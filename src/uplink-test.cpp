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

#include "uplink-test.hpp"

#include <QDateTime>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QMutexLocker>

#include <algorithm>

#include <obs-module.h>
#include <plugin-support.h>
#include <util/platform.h>

#include "ladder-srt.h"
#include "relay-auth.hpp"
#include "relay-http.hpp"
#include "relay-output.h"
#include "uplink-probe.h"
#include "vertical-canvas.hpp"
#include "whatnot-link.hpp"

namespace {

/* The probe climbs to twice its target and sends about eight times the
 * target in kilobits all told, so 8000 kbps keeps a test under 8 MB. A line
 * faster than twice the top is reported as at least that. */
constexpr uint32_t kMinTargetKbps = 2000;
constexpr uint32_t kMaxTargetKbps = 8000;

/* A relayed stream's own probe reading arrives from its output's thread and
 * finds the test through this, as do the outputs that stop it. */
QMutex liveMutex;
UplinkTest *liveTest = nullptr;

/* Any plugin's stream that has connected, OBS raising no event for most. */
bool enumStreaming(void *param, obs_output_t *output)
{
	if ((obs_output_get_flags(output) & OBS_OUTPUT_SERVICE) && obs_output_active(output)) {
		*static_cast<bool *>(param) = true;
		return false;
	}
	return true;
}

QString configPath()
{
	char *path = obs_module_config_path("uplink.json");
	if (!path)
		return QString();
	const QString result = QString::fromUtf8(path);
	bfree(path);
	return result;
}

} // namespace

extern "C" void dsr_uplink_test_record(uint32_t capacity_kbps, bool open)
{
	const QMutexLocker lock(&liveMutex);
	UplinkTest *test = liveTest;
	if (test)
		QMetaObject::invokeMethod(
			test, [test, capacity_kbps, open]() { test->record(capacity_kbps, open); },
			Qt::QueuedConnection);
}

UplinkTest::UplinkTest(RelayAuth *auth, QObject *parent) : QObject(parent), auth(auth)
{
	load();
	current = kept;
	{
		const QMutexLocker lock(&liveMutex);
		liveTest = this;
	}
	obs_frontend_add_event_callback(onFrontendEvent, this);
}

/* A test under way is stopped and waited for: its thread runs code in this
 * module, which OBS unloads at shutdown. The probe looks at the stop flag
 * every 50 ms and the token request about once a second. */
UplinkTest::~UplinkTest()
{
	obs_frontend_remove_event_callback(onFrontendEvent, this);
	{
		const QMutexLocker lock(&liveMutex);
		liveTest = nullptr;
	}
	stop();
	joinWorker();
}

const char *UplinkTest::stateName(State state)
{
	switch (state) {
	case State::Testing:
		return "testing";
	case State::Done:
		return "done";
	case State::Unavailable:
		return "unavailable";
	case State::None:
		break;
	}
	return "none";
}

UplinkTest::Reading UplinkTest::reading() const
{
	return current;
}

bool UplinkTest::start(uint32_t targetKbps)
{
	if (current.state == State::Testing || lineInUse())
		return false;
	joinWorker();

	aborting = false;
	current = kept;
	current.state = State::Testing;
	emit changed();

	const uint32_t target = std::clamp(targetKbps, kMinTargetKbps, kMaxTargetKbps);
	obs_log(LOG_INFO, "upload test started at %u kbps", target);
	const QByteArray tokenUrl = (auth->apiBase() + QStringLiteral("/api/relay/probe-token")).toUtf8();
	worker = std::thread(&UplinkTest::run, this, tokenUrl, target);
	return true;
}

/* On the worker. The token is asked for right before the connection it is
 * good for, since it expires two minutes after it is handed out. */
