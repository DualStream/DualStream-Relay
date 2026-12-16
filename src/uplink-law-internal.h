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

#include <stddef.h>

#include "uplink-law.h"

/* Shared between the socket readings (uplink-socket.c), the rules
 * (uplink-rules.c) and the rules that judge a cut afterwards
 * (uplink-check.c). */

/* ACKs before the round trip is trusted as a baseline. The receiver smooths
 * it by an eighth per ACK and acknowledges every 10 ms, so its first guess
 * weighs nothing after this many. */
#define DSR_UPLINK_ACK_WARMUP 64

/* Media time the growth rule reads what was sent over. Overlays loop over
 * several seconds, so one keyframe cycle can catch a burst that fills the
 * budget while the scene averages half of it. */
#define DSR_UPLINK_USED_WINDOW_MS 10000.0

/* Samples a window can hold. At a sample every 64 messages that is over ten
 * seconds of media at 60 Mbps. */
#define DSR_UPLINK_SLICES 1024

/* ACKs and round trips a cut needs before the receiver's smoothed round trip
 * can show what it did. */
#define DSR_UPLINK_SETTLE_ACKS 16
#define DSR_UPLINK_SETTLE_RTTS 2.0

#define DSR_UPLINK_MIN_MOVE_SHARE 0.01

/* Growth's first step, and its largest. */
#define DSR_UPLINK_GROWTH_STEP_FIRST 0.05
#define DSR_UPLINK_GROWTH_STEP_MAX 0.25

/* One sample's part of a window: the media time it spans, what it sent and
 * what its muxer made besides the video, kbit, and the packets it sent and
 * resent. */
struct dsr_uplink_slice {
	double media_ms;
	double unique_kbit;
	double wire_kbit;
	double non_video_kbit;
	double sent;
	double retransmitted;
};

/* The most recent samples that together span at least span_ms of media, and
 * their sums. */
struct dsr_uplink_window {
	struct dsr_uplink_slice slices[DSR_UPLINK_SLICES];
	size_t head;
	size_t count;
	double span_ms;
	double media_ms;
	double unique_kbit;
	double wire_kbit;
	double non_video_kbit;
	double sent;
	double retransmitted;
};

struct dsr_uplink_previous {
	bool set;
	uint64_t media_ns;
	struct dsr_uplink_counters counters;
	bool has_video_bytes;
	uint64_t video_bytes;
	bool has_mux_bytes;
	uint64_t mux_bytes;
};

/* One stream's socket readings and the counts the rules keep per stream. */
struct dsr_uplink_track {
	struct dsr_uplink_previous previous;
	/* What the queue is read against: the socket's lowest round trip, until
	 * a queue that stands with nothing lost becomes the path's baseline. */
	double min_rtt_ms;
	/* The lows of the three most recent whole cycles, oldest first, and
	 * the media time and wire kbit of the two newest. */
	double queue_points[3];
	double queue_span_ms[2];
	double queue_span_wire_kbit[2];
	/* The low the queue is read from: the last whole cycle's, and none
	 * after a cut until a whole cycle has passed. */
	double queue_low_rtt_ms;
	/* The resend share of the two most recent whole cycles, oldest first,
	 * and none after a cut until a whole cycle has passed. */
	double retransmit_points[2];
	/* The unfinished cycle: its lowest round trip so far, media time, wire
	 * kbit, and packets sent and resent. */
	double cycle_low_rtt_ms;
	double since_point_ms;
	double since_point_wire_kbit;
	uint64_t since_point_sent;
	uint64_t since_point_retransmitted;
	/* The baseline watch: media time nothing lost has interrupted, and the
	 * lowest round trip across it. */
	double quiet_ms;
	double quiet_low_rtt_ms;
	/* Kept across a new socket: it is what the stream's content costs. */
	double non_video_kbps;
	struct dsr_uplink_window cycle;
	struct dsr_uplink_window used;
	bool has_latest;
	struct dsr_uplink_evidence latest;
	uint32_t clean_samples;
	double clean_media_ms;
	double since_change_ms;
	uint32_t since_change_samples;
	/* NAN until the first cut, and until the first cut for abandoned
	 * packets. */
	double since_cut_ms;
	uint64_t since_cut_acks;
	double since_abandon_cut_ms;
};

