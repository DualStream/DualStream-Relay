/*
DualStream Relay for OBS
Copyright (C) 2026 Dual Stream Studio Inc <hello@dualstream.gg>

SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

/* The upload probe. Filler goes out against an absolute schedule: each tick
 * sends what the schedule says should have left by the end of it and then
 * sleeps to that tick's deadline, so time spent sending comes out of the
 * sleep and never out of the rate. The relay closes a publish that sends no
 * program tables, so the PAT and PMT of one video stream go out at the head
 * and twice a second after, and nothing else but null packets ever does. */

#include "uplink-probe.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <obs-module.h>
#include <util/platform.h>
#include <plugin-support.h>

#include "ladder-ts-internal.h"
#include "uplink-law.h"

#define RUNGS 4
#define TICK_NS 50000000ULL
#define WARMUP_SECONDS 2.0
#define STEP_SECONDS 1.0
#define SEND_SECONDS (WARMUP_SECONDS + STEP_SECONDS * RUNGS)
#define SAMPLE_SECONDS 0.5
/* A fresh socket settles over its first second; that is not the line. */
#define SETTLE_SECONDS 1.0
#define PSI_SECONDS 0.5
/* Time for the last resends to land, counted in packets but never in time. */
#define DRAIN_MS 500
#define MIN_MAX_CHUNK 128
/* First-pass loss past which a step has found the line's limit. */
#define SATURATION_LOSS 0.05
/* Loss past which a line is full whatever its queue shows. */
#define FULL_LINK_LOSS 0.5
/* A line carrying under a quarter of the target is measured again at a
 * quarter of it, where the steps can find its limit. */
#define LOWER_PROBE_DIVISOR 4

static const double multipliers[RUNGS] = {1.0, 1.33, 1.66, 2.0};

struct rung {
	double offered_kbps;
	double secs;
	uint64_t sent;
	uint64_t retransmitted;
	uint64_t lost;
	uint64_t dropped;
	double rtt_peak_ms;
};

struct samples {
	struct rung steps[RUNGS];
	/* The ~2 s the probe held the stream's own rate, after the socket
	 * settled. */
	struct rung at_rate;
	double rtt_min_ms;
	bool any;
	bool has_prev;
	double prev_elapsed;
	struct dsr_srt_counters prev;
};

static bool rung_valid(const struct rung *r)
{
	return r->secs >= 0.4 && r->sent > 0;
}

/* Payload that left for the first time, never above what the step offered. */
static double rung_goodput(const struct rung *r)
{
	uint64_t good = r->sent - (r->retransmitted < r->sent ? r->retransmitted : r->sent);
	good -= r->dropped < good ? r->dropped : good;
	const double kbps = (double)good * DSR_UPLINK_TS_PAYLOAD_BYTES * 8.0 / r->secs / 1000.0;
	return fmin(kbps, r->offered_kbps);
}

/* First-pass loss share of the sends, each packet the receiver reported
 * missing counted once. libsrt counts a packet into pktSndLoss again on every
 * repeat report that names it after its retransmission came up, so on a path
 * whose retransmissions take longer than the receiver's report interval the
 * counter passes the packets sent. Every missing packet is retransmitted at
 * least once or abandoned as too late, which bounds the count as well. */
static double rung_loss(const struct rung *r)
{
	const uint64_t bound = r->retransmitted + r->dropped;
	const uint64_t lost = r->lost < bound ? r->lost : bound;
	return r->sent ? (double)lost / (double)r->sent : 0.0;
}

static uint64_t grown(uint64_t now, uint64_t before)
{
	return now > before ? now - before : 0;
}

static void add_slice(struct rung *r, const struct dsr_srt_counters *now, const struct dsr_srt_counters *before,
		      double secs, bool count_time)
{
	r->sent += grown(now->sent, before->sent);
	r->retransmitted += grown(now->retransmitted, before->retransmitted);
	r->lost += grown(now->lost, before->lost);
	r->dropped += grown(now->dropped, before->dropped);
	if (count_time)
		r->secs += secs;
	if (now->rtt_ms > r->rtt_peak_ms)
		r->rtt_peak_ms = now->rtt_ms;
}

