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

#include "ladder-srt.h"

#ifdef __cplusplus
extern "C" {
#endif

/* What the upload carries, measured before a stream starts.
 *
 * The relay takes a publish on preflight/<ingest key> from any active key and
 * throws it away, so the probe sends filler there: two seconds at the rate
 * the stream wants, then a second each at 1, 1.33, 1.66 and 2 times it, and
 * stops early once a step starts losing. A line is only measured when it is
 * loaded past what it carries. */

struct dsr_uplink_probe_result {
	/* Payload the line carried without a queue building, kbps; 0 when the
	 * probe measured nothing. */
	uint32_t capacity_kbps;
	/* No step found the line's limit, so the capacity is only a floor of
	 * it. */
	bool open;
	/* The lowest round trip seen, the line's baseline. */
	double rtt_min_ms;
};

/* The relay's probe path for a stream id of the form
 * #!::r=relay/<key>_<canvas>,m=publish. False when the stream id names no
 * relay ingest. */
bool dsr_uplink_probe_stream_id(const char *stream_id, char *out, size_t out_len);

/* Blocking, about seven seconds, and as long again on a line far below the
 * target. The link is the caller's, so a stop on another thread can break it;
 * it is left closed. False when the probe measured nothing or was stopped. */
bool dsr_uplink_probe(struct dsr_srt_link *link, const char *server_url, const char *probe_stream_id,
		      uint32_t target_kbps, const volatile bool *abort_flag, struct dsr_uplink_probe_result *out);

/* One pass of the same probe, about seven seconds, with no second pass at a
 * quarter of the target on a line far below it. For a stream id that admits
 * one connection only, such as the upload test's. On a line below the target
 * the capacity is what got through at the target, a rougher reading than the
 * second pass would give. */
bool dsr_uplink_probe_single(struct dsr_srt_link *link, const char *server_url, const char *probe_stream_id,
			     uint32_t target_kbps, const volatile bool *abort_flag, struct dsr_uplink_probe_result *out);

/* A probe's reading of the line, kept for the upload test Stream Suite shows.
 * Safe from any thread. Defined in uplink-test.cpp. */
void dsr_uplink_test_record(uint32_t capacity_kbps, bool open);

#ifdef __cplusplus
}
#endif
