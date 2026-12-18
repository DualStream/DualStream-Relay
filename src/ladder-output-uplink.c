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

/* Where the output meets the upload budget. Before the first connection of a
 * stream session the desktop output measures the upload and opens the
 * budget; every start joins it; every 64 messages on the wire the socket is
 * read and the encoder told the rate the budget leaves it, if that moved
 * enough to be worth reconfiguring the encoder. NVENC starts a new keyframe
 * at every change and AMF reopens its session, so small moves are left
 * alone. */

#include "ladder-output-internal.h"

#include <math.h>
#include <string.h>

#include <util/dstr.h>
#include <plugin-support.h>

#include "uplink-probe.h"
#include "uplink-session.h"

/* Messages between two readings of the socket: 84 KB of stream, 84 ms of it
 * at 8 Mbps and a third of a second at 2. */
#define SAMPLE_EVERY_CHUNKS 64

/* The least the probe asks of the line per stream, so a stream set low still
 * finds out whether the line could carry more. */
#define PROBE_FLOOR_KBPS 3500

/* An AAC track of 160 kbps as transport stream. */
#define AUDIO_TRACK_TS_KBPS 163

/* A move the budget did not decide, only drifted into as the audio and
 * framing were measured, has to be this large to be written. */
#define DRIFT_SHARE_PERCENT 5

static uint32_t ts_kbps(uint32_t kbps)
{
	return (uint32_t)((uint64_t)kbps * 188 / 184);
}

/* The rate an encoder was set up to send, and whether it can be moved while
 * it runs. A quality-driven encoder has no rate to move. */
static uint32_t encoder_tier(obs_encoder_t *encoder, bool *steerable)
{
	obs_data_t *settings = obs_encoder_get_settings(encoder);
	const char *rate_control = obs_data_get_string(settings, "rate_control");
	long long kbps = obs_data_get_int(settings, "bitrate");
	if (rate_control && astrcmpi(rate_control, "CQVBR") == 0 && obs_data_get_int(settings, "max_bitrate") > 0)
		kbps = obs_data_get_int(settings, "max_bitrate");
	const bool quality = rate_control && (astrcmpi(rate_control, "CQP") == 0 || astrcmpi(rate_control, "CRF") == 0 ||
					      astrcmpi(rate_control, "ICQ") == 0 ||
					      astrcmpi(rate_control, "Lossless") == 0);
	obs_data_release(settings);
	*steerable = !quality && kbps > 0;
	return kbps > 0 ? (uint32_t)kbps : 0;
}

static uint32_t audio_tracks(obs_output_t *output)
{
	uint32_t count = 0;
	while (count < MAX_OUTPUT_AUDIO_ENCODERS && obs_output_get_audio_encoder(output, count))
		count++;
	return count;
}

static void set_rates(obs_encoder_t *encoder, long long bitrate, long long max_bitrate)
{
	obs_data_t *settings = obs_data_create();
	obs_data_set_int(settings, "bitrate", bitrate);
	obs_data_set_int(settings, "max_bitrate", max_bitrate);
	obs_encoder_update(encoder, settings);
	obs_data_release(settings);
}

static void write_rate(struct dsr_ladder_output *o, uint32_t kbps)
{
	/* A stop is winding the encoder down; a write now could reach it after
	 * it has gone. */
	if (o->stopping)
		return;
	obs_encoder_t *encoder = obs_output_get_video_encoder2(o->output, 0);
	if (!encoder)
		return;
	if (!o->rates_saved) {
		obs_data_t *settings = obs_encoder_get_settings(encoder);
		o->saved_bitrate = obs_data_get_int(settings, "bitrate");
		o->saved_max_bitrate = obs_data_get_int(settings, "max_bitrate");
		obs_data_release(settings);
		o->rates_saved = true;
	}
	/* Both figures, so a VBR encoder is held to the rate as well. */
	set_rates(encoder, kbps, kbps);
	o->written_kbps = kbps;
}

static void restore_rates(struct dsr_ladder_output *o)
{
	if (!o->rates_saved)
		return;
	o->rates_saved = false;
	o->written_kbps = 0;
	obs_encoder_t *encoder = obs_output_get_video_encoder2(o->output, 0);
	if (encoder)
		set_rates(encoder, o->saved_bitrate, o->saved_max_bitrate);
}

/* Ask the line for both streams when the mobile one will run, and size a
 * ladder to the desktop's part of what it carries. */
