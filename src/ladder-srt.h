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
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One SRT caller link to the relay, in live mode, carrying whole MPEG-TS
 * chunks as messages. The server URL is the one the relay minted, as
 * dsr_srt_prepare leaves it: srt://host:port with the latency figures in the
 * query, in microseconds. The stream id names the ingest path and travels as
 * a socket option, never inside the URL.
 *
 * A link exists before it connects, so the owner can break it from another
 * thread at any point of its life: a connect or send blocked on it returns
 * at once with an error. */

struct dsr_srt_link;

struct dsr_srt_link *dsr_srt_link_create(void);

/* A stream is paced by libsrt at its measured input rate with as much again
 * for resends. The upload probe paces itself, and must not be held to the
 * rate it sends at while it looks for the line's limit. */
enum dsr_srt_pacing {
	DSR_SRT_PACED,
	DSR_SRT_UNPACED,
};

/* Blocking connect. False with the reason in `error`, or at once when the
 * link was broken meanwhile. */
bool dsr_srt_connect(struct dsr_srt_link *link, const char *server_url, const char *stream_id,
		     enum dsr_srt_pacing pacing, char *error, size_t error_len);

/* One message. False means the link is gone; the reason is logged. */
bool dsr_srt_send(struct dsr_srt_link *link, const uint8_t *data, size_t len);

/* The sender's cumulative counters since the link connected. False while it
 * is not connected. */
struct dsr_srt_counters {
	uint64_t sent;
	uint64_t retransmitted;
	uint64_t lost;
	uint64_t dropped;
	uint64_t acks;
	double rtt_ms;
	uint32_t window_ms;
};
bool dsr_srt_counters(struct dsr_srt_link *link, struct dsr_srt_counters *out);

/* Close the connection and leave the link free to connect again. */
void dsr_srt_close(struct dsr_srt_link *link);

/* Break the link from any thread, for good: a connect or send in progress
 * returns at once, and so does every one after it. Safe to call more than
 * once. */
void dsr_srt_abort(struct dsr_srt_link *link);

void dsr_srt_link_destroy(struct dsr_srt_link *link);

#ifdef __cplusplus
}
#endif