/* One reading of the socket, credited to the step its midpoint fell in. */
static void sample(struct samples *s, struct dsr_srt_link *link, double elapsed, bool count_time)
{
	struct dsr_srt_counters now;
	if (!dsr_srt_counters(link, &now))
		return;
	s->any = true;
	if (now.rtt_ms > 0.0 && (s->rtt_min_ms == 0.0 || now.rtt_ms < s->rtt_min_ms))
		s->rtt_min_ms = now.rtt_ms;

	if (s->has_prev && now.sent >= s->prev.sent) {
		const double mid = (s->prev_elapsed + elapsed) / 2.0;
		const double secs = elapsed - s->prev_elapsed;
		if (mid >= WARMUP_SECONDS) {
			int index = (int)((mid - WARMUP_SECONDS) / STEP_SECONDS);
			if (index > RUNGS - 1)
				index = RUNGS - 1;
			add_slice(&s->steps[index], &now, &s->prev, secs, count_time);
		}
		if (mid >= SETTLE_SECONDS && mid < WARMUP_SECONDS + STEP_SECONDS)
			add_slice(&s->at_rate, &now, &s->prev, secs, count_time);
	}
	s->prev = now;
	s->prev_elapsed = elapsed;
	s->has_prev = true;
}

static bool saturated(const struct samples *s)
{
	for (int i = 0; i < RUNGS; i++) {
		if (rung_valid(&s->steps[i]) && rung_loss(&s->steps[i]) > SATURATION_LOSS)
			return true;
	}
	return false;
}

/* What the schedule wants sent by time t: the warmup at the target, then
 * each step at its multiple. */
static double offered_bytes_by(double t, uint32_t target_kbps)
{
	const double per_second = (double)target_kbps * 1000.0 / 8.0;
	double total = fmin(t, WARMUP_SECONDS) * per_second;
	double rest = t - WARMUP_SECONDS;
	for (int i = 0; i < RUNGS && rest > 0.0; i++) {
		const double span = fmin(rest, STEP_SECONDS);
		total += span * per_second * multipliers[i];
		rest -= span;
	}
	return total;
}

struct psi_sink {
	struct dsr_srt_link *link;
	bool ok;
};

static bool psi_send(void *ctx, const uint8_t *chunk, size_t len)
{
	struct psi_sink *sink = ctx;
	sink->ok = dsr_srt_send(sink->link, chunk, len);
	return sink->ok;
}

/* PAT and PMT, padded with null packets to one message. */
static bool send_tables(struct dsr_ts_mux *mux, struct psi_sink *sink, const uint8_t *null_packet)
{
	sink->ok = true;
	if (!dsr_ts_write_tables(mux))
		return false;
	for (int i = 0; i < DSR_TS_CHUNK_PACKETS - 2; i++) {
		if (!dsr_ts_emit_packet(mux, null_packet))
			return false;
	}
	return sink->ok;
}

static double seconds_since(uint64_t start_ns)
{
	return (double)(os_gettime_ns() - start_ns) / 1e9;
}

static bool run_ramp(struct dsr_srt_link *link, uint32_t target_kbps, const volatile bool *abort_flag,
		     struct samples *s)
{
	memset(s, 0, sizeof(*s));
	for (int i = 0; i < RUNGS; i++)
		s->steps[i].offered_kbps = target_kbps * multipliers[i];
	s->at_rate.offered_kbps = target_kbps;

	uint8_t null_packet[DSR_TS_PACKET_SIZE];
	memset(null_packet, 0xFF, sizeof(null_packet));
	null_packet[0] = 0x47;
	null_packet[1] = 0x1F;
	null_packet[2] = 0xFF;
	null_packet[3] = 0x10;
	uint8_t null_chunk[DSR_TS_CHUNK_SIZE];
	for (int i = 0; i < DSR_TS_CHUNK_PACKETS; i++)
		memcpy(null_chunk + i * DSR_TS_PACKET_SIZE, null_packet, DSR_TS_PACKET_SIZE);

	struct psi_sink sink = {.link = link, .ok = true};
	struct dsr_ts_mux *mux = dsr_ts_mux_create(psi_send, &sink);
	if (!mux || !dsr_ts_mux_add_video(mux, NULL, 0, false)) {
		dsr_ts_mux_destroy(mux);
		return false;
	}

