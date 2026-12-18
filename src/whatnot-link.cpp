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

#include "whatnot-link.hpp"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTcpServer>
#include <QTcpSocket>

#include <obs-module.h>
#include <plugin-support.h>

#include "relay-secrets.hpp"
#include "whatnot-session.hpp"
#include "whatnot-socket.hpp"

namespace {

WhatnotLink *singleton = nullptr;

/* The pages Show Tools is served from. */
const QStringList kAllowedOrigins = {QStringLiteral("https://www.whatnot.com"), QStringLiteral("https://whatnot.com")};

/* The profile a client finds before it has made one of its own. */
const char kDefaultProfile[] = "DualStream";

QString storePath()
{
	char *path = obs_module_config_path("whatnot.json");
	if (!path)
		return QString();
	const QString result = QString::fromUtf8(path);
	bfree(path);
	return result;
}

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

} // namespace

WhatnotLink *WhatnotLink::instance()
{
	return singleton;
}

WhatnotLink::WhatnotLink(QObject *parent) : QObject(parent)
{
	singleton = this;
	showOutput = new WhatnotShow(this);
	connect(showOutput, &WhatnotShow::started, this, &WhatnotLink::onShowStarted);
	connect(showOutput, &WhatnotShow::stopped, this, &WhatnotLink::onShowStopped);
	load();
	apply();
}

WhatnotLink::~WhatnotLink()
{
	stopListening();
	showOutput->forceStop();
	if (cpuInfo)
		os_cpu_usage_info_destroy(cpuInfo);
	singleton = nullptr;
}

void WhatnotLink::handleFrontendEvent(enum obs_frontend_event event)
{
	if (event != OBS_FRONTEND_EVENT_EXIT)
		return;
	showOutput->forceStop();
	stopListening();
}

void WhatnotLink::mobileCanvasClosing()
{
	if (!showOutput->running())
		return;
	obs_log(LOG_INFO, "whatnot show stopped: the mobile canvas is closing");
	showOutput->forceStop();
	setOutput(WhatnotOutput::Stopped);
	tell(text("Whatnot.Notice.CanvasGone"));
}

void WhatnotLink::setEnabled(bool on)
{
	if (wantEnabled == on || live())
		return;
	wantEnabled = on;
	persist();
	apply();
}

bool WhatnotLink::setPassword(const QString &value)
{
	if (value.size() < kMinPasswordLength || live())
		return false;
	/* Kept only the way stream keys are, sealed by the operating system.
	 * A machine with no such store keeps no password, and the link stays
	 * off rather than leave one in the clear. */
	if (dsrSecretProtectText(value).isEmpty())
		return false;
	password = value;
	persist();
	apply();
	return true;
}

bool WhatnotLink::listening() const
{
	return server && server->isListening();
}

/* Start or stop the listener to match the settings. A running one is
 * replaced, so a new password applies to the next connection. */
void WhatnotLink::apply()
{
	stopListening();
	currentProblem = Problem::None;
	serviceReceived = false;

	if (!wantEnabled) {
		emit statusChanged();
		return;
	}
	if (password.isEmpty()) {
		currentProblem = Problem::PasswordRequired;
		emit statusChanged();
		return;
	}

	server = new QTcpServer(this);
	connect(server, &QTcpServer::newConnection, this, &WhatnotLink::acceptClients);
	if (!server->listen(QHostAddress::LocalHost, kPort)) {
		/* Windows refuses a loopback bind with an access error, rather than
		 * address in use, when another program holds the port on every
		 * address, as OBS's WebSocket server does. */
		const QAbstractSocket::SocketError cause = server->serverError();
		const bool inUse = cause == QAbstractSocket::AddressInUseError ||
				   cause == QAbstractSocket::SocketAccessError;
		currentProblem = inUse ? Problem::PortInUse : Problem::Failed;
		obs_log(LOG_WARNING, "whatnot link could not listen on port %u: %s", kPort,
			server->errorString().toUtf8().constData());
		delete server;
		server = nullptr;
	} else {
		if (!cpuInfo)
			cpuInfo = os_cpu_usage_info_start();
		obs_log(LOG_INFO, "whatnot link listening on 127.0.0.1:%u", kPort);
	}
	emit statusChanged();
}

void WhatnotLink::stopListening()
{
	if (server) {
		server->close();
		delete server;
		server = nullptr;
	}
	for (WhatnotSession *session : findChildren<WhatnotSession *>(Qt::FindDirectChildrenOnly))
		session->closeNow();
}

void WhatnotLink::acceptClients()
{
	while (server && server->hasPendingConnections()) {
		QTcpSocket *socket = server->nextPendingConnection();
		DsrWebSocket *ws = new DsrWebSocket(socket, kAllowedOrigins, QStringLiteral("obswebsocket.json"));
		new WhatnotSession(ws, this);
	}
}

void WhatnotLink::setService(const WhatnotService &next)
{
	currentService = next;
	if (next.complete() && !serviceReceived) {
		serviceReceived = true;
		emit statusChanged();
	}
}

void WhatnotLink::startShow()
{
	stoppedHere = false;
	setOutput(WhatnotOutput::Starting);
	QString error;
	if (!showOutput->start(currentService.server, currentService.bearerToken, requestedPicture, &error)) {
		setOutput(WhatnotOutput::Stopped);
		tell(text("Whatnot.Notice.StartFailed").arg(error));
	}
}

