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

#include <QElapsedTimer>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>

#include <obs-frontend-api.h>
#include <util/platform.h>

#include "whatnot-show.hpp"

class QTcpServer;

/* Whatnot live shopping, driven from Whatnot's Show Tools.
 *
 * Show Tools is a web page that drives OBS over obs-websocket: it reads and
 * sets the video settings, writes a profile, hands over a WHIP server and
 * token, and starts the stream. Pointed at OBS's own obs-websocket it would
 * resize the main canvas to portrait and take over the stream service the
 * relay runs on. So the plugin answers Show Tools itself, on the port Show
 * Tools always uses, and puts the show on the mobile canvas with an output of
 * its own. The desktop canvas and the relay carry on untouched.
 *
 * OBS's own WebSocket server uses the same port by default, so only one of
 * the two can listen. The link says so rather than fight over it. */

/* The show's output in obs-websocket's terms. */
enum class WhatnotOutput { Stopped, Starting, Started, Stopping };

struct WhatnotService {
	QString server;
	QString bearerToken;

	bool complete() const { return !server.isEmpty() && !bearerToken.isEmpty(); }
};

/* Profiles Show Tools creates and writes parameters into, kept between
 * sessions the way OBS keeps profiles on disk, so a client reading one back
 * finds what it wrote. The show's encoders take their figures from the
 * mobile canvas, not from these. */
struct WhatnotProfiles {
	using Parameters = QMap<QPair<QString, QString>, QString>;
	QString current;
	QMap<QString, Parameters> profiles;
};

class WhatnotLink : public QObject {
	Q_OBJECT

public:
	enum class Problem { None, PasswordRequired, PortInUse, Failed };

	/* Show Tools offers no field to change it. */
	static constexpr quint16 kPort = 4455;
	/* What Show Tools accepts, and what obs-websocket asks of a password. */
	static constexpr int kMinPasswordLength = 6;

	static WhatnotLink *instance();

	explicit WhatnotLink(QObject *parent = nullptr);
	~WhatnotLink() override;

	bool enabled() const { return wantEnabled; }
	void setEnabled(bool on);
	bool passwordSet() const { return !password.isEmpty(); }
	/* False when the password is too short or could not be kept. */
	bool setPassword(const QString &value);

	bool listening() const;
	Problem problem() const { return currentProblem; }
	int clients() const { return identifiedClients; }
	/* A complete WHIP server and token arrived since the link came up. */
	bool showReady() const { return serviceReceived; }
	WhatnotOutput outputState() const { return state; }
	bool live() const { return state == WhatnotOutput::Started || state == WhatnotOutput::Stopping; }
	/* How long the show has been live, zero when it is not. */
	qint64 liveMs() const;
	/* The last thing the streamer needs telling, empty when nothing. */
	QString notice() const { return lastNotice; }
	WhatnotShow *show() const { return showOutput; }

	/* The settings card's stop: the video ends here, and the show stays
	 * open on Whatnot until Show Tools ends it. */
	void stopFromHere();

	/* What sessions use. */
	const QString &secret() const { return password; }
	const WhatnotService &service() const { return currentService; }
	void setService(const WhatnotService &next);
	const WhatnotPicture &picture() const { return requestedPicture; }
	void setPicture(const WhatnotPicture &next) { requestedPicture = next; }
	WhatnotProfiles &profiles() { return profileStore; }
	void persist();
	/* obs-websocket's StartStream and StopStream. Each answers at once;
	 * outputChanged carries the outcome. */
	void startShow();
	void endShow();
	/* Something the streamer has to do, shown on the settings card. */
	void tell(const QString &text);
	double cpuUsage();
	void clientIdentified();
	void clientLeft();

	void handleFrontendEvent(enum obs_frontend_event event);
	/* The mobile canvas is about to go, so the show's encoders let go of
	 * its mix first. */
	void mobileCanvasClosing();

signals:
	void statusChanged();
	void outputChanged(WhatnotOutput state);

private:
	void apply();
	void stopListening();
	void acceptClients();
	void setOutput(WhatnotOutput next);
	void onShowStarted();
	void onShowStopped(bool failed, const QString &detail);
	void load();

	bool wantEnabled = false;
	QString password;
	WhatnotProfiles profileStore;

	QTcpServer *server = nullptr;
	Problem currentProblem = Problem::None;
	int identifiedClients = 0;
	bool serviceReceived = false;
	WhatnotService currentService;
	WhatnotPicture requestedPicture;
	WhatnotOutput state = WhatnotOutput::Stopped;
	QElapsedTimer liveClock;
	bool stoppedHere = false;
	QString lastNotice;
	WhatnotShow *showOutput = nullptr;
	os_cpu_usage_info_t *cpuInfo = nullptr;
};

/* Whether a show is encoding from the mobile canvas, or about to. */
bool dsrWhatnotUsesMobileCanvas();
/* Stop any show before the mobile canvas is torn down. */
void dsrWhatnotReleaseMobileCanvas();