void dsr_ladder_uplink_measure(struct dsr_ladder_output *o)
{
	const uint64_t session = dsr_ladder_current_session();
	if (o->leg != DSR_UPLINK_DESKTOP || o->measured_session == session)
		return;
	o->measured_session = session;
	restore_rates(o);

	obs_encoder_t *encoder = obs_output_get_video_encoder2(o->output, 0);
	o->tier_kbps = encoder ? encoder_tier(encoder, &o->tier_steerable) : 0;
	const uint32_t nv_estimate = audio_tracks(o->output) * AUDIO_TRACK_TS_KBPS;
	const uint32_t mobile = dsr_uplink_mobile_plan();
	const uint32_t mobile_ts = mobile ? ts_kbps(mobile) + AUDIO_TRACK_TS_KBPS : 0;
	uint32_t target = ts_kbps(o->tier_kbps) + nv_estimate + mobile_ts;
	const uint32_t probe_floor = PROBE_FLOOR_KBPS * (mobile ? 2 : 1);
	if (target < probe_floor)
		target = probe_floor;

	char probe_id[512];
	struct dsr_uplink_probe_result result = {0};
	bool measured = false;
	if (dsr_uplink_probe_stream_id(o->stream_id, probe_id, sizeof(probe_id))) {
		struct dsr_srt_link *link = dsr_srt_link_create();
		pthread_mutex_lock(&o->start_mutex);
		o->probe_link = link;
		const bool stopped = o->abort_start;
		pthread_mutex_unlock(&o->start_mutex);

		if (link && !stopped)
			measured = dsr_uplink_probe(link, o->server, probe_id, target, &o->abort_start, &result);

		pthread_mutex_lock(&o->start_mutex);
		o->probe_link = NULL;
		pthread_mutex_unlock(&o->start_mutex);
		dsr_srt_link_destroy(link);
	}
	if (o->abort_start)
		return;

	dsr_uplink_session_begin(measured ? result.capacity_kbps : 0, measured && result.open);
	if (measured)
		dsr_uplink_test_record(result.capacity_kbps, result.open);

	/* A Twitch ladder asked for next is sized to what the line carries,
	 * not to what the profile was set to, so a thin upload is offered the
	 * one picture it can hold instead of a ladder it cannot. */
	if (measured) {
		const double desktop = (double)o->tier_kbps + nv_estimate;
		const double share = desktop > 0.0 ? desktop / (desktop + mobile_ts) : 1.0;
		const double start = (double)dsr_uplink_start_from_probe(result.capacity_kbps);
		int video = (int)lround(start * share) - (int)nv_estimate;
		if (video < DSR_UPLINK_FLOOR_KBPS)
			video = DSR_UPLINK_FLOOR_KBPS;
		const int configured = dsr_ladder_uplink_kbps();
		if (configured <= 0 || video < configured)
			dsr_ladder_set_uplink_kbps(video);
	}
}

/* The encoder now in slot 0 sets the tier, read before any rate is written
 * to it. What was written to the one before it went with that one. */
void dsr_ladder_uplink_encoder_replaced(struct dsr_ladder_output *o)
{
	o->rates_saved = false;
	o->written_kbps = 0;
	obs_encoder_t *encoder = obs_output_get_video_encoder2(o->output, 0);
	o->tier_steerable = false;
	o->tier_kbps = encoder ? encoder_tier(encoder, &o->tier_steerable) : 0;
}

void dsr_ladder_uplink_join(struct dsr_ladder_output *o)
{
	o->uplink_joined = false;
	o->uplink_steers = false;
	o->seen_decisions = 0;
	o->media_set = false;
	o->video_bytes = 0;
	o->chunks_since_sample = 0;
	o->sampled = false;
	o->congestion = 0.0f;

	obs_encoder_t *encoder = obs_output_get_video_encoder2(o->output, 0);
	if (!encoder)
		return;
	/* The mobile output is built fresh for each publish, so its first start
	 * is where its own rate is read. */
	if (o->leg == DSR_UPLINK_MOBILE && o->tier_kbps == 0)
		o->tier_kbps = encoder_tier(encoder, &o->tier_steerable);

	const uint32_t audio = audio_tracks(o->output) * AUDIO_TRACK_TS_KBPS;
	/* A ladder's encoders are attached by now; the spec alone outlives the
	 * session it was prepared for. */
	const bool plain = o->encoders == NULL;
	struct dsr_uplink_rails rails;
	if (plain && o->tier_steerable) {
		rails.tier_kbps = o->tier_kbps;
		rails.floor_kbps = DSR_UPLINK_FLOOR_KBPS < o->tier_kbps ? DSR_UPLINK_FLOOR_KBPS : o->tier_kbps;
		rails.non_video_estimate_kbps = audio;
		o->uplink_steers = true;
	} else {
		/* A Twitch ladder, or an encoder that cannot change its rate:
		 * counted as part of what the line carries, never moved. */
		uint32_t fixed = plain ? o->tier_kbps : 0;
		for (size_t i = 0; !plain && i < o->spec.count; i++)
			fixed += (uint32_t)o->spec.renditions[i].bitrate_kbps;
		rails.tier_kbps = 0;
		rails.floor_kbps = 0;
		rails.non_video_estimate_kbps = ts_kbps(fixed) + audio;
		if (plain)
			obs_log(LOG_INFO, "this stream's encoder cannot change its rate while live, so the upload "
					  "budget leaves it alone");
	}

	uint32_t start = 0;
	if (!dsr_uplink_session_join(o->leg, &rails, &start))
		return;
	o->uplink_joined = true;
	const uint32_t current = o->written_kbps ? o->written_kbps : o->tier_kbps;
	if (o->uplink_steers && start > 0 && start != current)
		write_rate(o, start);
	else if (o->uplink_steers)
		o->written_kbps = current;
}

