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

/* Dispatch, the read-only requests a client inspects OBS with, and the
 * stream service and stream output requests. */

#include "whatnot-requests.hpp"

#include <QStringList>

#include <cmath>

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/platform.h>

const char kWhatnotProtocolVersion[] = "5.7.6";

namespace {

/* The one output this side runs, as GetOutputList names it. */
const char kOutputName[] = "DualStream Whatnot";
const char kOutputKind[] = "whip_output";
const char kServiceType[] = "whip_custom";

/* Upper bound for a WHIP server URL or bearer token. */
const qsizetype kMaxServiceField = 8192;

const QStringList kRequests = {
	QStringLiteral("GetVersion"),
	QStringLiteral("GetStats"),
	QStringLiteral("GetSceneList"),
	QStringLiteral("GetInputList"),
	QStringLiteral("GetInputKindList"),
	QStringLiteral("GetSourceFilterKindList"),
	QStringLiteral("GetOutputList"),
	QStringLiteral("GetVideoSettings"),
	QStringLiteral("SetVideoSettings"),
	QStringLiteral("GetProfileList"),
	QStringLiteral("SetCurrentProfile"),
	QStringLiteral("CreateProfile"),
	QStringLiteral("RemoveProfile"),
	QStringLiteral("GetProfileParameter"),
	QStringLiteral("SetProfileParameter"),
	QStringLiteral("GetStreamServiceSettings"),
	QStringLiteral("SetStreamServiceSettings"),
	QStringLiteral("GetStreamStatus"),
	QStringLiteral("StartStream"),
	QStringLiteral("StopStream"),
	QStringLiteral("ToggleStream"),
};

const char *platformName()
{
#if defined(_WIN32)
	return "windows";
#elif defined(__APPLE__)
	return "macos";
#else
	return "linux";
#endif
}

const char *stateName(WhatnotOutput state)
{
	switch (state) {
	case WhatnotOutput::Starting:
		return "OBS_WEBSOCKET_OUTPUT_STARTING";
	case WhatnotOutput::Started:
		return "OBS_WEBSOCKET_OUTPUT_STARTED";
	case WhatnotOutput::Stopping:
		return "OBS_WEBSOCKET_OUTPUT_STOPPING";
	case WhatnotOutput::Stopped:
		break;
	}
	return "OBS_WEBSOCKET_OUTPUT_STOPPED";
}

/* HH:MM:SS.mmm, obs-websocket's output timecode. */
QString timecode(qint64 ms)
{
	return QStringLiteral("%1:%2:%3.%4")
		.arg(ms / 3600000, 2, 10, QLatin1Char('0'))
		.arg((ms / 60000) % 60, 2, 10, QLatin1Char('0'))
		.arg((ms / 1000) % 60, 2, 10, QLatin1Char('0'))
		.arg(ms % 1000, 3, 10, QLatin1Char('0'));
}

WhatnotOutcome version()
{
	const QString obsVersion = QString::fromUtf8(obs_get_version_string());
	return WhatnotOutcome::ok({
		{QStringLiteral("obsVersion"), obsVersion},
		{QStringLiteral("obsWebSocketVersion"), QString::fromUtf8(kWhatnotProtocolVersion)},
		{QStringLiteral("rpcVersion"), 1},
		{QStringLiteral("availableRequests"), whatnotAvailableRequests()},
		{QStringLiteral("supportedImageFormats"), QJsonArray()},
		{QStringLiteral("platform"), QString::fromUtf8(platformName())},
		{QStringLiteral("platformDescription"), QStringLiteral("DualStream Relay %1 in OBS %2 on %3")
								.arg(QString::fromUtf8(PLUGIN_VERSION), obsVersion,
								     QString::fromUtf8(platformName()))},
	});
}

WhatnotOutcome stats(WhatnotLink &link, const WhatnotSessionCounters &counters)
{
	return WhatnotOutcome::ok({
		{QStringLiteral("cpuUsage"), link.cpuUsage()},
		{QStringLiteral("memoryUsage"), double(os_get_proc_resident_size()) / (1024.0 * 1024.0)},
		{QStringLiteral("availableDiskSpace"), QJsonValue::Null},
		{QStringLiteral("activeFps"), obs_get_active_fps()},
		{QStringLiteral("averageFrameRenderTime"), double(obs_get_average_frame_time_ns()) / 1000000.0},
		{QStringLiteral("renderSkippedFrames"), qint64(obs_get_lagged_frames())},
		{QStringLiteral("renderTotalFrames"), qint64(obs_get_total_frames())},
		{QStringLiteral("outputSkippedFrames"), QJsonValue::Null},
		{QStringLiteral("outputTotalFrames"), QJsonValue::Null},
		{QStringLiteral("webSocketSessionIncomingMessages"), qint64(counters.incoming)},
		{QStringLiteral("webSocketSessionOutgoingMessages"), qint64(counters.outgoing)},
	});
}

/* OBS's own scenes, the desktop ones; the show carries their mobile
 * versions. */
WhatnotOutcome sceneList()
{
	QJsonArray scenes;
	struct obs_frontend_source_list list = {};
	obs_frontend_get_scenes(&list);
	for (size_t i = 0; i < list.sources.num; i++) {
		obs_source_t *scene = list.sources.array[i];
		scenes.append(QJsonObject{{QStringLiteral("sceneIndex"), qint64(i)},
					  {QStringLiteral("sceneName"), QString::fromUtf8(obs_source_get_name(scene))},
					  {QStringLiteral("sceneUuid"), QString::fromUtf8(obs_source_get_uuid(scene))}});
	}
	obs_frontend_source_list_free(&list);

	QJsonValue currentName = QJsonValue::Null;
	QJsonValue currentUuid = QJsonValue::Null;
	if (obs_source_t *current = obs_frontend_get_current_scene()) {
		currentName = QString::fromUtf8(obs_source_get_name(current));
		currentUuid = QString::fromUtf8(obs_source_get_uuid(current));
		obs_source_release(current);
	}
	return WhatnotOutcome::ok({
		{QStringLiteral("currentProgramSceneName"), currentName},
		{QStringLiteral("currentProgramSceneUuid"), currentUuid},
		{QStringLiteral("currentPreviewSceneName"), QJsonValue::Null},
		{QStringLiteral("currentPreviewSceneUuid"), QJsonValue::Null},
		{QStringLiteral("scenes"), scenes},
	});
}

WhatnotOutcome outputList(WhatnotLink &link)
{
	struct obs_video_info ovi = {};
	const bool known = WhatnotShow::mobileVideoInfo(&ovi);
	const WhatnotPicture &picture = link.picture();
	const qint64 width = picture.width ? picture.width : (known ? ovi.output_width : 0);
	const qint64 height = picture.height ? picture.height : (known ? ovi.output_height : 0);
	const QJsonObject flags = {
		{QStringLiteral("OBS_OUTPUT_AUDIO"), true},     {QStringLiteral("OBS_OUTPUT_VIDEO"), true},
		{QStringLiteral("OBS_OUTPUT_ENCODED"), true},   {QStringLiteral("OBS_OUTPUT_MULTI_TRACK"), false},
		{QStringLiteral("OBS_OUTPUT_SERVICE"), true},
	};
	const QJsonObject output = {
		{QStringLiteral("outputName"), QString::fromUtf8(kOutputName)},
		{QStringLiteral("outputKind"), QString::fromUtf8(kOutputKind)},
		{QStringLiteral("outputWidth"), width},
		{QStringLiteral("outputHeight"), height},
		{QStringLiteral("outputActive"), link.live()},
		{QStringLiteral("outputFlags"), flags},
	};
	return WhatnotOutcome::ok({{QStringLiteral("outputs"), QJsonArray{output}}});
}

WhatnotOutcome getService(WhatnotLink &link)
{
	QJsonObject settings;
	if (!link.service().server.isEmpty() || !link.service().bearerToken.isEmpty()) {
		settings.insert(QStringLiteral("server"), link.service().server);
		settings.insert(QStringLiteral("bearer_token"), link.service().bearerToken);
	}
	return WhatnotOutcome::ok({{QStringLiteral("streamServiceType"), QString::fromUtf8(kServiceType)},
				   {QStringLiteral("streamServiceSettings"), settings}});
}

/* A setting the request leaves out keeps its current value, as
 * obs-websocket merges settings for the service type already in use. */
bool mergedField(const QJsonObject &settings, const char *name, const QString &current, QString *out,
		 WhatnotOutcome *failure)
{
	const QString key = QString::fromUtf8(name);
	if (!settings.contains(key)) {
		*out = current;
		return true;
	}
	const QJsonValue value = settings.value(key);
	if (!value.isString()) {
		*failure = WhatnotOutcome::fail(WhatnotStatus::InvalidFieldType,
						QStringLiteral("The `%1` setting must be a string.").arg(key));
		return false;
	}
	if (value.toString().size() > kMaxServiceField) {
		*failure = WhatnotOutcome::fail(WhatnotStatus::FieldOutOfRange,
						QStringLiteral("The `%1` setting is too long.").arg(key));
		return false;
	}
	*out = value.toString().trimmed();
	return true;
}

WhatnotOutcome setService(WhatnotLink &link, const QJsonObject &data)
{
	if (link.outputState() != WhatnotOutput::Stopped)
		return WhatnotOutcome::fail(WhatnotStatus::OutputRunning,
					    QStringLiteral("You cannot change stream service settings while streaming."));
	WhatnotOutcome failure;
	QString type;
	if (!whatnotRequiredString(data, "streamServiceType", &type, &failure))
		return failure;
	const QJsonValue settingsValue = data.value(QStringLiteral("streamServiceSettings"));
	if (settingsValue.isUndefined() || settingsValue.isNull())
		return WhatnotOutcome::fail(WhatnotStatus::MissingField,
					    QStringLiteral("Your request is missing the `streamServiceSettings` field."));
	if (!settingsValue.isObject())
		return WhatnotOutcome::fail(
			WhatnotStatus::InvalidFieldType,
			QStringLiteral("The field value of `streamServiceSettings` must be an object."));
	if (type != QLatin1String(kServiceType))
		return WhatnotOutcome::fail(WhatnotStatus::InvalidField,
					    QStringLiteral("This stream goes out over WHIP; `streamServiceType` must "
							   "be `%1`.")
						    .arg(QString::fromUtf8(kServiceType)));

	const QJsonObject settings = settingsValue.toObject();
	WhatnotService next;
	if (!mergedField(settings, "server", link.service().server, &next.server, &failure) ||
	    !mergedField(settings, "bearer_token", link.service().bearerToken, &next.bearerToken, &failure))
		return failure;
	if (!next.server.isEmpty() && !next.server.startsWith(QLatin1String("https://")))
		return WhatnotOutcome::fail(WhatnotStatus::InvalidField,
					    QStringLiteral("The WHIP `server` must be an https:// URL."));
	link.setService(next);
	return WhatnotOutcome::ok();
}

WhatnotOutcome streamStatus(WhatnotLink &link)
{
	uint64_t bytes = 0;
	int dropped = 0;
	int total = 0;
	link.show()->counters(&bytes, &dropped, &total);
	const qint64 duration = link.liveMs();
	return WhatnotOutcome::ok({
		{QStringLiteral("outputActive"), link.live()},
		{QStringLiteral("outputReconnecting"), false},
		{QStringLiteral("outputTimecode"), timecode(duration)},
		{QStringLiteral("outputDuration"), duration},
		{QStringLiteral("outputCongestion"), 0},
		{QStringLiteral("outputBytes"), qint64(bytes)},
		{QStringLiteral("outputSkippedFrames"), dropped},
		{QStringLiteral("outputTotalFrames"), total},
	});
}

WhatnotOutcome startStream(WhatnotLink &link)
{
	if (link.outputState() != WhatnotOutput::Stopped)
		return WhatnotOutcome::fail(WhatnotStatus::OutputRunning,
					    QStringLiteral("The stream output is already running."));
	if (!link.service().complete())
		return WhatnotOutcome::fail(
			WhatnotStatus::InvalidState,
			QStringLiteral("No WHIP server and bearer token have been set for this stream."));
	link.startShow();
	return WhatnotOutcome::ok();
}

WhatnotOutcome stopStream(WhatnotLink &link)
{
	if (link.outputState() == WhatnotOutput::Stopped)
		return WhatnotOutcome::fail(WhatnotStatus::OutputNotRunning,
					    QStringLiteral("The stream output is not running."));
	link.endShow();
	return WhatnotOutcome::ok();
}

WhatnotOutcome toggleStream(WhatnotLink &link)
{
	const bool starting = link.outputState() == WhatnotOutput::Stopped;
	const WhatnotOutcome outcome = starting ? startStream(link) : stopStream(link);
	if (!outcome.succeeded())
		return outcome;
	return WhatnotOutcome::ok({{QStringLiteral("outputActive"), starting}});
}

} // namespace

