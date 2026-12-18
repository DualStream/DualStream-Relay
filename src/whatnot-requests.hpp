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

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include "whatnot-session.hpp"

/* obs-websocket requests, answered for Show Tools.
 *
 * Only what such a tool needs is answered; anything else gets
 * UnknownRequestType. Comments in answers are obs-websocket's own kind of
 * English, read by the tool rather than the streamer: whatever the streamer
 * has to act on also reaches the settings card in their language. */

/* obs-websocket's RequestStatus codes this side answers with. */
namespace WhatnotStatus {
constexpr int Success = 100;
constexpr int MissingRequestType = 203;
constexpr int UnknownRequestType = 204;
constexpr int UnsupportedBatchExecution = 206;
constexpr int MissingField = 300;
constexpr int InvalidField = 400;
constexpr int InvalidFieldType = 401;
constexpr int FieldOutOfRange = 402;
constexpr int FieldEmpty = 403;
constexpr int OutputRunning = 500;
constexpr int OutputNotRunning = 501;
constexpr int NotFound = 600;
constexpr int AlreadyExists = 601;
constexpr int InvalidState = 604;
constexpr int ProcessingFailed = 702;
} // namespace WhatnotStatus

/* The protocol revision this side speaks. */
extern const char kWhatnotProtocolVersion[];

struct WhatnotOutcome {
	int code = WhatnotStatus::Success;
	QString comment;
	QJsonObject data;
	bool hasData = false;

	bool succeeded() const { return code == WhatnotStatus::Success; }
	static WhatnotOutcome ok() { return {}; }
	static WhatnotOutcome ok(const QJsonObject &data) { return {WhatnotStatus::Success, QString(), data, true}; }
	static WhatnotOutcome fail(int code, const QString &comment) { return {code, comment, {}, false}; }

	/* A RequestResponse's data, which is also one entry of a batch. */
	QJsonObject toResponse(const QString &requestType, const QJsonValue &requestId) const;
};

/* The output state as StreamStateChanged names it. */
const char *whatnotStateName(WhatnotOutput state);

/* Every request type answered here, as GetVersion lists them. */
QJsonArray whatnotAvailableRequests();
bool whatnotAnswers(const QString &requestType);

WhatnotOutcome whatnotHandle(WhatnotLink &link, const QString &requestType, const QJsonObject &data,
			     const WhatnotSessionCounters &counters);

/* Video settings and profiles, in whatnot-requests-config.cpp. */
WhatnotOutcome whatnotGetVideoSettings(WhatnotLink &link);
WhatnotOutcome whatnotSetVideoSettings(WhatnotLink &link, const QJsonObject &data);
WhatnotOutcome whatnotProfileRequest(WhatnotLink &link, const QString &requestType, const QJsonObject &data);

/* Field checks with obs-websocket's codes and wording. Each returns false and
 * fills `failure` when the field is not what the request needs. */
bool whatnotRequiredString(const QJsonObject &data, const char *name, QString *out, WhatnotOutcome *failure);
bool whatnotOptionalNumber(const QJsonObject &data, const char *name, qint64 min, qint64 max, qint64 *out,
			   bool *present, WhatnotOutcome *failure);
