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

#ifdef __cplusplus
extern "C" {
#endif

/* The relay's ingest name, and the parent of every relay box's own name
 * (vin-1.ingest.dualstream.gg). The authoritative server URL comes from the
 * ingest-target API response; these only recognize one. */
#define DSR_INGEST_HOST "ingest.dualstream.gg"

/* Whether a server URL, of any scheme, names the relay. */
bool dsr_ingest_is_relay(const char *url);

/* Whether two server URLs reach the same relay ingest: one address up to its
 * query, or any two of the relay's SRT names. The stream key says whose
 * publish it is and holds on every box; the name only says which box takes
 * it. RTMPS counts as a different ingest, because it takes another key. */
bool dsr_ingest_same(const char *url, const char *other);

#ifdef __cplusplus
}
#endif
