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

/* The writer thread of the dual format output: takes queued packets in the
 * order the encoders delivered them, restates their timestamps on one clock,
 * and hands them to the transport stream writer, whose chunks go straight
 * onto the SRT link. */

#include "ladder-output-internal.h"

#include <plugin-support.h>

/* Where the first decode time lands, in 90 kHz ticks: ten seconds, so the
 * clock reference that runs behind it never goes negative. */
#define TIMESTAMP_BASE_90K 900000

/* A copy of an encoder's packet, handed to the writer. The encoder never
 * waits on the link: the writer drains the queue at whatever pace the link
 * takes it. Nothing is queued once the session is over or before it began. */
void dsr_ladder_queue_packet(struct dsr_ladder_output *o, const struct encoder_packet *packet)
{
	if (!o->active || o->stopping)
		return;

	struct dsr_queued_packet queued = {
		.data = bmemdup(packet->data, packet->size),
		.size = packet->size,
		.pts = packet->pts,
		.dts = packet->dts,
		.timebase_num = packet->timebase_num,
		.timebase_den = packet->timebase_den,
		.track = packet->track_idx,
		.video = packet->type == OBS_ENCODER_VIDEO,
		.keyframe = packet->keyframe,
	};

	pthread_mutex_lock(&o->queue_mutex);
	deque_push_back(&o->queue, &queued, sizeof(queued));
	pthread_mutex_unlock(&o->queue_mutex);
	os_sem_post(o->write_sem);
}

void dsr_ladder_free_queue(struct dsr_ladder_output *o)
{
	pthread_mutex_lock(&o->queue_mutex);
	while (o->queue.size >= sizeof(struct dsr_queued_packet)) {
		struct dsr_queued_packet packet;
		deque_pop_front(&o->queue, &packet, sizeof(packet));
		bfree(packet.data);
	}
	deque_free(&o->queue);
	deque_init(&o->queue);
	pthread_mutex_unlock(&o->queue_mutex);
}

/* What actually went on the wire, headers and padding included, which is
 * the figure OBS turns into the bitrate on its status bar. */
bool dsr_ladder_sink_chunk(void *ctx, const uint8_t *chunk, size_t len)
{
	struct dsr_ladder_output *o = ctx;
	if (!dsr_srt_send(o->link, chunk, len))
		return false;
	o->total_bytes += len;
	o->chunks_since_sample++;
	return true;
}

static int64_t to_90k(int64_t value, int32_t num, int32_t den)
{
	if (den <= 0)
		return 0;
	return value * 90000 * num / den;
}

/* The parameter sets a keyframe needs in front of it, taken from the
 * encoder at the first packet it delivers.
 *
 * NVENC, AMF and QSV lift their header out of that first packet, so they
 * have none to hand over while the output is still starting, and the OBS
 * stream encoder is not asked to repeat one in band. A keyframe that
 * reaches the relay without either is dropped, and with no video admitted
 * the program stays on the standby screen for the whole stream. Read here,
 * where a packet in hand is proof the header exists. */
static void adopt_video_header(struct dsr_ladder_output *o, size_t index)
{
	obs_encoder_t *encoder = obs_output_get_video_encoder2(o->output, index);
	if (!encoder)
		return;
	uint8_t *header = NULL;
	size_t size = 0;
	if (!obs_encoder_get_extra_data(encoder, &header, &size))
		return;
	if (dsr_ts_mux_set_video_header(o->mux, index, header, size))
		obs_log(LOG_INFO, "video rendition %zu parameter sets read from the encoder (%zu bytes)", index,
			size);
}

static bool mux_packet(struct dsr_ladder_output *o, const struct dsr_queued_packet *packet)
{
	/* Every stream starts near zero; the first decode time seen fixes
	 * one offset for all of them. */
	if (!o->base_set) {
		o->offset_90k = TIMESTAMP_BASE_90K - to_90k(packet->dts, packet->timebase_num, packet->timebase_den);
		o->base_set = true;
	}
	const int64_t pts = to_90k(packet->pts, packet->timebase_num, packet->timebase_den) + o->offset_90k;
	const int64_t dts = to_90k(packet->dts, packet->timebase_num, packet->timebase_den) + o->offset_90k;

	/* The stream's media time for the upload budget, which only ever moves
	 * forward, and the video it steers. */
	if (!o->media_set || dts > o->media_90k) {
		o->media_90k = dts;
		o->media_set = true;
	}
	if (packet->video && packet->track == 0)
		o->video_bytes += packet->size;

	if (packet->video) {
		if (dsr_ts_mux_video_needs_header(o->mux, packet->track))
			adopt_video_header(o, packet->track);
		/* A keyframe with no parameter sets anywhere leaves the relay
		 * nothing to admit, and the stream looks healthy from here
		 * while no destination receives a picture. The streamer is
		 * told, because nothing else in the chain can tell them. */
		if (packet->keyframe && !o->video_header_reported &&
		    dsr_ts_mux_video_needs_header(o->mux, packet->track)) {
			o->video_header_reported = true;
			obs_log(LOG_ERROR,
				"video rendition %zu has no parameter sets and its keyframes will be dropped by the relay",
				packet->track);
			if (o->leg == DSR_UPLINK_DESKTOP)
				dsr_ladder_report_no_parameter_sets();
		}
		return dsr_ts_mux_write_video(o->mux, packet->track, packet->data, packet->size, pts, dts,
					      packet->keyframe);
	}
	return dsr_ts_mux_write_audio(o->mux, packet->track, packet->data, packet->size, pts);
}

void *dsr_ladder_write_thread(void *data)
{
	struct dsr_ladder_output *o = data;

	while (os_sem_wait(o->write_sem) == 0) {
		if (os_event_try(o->stop_event) == 0)
			break;

		struct dsr_queued_packet packet;
		bool have = false;
		pthread_mutex_lock(&o->queue_mutex);
		if (o->queue.size >= sizeof(packet)) {
			deque_pop_front(&o->queue, &packet, sizeof(packet));
			have = true;
		}
		pthread_mutex_unlock(&o->queue_mutex);
		if (!have)
			continue;

		const bool ok = mux_packet(o, &packet);
		bfree(packet.data);
		if (ok) {
			/* Read between packets, where the video counted so far and
			 * the bytes muxed from it agree. */
			dsr_ladder_uplink_sample(o);
			continue;
		}

		/* A send that fails because a stop broke the link is the stop
		 * doing its job. Any other failure is a lost link, reported as
		 * a disconnect so OBS retries. Either way this thread only
		 * leaves; the lifecycle side joins it and frees what it used. */
		if (!o->stopping) {
			obs_log(LOG_WARNING, "relay output lost the relay link");
			dsr_ladder_uplink_lost(o);
			o->active = false;
			obs_output_signal_stop(o->output, OBS_OUTPUT_DISCONNECTED);
		}
		break;
	}
	return NULL;
}
