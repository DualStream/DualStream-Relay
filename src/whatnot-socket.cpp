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

#include "whatnot-socket.hpp"

#include <QCryptographicHash>
#include <QHash>
#include <QTcpSocket>
#include <QtEndian>

#include <obs-module.h>
#include <plugin-support.h>

namespace {

/* The GUID RFC 6455 appends to the client's key before hashing it. */
const char kAcceptGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

/* An upgrade request is a handful of headers; anything this long is not
 * one, and is not buffered while it grows. */
const qsizetype kMaxHandshakeBytes = 16 * 1024;

/* obs-websocket messages are small JSON objects. A cap keeps a client that
 * sends something else from growing the buffer without end. */
const quint64 kMaxMessageBytes = 4 * 1024 * 1024;

enum : quint8 {
	kOpContinuation = 0x0,
	kOpText = 0x1,
	kOpBinary = 0x2,
	kOpClose = 0x8,
	kOpPing = 0x9,
	kOpPong = 0xA,
};

/* Close codes RFC 6455 defines for the framing itself. */
const quint16 kCloseProtocolError = 1002;
const quint16 kCloseTooBig = 1009;

QList<QByteArray> headerTokens(const QByteArray &value)
{
	QList<QByteArray> tokens;
	for (const QByteArray &part : value.split(','))
		tokens.append(part.trimmed().toLower());
	return tokens;
}

} // namespace

DsrWebSocket::DsrWebSocket(QTcpSocket *socket, const QStringList &allowedOrigins, const QString &subprotocol,
			   QObject *parent)
	: QObject(parent),
	  socket(socket),
	  origins(allowedOrigins),
	  subprotocol(subprotocol)
{
	socket->setParent(this);
	connect(socket, &QTcpSocket::readyRead, this, &DsrWebSocket::onReadyRead);
	connect(socket, &QTcpSocket::disconnected, this, &DsrWebSocket::finish);
}

void DsrWebSocket::onReadyRead()
{
	const QByteArray incoming = socket->readAll();
	if (phase == Phase::Refused || phase == Phase::Closed)
		return;
	buffer.append(incoming);
	if (phase == Phase::Handshake && !takeHandshake())
		return;
	if (phase == Phase::Open || phase == Phase::Closing)
		takeFrames();
}

/* True once the upgrade is done. False while the request is still arriving
 * and after a refusal, which ends the connection. */
bool DsrWebSocket::takeHandshake()
{
	const qsizetype end = buffer.indexOf("\r\n\r\n");
	if (end < 0) {
		if (buffer.size() > kMaxHandshakeBytes)
			refuse("431 Request Header Fields Too Large", "The request headers are too large.");
		return false;
	}

	const QList<QByteArray> lines = buffer.left(end).split('\n');
	buffer.remove(0, end + 4);

	const QList<QByteArray> requestLine = lines.value(0).trimmed().split(' ');
	QHash<QByteArray, QByteArray> headers;
	for (qsizetype i = 1; i < lines.size(); i++) {
		const QByteArray line = lines[i].trimmed();
		const qsizetype colon = line.indexOf(':');
		if (colon <= 0)
			continue;
		const QByteArray name = line.left(colon).trimmed().toLower();
		const QByteArray value = line.mid(colon + 1).trimmed();
		/* Repeated headers are one comma separated list, as HTTP has
		 * them. */
		headers[name] = headers.contains(name) ? headers[name] + ", " + value : value;
	}

	if (requestLine.value(0) != "GET" || !headerTokens(headers.value("upgrade")).contains("websocket") ||
	    !headerTokens(headers.value("connection")).contains("upgrade") ||
	    headers.value("sec-websocket-version") != "13" || headers.value("sec-websocket-key").isEmpty()) {
		refuse("400 Bad Request", "This port speaks WebSocket only.");
		return false;
	}

	const QString origin = QString::fromUtf8(headers.value("origin"));
	if (!origins.contains(origin, Qt::CaseInsensitive)) {
		obs_log(LOG_INFO, "whatnot link refused a connection from origin '%s'", origin.toUtf8().constData());
		refuse("403 Forbidden", "This origin may not connect.");
		return false;
	}

	const QList<QByteArray> offered = headerTokens(headers.value("sec-websocket-protocol"));
	const QByteArray wanted = subprotocol.toUtf8().toLower();
	const bool offersAny = !headers.value("sec-websocket-protocol").isEmpty();
	if (offersAny && !offered.contains(wanted)) {
		refuse("400 Bad Request", "Only the JSON subprotocol is supported.");
		return false;
	}

	const QByteArray accept =
		QCryptographicHash::hash(headers.value("sec-websocket-key") + kAcceptGuid, QCryptographicHash::Sha1)
			.toBase64();
	QByteArray response = "HTTP/1.1 101 Switching Protocols\r\n"
			      "Upgrade: websocket\r\n"
			      "Connection: Upgrade\r\n"
			      "Sec-WebSocket-Accept: " +
			      accept + "\r\n";
	if (offersAny)
		response += "Sec-WebSocket-Protocol: " + subprotocol.toUtf8() + "\r\n";
	response += "\r\n";
	socket->write(response);

	phase = Phase::Open;
	emit opened();
	return true;
}

void DsrWebSocket::refuse(const char *status, const char *reason)
{
	const QByteArray body(reason);
	socket->write(QByteArray("HTTP/1.1 ") + status +
		      "\r\nContent-Type: text/plain\r\nConnection: close\r\nContent-Length: " +
		      QByteArray::number(body.size()) + "\r\n\r\n" + body);
	phase = Phase::Refused;
	buffer.clear();
	socket->disconnectFromHost();
}

