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

/* The rules that look back: whether the queue a cut answered was ours, when
 * a standing queue is simply the path's new baseline, and when the budget may
 * grow.
 *
 * A queue cut is judged on the first whole keyframe cycle after it, and only
 * when our own sending followed it: a cut the encoder had not taken yet, or
 * could not take, says nothing about whose queue it was. When our sending
 * fell by a share f of what it was, a queue of ours rising at slope s goes on
 * at s - f (1 + s), and one that is not ours goes on at s. The queue is read
 * as the lowest of the cycle after the cut, and a cycle's low is where a
 * rising queue stood when the cycle began and where a falling one stands when
 * it ends. From q0 at the cut, after t ms the reading is q0 + (s - f (1 + s)) t,
 * never below zero, if the queue is ours and falls, and q0 if it is not ours.
 * It counts as ours when it stands in the nearer half. A cut that would not
 * make our own queue fall by more than a clean queue reads near q0 either way,
 * and stands unjudged.
 *
 * q0 is read from the round trip when the cut is made, and s is at least what
 * the queue rose from the last cycle's low to q0: on a rising queue that low
 * is where it stood a cycle before the cut, and a line whose burst allowance
 * ran out fills faster than its lows show.
 *
 * That holds only while the bottleneck queues everything it is sent. One whose
 * buffer is full drops what it cannot carry, so its queue stops rising however
 * far past it we send. A queue that costs us any resend when the cut is judged
 * is therefore ours, and the cut keeps what it took.
 *
 * Our sending is everything on the wire, resends included: the queue fills
 * with those too. */

#include "uplink-law-internal.h"

#include <math.h>

/* Share of what a cut asked of the wire rate our sending must have given up
 * for the cut to be judged. */
#define FOLLOWED_SHARE 0.5
/* How far from where the cut should have taken the queue, toward where it
 * would stand untouched, it may be and still count as ours. */
#define OWN_QUEUE_RESPONSE 0.5

#define GROWTH_SAMPLES 4
#define GROWTH_STEP_RAMP 1.5
/* A budget the encoders did not fill was never tested: a scene sending 2 Mbps
 * of an allowed 3 says nothing about 4. */
#define GROWTH_USED_SHARE 0.9
#define FAST_RETURN_SHARE 0.9
/* How long a budget at or past the level the last congestion cut came from
 * holds clean, and unchanged, before growth steps past it: a whole used
 * window, so the level was carried as a level and not in a burst. */
#define EDGE_HOLD_MS DSR_UPLINK_USED_WINDOW_MS

/* A stream that leaves or drops its socket takes a pending check with it, or
 * the check would wait on samples that never come and hold rules 2 and 3 off
 * for the streams that remain. */
void dsr_uplink_forget_leg(struct dsr_uplink_law *law, int leg)
{
	if (law->check.set && law->check.leg == leg) {
		law->check.set = false;
		law->queue_run.set = false;
	}
}

/* The check for a cut. None, and the cut stands unjudged, when the stream had
 * not measured a whole cycle before it or the cut asked nothing of it. */
void dsr_uplink_arm_check(struct dsr_uplink_law *law, int leg, struct dsr_uplink_queue_run run, double applied,
			  double slope_before, double queue_start, double rtt_ms)
{
	law->check.set = false;
	const struct dsr_uplink_track *t = &law->tracks[leg];
	const double sent_before = dsr_uplink_track_cycle_wire(t);
	if (isnan(sent_before) || !law->has_rails[leg])
		return;
	bool has[DSR_UPLINK_LEGS];
	uint32_t video[DSR_UPLINK_LEGS];
	dsr_uplink_setpoints(law, applied, has, video);
	if (!has[leg])
		return;
	const double payload_after =
		(double)video[leg] + dsr_uplink_track_non_video(t, law->rails[leg].non_video_estimate_kbps);
	const double target_after = payload_after * DSR_UPLINK_WIRE_PACKET_BYTES / DSR_UPLINK_TS_PAYLOAD_BYTES;
	if (target_after >= sent_before)
		return;

	law->check = (struct dsr_uplink_cut_check){
		.set = true,
		.leg = leg,
		.run = run,
		.slope_before = slope_before,
		.queue_start = queue_start,
		.rtt_ms = rtt_ms,
		.sent_before = sent_before,
		.target_after = target_after,
	};
}

bool dsr_uplink_check_queue_cut(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e,
				double budget, double floor, double ceiling, struct dsr_uplink_outcome *out)
{
	struct dsr_uplink_cut_check *check = &law->check;
	if (!check->set || check->leg != leg)
		return false;
	check->elapsed_ms += e->media_ms;
	check->acks += e->acks;
	if (isnan(e->queue_ms))
		return false;
	if (check->elapsed_ms < fmax(law->keyframe_ms, DSR_UPLINK_SETTLE_RTTS * check->rtt_ms) ||
	    check->acks < DSR_UPLINK_SETTLE_ACKS)
		return false;

	const struct dsr_uplink_cut_check done = *check;
	check->set = false;
	if (dsr_uplink_retransmit_share(e) > 0.0) {
		law->queue_run.set = false;
		return false;
	}
	const double sent_now = dsr_uplink_track_cycle_wire(&law->tracks[leg]);
	if (isnan(sent_now))
		return false;
	const double fell = done.sent_before - sent_now;
	if (fell < FOLLOWED_SHARE * (done.sent_before - done.target_after))
		return false;

	const double f = fell / done.sent_before;
	const double t = done.elapsed_ms;
	const double s = done.slope_before;
	const double if_ours = fmax(done.queue_start + (s - f * (1.0 + s)) * t, 0.0);
	const double if_not = done.queue_start;
	law->queue_run.set = false;
	if (if_not - if_ours < DSR_UPLINK_CLEAN_QUEUE_MS ||
	    e->queue_ms <= if_ours + OWN_QUEUE_RESPONSE * (if_not - if_ours))
		return false;

	law->suspended = true;
	law->edge = done.run.edge_before;
	for (int j = 0; j < DSR_UPLINK_LEGS; j++)
		dsr_uplink_track_restart_quiet(&law->tracks[j]);
	return dsr_uplink_change(law, DSR_UPLINK_RULE_NOT_OUR_QUEUE, budget, fmax(done.run.top, budget), floor,
				 ceiling, out);
}

