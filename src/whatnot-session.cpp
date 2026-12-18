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

#include "whatnot-session.hpp"

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>

#include <obs-module.h>
#include <plugin-support.h>

#include "whatnot-requests.hpp"
#include "whatnot-socket.hpp"

namespace {

/* WebSocketOpCode. */
enum : int {
	kOpHello = 0,
	kOpIdentify = 1,
	kOpIdentified = 2,
	kOpReidentify = 3,
	kOpEvent = 5,
	kOpRequest = 6,
	kOpRequestResponse = 7,
	kOpRequestBatch = 8,
	kOpRequestBatchResponse = 9,
};

/* WebSocketCloseCode. */
enum : quint16 {
	kCloseDecodeError = 4002,
	kCloseMissingField = 4003,
	kCloseInvalidFieldType = 4004,
	kCloseUnknownOp = 4006,
	kCloseNotIdentified = 4007,
	kCloseAlreadyIdentified = 4008,
	kCloseAuthFailed = 4009,
	kCloseUnsupportedRpc = 4010,
};

/* EventSubscription: Outputs, which StreamStateChanged belongs to, and
 * All, every category that is not high volume. */
const quint64 kSubscriptionOutputs = 1 << 6;
const quint64 kSubscriptionAll = (1 << 12) - 1;

/* RequestBatchExecutionType values run here, both serially. */
const int kBatchSerialRealtime = 0;
const int kBatchSerialFrame = 1;

QString randomToken()
{
	quint32 words[4];
	QRandomGenerator::system()->fillRange(words);
	return QString::fromLatin1(QByteArray(reinterpret_cast<const char *>(words), sizeof(words)).toBase64());
}

QByteArray sha256Base64(const QByteArray &input)
{
	return QCryptographicHash::hash(input, QCryptographicHash::Sha256).toBase64();
}

quint64 subscriptionsOf(const QJsonObject &d)
{
	const QJsonValue value = d.value(QStringLiteral("eventSubscriptions"));
	return value.isDouble() ? quint64(value.toDouble()) : kSubscriptionAll;
}

} // namespace

WhatnotSession::WhatnotSession(DsrWebSocket *socket, WhatnotLink *link)
	: QObject(link),
	  socket(socket),
	  link(link),
	  challenge(randomToken()),
	  salt(randomToken())
{
	socket->setParent(this);
	connect(socket, &DsrWebSocket::opened, this, &WhatnotSession::sendHello);
	connect(socket, &DsrWebSocket::textReceived, this, &WhatnotSession::onText);
	connect(socket, &DsrWebSocket::binaryReceived, this,
		[this]() { this->socket->closeWith(kCloseDecodeError, "Only the JSON subprotocol is spoken here."); });
	connect(socket, &DsrWebSocket::closed, this, &WhatnotSession::onClosed);
	connect(link, &WhatnotLink::outputChanged, this, &WhatnotSession::onOutputChanged);
}

void WhatnotSession::closeNow()
{
	socket->closeWith(1001, "DualStream closed the connection.");
}

void WhatnotSession::sendHello()
{
	counters = WhatnotSessionCounters();
	send(kOpHello, {
			       {QStringLiteral("obsStudioVersion"), QString::fromUtf8(obs_get_version_string())},
			       {QStringLiteral("obsWebSocketVersion"), QString::fromUtf8(kWhatnotProtocolVersion)},
			       {QStringLiteral("rpcVersion"), 1},
			       {QStringLiteral("authentication"),
				QJsonObject{{QStringLiteral("challenge"), challenge}, {QStringLiteral("salt"), salt}}},
		       });
}

void WhatnotSession::onText(const QByteArray &utf8)
{
	counters.incoming++;
	QJsonParseError error;
	const QJsonDocument document = QJsonDocument::fromJson(utf8, &error);
	if (error.error != QJsonParseError::NoError || !document.isObject()) {
		socket->closeWith(kCloseDecodeError, "The message is not valid JSON.");
		return;
	}
	const QJsonObject message = document.object();
	const QJsonValue op = message.value(QStringLiteral("op"));
	if (op.isUndefined()) {
		socket->closeWith(kCloseMissingField, "The message is missing `op`.");
		return;
	}
	if (!op.isDouble()) {
		socket->closeWith(kCloseInvalidFieldType, "`op` must be a number.");
		return;
	}
	const QJsonValue d = message.value(QStringLiteral("d"));
	if (!d.isObject()) {
		socket->closeWith(kCloseMissingField, "The message is missing its `d` object.");
		return;
	}

	const int opcode = op.toInt(-1);
	if (!identified) {
		if (opcode == kOpIdentify)
			identify(d.toObject());
		else
			socket->closeWith(kCloseNotIdentified, "Identify before sending any other message.");
		return;
	}

	switch (opcode) {
	case kOpIdentify:
		socket->closeWith(kCloseAlreadyIdentified, "This session is already identified.");
		break;
	case kOpReidentify:
		subscriptions = subscriptionsOf(d.toObject());
		send(kOpIdentified, {{QStringLiteral("negotiatedRpcVersion"), 1}});
		break;
	case kOpRequest:
		send(kOpRequestResponse, request(d.toObject()));
		break;
	case kOpRequestBatch:
		send(kOpRequestBatchResponse, batch(d.toObject()));
		break;
	default:
		socket->closeWith(kCloseUnknownOp, "Unknown op code.");
		break;
	}
}