	/* Two ticks of the top step, so a send that stalled catches up without
	 * flooding. */
	const double top_per_tick = target_kbps * multipliers[RUNGS - 1] * 1000.0 / 8.0 * (TICK_NS / 1e9) /
				    DSR_TS_CHUNK_SIZE;
	uint64_t max_chunk = (uint64_t)ceil(top_per_tick * 2.0);
	if (max_chunk < MIN_MAX_CHUNK)
		max_chunk = MIN_MAX_CHUNK;

	const uint64_t start_ns = os_gettime_ns();
	uint64_t pushed = 0;
	uint64_t tick = 0;
	double next_sample = SAMPLE_SECONDS;
	double next_tables = 0.0;
	bool sending = true;
	while (sending && !*abort_flag) {
		const double elapsed = seconds_since(start_ns);
		if (elapsed >= SEND_SECONDS)
			break;
		if (elapsed >= next_tables) {
			if (!send_tables(mux, &sink, null_packet))
				break;
			pushed++;
			next_tables += PSI_SECONDS;
		}
		const double horizon = fmin((double)(tick + 1) * (TICK_NS / 1e9), SEND_SECONDS);
		const double deficit = offered_bytes_by(horizon, target_kbps) - (double)pushed * DSR_TS_CHUNK_SIZE;
		uint64_t count = deficit > 0.0 ? (uint64_t)(deficit / DSR_TS_CHUNK_SIZE) : 0;
		if (count > max_chunk)
			count = max_chunk;
		for (uint64_t i = 0; i < count; i++) {
			if (!dsr_srt_send(link, null_chunk, sizeof(null_chunk))) {
				sending = false;
				break;
			}
			pushed++;
		}
		if (elapsed >= next_sample) {
			sample(s, link, elapsed, true);
			next_sample += SAMPLE_SECONDS;
			/* The limit is found; every step past it only piles resends
			 * onto a line already full. */
			if (saturated(s))
				break;
		}
		tick++;
		os_sleepto_ns(start_ns + tick * TICK_NS);
	}
	dsr_ts_mux_destroy(mux);
	if (*abort_flag)
		return false;

	const double send_end = seconds_since(start_ns);
	sample(s, link, send_end, true);
	os_sleep_ms(DRAIN_MS);
	sample(s, link, send_end + DRAIN_MS / 1000.0, false);
	return s->any;
}

/* Under the knee on loss, and its round trip within a clean queue of the
 * probe's baseline. */
static bool rung_clean(const struct rung *r, double rtt_min_ms)
{
	return rung_valid(r) && rung_loss(r) <= SATURATION_LOSS && rtt_min_ms > 0.0 && r->rtt_peak_ms > 0.0 &&
	       r->rtt_peak_ms - rtt_min_ms < DSR_UPLINK_CLEAN_QUEUE_MS;
}

/* The rate a session may start from: what the probe carried at the stream's
 * own rate, less its first-pass loss. Higher only when every step stayed
 * clean on loss and on queue, so the best of them is a floor of the line. A
 * one-second step above the line's rate fills the router's buffer before it
 * loses anything, which is why the queue has to stay clean as well. */
static void start_capacity(const struct samples *s, struct dsr_uplink_probe_result *out)
{
	const double at_rate =
		rung_valid(&s->at_rate) ? rung_goodput(&s->at_rate) * (1.0 - fmin(rung_loss(&s->at_rate), 1.0)) : 0.0;
	bool any_valid = false;
	bool all_clean = true;
	double best = 0.0;
	for (int i = 0; i < RUNGS; i++) {
		if (!rung_valid(&s->steps[i]))
			continue;
		any_valid = true;
		if (!rung_clean(&s->steps[i], s->rtt_min_ms))
			all_clean = false;
		best = fmax(best, rung_goodput(&s->steps[i]));
	}
	all_clean = all_clean && any_valid;
	const double kbps = fmax(at_rate, all_clean ? best : 0.0);
	out->capacity_kbps = (uint32_t)lround(kbps);
	out->open = all_clean && out->capacity_kbps > 0;
	out->rtt_min_ms = s->rtt_min_ms;
}

/* What the line carried when it could not hold the stream's rate: loss past
 * the knee with a queue growing, or most of it lost. Otherwise the best step
 * stands. */
