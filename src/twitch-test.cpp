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

#include "twitch-test.h"

#include <functional>
#include <mutex>
#include <stdio.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

#include <obs-module.h>
#include <plugin-support.h>

#include "ladder.h"
#include "ladder-internal.hpp"
#include "relay-http.hpp"

namespace {

constexpr const char *kListPath = "/api/relay/destinations";

std::mutex stateMutex;
bool wantedFlag = false;
bool onAirFlag = false;
/* A stream has gone out in Test Mode since OBS opened, so a channel can still
 * carry a flag the relay did not manage to clear. */
bool usedFlag = false;
QSet<QString> carriedIds;

bool succeeded(const DsrHttpReply &reply)
{
	return reply.transportOk && reply.status >= 200 && reply.status < 300;
}

/* The relay takes a stream to Inspector only for a flag that is exactly
 * true, and so does this. */
bool flagged(const QJsonObject &row)
{
	const QJsonValue flag = row.value(QStringLiteral("metadata"))
					.toObject()
					.value(QStringLiteral("twitch"))
					.toObject()
					.value(QStringLiteral("bandwidth_test"));
	return flag.isBool() && flag.toBool();
}

/* Set, or cleared with a null, leaving the rest of the destination's
 * settings as they are. */
bool write(const QByteArray &base, const QByteArray &auth, const QString &id, bool test,
	   const std::function<bool()> &aborted)
{
	QJsonObject twitch;
	twitch.insert(QStringLiteral("bandwidth_test"), test ? QJsonValue(true) : QJsonValue(QJsonValue::Null));
	QJsonObject patch;
	patch.insert(QStringLiteral("twitch"), twitch);
	QJsonObject body;
	body.insert(QStringLiteral("metadata_patch"), patch);
	const DsrHttpReply reply = dsrHttpRequestSync("PATCH", base + kListPath + "/" + id.toUtf8(),
						      QJsonDocument(body).toJson(QJsonDocument::Compact), true, auth,
						      aborted);
	if (succeeded(reply))
		return true;
	obs_log(LOG_WARNING, "Twitch Test Mode could not be %s on a Twitch channel (%d)", test ? "set" : "cleared",
		reply.status);
	return false;
}

bool refuse(char *error, size_t error_len)
{
	snprintf(error, error_len, "%s", obs_module_text("TwitchTest.NotSet"));
	return false;
}

} // namespace

void dsr_twitch_test_set_wanted(bool wanted)
{
	const std::lock_guard<std::mutex> lock(stateMutex);
	wantedFlag = wanted;
}

bool dsr_twitch_test_wanted(void)
{
	const std::lock_guard<std::mutex> lock(stateMutex);
	return wantedFlag;
}

bool dsr_twitch_test_on_air(void)
{
	const std::lock_guard<std::mutex> lock(stateMutex);
	return onAirFlag;
}

bool dsr_twitch_test_carries(const char *destination_id)
{
	const std::lock_guard<std::mutex> lock(stateMutex);
	return onAirFlag && destination_id && carriedIds.contains(QString::fromUtf8(destination_id));
}

/* Read fresh rather than from the dock's list: the relay clears the flag
 * when a session ends, so whatever the list said earlier may no longer
 * hold, and a channel the list never showed would otherwise go live. */
bool dsr_twitch_test_apply(bool resume, const volatile bool *abort_flag, char *error, size_t error_len)
{
	bool wanted;
	bool used;
	{
		const std::lock_guard<std::mutex> lock(stateMutex);
		if (!resume)
			onAirFlag = wantedFlag;
		wanted = onAirFlag;
		used = usedFlag;
		usedFlag = usedFlag || wanted;
		carriedIds.clear();
	}
	/* Off, and never on since OBS opened: the relay clears the flag as each
	 * session ends, so there is nothing to clear and no reason to hold the
	 * stream up asking. */
	if (!wanted && !used)
		return true;

	const std::function<bool()> aborted = [abort_flag]() {
		return abort_flag && *abort_flag;
	};
	QByteArray base;
	QByteArray auth;
	dsrLadderAuth(base, auth);
	DsrHttpReply list;
	if (!base.isEmpty() && !auth.isEmpty())
		list = dsrHttpRequestSync("GET", base + kListPath, QByteArray(), false, auth, aborted);
	if (aborted())
		return true;
	if (!succeeded(list)) {
		obs_log(LOG_WARNING, "Twitch destinations could not be read to %s Twitch Test Mode (%d)",
			wanted ? "set" : "check", list.status);
		return wanted ? refuse(error, error_len) : true;
	}

	const QJsonValue listed = QJsonDocument::fromJson(list.body).object().value(QStringLiteral("destinations"));
	if (!listed.isArray()) {
		obs_log(LOG_WARNING, "Twitch destinations could not be read to %s Twitch Test Mode (unexpected reply)",
			wanted ? "set" : "check");
		return wanted ? refuse(error, error_len) : true;
	}
	QSet<QString> carried;
	for (const QJsonValue &value : listed.toArray()) {
		const QJsonObject row = value.toObject();
		if (row.value(QStringLiteral("type")).toString() != QLatin1String("oauth") ||
		    row.value(QStringLiteral("platform")).toString() != QLatin1String("twitch"))
			continue;
		/* On, every channel is set, switched on or not, and whatever it
		 * says already: one switched on during the stream joins it with
		 * its own flag, and the end of an earlier session can still
		 * clear one. Off, only a flag the relay left behind needs
		 * clearing. */
		if (!wanted && !flagged(row))
			continue;
		const QString id = row.value(QStringLiteral("id")).toString();
		if (!write(base, auth, id, wanted, aborted)) {
			if (aborted())
				return true;
			if (wanted)
				return refuse(error, error_len);
			continue;
		}
		carried.insert(id);
	}
	if (wanted) {
		obs_log(LOG_INFO, "Twitch Test Mode: %d Twitch channel(s) stream to Twitch Inspector",
			int(carried.size()));
		const std::lock_guard<std::mutex> lock(stateMutex);
		carriedIds = carried;
	} else if (!carried.isEmpty()) {
		obs_log(LOG_INFO, "Twitch Test Mode left on %d Twitch channel(s) by an earlier stream is cleared",
			int(carried.size()));
	}
	return true;
}