void DsrWebSocket::takeFrames()
{
	while (phase == Phase::Open || phase == Phase::Closing) {
		qsizetype consumed = 0;
		if (!takeFrame(&consumed))
			return;
		buffer.remove(0, consumed);
	}
}

/* One complete frame off the front of the buffer. False when the buffer does
 * not hold one yet, or when the frame broke the protocol and the connection
 * is closing. */
bool DsrWebSocket::takeFrame(qsizetype *consumed)
{
	if (buffer.size() < 2)
		return false;
	const auto *bytes = reinterpret_cast<const uchar *>(buffer.constData());
	const bool fin = bytes[0] & 0x80;
	const quint8 opcode = bytes[0] & 0x0F;
	const bool masked = bytes[1] & 0x80;
	quint64 length = bytes[1] & 0x7F;
	qsizetype header = 2;

	/* Reserved bits mean an extension this side never agreed to, and a
	 * client must mask every frame it sends. */
	if ((bytes[0] & 0x70) || !masked) {
		closeWith(kCloseProtocolError, "Invalid frame.");
		return false;
	}
	if (length == 126) {
		if (buffer.size() < 4)
			return false;
		length = qFromBigEndian<quint16>(bytes + 2);
		header = 4;
	} else if (length == 127) {
		if (buffer.size() < 10)
			return false;
		length = qFromBigEndian<quint64>(bytes + 2);
		header = 10;
	}
	if (length > kMaxMessageBytes) {
		closeWith(kCloseTooBig, "Message too large.");
		return false;
	}
	const qsizetype total = header + 4 + qsizetype(length);
	if (buffer.size() < total)
		return false;

	const uchar *mask = bytes + header;
	QByteArray payload(buffer.constData() + header + 4, qsizetype(length));
	for (qsizetype i = 0; i < payload.size(); i++)
		payload[i] = char(uchar(payload[i]) ^ mask[i % 4]);

	*consumed = total;
	deliver(opcode, payload, fin);
	return phase == Phase::Open || phase == Phase::Closing;
}

void DsrWebSocket::deliver(quint8 opcode, const QByteArray &payload, bool fin)
{
	if (opcode >= kOpClose) {
		/* Control frames are never fragmented and stay short. */
		if (!fin || payload.size() > 125) {
			closeWith(kCloseProtocolError, "Invalid control frame.");
			return;
		}
		if (opcode == kOpClose) {
			/* Echo the client's code back, as RFC 6455 asks, and
			 * end the connection. */
			if (phase == Phase::Open)
				sendFrame(kOpClose, payload.left(2));
			phase = Phase::Closing;
			socket->disconnectFromHost();
		} else if (opcode == kOpPing) {
			sendFrame(kOpPong, payload);
		} else if (opcode != kOpPong) {
			closeWith(kCloseProtocolError, "Unknown opcode.");
		}
		return;
	}

	if (phase != Phase::Open)
		return;

	if (opcode == kOpContinuation) {
		if (partialOpcode == 0) {
			closeWith(kCloseProtocolError, "Continuation without a message.");
			return;
		}
		partial.append(payload);
	} else if (opcode == kOpText || opcode == kOpBinary) {
		if (partialOpcode != 0) {
			closeWith(kCloseProtocolError, "A new message began inside another.");
			return;
		}
		partialOpcode = opcode;
		partial = payload;
	} else {
		closeWith(kCloseProtocolError, "Unknown opcode.");
		return;
	}

	if (quint64(partial.size()) > kMaxMessageBytes) {
		closeWith(kCloseTooBig, "Message too large.");
		return;
	}
	if (!fin)
		return;

	const quint8 kind = partialOpcode;
	const QByteArray message = partial;
	partialOpcode = 0;
	partial.clear();
	if (kind == kOpText)
		emit textReceived(message);
	else
		emit binaryReceived();
}

void DsrWebSocket::sendText(const QByteArray &utf8)
{
	if (phase == Phase::Open)
		sendFrame(kOpText, utf8);
}

void DsrWebSocket::closeWith(quint16 code, const QByteArray &reason)
{
	/* Not upgraded yet, so there is no frame to send; the connection just
	 * ends. */
	if (phase == Phase::Handshake) {
		phase = Phase::Refused;
		socket->disconnectFromHost();
		return;
	}
	if (phase != Phase::Open)
		return;
	QByteArray payload(2, '\0');
	qToBigEndian<quint16>(code, payload.data());
	payload.append(reason.left(123));
	sendFrame(kOpClose, payload);
	phase = Phase::Closing;
	socket->disconnectFromHost();
}

/* Server frames go out unmasked, in one piece. */
void DsrWebSocket::sendFrame(quint8 opcode, const QByteArray &payload)
{
	QByteArray frame;
	frame.append(char(0x80 | opcode));
	const quint64 length = quint64(payload.size());
	if (length < 126) {
		frame.append(char(length));
	} else if (length <= 0xFFFF) {
		frame.append(char(126));
		char extended[2];
		qToBigEndian<quint16>(quint16(length), extended);
		frame.append(extended, 2);
	} else {
		frame.append(char(127));
		char extended[8];
		qToBigEndian<quint64>(length, extended);
		frame.append(extended, 8);
	}
	frame.append(payload);
	socket->write(frame);
}

void DsrWebSocket::finish()
{
	if (phase == Phase::Closed)
		return;
	phase = Phase::Closed;
	emit closed();
}