/* Lift a stand-down once the queue is clean, and take a queue that has stood
 * across a whole window of the stream's with nothing lost as the path's new
 * baseline. A cut still waiting to be judged reads against the baseline it
 * was made under, and a queue still rising may be ours, unless the queue was
 * already found not ours. True when this sample adopted a baseline. */
bool dsr_uplink_track_baseline(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e)
{
	if (law->suspended && !isnan(e->queue_ms) && e->queue_ms < DSR_UPLINK_CLEAN_QUEUE_MS) {
		law->suspended = false;
		return false;
	}
	struct dsr_uplink_track *t = &law->tracks[leg];
	if (t->quiet_ms < (double)e->window_ms)
		return false;
	const double low = t->quiet_low_rtt_ms;
	dsr_uplink_track_restart_quiet(t);
	const bool stands = !isnan(e->queue_ms) && e->queue_ms >= DSR_UPLINK_CLEAN_QUEUE_MS;
	const bool held = law->check.set || (!law->suspended && !isnan(dsr_uplink_track_rising_slope(t)));
	if (isnan(low) || !stands || held)
		return false;
	dsr_uplink_track_rebaseline(t, low);
	law->suspended = false;
	return true;
}

/* What every stream sent over its used window; NAN while any of them has not
 * measured a whole one. */
static double sum_used(const struct dsr_uplink_law *law)
{
	double sum = 0.0;
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		if (!law->has_rails[leg])
			continue;
		const double used = dsr_uplink_track_used_unique(&law->tracks[leg]);
		if (isnan(used))
			return NAN;
		sum += used;
	}
	return sum;
}

/* One step per keyframe cycle that was clean throughout, on every stream,
 * while what they sent over the used window filled the budget. Back toward
 * the budget the last congestion cut came from at the largest step, up to
 * 90% of it; then the first step at a time up to it; past it the first step,
 * each from a level held clean for a whole used window. With no cut yet 5%,
 * growing by half again each step up to 25%. */
bool dsr_uplink_growth(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e, double budget,
		       double floor, double ceiling, struct dsr_uplink_outcome *out)
{
	const double cycle = fmax(law->keyframe_ms, e->rtt_ms);
	const struct dsr_uplink_track *t = &law->tracks[leg];
	/* The queue reading is a whole cycle old; the round trip now shows a
	 * queue that has risen since. */
	const bool clean_now = !isnan(e->min_rtt_ms) && e->rtt_ms - e->min_rtt_ms < DSR_UPLINK_CLEAN_QUEUE_MS;
	const bool clean_run = dsr_uplink_clean(e) && clean_now && t->clean_samples >= GROWTH_SAMPLES &&
			       t->clean_media_ms >= cycle;
	const bool quiet = t->since_change_samples >= GROWTH_SAMPLES && t->since_change_ms >= cycle;
	if (!clean_run || !quiet || budget >= ceiling)
		return false;

	for (int j = 0; j < DSR_UPLINK_LEGS; j++) {
		if (j == leg || !law->has_rails[j])
			continue;
		const struct dsr_uplink_track *other = &law->tracks[j];
		if (other->has_latest && !dsr_uplink_clean(&other->latest))
			return false;
	}

	const double sent = sum_used(law);
	if (isnan(sent) || sent < budget * GROWTH_USED_SHARE)
		return false;

	/* A step that grew with every clean cycle would cross a level the line
	 * has already failed to carry within two cycles of reaching it, and a
	 * line with a burst allowance carries a level for a few cycles that it
	 * cannot hold. */
	const double edge = law->edge;
	const double min_move = budget * DSR_UPLINK_MIN_MOVE_SHARE;
	double to;
	if (isnan(edge))
		to = budget * (1.0 + law->growth_step);
	else if (edge * FAST_RETURN_SHARE - budget >= min_move)
		to = fmin(budget * (1.0 + DSR_UPLINK_GROWTH_STEP_MAX), edge * FAST_RETURN_SHARE);
	else if (edge - budget >= min_move)
		to = fmin(budget * (1.0 + DSR_UPLINK_GROWTH_STEP_FIRST), edge);
	else if (t->clean_media_ms >= EDGE_HOLD_MS && t->since_change_ms >= EDGE_HOLD_MS)
		to = budget * (1.0 + DSR_UPLINK_GROWTH_STEP_FIRST);
	else
		return false;
	to = fmin(to, ceiling);
	if (to - budget < min_move)
		return false;

	if (!dsr_uplink_change(law, DSR_UPLINK_RULE_GROWTH, budget, to, floor, ceiling, out))
		return false;
	law->queue_run.set = false;
	if (isnan(edge))
		law->growth_step = fmin(law->growth_step * GROWTH_STEP_RAMP, DSR_UPLINK_GROWTH_STEP_MAX);
	return true;
}
