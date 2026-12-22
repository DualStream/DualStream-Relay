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
#include "relay-update.hpp"

#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QVersionNumber>

#include <obs-module.h>
#include <plugin-support.h>

#include "relay-auth.hpp"

namespace {

const char *const kLatestRelease = "https://api.github.com/repos/DualStream/DualStream-Relay/releases/latest";

} // namespace

UpdateCheck::UpdateCheck(RelayAuth *auth, QObject *parent) : QObject(parent), auth(auth) {}

QString UpdateCheck::page()
{
	return QStringLiteral("https://github.com/DualStream/DualStream-Relay/releases/latest");
}

void UpdateCheck::ask()
{
	const QPointer<UpdateCheck> guard(this);
	auth->sendUnauthenticated("GET", kLatestRelease, QByteArray(), QByteArray(), 0,
				  [guard](const DsrHttpReply &reply) {
					  if (!guard || !reply.transportOk || reply.status != 200)
						  return;
					  const QString tag = QJsonDocument::fromJson(reply.body)
								      .object()
								      .value(QStringLiteral("tag_name"))
								      .toString();
					  const QVersionNumber latest = QVersionNumber::fromString(tag);
					  if (latest <= QVersionNumber::fromString(QLatin1String(PLUGIN_VERSION)))
						  return;
					  guard->newer = latest.toString();
					  obs_log(LOG_INFO, "version %s is out", tag.toUtf8().constData());
					  emit guard->found();
				  });
}