static double delivered(const struct samples *s)
{
	const struct rung *a = &s->at_rate;
	const double loss = rung_loss(a);
	const bool queue_grew = s->rtt_min_ms > 0.0 && a->rtt_peak_ms - s->rtt_min_ms >= DSR_UPLINK_CLEAN_QUEUE_MS;
	if (rung_valid(a) && loss > SATURATION_LOSS && (queue_grew || loss > FULL_LINK_LOSS))
		return rung_goodput(a) * (1.0 - fmin(loss, 1.0));
	double best = 0.0;
	for (int i = 0; i < RUNGS; i++) {
		if (rung_valid(&s->steps[i]))
			best = fmax(best, rung_goodput(&s->steps[i]));
	}
	return best;
}

static bool probe_once(struct dsr_srt_link *link, const char *server_url, const char *stream_id, uint32_t target_kbps,
		       const volatile bool *abort_flag, struct samples *s)
{
	char error[256] = {0};
	if (!dsr_srt_connect(link, server_url, stream_id, DSR_SRT_UNPACED, error, sizeof(error))) {
		obs_log(LOG_WARNING, "upload probe could not connect: %s", error);
		return false;
	}
	const bool measured = run_ramp(link, target_kbps, abort_flag, s);
	dsr_srt_close(link);
	if (measured)
		obs_log(LOG_INFO, "upload probe at %u kbps carried %.0f kbps, round trip %.0f ms", target_kbps,
			delivered(s), s->rtt_min_ms);
	return measured;
}

bool dsr_uplink_probe_stream_id(const char *stream_id, char *out, size_t out_len)
{
	static const char prefix[] = "r=relay/";
	static const char *const suffixes[] = {"_landscape", "_portrait"};
	const char *path = stream_id ? strstr(stream_id, prefix) : NULL;
	if (!path)
		return false;
	path += sizeof(prefix) - 1;
	const char *end = strchr(path, ',');
	size_t len = end ? (size_t)(end - path) : strlen(path);
	for (size_t i = 0; i < sizeof(suffixes) / sizeof(suffixes[0]); i++) {
		const size_t suffix_len = strlen(suffixes[i]);
		if (len > suffix_len && memcmp(path + len - suffix_len, suffixes[i], suffix_len) == 0) {
			len -= suffix_len;
			break;
		}
	}
	if (len == 0)
		return false;
	const int written = snprintf(out, out_len, "#!::r=preflight/%.*s,m=publish", (int)len, path);
	return written > 0 && (size_t)written < out_len;
}

static bool probe_single(struct dsr_srt_link *link, const char *server_url, const char *probe_stream_id,
			 uint32_t target_kbps, const volatile bool *abort_flag, struct samples *s,
			 struct dsr_uplink_probe_result *out)
{
	memset(out, 0, sizeof(*out));
	if (target_kbps == 0 || !probe_once(link, server_url, probe_stream_id, target_kbps, abort_flag, s))
		return false;
	start_capacity(s, out);
	return true;
}

bool dsr_uplink_probe_single(struct dsr_srt_link *link, const char *server_url, const char *probe_stream_id,
			     uint32_t target_kbps, const volatile bool *abort_flag, struct dsr_uplink_probe_result *out)
{
	struct samples s;
	return probe_single(link, server_url, probe_stream_id, target_kbps, abort_flag, &s, out) &&
	       out->capacity_kbps > 0;
}

bool dsr_uplink_probe(struct dsr_srt_link *link, const char *server_url, const char *probe_stream_id,
		      uint32_t target_kbps, const volatile bool *abort_flag, struct dsr_uplink_probe_result *out)
{
	struct samples s;
	if (!probe_single(link, server_url, probe_stream_id, target_kbps, abort_flag, &s, out))
		return false;

	if (delivered(&s) < (double)target_kbps / LOWER_PROBE_DIVISOR) {
		struct samples lower;
		const uint32_t lower_kbps = target_kbps / LOWER_PROBE_DIVISOR;
		if (probe_once(link, server_url, probe_stream_id, lower_kbps, abort_flag, &lower)) {
			start_capacity(&lower, out);
			if (s.rtt_min_ms > 0.0 && (out->rtt_min_ms == 0.0 || s.rtt_min_ms < out->rtt_min_ms))
				out->rtt_min_ms = s.rtt_min_ms;
		} else if (*abort_flag) {
			return false;
		}
	}
	return out->capacity_kbps > 0;
}