void UplinkTest::run(QByteArray tokenUrl, uint32_t targetKbps)
{
	auto post = [this](State outcome, uint32_t kbps, bool open) {
		QMetaObject::invokeMethod(
			this, [this, outcome, kbps, open]() { finish(outcome, kbps, open); }, Qt::QueuedConnection);
	};

	const DsrHttpReply reply = dsrHttpRequestSync("POST", tokenUrl, QByteArrayLiteral("{}"), true, QByteArray(),
						      [this]() { return aborting; });
	if (aborting) {
		post(State::None, 0, false);
		return;
	}
	const QJsonObject json = QJsonDocument::fromJson(reply.body).object();
	const QByteArray server = json.value(QStringLiteral("server")).toString().toUtf8();
	const QByteArray path = json.value(QStringLiteral("streamId")).toString().toUtf8();
	if (!reply.transportOk || reply.status != 200 || server.isEmpty() || path.isEmpty()) {
		obs_log(LOG_INFO, "upload test unavailable: no token (%s)",
			reply.transportOk ? QByteArray::number(reply.status).constData()
					  : reply.transportError.constData());
		post(State::Unavailable, 0, false);
		return;
	}

	const QByteArray streamId = "#!::r=" + path + ",m=publish";
	dsr_srt_link *created = dsr_srt_link_create();
	{
		const QMutexLocker lock(&linkMutex);
		link = created;
	}
	struct dsr_uplink_probe_result result = {};
	const bool measured = created && !aborting &&
			      dsr_uplink_probe_single(created, server.constData(), streamId.constData(), targetKbps,
						      &aborting, &result);
	{
		const QMutexLocker lock(&linkMutex);
		link = nullptr;
	}
	dsr_srt_link_destroy(created);

	if (aborting)
		post(State::None, 0, false);
	else if (measured)
		post(State::Done, result.capacity_kbps, result.open);
	else
		post(State::Unavailable, 0, false);
}

void UplinkTest::finish(State outcome, uint32_t kbps, bool open)
{
	if (outcome == State::Done) {
		obs_log(LOG_INFO, "upload test carried %u kbps%s", kbps, open ? " without reaching the line's limit" : "");
		record(kbps, open);
		return;
	}
	current = kept;
	if (outcome == State::Unavailable)
		current.state = State::Unavailable;
	else
		obs_log(LOG_INFO, "upload test stopped for a stream or recording");
	emit changed();
}

void UplinkTest::record(uint32_t kbps, bool open)
{
	kept.state = State::Done;
	kept.kbps = kbps;
	kept.open = open;
	kept.at = QDateTime::currentSecsSinceEpoch();
	save();
	/* A test under way reports on its own when it ends. */
	if (current.state == State::Testing)
		return;
	current = kept;
	emit changed();
}

bool UplinkTest::lineInUse()
{
	/* OBS's stream holds the line from its first connect attempt, before
	 * the frontend calls it active. */
	if (dsr_stream_output_engaged() || obs_frontend_streaming_active() || obs_frontend_recording_active())
		return true;
	const VerticalCanvas *canvas = VerticalCanvas::instance();
	if ((canvas && canvas->publishing()) || dsrWhatnotUsesMobileCanvas())
		return true;
	bool streaming = false;
	obs_enum_outputs(enumStreaming, &streaming);
	return streaming;
}

void UplinkTest::stopForOutput()
{
	const QMutexLocker lock(&liveMutex);
	if (liveTest && liveTest->current.state == State::Testing)
		liveTest->stop();
}

void UplinkTest::stop()
{
	aborting = true;
	const QMutexLocker lock(&linkMutex);
	if (link)
		dsr_srt_abort(link);
}

void UplinkTest::joinWorker()
{
	if (worker.joinable())
		worker.join();
}

void UplinkTest::onFrontendEvent(enum obs_frontend_event event, void *data)
{
	UplinkTest *self = static_cast<UplinkTest *>(data);
	if ((event == OBS_FRONTEND_EVENT_STREAMING_STARTING || event == OBS_FRONTEND_EVENT_RECORDING_STARTING) &&
	    self->current.state == State::Testing)
		self->stop();
}

void UplinkTest::load()
{
	const QString path = configPath();
	obs_data_t *data = path.isEmpty() ? nullptr
					  : obs_data_create_from_json_file_safe(path.toUtf8().constData(), "bak");
	if (!data)
		return;
	const qint64 at = obs_data_get_int(data, "at");
	const long long kbps = obs_data_get_int(data, "kbps");
	if (at > 0 && kbps > 0) {
		kept.state = State::Done;
		kept.kbps = (uint32_t)kbps;
		kept.open = obs_data_get_bool(data, "open");
		kept.at = at;
	}
	obs_data_release(data);
}

void UplinkTest::save() const
{
	const QString path = configPath();
	if (path.isEmpty())
		return;
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	obs_data_t *data = obs_data_create();
	obs_data_set_int(data, "kbps", kept.kbps);
	obs_data_set_bool(data, "open", kept.open);
	obs_data_set_int(data, "at", kept.at);
	if (!obs_data_save_json_safe(data, path.toUtf8().constData(), "tmp", "bak"))
		obs_log(LOG_WARNING, "upload test reading could not be saved");
	obs_data_release(data);
}
