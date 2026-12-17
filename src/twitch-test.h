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

/* Twitch Test Mode: a stream sent to Twitch Inspector rather than shown live
 * on the channel. The relay decides it per Twitch channel, from a flag on
 * the destination, when the session starts, and clears the flag when the
 * session ends; the plugin writes the flag before each stream connects. */

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The setting for the next stream. Held for as long as OBS runs and no
 * longer, so a test left switched on cannot keep a later stream off air. */
void dsr_twitch_test_set_wanted(bool wanted);
bool dsr_twitch_test_wanted(void);

/* The setting the most recent stream went out with. */
bool dsr_twitch_test_on_air(void);

/* Whether the stream on air set Test Mode on this destination, which is what
 * the relay reads for it. */
bool dsr_twitch_test_carries(const char *destination_id);

/* Puts the setting on every Twitch channel connected by signing in, before
 * the main output connects. A stream takes the setting once, as it starts;
 * resume, for the same stream connecting again, keeps the one it took.
 * False, with the reason in error, only when Test Mode is on and a channel
 * could not be set: that stream would go live instead. */
bool dsr_twitch_test_apply(bool resume, const volatile bool *abort_flag, char *error, size_t error_len);

#ifdef __cplusplus
}
#endif
