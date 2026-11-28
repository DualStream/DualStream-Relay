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

#include "uplink-law.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The one upload budget of a stream session. The desktop and mobile outputs
 * each run on their own threads and leave on the same line, so they share
 * it, behind one lock. */

/* A new session, from what the probe measured: 0 when it measured nothing,
 * in which case the session starts at the streams' own rates. */
void dsr_uplink_session_begin(uint32_t capacity_kbps, bool open);

/* The video rate the mobile stream will send this session, 0 when it will
 * not run. Set as a stream starts, so the probe asks the line for both
 * streams and a ladder is sized to the desktop's part. */
void dsr_uplink_set_mobile_plan(uint32_t kbps);
uint32_t dsr_uplink_mobile_plan(void);

/* A stream joins, or joins again after a reconnect. Gives back the video rate
 * it should start at. */
bool dsr_uplink_session_join(int leg, const struct dsr_uplink_rails *rails, uint32_t *start_video_kbps);

/* The stream's socket went away; what it measured about its content stays. */
void dsr_uplink_session_disconnected(int leg);

void dsr_uplink_session_leave(int leg);

/* Fold in a sample. False when the stream is not part of a session. */
bool dsr_uplink_session_observe(const struct dsr_uplink_observation *obs, struct dsr_uplink_outcome *out);

void dsr_uplink_session_shutdown(void);

#ifdef __cplusplus
}
#endif
