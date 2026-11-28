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

#include "uplink-session.h"

#include <string.h>

#include <obs-module.h>
#include <util/threading.h>
#include <plugin-support.h>

#include "relay-limits.h"

static pthread_mutex_t session_mutex = PTHREAD_MUTEX_INITIALIZER;
static struct dsr_uplink_law *law = NULL;
static bool joined[DSR_UPLINK_LEGS];
static struct dsr_uplink_rails joined_rails[DSR_UPLINK_LEGS];
static bool floor_reported = false;
static uint32_t mobile_plan_kbps = 0;

static const char *leg_name(int leg)
{
	return leg == DSR_UPLINK_MOBILE ? "mobile" : "desktop";
}

/* The span every rate is read over: one keyframe interval of the relay's. */
static double keyframe_ms(void)
{
	const int seconds = dsr_limits_get()->landscape.keyint_sec;
	return (seconds > 0 ? seconds : 2) * 1000.0;
}

/* A stream still on the line carries into the new session, or it would run
 * unsteered until it next reconnected. */
static void replace_law(uint32_t start_kbps, bool open)
{
	dsr_uplink_law_destroy(law);
	law = dsr_uplink_law_create(start_kbps, keyframe_ms());
	if (open && start_kbps)
		dsr_uplink_law_open_start(law);
	for (int leg = 0; leg < DSR_UPLINK_LEGS; leg++) {
		if (joined[leg])
			dsr_uplink_law_set_rails(law, leg, &joined_rails[leg]);
	}
	floor_reported = false;
}

void dsr_uplink_set_mobile_plan(uint32_t kbps)
{
	pthread_mutex_lock(&session_mutex);
	mobile_plan_kbps = kbps;
	pthread_mutex_unlock(&session_mutex);
}

uint32_t dsr_uplink_mobile_plan(void)
{
	pthread_mutex_lock(&session_mutex);
	const uint32_t kbps = mobile_plan_kbps;
	pthread_mutex_unlock(&session_mutex);
	return kbps;
}

void dsr_uplink_session_begin(uint32_t capacity_kbps, bool open)
{
	const uint32_t start = dsr_uplink_start_from_probe(capacity_kbps);
	pthread_mutex_lock(&session_mutex);
	replace_law(start, open);
	pthread_mutex_unlock(&session_mutex);
	if (start)
		obs_log(LOG_INFO, "upload budget starts at %u kbps of the %u kbps measured%s", start, capacity_kbps,
			open ? ", which is only a floor of the line" : "");
	else
		obs_log(LOG_INFO, "upload not measured; the budget starts at the streams' own rates");
}

bool dsr_uplink_session_join(int leg, const struct dsr_uplink_rails *rails, uint32_t *start_video_kbps)
{
	if (leg < 0 || leg >= DSR_UPLINK_LEGS || !rails)
		return false;
	bool has[DSR_UPLINK_LEGS];
	uint32_t setpoint[DSR_UPLINK_LEGS];
	pthread_mutex_lock(&session_mutex);
	/* A stream that starts with no session open, such as the mobile one
	 * reconnecting after the desktop stopped, still gets one. */
	if (!law)
		replace_law(0, false);
	dsr_uplink_law_set_rails(law, leg, rails);
	joined[leg] = true;
	joined_rails[leg] = *rails;
	dsr_uplink_law_preview(law, has, setpoint);
	pthread_mutex_unlock(&session_mutex);

	if (start_video_kbps)
		*start_video_kbps = has[leg] ? setpoint[leg] : rails->tier_kbps;
	obs_log(LOG_INFO, "%s stream joins the upload budget: up to %u kbps of video, starting at %u kbps",
		leg_name(leg), rails->tier_kbps, has[leg] ? setpoint[leg] : rails->tier_kbps);
	return true;
}

void dsr_uplink_session_disconnected(int leg)
{
	if (leg < 0 || leg >= DSR_UPLINK_LEGS)
		return;
	struct dsr_uplink_observation obs;
	memset(&obs, 0, sizeof(obs));
	obs.leg = leg;
	obs.connected = false;
	struct dsr_uplink_outcome out;
	pthread_mutex_lock(&session_mutex);
	if (law && joined[leg])
		dsr_uplink_law_observe(law, &obs, &out);
	pthread_mutex_unlock(&session_mutex);
}

void dsr_uplink_session_leave(int leg)
{
	if (leg < 0 || leg >= DSR_UPLINK_LEGS)
		return;
	pthread_mutex_lock(&session_mutex);
	if (law && joined[leg]) {
		dsr_uplink_law_set_rails(law, leg, NULL);
		joined[leg] = false;
	}
	pthread_mutex_unlock(&session_mutex);
}

bool dsr_uplink_session_observe(const struct dsr_uplink_observation *obs, struct dsr_uplink_outcome *out)
{
	if (obs->leg < 0 || obs->leg >= DSR_UPLINK_LEGS)
		return false;
	bool report_floor = false;
	pthread_mutex_lock(&session_mutex);
	const bool live = law && joined[obs->leg];
	if (live) {
		dsr_uplink_law_observe(law, obs, out);
		if (out->floor_exhausted && !floor_reported) {
			floor_reported = true;
			report_floor = true;
		}
	}
	pthread_mutex_unlock(&session_mutex);
	if (!live)
		return false;

	if (out->decided && out->rule != DSR_UPLINK_RULE_START)
		obs_log(LOG_INFO, "upload budget %u -> %u kbps (%s); video desktop %u, mobile %u kbps", out->from_kbps,
			out->to_kbps, dsr_uplink_rule_name(out->rule),
			out->has_setpoint[DSR_UPLINK_DESKTOP] ? out->setpoint[DSR_UPLINK_DESKTOP] : 0,
			out->has_setpoint[DSR_UPLINK_MOBILE] ? out->setpoint[DSR_UPLINK_MOBILE] : 0);
	if (report_floor)
		obs_log(LOG_WARNING, "the upload is losing packets even at the lowest rate the stream is set to");
	return true;
}

void dsr_uplink_session_shutdown(void)
{
	pthread_mutex_lock(&session_mutex);
	dsr_uplink_law_destroy(law);
	law = NULL;
	memset(joined, 0, sizeof(joined));
	pthread_mutex_unlock(&session_mutex);
}
