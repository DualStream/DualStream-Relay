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

#include "uplink-law-internal.h"

#include <math.h>
#include <string.h>

#include <util/bmem.h>

/* The probe ran on an idle line; the session leaves room for whatever else
 * the line carries once it is live. */
#define START_SHARE_OF_PROBE 0.85

struct dsr_uplink_law *dsr_uplink_law_create(uint32_t start_kbps, double keyframe_ms)
{
	struct dsr_uplink_law *law = bzalloc(sizeof(*law));
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++)
		dsr_uplink_track_reset(&law->tracks[leg]);
	law->keyframe_ms = keyframe_ms;
	law->budget = NAN;
	law->start_kbps = start_kbps;
	law->growth_step = DSR_UPLINK_GROWTH_STEP_FIRST;
	law->edge = NAN;
	return law;
}

void dsr_uplink_law_destroy(struct dsr_uplink_law *law)
{
	bfree(law);
}

void dsr_uplink_law_open_start(struct dsr_uplink_law *law)
{
	law->growth_step = DSR_UPLINK_GROWTH_STEP_MAX;
}

void dsr_uplink_law_set_rails(struct dsr_uplink_law *law, int leg, const struct dsr_uplink_rails *rails)
{
	if (leg < 0 || leg >= DSR_UPLINK_LEGS)
		return;
	if (!rails) {
		dsr_uplink_track_reset(&law->tracks[leg]);
		dsr_uplink_forget_leg(law, leg);
		law->has_rails[leg] = false;
		return;
	}
	law->rails[leg] = *rails;
	law->has_rails[leg] = true;

	/* A stream that joins before anything has been cut takes its part of
	 * the session's start, rather than a share of what the streams already
	 * on the line were given. The mobile stream always joins after the
	 * desktop one has started. */
	if (!isnan(law->budget) && isnan(law->edge) && !law->check.set) {
		double floor;
		double ceiling;
		dsr_uplink_bounds(law, &floor, &ceiling);
		double start = law->start_kbps ? (double)law->start_kbps : ceiling;
		start = start < floor ? floor : (start > ceiling ? ceiling : start);
		if (start > law->budget)
			law->budget = start;
	}
}

void dsr_uplink_law_observe(struct dsr_uplink_law *law, const struct dsr_uplink_observation *obs,
			    struct dsr_uplink_outcome *out)
{
	memset(out, 0, sizeof(*out));
	const int leg = obs->leg;
	if (leg < 0 || leg >= DSR_UPLINK_LEGS)
		return;
	if (!obs->connected)
		dsr_uplink_forget_leg(law, leg);

	struct dsr_uplink_evidence e;
	out->has_evidence = dsr_uplink_track_update(&law->tracks[leg], obs, law->suspended, law->keyframe_ms, &e);
	if (out->has_evidence)
		out->evidence = e;
	if (law->has_rails[leg])
		dsr_uplink_step(law, leg, out->has_evidence ? &e : NULL, out);

	dsr_uplink_setpoints(law, law->budget, out->has_setpoint, out->setpoint);
	out->has_budget = !isnan(law->budget);
	out->budget_kbps = out->has_budget ? (uint32_t)lround(law->budget) : 0;
	out->floor_exhausted = law->floor_exhausted;
	out->decisions = law->decisions;
}

void dsr_uplink_law_preview(const struct dsr_uplink_law *law, bool has[DSR_UPLINK_LEGS],
			    uint32_t setpoint[DSR_UPLINK_LEGS])
{
	double budget = law->budget;
	if (isnan(budget)) {
		double floor;
		double ceiling;
		dsr_uplink_bounds(law, &floor, &ceiling);
		budget = law->start_kbps ? (double)law->start_kbps : ceiling;
		budget = budget < floor ? floor : (budget > ceiling ? ceiling : budget);
	}
	dsr_uplink_setpoints(law, budget, has, setpoint);
}

uint32_t dsr_uplink_start_from_probe(uint32_t capacity_kbps)
{
	return capacity_kbps ? (uint32_t)lround((double)capacity_kbps * START_SHARE_OF_PROBE) : 0;
}

bool dsr_uplink_worth_writing(uint32_t live_kbps, uint32_t target_kbps)
{
	const uint64_t live = live_kbps ? live_kbps : 1;
	const uint64_t target = target_kbps;
	return target * 100 <= live * 99 || target * 100 >= live * 105;
}

const char *dsr_uplink_rule_name(enum dsr_uplink_rule rule)
{
	switch (rule) {
	case DSR_UPLINK_RULE_START:
		return "start";
	case DSR_UPLINK_RULE_ABANDONED:
		return "packets given up";
	case DSR_UPLINK_RULE_RECOVERY_HEADROOM:
		return "round trip near the window";
	case DSR_UPLINK_RULE_QUEUE_GROWTH:
		return "router queue growing";
	case DSR_UPLINK_RULE_NOT_OUR_QUEUE:
		return "queue was other traffic";
	case DSR_UPLINK_RULE_RETRANSMISSION:
		return "resends";
	case DSR_UPLINK_RULE_GROWTH:
		return "clean, growing";
	case DSR_UPLINK_RULE_RAILS:
		return "limits";
	}
	return "unknown";
}
