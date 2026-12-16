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

/* What one stream's socket measured between two of its samples.
 *
 * Rates are taken over a whole keyframe cycle of media, never one sample: a
 * keyframe leaves as a burst, so the sample holding it reads several times the
 * stream's rate and the one after it a fraction. The queue is read once a
 * cycle too, as the lowest round trip the cycle held above the baseline: a
 * keyframe lifts the round trip for part of its cycle and drains before the
 * next one, so only a level the whole cycle stayed above is a queue.
 *
 * The resend share is read over whole cycles as well. A lost burst is resent
 * in a run of samples that one sample reads as most of what it sent; only a
 * share that holds from one whole cycle to the next is a line carrying less
 * than it is sent. */

#include "uplink-law-internal.h"

#include <math.h>
#include <string.h>

static void window_clear(struct dsr_uplink_window *w)
{
	w->head = 0;
	w->count = 0;
	w->span_ms = 0.0;
	w->media_ms = 0.0;
	w->unique_kbit = 0.0;
	w->wire_kbit = 0.0;
	w->non_video_kbit = 0.0;
	w->sent = 0.0;
	w->retransmitted = 0.0;
}

static void window_pop(struct dsr_uplink_window *w)
{
	const struct dsr_uplink_slice *oldest = &w->slices[w->head];
	w->media_ms -= oldest->media_ms;
	w->unique_kbit -= oldest->unique_kbit;
	w->wire_kbit -= oldest->wire_kbit;
	w->non_video_kbit -= oldest->non_video_kbit;
	w->sent -= oldest->sent;
	w->retransmitted -= oldest->retransmitted;
	w->head = (w->head + 1) % DSR_UPLINK_SLICES;
	w->count--;
}

/* Add a sample, then let go of the oldest ones the window no longer needs to
 * span span_ms. */
static void window_push(struct dsr_uplink_window *w, const struct dsr_uplink_slice *slice, double span_ms)
{
	w->span_ms = span_ms;
	if (w->count == DSR_UPLINK_SLICES)
		window_pop(w);
	w->slices[(w->head + w->count) % DSR_UPLINK_SLICES] = *slice;
	w->count++;
	w->media_ms += slice->media_ms;
	w->unique_kbit += slice->unique_kbit;
	w->wire_kbit += slice->wire_kbit;
	w->non_video_kbit += slice->non_video_kbit;
	w->sent += slice->sent;
	w->retransmitted += slice->retransmitted;
	while (w->count > 0 && w->media_ms - w->slices[w->head].media_ms >= span_ms)
		window_pop(w);
}

/* kbit over the window as kbps, once it spans a whole cycle. */
static double window_rate(const struct dsr_uplink_window *w, double kbit)
{
	if (w->media_ms > 0.0 && w->media_ms >= w->span_ms)
		return kbit * 1000.0 / w->media_ms;
	return NAN;
}

/* Packets resent over every packet sent across the window, once it spans a
 * whole cycle. */
static double window_retransmit_share(const struct dsr_uplink_window *w)
{
	if (w->sent > 0.0 && w->media_ms >= w->span_ms)
		return fmax(w->retransmitted / w->sent, 0.0);
	return NAN;
}

void dsr_uplink_track_reset(struct dsr_uplink_track *t)
{
	memset(t, 0, sizeof(*t));
	t->min_rtt_ms = NAN;
	t->queue_points[0] = NAN;
	t->queue_points[1] = NAN;
	t->queue_points[2] = NAN;
	t->queue_low_rtt_ms = NAN;
	t->retransmit_points[0] = NAN;
	t->retransmit_points[1] = NAN;
	t->cycle_low_rtt_ms = NAN;
	t->quiet_low_rtt_ms = NAN;
	t->non_video_kbps = NAN;
	t->since_cut_ms = NAN;
	t->since_abandon_cut_ms = NAN;
	window_clear(&t->cycle);
	window_clear(&t->used);
}

/* A new socket starts from nothing but keeps what the stream's content costs
 * and how long ago the last cuts were. */
static void track_restart(struct dsr_uplink_track *t)
{
	const double non_video = t->non_video_kbps;
	const double since_cut = t->since_cut_ms;
	const uint64_t since_cut_acks = t->since_cut_acks;
	const double since_abandon_cut = t->since_abandon_cut_ms;
	dsr_uplink_track_reset(t);
	t->non_video_kbps = non_video;
	t->since_cut_ms = since_cut;
	t->since_cut_acks = since_cut_acks;
	t->since_abandon_cut_ms = since_abandon_cut;
}

double dsr_uplink_track_non_video(const struct dsr_uplink_track *t, uint32_t estimate_kbps)
{
	return isnan(t->non_video_kbps) ? (double)estimate_kbps : t->non_video_kbps;
}

