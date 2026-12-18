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

#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>

#include "whatnot-link.hpp"

class DsrWebSocket;

/* What one client connection keeps across its requests. */
struct WhatnotSessionCounters {
	quint64 incoming = 0;
	quint64 outgoing = 0;
};

/* One obs-websocket v5 client: Hello with an authentication challenge,
 * Identify, then requests, request batches and stream state events until
 * either side closes. JSON only. */
class WhatnotSession : public QObject {
	Q_OBJECT

public:
	WhatnotSession(DsrWebSocket *socket, WhatnotLink *link);

	void closeNow();

private:
	void sendHello();
	void onText(const QByteArray &utf8);
	void identify(const QJsonObject &d);
	QJsonObject request(const QJsonObject &d);
	QJsonObject batch(const QJsonObject &d);
	void onOutputChanged(WhatnotOutput state);
	void send(int op, const QJsonObject &d);
	void onClosed();

	DsrWebSocket *socket;
	WhatnotLink *link;
	QString challenge;
	QString salt;
	bool identified = false;
	quint64 subscriptions = 0;
	WhatnotSessionCounters counters;
	/* Request types already logged as unanswered, so a client polling one
	 * is logged once. */
	QSet<QString> unknownLogged;
};
