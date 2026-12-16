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

/* The rows Stream Suite shows under its built-in stream: every destination
 * on this account that did not come from one of its own outputs, what each
 * is doing, and a switch that turns it on or off. The built-in stream is the
 * one upload the relay takes, so these are where it goes. */

#include "aitum-bridge.hpp"

#include <QJsonObject>
#include <QPointer>

#include <obs-module.h>
#include <plugin-support.h>

#include "relay-auth.hpp"
#include "relay-destinations.hpp"
#include "relay-status.hpp"
#include "ui/dsr-platform-mark.hpp"
#include "ui/dsr-ui-common.hpp"

namespace {

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QPair<QString, QString> state(const char *name, const QString &detail = QString())
{
	return qMakePair(QString::fromLatin1(name), detail);
}

} // namespace

/* Why the relay is not carrying a destination, in the words the DualStream
 * dock uses. */
QString AitumBridge::refusalText(const QString &code)
{
	const QString words = dsrDestRefusalText(code);
	return words.isEmpty() ? text("Aitum.Rejected") : words;
}

bool AitumBridge::Row::operator==(const Row &other) const
{
	return id == other.id && label == other.label && platform == other.platform && canvas == other.canvas &&
	       canvasName == other.canvasName && enabled == other.enabled && state == other.state &&
	       detail == other.detail;
}

QVector<AitumBridge::Row> AitumBridge::buildRows(const QString &mobileCanvas) const
{
	QVector<Row> rows;
	if (!auth->signedIn())
		return rows;

	QSet<QString> fromSuite;
	for (const QString &destId : links)
		fromSuite.insert(destId);

	for (const DsrDestination &dest : destinations->list()) {
		if (fromSuite.contains(dest.id))
			continue;
		Row row;
		row.id = dest.id;
		row.platform = dest.type == QLatin1String("custom") && !dest.customPlatform.isEmpty() ? dest.customPlatform
												       : dest.platform;
		/* The icon already names the platform, so the label is the account,
		 * as in the DualStream dock. */
		row.label = dsrStripPlatformPrefix(dest.label, dest.platform);
		if (row.label.isEmpty())
			row.label = dsrPlatformName(row.platform);
		if (row.label.isEmpty())
			row.label = text("Aitum.CustomRtmp");
		row.canvas = dest.canvas;
		/* Stream Suite names its main canvas itself; only the mobile one
		 * has to be named for it. */
		row.canvasName = dest.canvas == QLatin1String("landscape") ? QString() : mobileCanvas;
		row.enabled = pendingEnabled.value(dest.id, dest.enabled);
		const QPair<QString, QString> current = rowState(dest);
		row.state = current.first;
		row.detail = current.second;
		rows.append(row);
	}
	return rows;
}

QPair<QString, QString> AitumBridge::rowState(const DsrDestination &dest) const
{
	if (!ready)
		return state("unavailable", reason);
	if (!pendingEnabled.value(dest.id, dest.enabled))
		return state("stopped");
	if (!routed)
		return state("waiting", text("Aitum.NotRouted"));
	if (!obs_frontend_streaming_active())
		return state("waiting", text("Aitum.Waiting"));

	for (const DsrDestStatus &leg : status->destinations()) {
		if (leg.destinationId != dest.id)
			continue;
		/* Live with a note is still live: the note is about how, such as a
		 * picture smaller than the one sent. */
		if (leg.state == QLatin1String("live"))
			return state("live", dsrDestErrorText(leg.lastError));
		if (leg.state == QLatin1String("rejected") || leg.state == QLatin1String("ended"))
			return state("error", refusalText(leg.lastError));
		/* Still retrying, with what the streamer has to do on Facebook. */
		if (leg.lastError == QLatin1String("FACEBOOK_LIVE_ENDED"))
			return state("connecting", dsrDestErrorText(leg.lastError));
		break;
	}
	return state("connecting");
}

void AitumBridge::takeSetDestination(const QString &id, bool enabled)
{
	pendingEnabled.insert(id, enabled);
	recompute();

	QJsonObject body;
	body.insert(QStringLiteral("enabled"), enabled);
	QPointer<AitumBridge> guard(this);
	destinations->modify(id, body, [guard, id](bool ok, QString errorKey) {
		/* A write that lands is cleared when the list is read again. */
		if (!guard || ok)
			return;
		guard->pendingEnabled.remove(id);
		obs_log(LOG_WARNING, "destination could not be switched from Stream Suite (%s)",
			errorKey.toUtf8().constData());
		guard->recompute();
	});
}