double dsr_uplink_track_cycle_unique(const struct dsr_uplink_track *t)
{
	return window_rate(&t->cycle, t->cycle.unique_kbit);
}

double dsr_uplink_track_used_unique(const struct dsr_uplink_track *t)
{
	return window_rate(&t->used, t->used.unique_kbit);
}

double dsr_uplink_track_cycle_wire(const struct dsr_uplink_track *t)
{
	return window_rate(&t->cycle, t->cycle.wire_kbit);
}

/* Queue growth per ms of media over the last two cycles, when it rose on
 * both. */
double dsr_uplink_track_rising_slope(const struct dsr_uplink_track *t)
{
	const double older = t->queue_points[0];
	const double middle = t->queue_points[1];
	const double newer = t->queue_points[2];
	if (isnan(older) || isnan(middle) || isnan(newer))
		return NAN;
	const double span = t->queue_span_ms[0] + t->queue_span_ms[1];
	if (newer > middle && middle > older && span > 0.0)
		return (newer - older) / span;
	return NAN;
}

/* What the stream put on the wire over the two cycles the slope is taken
 * from: the rate the queue grew under. */
double dsr_uplink_track_slope_wire(const struct dsr_uplink_track *t)
{
	const double span = t->queue_span_ms[0] + t->queue_span_ms[1];
	if (span > 0.0)
		return (t->queue_span_wire_kbit[0] + t->queue_span_wire_kbit[1]) * 1000.0 / span;
	return NAN;
}

/* The slope whatever its sign, 0 without all three points. */
double dsr_uplink_track_slope(const struct dsr_uplink_track *t)
{
	const double older = t->queue_points[0];
	const double newer = t->queue_points[2];
	const double span = t->queue_span_ms[0] + t->queue_span_ms[1];
	if (isnan(older) || isnan(newer) || span <= 0.0)
		return 0.0;
	return (newer - older) / span;
}

/* Media time since the newest whole cycle began: the longest a queue has
 * taken to rise from that cycle's low to where it stands now. */
double dsr_uplink_track_since_reading_start(const struct dsr_uplink_track *t)
{
	return t->queue_span_ms[1] + t->since_point_ms;
}

void dsr_uplink_track_restart_quiet(struct dsr_uplink_track *t)
{
	t->quiet_ms = 0.0;
	t->quiet_low_rtt_ms = NAN;
}

void dsr_uplink_track_rebaseline(struct dsr_uplink_track *t, double min_rtt_ms)
{
	t->min_rtt_ms = min_rtt_ms;
	t->queue_points[0] = NAN;
	t->queue_points[1] = NAN;
	t->queue_points[2] = NAN;
	dsr_uplink_track_restart_quiet(t);
}

/* A cut moved the rate: drop the readings and the unfinished cycle, which
 * hold the old rate's queue and resends, so the next readings lie wholly
 * after the cut. */
void dsr_uplink_track_restart_queue_cycle(struct dsr_uplink_track *t)
{
	t->queue_low_rtt_ms = NAN;
	t->retransmit_points[0] = NAN;
	t->retransmit_points[1] = NAN;
	t->cycle_low_rtt_ms = NAN;
	t->since_point_ms = 0.0;
	t->since_point_wire_kbit = 0.0;
	t->since_point_sent = 0;
	t->since_point_retransmitted = 0;
	dsr_uplink_track_restart_quiet(t);
}

static bool counters_went_back(const struct dsr_uplink_counters *now, const struct dsr_uplink_counters *before)
{
	return now->sent < before->sent || now->retransmitted < before->retransmitted ||
	       now->dropped < before->dropped || now->acks < before->acks;
}

static double grown_bits(bool had, uint64_t before, bool has, uint64_t now, double otherwise)
{
	if (had && has && now >= before)
		return (double)(now - before) * 8.0;
	return otherwise;
}

/* Fold one sample in. False when it measured nothing: not connected, the
 * first sample, a new socket, no media elapsed, or nothing sent. */
