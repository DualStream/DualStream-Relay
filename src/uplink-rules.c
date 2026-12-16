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

/* The rules that move the budget, in the order they are tried. At most one
 * acts on a sample.
 *
 * 1. Abandoned packets: the sender gave up data the relay will never get. Cut
 *    to the lower of 70% of the budget and 85% of what the line delivered
 *    (the cycle's first sends). Drops within one window and one round trip
 *    of that cut are the backlog it already answered. Drops at the floor past
 *    that mean the line carries less than the floor.
 * 2. Recovery headroom: a round trip more than a quarter of the relay's
 *    window above the baseline leaves too little of it for resends. Cut 30%.
 *    Read on every sample, because this one cannot wait a cycle.
 * 3. Queue growth: the queue rose over the last two cycles above the clean
 *    level, or stands above 150 ms. The line drains wire / (1 + slope); cut to
 *    90% of that, less the resend share.
 * 4. Not our queue (uplink-check.c): a queue cut our own sending followed,
 *    while the queue stood where it was at the cut, means the queue belongs
 *    to other traffic. The budget from before the cuts comes back and rules
 *    2 and 3 stand down until the queue is clean. A queue that costs us any
 *    resend when the cut is judged is ours.
 * 5. Resends over 15% of what was sent across two whole keyframe cycles in a
 *    row: cut to 90% of what the line delivered.
 * 6. First-pass loss never cuts. libsrt counts a sequence again every time
 *    the relay reports it, and recovers it inside the window, so a distant
 *    but healthy line shows several percent of it while delivering
 *    everything.
 * 7. Growth (uplink-check.c), after a whole clean cycle on every stream that
 *    used the budget. Back toward the budget the last congestion cut came
 *    from fast, then a first step at a time up to it, and past it only from
 *    a level held clean for a whole used window.
 * 8. Rails: the budget stays between the streams' floors and tiers.
 *
 * A cut from rules 2, 3 or 5 waits until the previous one has settled. A cut
 * from a budget already at its floor is no cut. */

#include "uplink-law-internal.h"

#include <math.h>

#define STANDING_QUEUE_MS 150.0
#define RECOVERY_QUEUE_SHARE 0.25
/* Pacing lets resends take as much of the wire as the stream itself, so this
 * is no pacing limit. A line that carries less than it is sent loses the
 * difference on every cycle, while a lost burst it recovered is resent
 * within one cycle and weighs against everything that cycle sent. */
#define RETRANSMIT_LIMIT 0.15
/* Under this a stream counts as clean: over its last keyframe cycle for
 * growth, in the sample itself for the baseline's watch. */
#define RETRANSMIT_CLEAN 0.05
#define ABANDON_BUDGET_SHARE 0.7
#define ABANDON_SENT_SHARE 0.85
#define HEADROOM_KEEP 0.7
#define QUEUE_CAPACITY_SHARE 0.9
#define RETRANSMIT_SENT_SHARE 0.9
/* Within this share of the floor the budget counts as at it. The floor moves
 * with the measured audio and framing, and an encoder takes no write for a
 * smaller move. */
#define FLOOR_NEAR_SHARE 0.05

static double clampd(double value, double low, double high)
{
	return value < low ? low : (value > high ? high : value);
}

/* The stream's resend share over its last keyframe cycle, or in its last
 * sample until it has measured a whole cycle. Every rate a cut reads is a
 * cycle's, and so is the share it takes off them. */
double dsr_uplink_retransmit_share(const struct dsr_uplink_evidence *e)
{
	return isnan(e->cycle_retransmit_share) ? e->retransmit_share : e->cycle_retransmit_share;
}

bool dsr_uplink_clean(const struct dsr_uplink_evidence *e)
{
	return !isnan(e->queue_ms) && e->queue_ms < DSR_UPLINK_CLEAN_QUEUE_MS &&
	       dsr_uplink_retransmit_share(e) < RETRANSMIT_CLEAN && e->drops == 0;
}

static bool at_floor(double budget, double floor)
{
	return fabs(budget - floor) <= floor * FLOOR_NEAR_SHARE;
}

static bool settled(const struct dsr_uplink_track *t, const struct dsr_uplink_evidence *e)
{
	if (isnan(t->since_cut_ms))
		return true;
	return t->since_cut_ms >= DSR_UPLINK_SETTLE_RTTS * e->rtt_ms && t->since_cut_acks >= DSR_UPLINK_SETTLE_ACKS;
}

