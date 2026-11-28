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

#include <QDateTime>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

#include "relay-auth.hpp"

struct DsrDestStatus {
	QString destinationId;
	QString canvas;
	QString state; /* connecting, live, reconnecting, rejected, ended */
	QString lastError;
};

/* How much a status row says about what its destination is doing now: a
 * running leg over one on its way up, either over one that is finished. */
int dsrDestStateRank(const QString &state);

/* Session telemetry over plain HTTPS: GET /api/relay/sessions/current every
 * few seconds while OBS is streaming, nothing while idle. Also owns the
 * end-stream call, which is what turns a Stop Streaming press into an
 * immediate session end instead of five minutes of standby slate. */
class RelayStatus : public QObject {
	Q_OBJECT

public:
	explicit RelayStatus(RelayAuth *auth, QObject *parent = nullptr);

	void setLivePolling(bool enabled);
	void pollNow();
	void requestEnd();

	/* One live show per paid account (website lib/live-claims.ts). The
	 * stream claims the account for this install as it starts; pressing
	 * Start Streaming is the intent, so a show on another device that
	 * shares a canvas ends. The live poll then hears when another device
	 * takes the show from this one: OBS stops, and the relay session,
	 * which belongs to that device now, is left alone. */
	void claimLive();
	void releaseLive();
	bool claimTaken() const { return claimTakenFlag; }

	/* False when the server does not implement the endpoint yet; the dock
	 * then falls back to purely local information. */
	bool endpointAvailable() const { return available; }

	bool reachable() const { return reachableFlag; }
	QDateTime lastSuccessAt() const { return lastSuccess; }

	bool hasSession() const
	{
		return !sessionStatusValue.isEmpty() && sessionStatusValue != QLatin1String("ended");
	}
	QString sessionStatus() const { return sessionStatusValue; }
	QDateTime sessionStartedAt() const { return startedAtValue; }
	QDateTime protectedSince() const { return protectedSinceValue; }
	bool ending() const { return endingFlag; }
	const QVector<DsrDestStatus> &destinations() const { return destStates; }
	/* The row that speaks for a destination: its best-ranked one. */
	const DsrDestStatus *destination(const QString &id) const;

signals:
	void updated();
	/* The end POST reached the server (or failed). OBS exit waits on this,
	 * bounded, so quitting mid-stream still ends the session. */
	void endPosted(bool ok);
	void endFinished(bool ok);
	/* Another device took this install's show; OBS has been told to stop. */
	void claimTakenBy(const QString &device);

private:
	void handleFrame(const DsrApiResult &result);
	void takeDestState(const DsrDestStatus &state);
	void updateTimer();
	void abandonEnd();
	void handleClaimTaken(const QString &device);

	RelayAuth *auth;
	QTimer timer;
	bool liveWanted = false;
	qint64 endDeadlineMs = 0;
	bool available = true;
	bool reachableFlag = true;
	int failStreak = 0;
	QDateTime lastSuccess;
	QString sessionStatusValue;
	QDateTime startedAtValue;
	QDateTime protectedSinceValue;
	QVector<DsrDestStatus> destStates;
	bool endingFlag = false;
	bool pollInFlight = false;
	bool claimTakenFlag = false;
};