/* AMF lets the first update after its session opens go by without applying
 * it, and the write made at join came before the session opened. This one
 * is the update it lets go by, so the next real one lands. */
void dsr_ladder_uplink_started(struct dsr_ladder_output *o)
{
	if (!o->uplink_steers)
		return;
	obs_encoder_t *encoder = obs_output_get_video_encoder2(o->output, 0);
	const char *id = encoder ? obs_encoder_get_id(encoder) : NULL;
	if (!id || !strstr(id, "_amf"))
		return;
	obs_data_t *nothing = obs_data_create();
	obs_encoder_update(encoder, nothing);
	obs_data_release(nothing);
}

void dsr_ladder_uplink_sample(struct dsr_ladder_output *o)
{
	if (!o->uplink_joined || !o->media_set)
		return;
	/* The first reading as soon as anything has gone out, then one every
	 * SAMPLE_EVERY_CHUNKS messages. */
	if (o->sampled ? o->chunks_since_sample < SAMPLE_EVERY_CHUNKS : o->chunks_since_sample == 0)
		return;
	o->chunks_since_sample = 0;
	o->sampled = true;

	struct dsr_uplink_observation obs = {0};
	obs.leg = o->leg;
	obs.media_ns = (uint64_t)o->media_90k * 100000 / 9;
	obs.has_video_bytes = o->uplink_steers;
	obs.video_bytes = o->video_bytes;
	obs.has_mux_bytes = true;
	obs.mux_bytes = o->total_bytes;
	struct dsr_srt_counters counters;
	obs.connected = dsr_srt_counters(o->link, &counters);
	if (obs.connected) {
		obs.counters.sent = counters.sent;
		obs.counters.retransmitted = counters.retransmitted;
		obs.counters.dropped = counters.dropped;
		obs.counters.acks = counters.acks;
		obs.counters.rtt_ms = counters.rtt_ms;
		obs.counters.window_ms = counters.window_ms;
	}

	struct dsr_uplink_outcome out;
	if (!dsr_uplink_session_observe(&obs, &out))
		return;
	/* A decision counts as one here whichever stream's sample made it. */
	const bool decided = out.decisions != o->seen_decisions;
	o->seen_decisions = out.decisions;

	/* What OBS colours its status bar square by: a queue on its way to the
	 * level the budget cuts at, or packets given up. */
	if (out.floor_exhausted || (out.has_evidence && out.evidence.drops > 0)) {
		o->congestion = 1.0f;
	} else if (out.has_evidence && !isnan(out.evidence.queue_ms)) {
		const double share = out.evidence.queue_ms / 150.0;
		o->congestion = (float)(share > 1.0 ? 1.0 : share);
	}

	if (!o->uplink_steers || !out.has_setpoint[o->leg])
		return;
	const uint32_t target = out.setpoint[o->leg];
	const uint32_t live = o->written_kbps ? o->written_kbps : o->tier_kbps;
	const bool drift_worth = (uint64_t)target * 100 <= (uint64_t)live * (100 - DRIFT_SHARE_PERCENT) ||
				 (uint64_t)target * 100 >= (uint64_t)live * (100 + DRIFT_SHARE_PERCENT);
	if (decided ? dsr_uplink_worth_writing(live, target) : drift_worth)
		write_rate(o, target);
}

void dsr_ladder_uplink_lost(struct dsr_ladder_output *o)
{
	if (o->uplink_joined)
		dsr_uplink_session_disconnected(o->leg);
}

/* The stream is over for good: out of the budget, and the encoder given back
 * its own rates. */
void dsr_ladder_uplink_leave(struct dsr_ladder_output *o)
{
	restore_rates(o);
	if (!o->uplink_joined)
		return;
	o->uplink_joined = false;
	dsr_uplink_session_leave(o->leg);
}