/* Payload every stream delivered over its last keyframe cycle, or in its last
 * sample until it has measured a whole cycle: its first sends. A line that
 * loses packets carries the resends in their place, so the first sends are
 * what it delivered of the stream. Taking the resend share off them as well
 * would count every resend twice. */
static double delivered(const struct dsr_uplink_law *law)
{
	double sum = 0.0;
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		if (!law->has_rails[leg])
			continue;
		const struct dsr_uplink_track *t = &law->tracks[leg];
		const double cycle = dsr_uplink_track_cycle_unique(t);
		if (!isnan(cycle))
			sum += cycle;
		else if (t->has_latest)
			sum += t->latest.unique_kbps;
	}
	return sum;
}

void dsr_uplink_bounds(const struct dsr_uplink_law *law, double *floor, double *ceiling)
{
	*floor = 0.0;
	*ceiling = 0.0;
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		if (!law->has_rails[leg])
			continue;
		const struct dsr_uplink_rails *r = &law->rails[leg];
		const double non_video = dsr_uplink_track_non_video(&law->tracks[leg], r->non_video_estimate_kbps);
		const uint32_t low = r->floor_kbps < r->tier_kbps ? r->floor_kbps : r->tier_kbps;
		*floor += (double)low + non_video;
		*ceiling += (double)r->tier_kbps + non_video;
	}
}

/* Each stream's video: its tier's share of the budget less its audio and
 * framing, between its floor and tier. A stream with no tier sends at a fixed
 * rate, a Twitch ladder or an encoder that cannot move, so what it sends comes
 * off the top and the rest is shared among the streams that can move. */
void dsr_uplink_setpoints(const struct dsr_uplink_law *law, double budget, bool has[DSR_UPLINK_LEGS],
			  uint32_t setpoint[DSR_UPLINK_LEGS])
{
	double fixed = 0.0;
	double steered = 0.0;
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		if (!law->has_rails[leg])
			continue;
		const struct dsr_uplink_rails *r = &law->rails[leg];
		const double non_video = dsr_uplink_track_non_video(&law->tracks[leg], r->non_video_estimate_kbps);
		if (r->tier_kbps == 0)
			fixed += non_video;
		else
			steered += (double)r->tier_kbps + non_video;
	}
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		has[leg] = false;
		setpoint[leg] = 0;
		if (isnan(budget) || !law->has_rails[leg])
			continue;
		has[leg] = true;
		const struct dsr_uplink_rails *r = &law->rails[leg];
		if (r->tier_kbps == 0)
			continue;
		const double non_video = dsr_uplink_track_non_video(&law->tracks[leg], r->non_video_estimate_kbps);
		const double share = steered > 0.0 ? ((double)r->tier_kbps + non_video) / steered : 0.0;
		const double video = (budget - fixed) * share - non_video;
		const double low = (double)(r->floor_kbps < r->tier_kbps ? r->floor_kbps : r->tier_kbps);
		setpoint[leg] = (uint32_t)lround(clampd(video, low, (double)r->tier_kbps));
	}
}

static void decide(struct dsr_uplink_law *law, struct dsr_uplink_outcome *out, enum dsr_uplink_rule rule, double from,
		   double to)
{
	law->decisions++;
	out->decided = true;
	out->rule = rule;
	out->from_kbps = (uint32_t)lround(from);
	out->to_kbps = (uint32_t)lround(to);
}

/* Move the budget within the rails. False when it does not move. */
bool dsr_uplink_change(struct dsr_uplink_law *law, enum dsr_uplink_rule rule, double from, double to, double floor,
		       double ceiling, struct dsr_uplink_outcome *out)
{
	if (!isfinite(to))
		return false;
	to = clampd(to, floor, ceiling);
	if (fabs(to - from) < 0.5)
		return false;
	if (rule == DSR_UPLINK_RULE_RAILS && (fabs(to - from) < from * DSR_UPLINK_MIN_MOVE_SHARE || at_floor(from, floor))) {
		law->budget = to;
		return false;
	}
	law->budget = to;
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		law->tracks[leg].since_change_ms = 0.0;
		law->tracks[leg].since_change_samples = 0;
	}
	decide(law, out, rule, from, to);
	return true;
}

