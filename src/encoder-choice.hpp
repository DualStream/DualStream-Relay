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

/* The H.264 encoder this machine should use for a program the plugin encodes
 * itself. Hardware first, matching what simple output mode would pick on the
 * same machine, with obs_x264 as the floor. */
const char *dsrPickH264EncoderId();

/* The H.264 encoder on the same hardware as `sourceId`, an encoder of another
 * codec the user picked: NVENC for NVENC, AMF for AMF, Quick Sync for Quick
 * Sync. Anything else, or hardware with no H.264 encoder registered, gets the
 * pick above. */
const char *dsrPickH264EncoderIdFor(const char *sourceId);

/* The HEVC encoder for a rendition Twitch dictates in HEVC. Hardware only,
 * since OBS ships no software HEVC encoder; null when this machine has none,
 * in which case such a rendition cannot be encoded here. */
const char *dsrPickHevcEncoderId();
