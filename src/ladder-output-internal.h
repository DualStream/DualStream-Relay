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

#pragma once

#include <obs-module.h>
#include <util/deque.h>
#include <util/threading.h>

#include "ladder.h"
#include "ladder-srt.h"
#include "ladder-ts.h"
#include "uplink-law.h"

/* Shared between the output's lifecycle and its writer thread.
 *
 * Ownership is one-directional: the lifecycle side (start, stop, destroy,
 * all on threads OBS drives) creates the link, the muxer, the queue and the
 * writer thread, and is the only side that frees them or joins the writer.
 * The writer only consumes the queue and reports a lost link. */

struct dsr_queued_packet {
	uint8_t *data;
	size_t size;
	int64_t pts;
	int64_t dts;
	int32_t timebase_num;
	int32_t timebase_den;
	size_t track;
	bool video;
	bool keyframe;
};

struct dsr_ladder_output {
	obs_output_t *output;

	/* The start thread, and the flags that decide whether the lifecycle
	 * side joins it or it lets go of itself. */
	pthread_mutex_t start_mutex;
	pthread_t start_thread;
	bool connecting;
	volatile bool abort_start;

	pthread_t write_thread;
	bool write_thread_active;
	pthread_mutex_t queue_mutex;
	struct deque queue;
	os_sem_t *write_sem;
	os_event_t *stop_event;

	volatile bool active;
	volatile bool stopping;

	/* The link exists from the moment a start begins, so a stop can break
	 * a connect or a send in progress from any thread. */
	struct dsr_srt_link *link;
	struct dsr_ts_mux *mux;

	struct dsr_ladder_encoders *encoders;
	/* The H.264 encoder a plain stream goes out on in place of OBS's own,
	 * when that one makes another codec (dsr_plain_h264_keep). */
	struct dsr_plain_h264 plain;
	struct dsr_ladder_spec spec;
	bool spec_valid;
	uint64_t session;
	size_t video_count;
	size_t audio_count;

	bool base_set;
	int64_t offset_90k;

	/* Said once per session: a rendition whose keyframes went out with no
	 * parameter sets at all, which is a stream the relay cannot read. */
	bool video_header_reported;

	uint64_t total_bytes;
	uint64_t connect_started_ns;
	int connect_time_ms;

	char *server;
	char *stream_id;

	/* Which stream this output carries: the desktop one OBS starts, or the
	 * mobile one this plugin starts beside it. Only the desktop one has a
	 * ladder and reports to the dock. */
	int leg;
	/* The mobile stream going out by itself, so nothing before it has put
	 * Twitch Test Mode on the channels. */
	bool solo;

	/* The upload probe's own link while it runs, so a stop can break it.
	 * Guarded by start_mutex. */
	struct dsr_srt_link *probe_link;
	uint64_t measured_session;

	/* The video rate the stream was set up with, which the budget never
	 * goes above, and the rate last written to its encoder. */
	uint32_t tier_kbps;
	bool tier_steerable;
	uint32_t written_kbps;
	bool uplink_joined;
	bool uplink_steers;
	uint64_t seen_decisions;

	/* The encoder's own rates before the budget first wrote to it, put
	 * back when the stream ends. OBS only sets them again at a start when
	 * nothing else has the encoder, so a recording sharing it, or the next
	 * stream, would otherwise carry the last cut. */
	bool rates_saved;
	long long saved_bitrate;
	long long saved_max_bitrate;

	/* What the budget reads on the writer thread: the stream's media time
	 * as the latest decode time muxed, and the bytes of the video it
	 * steers. */
	bool media_set;
	int64_t media_90k;
	uint64_t video_bytes;
	uint32_t chunks_since_sample;
	bool sampled;
	volatile float congestion;
};

/* Writer side, in ladder-output-writer.c. */
void *dsr_ladder_write_thread(void *data);
bool dsr_ladder_sink_chunk(void *ctx, const uint8_t *chunk, size_t len);
void dsr_ladder_free_queue(struct dsr_ladder_output *o);
void dsr_ladder_queue_packet(struct dsr_ladder_output *o, const struct encoder_packet *packet);

/* The upload budget, in ladder-output-uplink.c. Measure runs once per stream
 * session on the desktop output's start thread, before its ladder is asked
 * for; join runs on every start, before the encoders are initialised, and
 * started once capture has begun. The writer samples between packets.
 * Encoder replaced follows a change of encoder in slot 0 that the session's
 * measure did not see, and comes before the join. */
void dsr_ladder_uplink_measure(struct dsr_ladder_output *o);
void dsr_ladder_uplink_encoder_replaced(struct dsr_ladder_output *o);
void dsr_ladder_uplink_join(struct dsr_ladder_output *o);
void dsr_ladder_uplink_started(struct dsr_ladder_output *o);
void dsr_ladder_uplink_sample(struct dsr_ladder_output *o);
void dsr_ladder_uplink_lost(struct dsr_ladder_output *o);
void dsr_ladder_uplink_leave(struct dsr_ladder_output *o);