/* Every stream restarts its settle count and its queue reading, growth goes
 * back to its first step, the budget cut from becomes the edge, and a queue
 * cut still waiting to be judged is answered by this one. */
static bool cut(struct dsr_uplink_law *law, enum dsr_uplink_rule rule, double from, double to, double floor,
		double ceiling, bool abandoned, struct dsr_uplink_outcome *out)
{
	if (at_floor(from, floor)) {
		law->budget = floor;
		return false;
	}
	if (!dsr_uplink_change(law, rule, from, to, floor, ceiling, out))
		return false;
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		struct dsr_uplink_track *t = &law->tracks[leg];
		t->since_cut_ms = 0.0;
		t->since_cut_acks = 0;
		dsr_uplink_track_restart_queue_cycle(t);
		if (abandoned)
			t->since_abandon_cut_ms = 0.0;
	}
	law->growth_step = DSR_UPLINK_GROWTH_STEP_FIRST;
	law->edge = from;
	law->check.set = false;
	law->queue_run.set = false;
	return true;
}

static void account(struct dsr_uplink_track *t, const struct dsr_uplink_evidence *e)
{
	t->since_change_ms += e->media_ms;
	t->since_change_samples++;
	if (!isnan(t->since_cut_ms))
		t->since_cut_ms += e->media_ms;
	t->since_cut_acks += e->acks;
	if (!isnan(t->since_abandon_cut_ms))
		t->since_abandon_cut_ms += e->media_ms;
	if (dsr_uplink_clean(e)) {
		t->clean_samples++;
		t->clean_media_ms += e->media_ms;
	} else {
		t->clean_samples = 0;
		t->clean_media_ms = 0.0;
	}
	if (e->retransmit_share >= RETRANSMIT_CLEAN || e->drops > 0) {
		dsr_uplink_track_restart_quiet(t);
	} else if (!isnan(e->min_rtt_ms)) {
		t->quiet_ms += e->media_ms;
		t->quiet_low_rtt_ms = isnan(t->quiet_low_rtt_ms) ? e->rtt_ms : fmin(t->quiet_low_rtt_ms, e->rtt_ms);
	}
}

static bool abandoned(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e, double budget,
		      double floor, double ceiling, struct dsr_uplink_outcome *out)
{
	if (e->drops == 0)
		return false;
	struct dsr_uplink_track *t = &law->tracks[leg];
	const double horizon = (double)e->window_ms + e->rtt_ms;
	if (!isnan(t->since_abandon_cut_ms) && t->since_abandon_cut_ms < horizon)
		return false;
	if (at_floor(budget, floor) && (isnan(t->since_cut_ms) || t->since_cut_ms >= horizon))
		law->floor_exhausted = true;
	const double to = fmin(budget * ABANDON_BUDGET_SHARE, delivered(law) * ABANDON_SENT_SHARE);
	return cut(law, DSR_UPLINK_RULE_ABANDONED, budget, to, floor, ceiling, true, out);
}