void WhatnotSession::identify(const QJsonObject &d)
{
	const QJsonValue rpc = d.value(QStringLiteral("rpcVersion"));
	if (rpc.isUndefined()) {
		socket->closeWith(kCloseMissingField, "Identify is missing `rpcVersion`.");
		return;
	}
	if (!rpc.isDouble()) {
		socket->closeWith(kCloseInvalidFieldType, "`rpcVersion` must be a number.");
		return;
	}
	if (rpc.toInt() != 1) {
		socket->closeWith(kCloseUnsupportedRpc, "Only RPC version 1 is supported.");
		return;
	}

	/* obs-websocket's scheme: the secret is the password hashed with the
	 * salt, and the answer is the secret hashed with the challenge. */
	const QByteArray secret = sha256Base64(link->secret().toUtf8() + salt.toUtf8());
	const QByteArray expected = sha256Base64(secret + challenge.toUtf8());
	const QByteArray answer = d.value(QStringLiteral("authentication")).toString().toUtf8();
	if (answer.isEmpty() || answer != expected) {
		obs_log(LOG_INFO, "whatnot link: a client failed authentication");
		socket->closeWith(kCloseAuthFailed, "Authentication failed.");
		return;
	}

	identified = true;
	subscriptions = subscriptionsOf(d);
	link->clientIdentified();
	obs_log(LOG_INFO, "whatnot link: Show Tools connected");
	send(kOpIdentified, {{QStringLiteral("negotiatedRpcVersion"), 1}});
}

QJsonObject WhatnotSession::request(const QJsonObject &d)
{
	const QString type = d.value(QStringLiteral("requestType")).toString();
	const QJsonValue id = d.value(QStringLiteral("requestId"));
	if (!type.isEmpty() && !whatnotAnswers(type) && !unknownLogged.contains(type)) {
		unknownLogged.insert(type);
		obs_log(LOG_INFO, "whatnot link: Show Tools sent %s, which is not answered here",
			type.toUtf8().constData());
	}
	const WhatnotOutcome outcome =
		whatnotHandle(*link, type, d.value(QStringLiteral("requestData")).toObject(), counters);
	return outcome.toResponse(type, id.isString() ? id : QJsonValue(QString()));
}

QJsonObject WhatnotSession::batch(const QJsonObject &d)
{
	const bool haltOnFailure = d.value(QStringLiteral("haltOnFailure")).toBool(false);
	const int execution = d.value(QStringLiteral("executionType")).toInt(kBatchSerialRealtime);
	const bool serial = execution == kBatchSerialRealtime || execution == kBatchSerialFrame;

	QJsonArray results;
	for (const QJsonValue &entry : d.value(QStringLiteral("requests")).toArray()) {
		const QJsonObject item = entry.toObject();
		const QString type = item.value(QStringLiteral("requestType")).toString();
		const WhatnotOutcome outcome =
			serial ? whatnotHandle(*link, type, item.value(QStringLiteral("requestData")).toObject(),
					       counters)
			       : WhatnotOutcome::fail(WhatnotStatus::UnsupportedBatchExecution,
						      QStringLiteral("DualStream runs request batches serially."));
		results.append(outcome.toResponse(type, item.value(QStringLiteral("requestId"))));
		if (!outcome.succeeded() && haltOnFailure)
			break;
	}
	return {{QStringLiteral("requestId"), d.value(QStringLiteral("requestId")).toString()},
		{QStringLiteral("results"), results}};
}

void WhatnotSession::onOutputChanged(WhatnotOutput state)
{
	if (!identified || !(subscriptions & kSubscriptionOutputs))
		return;
	const bool active = state == WhatnotOutput::Started || state == WhatnotOutput::Stopping;
	send(kOpEvent, {
			       {QStringLiteral("eventType"), QStringLiteral("StreamStateChanged")},
			       {QStringLiteral("eventIntent"), qint64(kSubscriptionOutputs)},
			       {QStringLiteral("eventData"),
				QJsonObject{{QStringLiteral("outputActive"), active},
					    {QStringLiteral("outputState"), QString::fromUtf8(whatnotStateName(state))}}},
		       });
}

void WhatnotSession::send(int op, const QJsonObject &d)
{
	counters.outgoing++;
	socket->sendText(QJsonDocument(QJsonObject{{QStringLiteral("op"), op}, {QStringLiteral("d"), d}})
				 .toJson(QJsonDocument::Compact));
}

void WhatnotSession::onClosed()
{
	if (identified) {
		identified = false;
		link->clientLeft();
		obs_log(LOG_INFO, "whatnot link: Show Tools disconnected");
	}
	deleteLater();
}
