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

#include "relay-status.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QSaveFile>
#include <QSysInfo>
#include <QUrl>
#include <QUuid>

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>
#include <util/platform.h>

#include "vertical-canvas.hpp"

namespace {
const int kPollIntervalMs = 3000;
const int kOfflineAfterFailures = 2;
/* How long the dock will sit in Ending before giving up on hearing that the
 * session closed. The end call itself has already succeeded by then; what has
 * not arrived is confirmation, and past this point the honest thing to show is
 * the ordinary offline state rather than a spinner that never resolves. */
const qint64 kEndConfirmTimeoutMs = 20000;
/* This install's id for live claims: a UUID kept in the module config folder
 * from first use. A folder that cannot be written keeps one id for this run. */
QString deviceId()
{
	static QString id;
	if (!id.isEmpty())
		return id;

	char *path = obs_module_config_path("device.json");
	const QString file = path ? QString::fromUtf8(path) : QString();
	bfree(path);

	if (!file.isEmpty()) {
		QFile in(file);
		if (in.open(QIODevice::ReadOnly)) {
			const QString saved =
				QJsonDocument::fromJson(in.readAll()).object().value(QStringLiteral("id")).toString();
			if (!QUuid::fromString(saved).isNull()) {
				id = saved;
				return id;
			}
		}
	}

	id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	if (!file.isEmpty()) {
		char *dir = obs_module_config_path("");
		if (dir) {
			os_mkdirs(dir);
			bfree(dir);
		}
		QSaveFile out(file);
		const bool saved = out.open(QIODevice::WriteOnly) &&
				   out.write(QJsonDocument(QJsonObject{{QStringLiteral("id"), id}}).toJson()) >= 0 &&
				   out.commit();
		if (!saved)
			obs_log(LOG_WARNING, "device id not saved; using one for this run");
	}
	return id;
}

} // namespace

int dsrDestStateRank(const QString &state)
{
	if (state == QLatin1String("live"))
		return 3;
	if (state == QLatin1String("connecting") || state == QLatin1String("reconnecting"))
		return 2;
	return 1;
}

/* The relay keeps one status row per attempt to carry a destination, so a
 * session accumulates several for the same one on the same canvas: the
 * first try it refused, the leg that then ran, the one that took over after
 * a handover. The frame lists them all in no particular order, and only
 * the one that says what the destination is doing now is worth keeping: an
 * open row over a closed one, and between rows of a kind the later one,
 * which is the later attempt. */
void RelayStatus::takeDestState(const DsrDestStatus &state)
{
	for (DsrDestStatus &kept : destStates) {
		if (kept.destinationId != state.destinationId || kept.canvas != state.canvas)
			continue;
		if (dsrDestStateRank(state.state) >= dsrDestStateRank(kept.state))
			kept = state;
		return;
	}
	destStates.append(state);
}

const DsrDestStatus *RelayStatus::destination(const QString &id) const
{
	const DsrDestStatus *best = nullptr;
	for (const DsrDestStatus &state : destStates) {
		if (state.destinationId != id)
			continue;
		/* Between two legs saying as much, the one with something to
		 * report wins, so a note the relay names on one leg is not lost
		 * to the order the rows arrived in. */
		const int rank = dsrDestStateRank(state.state);
		const int bestRank = best ? dsrDestStateRank(best->state) : -1;
		if (!best || rank > bestRank ||
		    (rank == bestRank && best->lastError.isEmpty() && !state.lastError.isEmpty()))
			best = &state;
	}
	return best;
}

RelayStatus::RelayStatus(RelayAuth *auth, QObject *parent) : QObject(parent), auth(auth)
{
	timer.setInterval(kPollIntervalMs);
	connect(&timer, &QTimer::timeout, this, &RelayStatus::pollNow);
}

void RelayStatus::setLivePolling(bool enabled)
{
	liveWanted = enabled;
	updateTimer();
}

/* Polling runs while the stream is live and for as long as an end is still
 * unconfirmed. Ending outlives the stream by design: OBS stops first, and the
 * relay reports the session closed a moment later. Stopping the timer at
 * STREAMING_STOPPED left nothing to notice that it had. */
void RelayStatus::updateTimer()
{
	const bool wanted = liveWanted || endingFlag;
	if (wanted && !timer.isActive())
		timer.start();
	else if (!wanted && timer.isActive())
		timer.stop();
}

void RelayStatus::abandonEnd()
{
	endingFlag = false;
	endDeadlineMs = 0;
	updateTimer();
	emit endFinished(false);
	emit updated();
}

void RelayStatus::pollNow()
{
	if (endingFlag && endDeadlineMs && QDateTime::currentMSecsSinceEpoch() > endDeadlineMs) {
		abandonEnd();
		return;
	}

	if (!auth->signedIn() || pollInFlight)
		return;

	pollInFlight = true;
	/* The device id makes the answer say whether another device has taken
	 * this install's show (claimTaken). */
	const QString path = QStringLiteral("/api/relay/sessions/current?deviceId=") +
			     QString::fromUtf8(QUrl::toPercentEncoding(deviceId()));
	auth->get(path, [this](const DsrApiResult &result) {
		pollInFlight = false;
		handleFrame(result);
	});
}

