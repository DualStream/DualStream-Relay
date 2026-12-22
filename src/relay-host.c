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

/* Telling the relay's server names from any other. */

#include "relay-host.h"

#include <ctype.h>
#include <string.h>

#define SRT_SCHEME "srt://"

/* A name counts only as the host the URL connects to: a longer domain that
 * starts with it, or a path or login that carries it, is somebody else's. */
bool dsr_ingest_is_relay(const char *url)
{
	const char *host = url ? strstr(url, "://") : NULL;
	if (!host)
		return false;
	host += 3;
	if (memchr(host, '@', strcspn(host, "/?#")))
		return false;

	const size_t len = strcspn(host, ":/?#");
	const size_t name = sizeof(DSR_INGEST_HOST) - 1;
	if (len < name || (len > name && host[len - name - 1] != '.'))
		return false;
	for (size_t i = 0; i < name; i++) {
		if (tolower((unsigned char)host[len - name + i]) != DSR_INGEST_HOST[i])
			return false;
	}
	return true;
}

static bool is_relay_srt(const char *url)
{
	return strncmp(url, SRT_SCHEME, sizeof(SRT_SCHEME) - 1) == 0 && dsr_ingest_is_relay(url);
}

bool dsr_ingest_same(const char *url, const char *other)
{
	if (!url || !other)
		return false;
	const size_t len = strcspn(url, "?");
	if (len && len == strcspn(other, "?") && strncmp(url, other, len) == 0)
		return true;
	return is_relay_srt(url) && is_relay_srt(other);
}