QJsonObject WhatnotOutcome::toResponse(const QString &requestType, const QJsonValue &requestId) const
{
	QJsonObject status{{QStringLiteral("result"), succeeded()}, {QStringLiteral("code"), code}};
	if (!comment.isEmpty())
		status.insert(QStringLiteral("comment"), comment);
	QJsonObject response{{QStringLiteral("requestType"), requestType}, {QStringLiteral("requestStatus"), status}};
	if (requestId.isString())
		response.insert(QStringLiteral("requestId"), requestId);
	if (hasData)
		response.insert(QStringLiteral("responseData"), data);
	return response;
}

QJsonArray whatnotAvailableRequests()
{
	return QJsonArray::fromStringList(kRequests);
}

bool whatnotAnswers(const QString &requestType)
{
	return kRequests.contains(requestType);
}

/* The stream's state as an event's name, for sessions. */
const char *whatnotStateName(WhatnotOutput state)
{
	return stateName(state);
}

WhatnotOutcome whatnotHandle(WhatnotLink &link, const QString &requestType, const QJsonObject &data,
			     const WhatnotSessionCounters &counters)
{
	if (requestType.isEmpty())
		return WhatnotOutcome::fail(WhatnotStatus::MissingRequestType, QStringLiteral("A request type is required."));
	if (requestType == QLatin1String("GetVersion"))
		return version();
	if (requestType == QLatin1String("GetStats"))
		return stats(link, counters);
	if (requestType == QLatin1String("GetSceneList"))
		return sceneList();
	/* The show's sources are the mobile canvas's, which an OBS tool has
	 * no business editing through this side, so these lists are empty. */
	if (requestType == QLatin1String("GetInputList"))
		return WhatnotOutcome::ok({{QStringLiteral("inputs"), QJsonArray()}});
	if (requestType == QLatin1String("GetInputKindList"))
		return WhatnotOutcome::ok({{QStringLiteral("inputKinds"), QJsonArray()}});
	if (requestType == QLatin1String("GetSourceFilterKindList"))
		return WhatnotOutcome::ok({{QStringLiteral("sourceFilterKinds"), QJsonArray()}});
	if (requestType == QLatin1String("GetOutputList"))
		return outputList(link);
	if (requestType == QLatin1String("GetVideoSettings"))
		return whatnotGetVideoSettings(link);
	if (requestType == QLatin1String("SetVideoSettings"))
		return whatnotSetVideoSettings(link, data);
	if (requestType == QLatin1String("GetStreamServiceSettings"))
		return getService(link);
	if (requestType == QLatin1String("SetStreamServiceSettings"))
		return setService(link, data);
	if (requestType == QLatin1String("GetStreamStatus"))
		return streamStatus(link);
	if (requestType == QLatin1String("StartStream"))
		return startStream(link);
	if (requestType == QLatin1String("StopStream"))
		return stopStream(link);
	if (requestType == QLatin1String("ToggleStream"))
		return toggleStream(link);
	if (whatnotAnswers(requestType))
		return whatnotProfileRequest(link, requestType, data);
	return WhatnotOutcome::fail(WhatnotStatus::UnknownRequestType,
				    QStringLiteral("DualStream does not support the %1 request.").arg(requestType));
}