void RelayStatus::handleFrame(const DsrApiResult &result)
{
	if (!result.transportOk) {
		if (++failStreak >= kOfflineAfterFailures && reachableFlag) {
			reachableFlag = false;
			emit updated();
		}
		return;
	}

	failStreak = 0;
	if (!reachableFlag) {
		reachableFlag = true;
	}

	if (result.status == 404) {
		/* Endpoint not deployed. Keep the dock on local information
		 * only; this is not an outage. */
		available = false;
		lastSuccess = QDateTime::currentDateTime();
		emit updated();
		return;
	}

	if (!result.ok()) {
		emit updated();
		return;
	}

	available = true;
	lastSuccess = QDateTime::currentDateTime();

	if (result.body.value(QStringLiteral("claimTaken")).toBool() && !claimTakenFlag &&
	    obs_frontend_streaming_active()) {
		handleClaimTaken(result.body.value(QStringLiteral("claimTakenBy")).toString());
		return;
	}

	const QJsonValue statusValue = result.body.value(QStringLiteral("status"));
	if (!statusValue.isObject()) {
		sessionStatusValue.clear();
		startedAtValue = QDateTime();
		protectedSinceValue = QDateTime();
		destStates.clear();
		if (endingFlag) {
			endingFlag = false;
			endDeadlineMs = 0;
			updateTimer();
			emit endFinished(true);
		}
		emit updated();
		return;
	}

	const QJsonObject frame = statusValue.toObject();
	sessionStatusValue = frame.value(QStringLiteral("status")).toString();
	startedAtValue = QDateTime::fromString(frame.value(QStringLiteral("started_at")).toString(), Qt::ISODate);
	protectedSinceValue =
		QDateTime::fromString(frame.value(QStringLiteral("protected_since")).toString(), Qt::ISODate);

	destStates.clear();
	const QJsonArray rows = frame.value(QStringLiteral("destinations")).toArray();
	for (const QJsonValue &value : rows) {
		const QJsonObject row = value.toObject();
		DsrDestStatus state;
		state.destinationId = row.value(QStringLiteral("destination_id")).toString();
		state.canvas = row.value(QStringLiteral("canvas")).toString();
		state.state = row.value(QStringLiteral("state")).toString();
		state.lastError = row.value(QStringLiteral("last_error")).toString();
		takeDestState(state);
	}

	if (endingFlag && sessionStatusValue == QLatin1String("ended")) {
		endingFlag = false;
		endDeadlineMs = 0;
		updateTimer();
		emit endFinished(true);
	}

	emit updated();
}

void RelayStatus::requestEnd()
{
	/* After a take-over the session belongs to the device that took it:
	 * ending it here would end that device's show. */
	if (!auth->signedIn() || endingFlag || claimTakenFlag)
		return;

	/* Set the flag before the call returns: STREAMING_STOPPING arrives
	 * moments before the ingest drops, and the dock needs to render the
	 * Ending state immediately. */
	endingFlag = true;
	endDeadlineMs = QDateTime::currentMSecsSinceEpoch() + kEndConfirmTimeoutMs;
	updateTimer();
	emit updated();

	auth->post(QStringLiteral("/api/relay/sessions/end"), QJsonObject(), [this](const DsrApiResult &result) {
		emit endPosted(result.ok());
		if (!result.ok()) {
			abandonEnd();
			return;
		}
		/* The flag clears when a later poll shows the session gone. A
		 * safety poll keeps that prompt when the timer is off. */
		pollNow();
	});
}

void RelayStatus::claimLive()
{
	claimTakenFlag = false;
	if (!auth->signedIn())
		return;

	QJsonArray canvases{QStringLiteral("landscape")};
	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (vertical && vertical->mobileAvailable() &&
	    (vertical->hasPortraitDestinations() || vertical->hasDualFormatDestination()))
		canvases.append(QStringLiteral("portrait"));

	QString label = QSysInfo::machineHostName().trimmed();
	if (label.isEmpty())
		label = QStringLiteral("OBS");

	const QJsonObject body{
		{QStringLiteral("deviceId"), deviceId()},
		{QStringLiteral("deviceLabel"), label},
		{QStringLiteral("client"), QStringLiteral("obs")},
		{QStringLiteral("mode"), QStringLiteral("relay")},
		{QStringLiteral("canvases"), canvases},
		{QStringLiteral("takeover"), true},
	};
	/* Fails open: a claim the website cannot answer changes nothing about
	 * this stream. */
	auth->post(QStringLiteral("/api/stream/claim"), body, [](const DsrApiResult &result) {
		if (!result.ok())
			obs_log(LOG_INFO, "live claim not recorded (%d)", result.status);
	});
}

void RelayStatus::releaseLive()
{
	if (!auth->signedIn())
		return;
	auth->post(QStringLiteral("/api/stream/claim/release"), QJsonObject{{QStringLiteral("deviceId"), deviceId()}},
		   [](const DsrApiResult &) {});
}

/* Another device went live on this account and took the show. Stop OBS
 * without the end call, show the past session as gone, and say why. */
void RelayStatus::handleClaimTaken(const QString &device)
{
	claimTakenFlag = true;
	obs_log(LOG_WARNING, "another device took this account's live show; stopping the stream");

	sessionStatusValue.clear();
	startedAtValue = QDateTime();
	protectedSinceValue = QDateTime();
	destStates.clear();

	obs_frontend_streaming_stop();
	emit claimTakenBy(device);
	emit updated();

	const QString who = device.isEmpty() ? QString::fromUtf8(obs_module_text("LiveClaim.AnotherDevice")) : device;
	QMessageBox *box = new QMessageBox(QMessageBox::Information, QString::fromUtf8(obs_module_text("LiveClaim.TakenTitle")),
					   QString::fromUtf8(obs_module_text("LiveClaim.TakenBody")).arg(who), QMessageBox::Ok,
					   static_cast<QWidget *>(obs_frontend_get_main_window()));
	box->setAttribute(Qt::WA_DeleteOnClose);
	box->setModal(false);
	box->show();
}