void WhatnotLink::endShow()
{
	if (state == WhatnotOutput::Stopped || state == WhatnotOutput::Stopping)
		return;
	setOutput(WhatnotOutput::Stopping);
	if (showOutput->running())
		showOutput->stop();
	else
		setOutput(WhatnotOutput::Stopped);
}

void WhatnotLink::stopFromHere()
{
	if (state == WhatnotOutput::Stopped)
		return;
	stoppedHere = true;
	endShow();
}

void WhatnotLink::onShowStarted()
{
	if (state != WhatnotOutput::Starting)
		return;
	lastNotice.clear();
	setOutput(WhatnotOutput::Started);
}

void WhatnotLink::onShowStopped(bool failed, const QString &detail)
{
	const WhatnotOutput was = state;
	setOutput(WhatnotOutput::Stopped);
	const QString reason = detail.isEmpty() ? text("Whatnot.Notice.NoReason") : detail;
	if (stoppedHere)
		tell(text("Whatnot.Notice.StoppedHere"));
	else if (failed && was == WhatnotOutput::Starting)
		tell(text("Whatnot.Notice.StartFailed").arg(reason));
	else if (failed)
		tell(text("Whatnot.Notice.Dropped").arg(reason));
	else
		tell(text("Whatnot.Notice.Ended"));
	stoppedHere = false;
}

void WhatnotLink::setOutput(WhatnotOutput next)
{
	if (state == next)
		return;
	state = next;
	if (next == WhatnotOutput::Started)
		liveClock.start();
	else if (next == WhatnotOutput::Stopped)
		liveClock.invalidate();
	emit outputChanged(next);
	emit statusChanged();
}

qint64 WhatnotLink::liveMs() const
{
	return live() && liveClock.isValid() ? liveClock.elapsed() : 0;
}

void WhatnotLink::tell(const QString &message)
{
	lastNotice = message;
	emit statusChanged();
}

double WhatnotLink::cpuUsage()
{
	return cpuInfo ? os_cpu_usage_info_query(cpuInfo) : 0.0;
}

void WhatnotLink::clientIdentified()
{
	identifiedClients++;
	emit statusChanged();
}

void WhatnotLink::clientLeft()
{
	if (identifiedClients > 0)
		identifiedClients--;
	emit statusChanged();
}

void WhatnotLink::load()
{
	QFile file(storePath());
	QJsonObject root;
	if (file.open(QIODevice::ReadOnly))
		root = QJsonDocument::fromJson(file.readAll()).object();

	wantEnabled = root.value(QStringLiteral("enabled")).toBool();
	password = dsrSecretUnprotectText(root.value(QStringLiteral("password")).toString());

	const QJsonObject stored = root.value(QStringLiteral("profiles")).toObject();
	for (const QJsonValue &entry : stored.value(QStringLiteral("list")).toArray()) {
		const QJsonObject profile = entry.toObject();
		WhatnotProfiles::Parameters parameters;
		for (const QJsonValue &item : profile.value(QStringLiteral("parameters")).toArray()) {
			const QJsonObject parameter = item.toObject();
			parameters.insert({parameter.value(QStringLiteral("category")).toString(),
					   parameter.value(QStringLiteral("name")).toString()},
					  parameter.value(QStringLiteral("value")).toString());
		}
		profileStore.profiles.insert(profile.value(QStringLiteral("name")).toString(), parameters);
	}
	profileStore.current = stored.value(QStringLiteral("current")).toString();
	if (!profileStore.profiles.contains(profileStore.current)) {
		profileStore.profiles.clear();
		profileStore.current = QString::fromUtf8(kDefaultProfile);
		profileStore.profiles.insert(profileStore.current, {});
	}
}

void WhatnotLink::persist()
{
	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}

	QJsonArray list;
	for (auto profile = profileStore.profiles.cbegin(); profile != profileStore.profiles.cend(); ++profile) {
		QJsonArray parameters;
		for (auto parameter = profile->cbegin(); parameter != profile->cend(); ++parameter)
			parameters.append(QJsonObject{{QStringLiteral("category"), parameter.key().first},
						      {QStringLiteral("name"), parameter.key().second},
						      {QStringLiteral("value"), parameter.value()}});
		list.append(QJsonObject{{QStringLiteral("name"), profile.key()},
					{QStringLiteral("parameters"), parameters}});
	}

	QJsonObject root;
	root.insert(QStringLiteral("enabled"), wantEnabled);
	if (!password.isEmpty())
		root.insert(QStringLiteral("password"), dsrSecretProtectText(password));
	root.insert(QStringLiteral("profiles"),
		    QJsonObject{{QStringLiteral("current"), profileStore.current}, {QStringLiteral("list"), list}});

	QSaveFile file(storePath());
	if (!file.open(QIODevice::WriteOnly))
		return;
	file.write(QJsonDocument(root).toJson(QJsonDocument::Compact));
	if (!file.commit())
		obs_log(LOG_WARNING, "whatnot link settings could not be saved");
}

bool dsrWhatnotUsesMobileCanvas()
{
	return singleton && singleton->show()->running();
}

void dsrWhatnotReleaseMobileCanvas()
{
	if (singleton)
		singleton->mobileCanvasClosing();
}