bool dsr_uplink_track_update(struct dsr_uplink_track *t, const struct dsr_uplink_observation *obs,
			     bool min_rtt_frozen, double keyframe_ms, struct dsr_uplink_evidence *out)
{
	if (!obs->connected) {
		track_restart(t);
		return false;
	}

	const struct dsr_uplink_previous current = {
		.set = true,
		.media_ns = obs->media_ns,
		.counters = obs->counters,
		.has_video_bytes = obs->has_video_bytes,
		.video_bytes = obs->video_bytes,
		.has_mux_bytes = obs->has_mux_bytes,
		.mux_bytes = obs->mux_bytes,
	};
	const struct dsr_uplink_previous prev = t->previous;
	t->previous = current;
	if (!prev.set)
		return false;

	const struct dsr_uplink_counters *now = &obs->counters;
	if (counters_went_back(now, &prev.counters)) {
		track_restart(t);
		t->previous = current;
		return false;
	}
	/* Media time that went back spans nothing; the next sample measures
	 * from here. */
	if (obs->media_ns <= prev.media_ns)
		return false;
	const double media_ms = (double)(obs->media_ns - prev.media_ns) / 1000000.0;

	const uint64_t sent = now->sent - prev.counters.sent;
	uint64_t retransmitted = now->retransmitted - prev.counters.retransmitted;
	if (retransmitted > sent)
		retransmitted = sent;
	const double wire_bits = (double)sent * DSR_UPLINK_WIRE_PACKET_BYTES * 8.0;
	const double unique_bits = (double)(sent - retransmitted) * DSR_UPLINK_TS_PAYLOAD_BYTES * 8.0;
	const double mux_bits =
		grown_bits(prev.has_mux_bytes, prev.mux_bytes, obs->has_mux_bytes, obs->mux_bytes, unique_bits);
	const double video_bits =
		grown_bits(prev.has_video_bytes, prev.video_bytes, obs->has_video_bytes, obs->video_bytes, 0.0);

	/* A sample that sent nothing still spans media the cycle covers. */
	const struct dsr_uplink_slice slice = {
		.media_ms = media_ms,
		.unique_kbit = unique_bits / 1000.0,
		.wire_kbit = wire_bits / 1000.0,
		.non_video_kbit = (mux_bits - video_bits) / 1000.0,
		.sent = (double)sent,
		.retransmitted = (double)retransmitted,
	};
	window_push(&t->cycle, &slice, keyframe_ms);
	window_push(&t->used, &slice, fmax(DSR_UPLINK_USED_WINDOW_MS, keyframe_ms));
	const double non_video = window_rate(&t->cycle, t->cycle.non_video_kbit);
	if (!isnan(non_video))
		t->non_video_kbps = fmax(non_video, 0.0);
	if (sent == 0)
		return false;

	const double rtt = now->rtt_ms;
	if (now->acks >= DSR_UPLINK_ACK_WARMUP && isfinite(rtt) && rtt > 0.0) {
		if (isnan(t->min_rtt_ms))
			t->min_rtt_ms = rtt;
		else if (!min_rtt_frozen)
			t->min_rtt_ms = fmin(t->min_rtt_ms, rtt);
		t->cycle_low_rtt_ms = isnan(t->cycle_low_rtt_ms) ? rtt : fmin(t->cycle_low_rtt_ms, rtt);
	}
	t->since_point_ms += media_ms;
	t->since_point_wire_kbit += wire_bits / 1000.0;
	t->since_point_sent += sent;
	t->since_point_retransmitted += retransmitted;
	if (t->since_point_ms >= keyframe_ms) {
		t->retransmit_points[0] = t->retransmit_points[1];
		t->retransmit_points[1] = (double)t->since_point_retransmitted / (double)t->since_point_sent;
		t->queue_points[0] = t->queue_points[1];
		t->queue_points[1] = t->queue_points[2];
		t->queue_points[2] = t->cycle_low_rtt_ms;
		t->queue_span_ms[0] = t->queue_span_ms[1];
		t->queue_span_ms[1] = t->since_point_ms;
		t->queue_span_wire_kbit[0] = t->queue_span_wire_kbit[1];
		t->queue_span_wire_kbit[1] = t->since_point_wire_kbit;
		t->queue_low_rtt_ms = t->cycle_low_rtt_ms;
		t->cycle_low_rtt_ms = NAN;
		t->since_point_ms = 0.0;
		t->since_point_wire_kbit = 0.0;
		t->since_point_sent = 0;
		t->since_point_retransmitted = 0;
	}

	struct dsr_uplink_evidence e = {
		.media_ms = media_ms,
		.wire_kbps = wire_bits / media_ms,
		.unique_kbps = unique_bits / media_ms,
		.cycle_unique_kbps = dsr_uplink_track_cycle_unique(t),
		.non_video_kbps = t->non_video_kbps,
		.retransmit_share = (double)retransmitted / (double)sent,
		.cycle_retransmit_share = window_retransmit_share(&t->cycle),
		.drops = now->dropped - prev.counters.dropped,
		.acks = now->acks - prev.counters.acks,
		.rtt_ms = rtt,
		.queue_ms = NAN,
		.min_rtt_ms = t->min_rtt_ms,
		.window_ms = now->window_ms,
	};
	if (!isnan(t->queue_low_rtt_ms) && !isnan(t->min_rtt_ms))
		e.queue_ms = fmax(t->queue_low_rtt_ms - t->min_rtt_ms, 0.0);

	t->latest = e;
	t->has_latest = true;
	*out = e;
	return true;
}