static bool queue_growth(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e, double queue,
			 double budget, double floor, double ceiling, struct dsr_uplink_outcome *out)
{
	const struct dsr_uplink_track *own = &law->tracks[leg];
	const double rising = dsr_uplink_track_rising_slope(own);
	double slope;
	if (!isnan(rising) && queue > DSR_UPLINK_CLEAN_QUEUE_MS)
		slope = rising;
	else if (queue > STANDING_QUEUE_MS)
		slope = fmax(dsr_uplink_track_slope(own), 0.0);
	else
		return false;

	/* The rate the queue grew under, over the cycles the slope spans. */
	double wire = 0.0;
	for (int j = 0; j < DSR_UPLINK_LEGS; j++) {
		if (!law->has_rails[j])
			continue;
		const struct dsr_uplink_track *t = &law->tracks[j];
		double rate = j == leg ? dsr_uplink_track_slope_wire(t) : NAN;
		if (isnan(rate))
			rate = dsr_uplink_track_cycle_wire(t);
		if (isnan(rate) && t->has_latest)
			rate = t->latest.wire_kbps;
		if (!isnan(rate))
			wire += rate;
	}
	const double drained = wire / (1.0 + slope) * (DSR_UPLINK_TS_PAYLOAD_BYTES / DSR_UPLINK_WIRE_PACKET_BYTES);
	const double to = QUEUE_CAPACITY_SHARE * drained * (1.0 - dsr_uplink_retransmit_share(e));
	if (to >= budget)
		return false;

	/* Rule 4 judges the cut from the queue as it stands now, read from the
	 * round trip: the reading is the low of the last whole cycle, where a
	 * rising queue stood a cycle ago. What it rose since that low is the
	 * least it was rising at, faster than the lows show when it filled at a
	 * growing rate, on a line whose burst allowance ran out. Read before the
	 * cut restarts the cycle. */
	const double queue_now = isnan(e->min_rtt_ms) ? queue : fmax(e->rtt_ms - e->min_rtt_ms, queue);
	const double since_low = dsr_uplink_track_since_reading_start(own);
	const double rising_now = since_low > 0.0 ? (queue_now - queue) / since_low : 0.0;

	struct dsr_uplink_queue_run run = law->queue_run;
	if (!run.set) {
		run.set = true;
		run.top = budget;
		run.edge_before = law->edge;
	}
	if (!cut(law, DSR_UPLINK_RULE_QUEUE_GROWTH, budget, to, floor, ceiling, false, out))
		return false;
	law->queue_run = run;
	dsr_uplink_arm_check(law, leg, run, (double)out->to_kbps, fmax(slope, rising_now), queue_now, e->rtt_ms);
	return true;
}

/* Apply the rules to one sample of one stream. */
bool dsr_uplink_step(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_evidence *e,
		     struct dsr_uplink_outcome *out)
{
	double floor;
	double ceiling;
	dsr_uplink_bounds(law, &floor, &ceiling);
	/* Nothing on the line can move: every stream is fixed. There is no
	 * budget to cut, and a drop is no sign the floor is too high. */
	if (ceiling - floor < 0.5) {
		law->budget = ceiling;
		return false;
	}
	if (isnan(law->budget)) {
		const double start = clampd(law->start_kbps ? (double)law->start_kbps : ceiling, floor, ceiling);
		law->budget = start;
		decide(law, out, DSR_UPLINK_RULE_START, 0.0, start);
		return true;
	}
	const double budget = law->budget;
	if (!e)
		return dsr_uplink_change(law, DSR_UPLINK_RULE_RAILS, budget, clampd(budget, floor, ceiling), floor,
					 ceiling, out);

	struct dsr_uplink_track *t = &law->tracks[leg];
	account(t, e);

	if (abandoned(law, leg, e, budget, floor, ceiling, out))
		return true;
	if (dsr_uplink_check_queue_cut(law, leg, e, budget, floor, ceiling, out))
		return true;

	/* The sample that adopts a new baseline still carries the queue read
	 * against the old one, so it cannot justify a queue cut. */
	const bool rebaselined = dsr_uplink_track_baseline(law, leg, e);
	const bool may_cut = !rebaselined && !law->suspended && !law->check.set && settled(t, e);
	if (may_cut) {
		if (!isnan(e->min_rtt_ms) && e->rtt_ms - e->min_rtt_ms > (double)e->window_ms * RECOVERY_QUEUE_SHARE)
			return cut(law, DSR_UPLINK_RULE_RECOVERY_HEADROOM, budget, budget * HEADROOM_KEEP, floor,
				   ceiling, false, out);
		if (!isnan(e->queue_ms) && queue_growth(law, leg, e, e->queue_ms, budget, floor, ceiling, out))
			return true;
	}
	/* The share both cycles held: a line sent more than it carries loses
	 * resends too and resends them again, so the later cycle reads more than
	 * the line failed to carry. */
	const double older = t->retransmit_points[0];
	const double newer = t->retransmit_points[1];
	if (!isnan(older) && !isnan(newer) && fmin(older, newer) > RETRANSMIT_LIMIT && settled(t, e)) {
		const double to = RETRANSMIT_SENT_SHARE * delivered(law);
		if (to < budget)
			return cut(law, DSR_UPLINK_RULE_RETRANSMISSION, budget, to, floor, ceiling, false, out);
	}
	if (dsr_uplink_growth(law, leg, e, budget, floor, ceiling, out))
		return true;
	return dsr_uplink_change(law, DSR_UPLINK_RULE_RAILS, budget, clampd(budget, floor, ceiling), floor, ceiling,
				 out);
}
