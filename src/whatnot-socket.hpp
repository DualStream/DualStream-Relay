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

#include <QByteArray>
#include <QObject>
#include <QStringList>

class QTcpSocket;

/* One WebSocket connection taken from a loopback listener: the HTTP upgrade,
 * then RFC 6455 framing. Only what an obs-websocket client uses is here:
 * text messages both ways, ping, and close. OBS ships no Qt WebSockets
 * module, so the framing lives in the plugin.
 *
 * The upgrade is refused unless the page's Origin is one of the allowed
 * ones, and unless the client either offers the given subprotocol or offers
 * none, which obs-websocket also reads as JSON. */
class DsrWebSocket : public QObject {
	Q_OBJECT

public:
	DsrWebSocket(QTcpSocket *socket, const QStringList &allowedOrigins, const QString &subprotocol,
		     QObject *parent = nullptr);

	void sendText(const QByteArray &utf8);

	/* Send a close frame with an application code and end the
	 * connection. Before the upgrade it only ends the connection. */
	void closeWith(quint16 code, const QByteArray &reason);

signals:
	void opened();
	void textReceived(const QByteArray &utf8);
	void binaryReceived();
	/* Raised once, however the connection ended. */
	void closed();

private:
	enum class Phase { Handshake, Open, Closing, Refused, Closed };

	void onReadyRead();
	bool takeHandshake();
	void refuse(const char *status, const char *reason);
	void takeFrames();
	bool takeFrame(qsizetype *consumed);
	void deliver(quint8 opcode, const QByteArray &payload, bool fin);
	void sendFrame(quint8 opcode, const QByteArray &payload);
	void finish();

	QTcpSocket *socket;
	QStringList origins;
	QString subprotocol;
	Phase phase = Phase::Handshake;
	QByteArray buffer;
	/* A message split across frames, and the opcode its first frame
	 * carried; zero while no message is in progress. */
	QByteArray partial;
	quint8 partialOpcode = 0;
};