bool whatnotRequiredString(const QJsonObject &data, const char *name, QString *out, WhatnotOutcome *failure)
{
	const QString key = QString::fromUtf8(name);
	const QJsonValue value = data.value(key);
	if (value.isUndefined() || value.isNull()) {
		*failure = WhatnotOutcome::fail(WhatnotStatus::MissingField,
						QStringLiteral("Your request is missing the `%1` field.").arg(key));
		return false;
	}
	if (!value.isString()) {
		*failure = WhatnotOutcome::fail(WhatnotStatus::InvalidFieldType,
						QStringLiteral("The field value of `%1` must be a string.").arg(key));
		return false;
	}
	if (value.toString().isEmpty()) {
		*failure = WhatnotOutcome::fail(WhatnotStatus::FieldEmpty,
						QStringLiteral("The field value of `%1` must not be empty.").arg(key));
		return false;
	}
	*out = value.toString();
	return true;
}

bool whatnotOptionalNumber(const QJsonObject &data, const char *name, qint64 min, qint64 max, qint64 *out,
			   bool *present, WhatnotOutcome *failure)
{
	const QString key = QString::fromUtf8(name);
	const QJsonValue value = data.value(key);
	*present = !(value.isUndefined() || value.isNull());
	if (!*present)
		return true;
	const double number = value.toDouble(std::nan(""));
	if (!value.isDouble() || std::floor(number) != number) {
		*failure = WhatnotOutcome::fail(WhatnotStatus::InvalidFieldType,
						QStringLiteral("The field value of `%1` must be a number.").arg(key));
		return false;
	}
	if (number < double(min) || number > double(max)) {
		*failure = WhatnotOutcome::fail(
			WhatnotStatus::FieldOutOfRange,
			QStringLiteral("The field value of `%1` must be between %2 and %3.").arg(key).arg(min).arg(max));
		return false;
	}
	*out = qint64(number);
	return true;
}
