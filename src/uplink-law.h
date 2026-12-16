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

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* How much of the upload the relay contribution may take.
 *
 * SRT in live mode never backs off: it sends whatever the encoder makes,
 * resends whatever was lost, and on an upload smaller than that it fills the
 * router's queue until every other connection in the house stalls behind it.
 * This keeps one budget for the whole upload, shared by the desktop and
 * mobile streams because they leave on the same line, and moves it on what
 * the SRT sockets report: packets given up as too late, a queue building in
 * the router, and resends that hold across whole keyframe cycles.
 *
 * Nothing here reads a clock. Each socket is sampled as its data flows and
 * the time between two samples is the media time they span, so a stream that
 * stops sending stops deciding. The budget is in kbps of MPEG-TS payload, the
 * unit the SRT counters count in.
 *
 * Values that may be absent are NAN. */

#define DSR_UPLINK_LEGS 2
#define DSR_UPLINK_DESKTOP 0
#define DSR_UPLINK_MOBILE 1

/* Seven transport packets per SRT message, and that message on the wire with
 * the SRT, UDP and IPv4 headers libsrt counts. */
#define DSR_UPLINK_TS_PAYLOAD_BYTES 1316.0
#define DSR_UPLINK_WIRE_PACKET_BYTES 1360.0

/* A router queue under this many ms counts as no queue. */
#define DSR_UPLINK_CLEAN_QUEUE_MS 30.0

/* The lowest video rate the budget ever sets. A 2 Mbps upload carrying the
 * audio, the transport stream framing and room for resends has about this
 * much left for video. */
#define DSR_UPLINK_FLOOR_KBPS 1000

/* Cumulative counters of one socket, all back to zero on a new connection. */
struct dsr_uplink_counters {
	/* Data packets sent, resends included. */
	uint64_t sent;
	uint64_t retransmitted;
	/* Packets given up as too late to arrive. */
	uint64_t dropped;
	uint64_t acks;
	/* The receiver's smoothed round trip, which includes the router queue. */
	double rtt_ms;
	/* The receiver's window. */
	uint32_t window_ms;
};

/* One sample of one stream's socket. */
struct dsr_uplink_observation {
	int leg;
	/* Media time of the stream when the sample was taken. */
	uint64_t media_ns;
	/* Cumulative bytes of the video the budget steers, as handed to the
	 * muxer; absent on a stream whose video is fixed. */
	bool has_video_bytes;
	uint64_t video_bytes;
	/* Cumulative bytes the muxer handed the socket. */
	bool has_mux_bytes;
	uint64_t mux_bytes;
	bool connected;
	struct dsr_uplink_counters counters;
};

/* What one stream's video may be set to, kbps. */
struct dsr_uplink_rails {
	/* The rate the stream was set up to send, and never above. */
	uint32_t tier_kbps;
	uint32_t floor_kbps;
	/* Audio, framing and any fixed video, until the stream has measured
	 * them. */
	uint32_t non_video_estimate_kbps;
};

enum dsr_uplink_rule {
	DSR_UPLINK_RULE_START,
	DSR_UPLINK_RULE_ABANDONED,
	DSR_UPLINK_RULE_RECOVERY_HEADROOM,
	DSR_UPLINK_RULE_QUEUE_GROWTH,
	DSR_UPLINK_RULE_NOT_OUR_QUEUE,
	DSR_UPLINK_RULE_RETRANSMISSION,
	DSR_UPLINK_RULE_GROWTH,
	DSR_UPLINK_RULE_RAILS,
};

/* What one sample measured. */
struct dsr_uplink_evidence {
	double media_ms;
	double wire_kbps;
	/* Payload sent for the first time. */
	double unique_kbps;
	/* The same over the stream's last keyframe cycle. */
	double cycle_unique_kbps;
	double non_video_kbps;
	/* Resends over everything sent, in this sample and over the stream's
	 * last keyframe cycle. */
	double retransmit_share;
	double cycle_retransmit_share;
	uint64_t drops;
	uint64_t acks;
	double rtt_ms;
	/* The lowest round trip of the last whole keyframe cycle above the
	 * baseline. */
	double queue_ms;
	double min_rtt_ms;
	uint32_t window_ms;
};

struct dsr_uplink_outcome {
	bool decided;
	enum dsr_uplink_rule rule;
	uint32_t from_kbps;
	uint32_t to_kbps;
	/* Video rate per stream for the budget as it now stands. */
	bool has_setpoint[DSR_UPLINK_LEGS];
	uint32_t setpoint[DSR_UPLINK_LEGS];
	bool has_evidence;
	struct dsr_uplink_evidence evidence;
	bool has_budget;
	uint32_t budget_kbps;
	/* The line lost packets with the budget at its floor: it cannot carry
	 * even the lowest rate. Holds for the session. */
	bool floor_exhausted;
	/* Every decision the session has made, on any stream's sample, so a
	 * stream can tell a decided move from drift when the decision was
	 * made on the other stream's sample. */
	uint64_t decisions;
};

struct dsr_uplink_law;

/* start_kbps is the first budget, 0 to start at the tiers. keyframe_ms is the
 * span every rate is measured over. */
struct dsr_uplink_law *dsr_uplink_law_create(uint32_t start_kbps, double keyframe_ms);
void dsr_uplink_law_destroy(struct dsr_uplink_law *law);

/* The start is only a floor of what the line carries, so growth from it
 * begins at its largest step. */
void dsr_uplink_law_open_start(struct dsr_uplink_law *law);

/* NULL rails take the stream out and forget what its socket measured. */
void dsr_uplink_law_set_rails(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_rails *rails);

void dsr_uplink_law_observe(struct dsr_uplink_law *law, const struct dsr_uplink_observation *obs,
			    struct dsr_uplink_outcome *out);

/* Each stream's video rate for the budget the law holds, or the one it would
 * start at if it has none yet. */
void dsr_uplink_law_preview(const struct dsr_uplink_law *law, bool has[DSR_UPLINK_LEGS],
			    uint32_t setpoint[DSR_UPLINK_LEGS]);

/* The first budget for a probe that showed the line carries capacity_kbps,
 * leaving room for whatever else the line carries once live; 0 for none. */
uint32_t dsr_uplink_start_from_probe(uint32_t capacity_kbps);

/* Whether a new rate differs enough from the one the encoder carries to be
 * worth reconfiguring it: at least 1% down or 5% up. */
bool dsr_uplink_worth_writing(uint32_t live_kbps, uint32_t target_kbps);

const char *dsr_uplink_rule_name(enum dsr_uplink_rule rule);

#ifdef __cplusplus
}
#endif