/* Queue cuts in a row no cycle has judged ours; they all read the same queue,
 * so a queue found not ours gives every one of them back. */
struct dsr_uplink_queue_run {
	bool set;
	double top;
	double edge_before;
};

/* A queue cut waiting to show whether the queue was ours. */
struct dsr_uplink_cut_check {
	bool set;
	int leg;
	struct dsr_uplink_queue_run run;
	double slope_before;
	double queue_start;
	double rtt_ms;
	double sent_before;
	double target_after;
	double elapsed_ms;
	uint64_t acks;
};

struct dsr_uplink_law {
	struct dsr_uplink_track tracks[DSR_UPLINK_LEGS];
	bool has_rails[DSR_UPLINK_LEGS];
	struct dsr_uplink_rails rails[DSR_UPLINK_LEGS];
	double keyframe_ms;

	double budget;
	uint32_t start_kbps;
	double growth_step;
	/* The budget the last congestion cut came from: a rate the line failed
	 * to carry. Growth goes back toward it fast, closes on it a first step
	 * at a time, and passes it only from a level held clean for a used
	 * window. */
	double edge;
	struct dsr_uplink_cut_check check;
	struct dsr_uplink_queue_run queue_run;
	/* The queue cut rules stand down: the queue was found not ours. */
	bool suspended;
	bool floor_exhausted;
	/* Every decision so far, whichever stream's sample made it. */
	uint64_t decisions;
};

/* uplink-socket.c */
void dsr_uplink_track_reset(struct dsr_uplink_track *t);
bool dsr_uplink_track_update(struct dsr_uplink_track *t, const struct dsr_uplink_observation *obs,
			     bool min_rtt_frozen, double keyframe_ms, struct dsr_uplink_evidence *out);
double dsr_uplink_track_non_video(const struct dsr_uplink_track *t, uint32_t estimate_kbps);
double dsr_uplink_track_cycle_unique(const struct dsr_uplink_track *t);
double dsr_uplink_track_used_unique(const struct dsr_uplink_track *t);
double dsr_uplink_track_cycle_wire(const struct dsr_uplink_track *t);
double dsr_uplink_track_rising_slope(const struct dsr_uplink_track *t);
double dsr_uplink_track_slope_wire(const struct dsr_uplink_track *t);
double dsr_uplink_track_slope(const struct dsr_uplink_track *t);
double dsr_uplink_track_since_reading_start(const struct dsr_uplink_track *t);
void dsr_uplink_track_rebaseline(struct dsr_uplink_track *t, double min_rtt_ms);
void dsr_uplink_track_restart_quiet(struct dsr_uplink_track *t);
void dsr_uplink_track_restart_queue_cycle(struct dsr_uplink_track *t);

/* uplink-rules.c */
void dsr_uplink_bounds(const struct dsr_uplink_law *law, double *floor, double *ceiling);
void dsr_uplink_setpoints(const struct dsr_uplink_law *law, double budget, bool has[DSR_UPLINK_LEGS],
			  uint32_t setpoint[DSR_UPLINK_LEGS]);
bool dsr_uplink_clean(const struct dsr_uplink_evidence *e);
double dsr_uplink_retransmit_share(const struct dsr_uplink_evidence *e);
bool dsr_uplink_change(struct dsr_uplink_law *law, enum dsr_uplink_rule rule, double from, double to, double floor,
		       double ceiling, struct dsr_uplink_outcome *out);
bool dsr_uplink_step(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e,
		     struct dsr_uplink_outcome *out);

/* uplink-check.c */
void dsr_uplink_forget_leg(struct dsr_uplink_law *law, int leg);
void dsr_uplink_arm_check(struct dsr_uplink_law *law, int leg, struct dsr_uplink_queue_run run, double applied,
			  double slope_before, double queue_start, double rtt_ms);
bool dsr_uplink_check_queue_cut(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e,
				double budget, double floor, double ceiling, struct dsr_uplink_outcome *out);
bool dsr_uplink_track_baseline(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e);
bool dsr_uplink_growth(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e, double budget,
		       double floor, double ceiling, struct dsr_uplink_outcome *out);
