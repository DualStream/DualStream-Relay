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

/* Keeping a relay destination in line with each Aitum output that is sent
 * through the relay: created when the switch goes on, rewritten when the
 * output's server, key or canvas changes, turned on and off by its start and
 * stop buttons, and deleted when the switch goes off.
 *
 * Nothing is deleted before the plugin the output belongs to has sent its
 * list, so a session without that plugin loaded never touches a row. */

#include "aitum-bridge.hpp"

#include <QCryptographicHash>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QSaveFile>
#include <QStringList>
#include <QUrl>

#include <utility>

#include <obs-module.h>
#include <plugin-support.h>
#include <util/platform.h>

#include "relay-auth.hpp"
#include "relay-destinations.hpp"
#include "vertical-canvas.hpp"

namespace {

/* Output ids to destination ids, per account. Stream keys are never kept
 * here: the relay holds them, encrypted, once the row is written. */
QString linksPath()
{
	char *path = obs_module_config_path("aitum.json");
	if (!path)
		return QString();
	QString result = QString::fromUtf8(path);
	bfree(path);
	return result;
}

QJsonObject readLinksFile()
{
	QFile file(linksPath());
	if (!file.open(QIODevice::ReadOnly))
		return QJsonObject();
	return QJsonDocument::fromJson(file.readAll()).object();
}

QByteArray fingerprint(const QString &server, const QString &key, const QString &role, const QString &label)
{
	const QByteArray joined = QStringList{server, key, role, label}.join(QChar('\n')).toUtf8();
	return QCryptographicHash::hash(joined, QCryptographicHash::Sha256);
}

/* The platforms the relay knows by name and holds to their own limits.
 * Anything else goes out as a plain RTMP destination. */
QString presetFor(const QString &server, const QString &role)
{
	const QString host = QUrl(server).host().toLower();
	if (host.contains(QLatin1String("tiktok")))
		return QStringLiteral("tiktok");
	if (host.contains(QLatin1String("facebook")))
		return role == QLatin1String("portrait") ? QStringLiteral("facebook_reels")
							 : QStringLiteral("facebook");
	return QString();
}

QJsonValue presetValue(const QString &server, const QString &role)
{
	const QString preset = presetFor(server, role);
	return preset.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(preset);
}

/* The label is how the row reads in the DualStream dock: the output's own
 * name, held to the API's 120 characters. */
QString labelFor(const QString &key)
{
	return key.section(QChar('\n'), 1).left(120);
}

} // namespace

void AitumBridge::listRead()
{
	settling.clear();
	pendingEnabled.clear();
	reconcileAll();
	recompute();
}

void AitumBridge::reconcileAll()
{
	/* Once the list has come, a row whose output is not on it was left by
	 * one that was renamed, deleted or switched off while this plugin was
	 * not there to hear it. */
	for (const QString &scope : std::as_const(syncedScopes)) {
		const QString prefix = keyFor(scope, QString());
		for (auto it = links.constBegin(); it != links.constEnd(); ++it) {
			if (it.key().startsWith(prefix) && !outputs.contains(it.key()))
				outputs.insert(it.key(), Output());
		}
	}
	const QStringList ids = outputs.keys();
	for (const QString &id : ids)
		reconcile(id);
}

void AitumBridge::reconcile(const QString &id)
{
	if (inFlight.contains(id) || settling.contains(id))
		return;
	if (!auth->signedIn() || !destinations->loaded() || linksAccount != auth->email())
		return;

	const auto found = outputs.constFind(id);
	if (found == outputs.constEnd())
		return;
	const Output output = *found;
	const QString role = canvasRole(output.canvas);
	const QString destId = links.value(id);

	const DsrDestination *dest = nullptr;
	for (const DsrDestination &candidate : destinations->list()) {
		if (!destId.isEmpty() && candidate.id == destId) {
			dest = &candidate;
			break;
		}
	}

	/* Aitum takes its canvas down while OBS switches scene collections and
	 * when it closes. The row stays as it is until the canvas is back. */
	const VerticalCanvas *vertical = VerticalCanvas::instance();
	if (output.relay && role.isEmpty() && !(vertical && vertical->deferring()))
		return;

	if (!output.relay || role.isEmpty() || isTwitchIngest(output.server)) {
		if (dest) {
			removeRow(id, destId);
		} else if (!destId.isEmpty()) {
			/* Deleted from somewhere else already. */
			links.remove(id);
			synced.remove(id);
			saveLinks();
		}
		return;
	}

	if (!ready || failures.contains(id))
		return;

	if (!dest) {
		createRow(id, output, role);
		return;
	}
	if (synced.value(id) != fingerprint(output.server, output.key, role, labelFor(id))) {
		updateRow(id, destId, output, role);
		return;
	}
	if (output.intentKnown && dest->enabled != output.wantEnabled)
		setRowEnabled(id, destId, output.wantEnabled);
}

void AitumBridge::createRow(const QString &id, const Output &output, const QString &role)
{
	QJsonObject body;
	body.insert(QStringLiteral("type"), QStringLiteral("custom"));
	body.insert(QStringLiteral("platform"), QStringLiteral("custom"));
	body.insert(QStringLiteral("custom_platform"), presetValue(output.server, role));
	body.insert(QStringLiteral("rtmp_url"), output.server);
	body.insert(QStringLiteral("rtmp_key"), output.key);
	body.insert(QStringLiteral("canvas"), role);
	body.insert(QStringLiteral("label"), labelFor(id));
	body.insert(QStringLiteral("enabled"), output.intentKnown && output.wantEnabled);
	/* The switch in Aitum shows our terms beside it, so turning it on is
	 * the acknowledgement the add dialog asks for with a checkbox. */
	body.insert(QStringLiteral("terms_ack"), true);

	inFlight.insert(id);
	const QByteArray sent = fingerprint(output.server, output.key, role, labelFor(id));
	const QString account = linksAccount;
	QPointer<AitumBridge> guard(this);
	destinations->create(body, [guard, id, sent, account](bool ok, QString errorKey, QString destId) {
		if (!guard)
			return;
		guard->inFlight.remove(id);
		if (ok && account == guard->linksAccount && !destId.isEmpty()) {
			guard->links.insert(id, destId);
			guard->synced.insert(id, sent);
			guard->saveLinks();
			obs_log(LOG_INFO, "relay destination created for Aitum output '%s'",
				idOf(id).toUtf8().constData());
		}
		guard->finish(id, ok, errorKey);
	});
}

void AitumBridge::updateRow(const QString &id, const QString &destId, const Output &output, const QString &role)
{
	QJsonObject body;
	body.insert(QStringLiteral("custom_platform"), presetValue(output.server, role));
	body.insert(QStringLiteral("rtmp_url"), output.server);
	body.insert(QStringLiteral("rtmp_key"), output.key);
	body.insert(QStringLiteral("canvas"), role);
	body.insert(QStringLiteral("label"), labelFor(id));

	inFlight.insert(id);
	const QByteArray sent = fingerprint(output.server, output.key, role, labelFor(id));
	QPointer<AitumBridge> guard(this);
	destinations->modify(destId, body, [guard, id, sent](bool ok, QString errorKey) {
		if (!guard)
			return;
		guard->inFlight.remove(id);
		if (ok)
			guard->synced.insert(id, sent);
		guard->finish(id, ok, errorKey);
	});
}

void AitumBridge::setRowEnabled(const QString &id, const QString &destId, bool enabled)
{
	QJsonObject body;
	body.insert(QStringLiteral("enabled"), enabled);

	inFlight.insert(id);
	QPointer<AitumBridge> guard(this);
	destinations->modify(destId, body, [guard, id](bool ok, QString errorKey) {
		if (!guard)
			return;
		guard->inFlight.remove(id);
		guard->finish(id, ok, errorKey);
	});
}

void AitumBridge::removeRow(const QString &id, const QString &destId)
{
	inFlight.insert(id);
	QPointer<AitumBridge> guard(this);
	destinations->remove(destId, [guard, id](bool ok, QString errorKey) {
		if (!guard)
			return;
		guard->inFlight.remove(id);
		if (ok) {
			guard->links.remove(id);
			guard->synced.remove(id);
			guard->saveLinks();
			obs_log(LOG_INFO, "relay destination removed for Aitum output '%s'",
				idOf(id).toUtf8().constData());
		}
		guard->finish(id, ok, errorKey);
	});
}

void AitumBridge::finish(const QString &id, bool ok, const QString &errorKey)
{
	if (ok) {
		failures.remove(id);
		settling.insert(id);
	} else {
		const QString why = errorKey.isEmpty()
					    ? QString::fromUtf8(obs_module_text("Aitum.Failed"))
					    : QString::fromUtf8(obs_module_text(errorKey.toUtf8().constData()));
		failures.insert(id, why);
		obs_log(LOG_WARNING, "relay destination for Aitum output '%s' could not be written (%s)",
			idOf(id).toUtf8().constData(), errorKey.toUtf8().constData());
	}
	recompute();
}

void AitumBridge::loadLinks()
{
	const QString account = auth->signedIn() ? auth->email() : QString();
	if (account == linksAccount && !account.isEmpty())
		return;

	/* Another account's rows are not this one's to touch, and neither is
	 * anything learned about them. */
	linksAccount = account;
	links.clear();
	synced.clear();
	failures.clear();
	settling.clear();
	if (account.isEmpty())
		return;

	const QJsonObject mine = readLinksFile().value(account).toObject();
	for (auto it = mine.constBegin(); it != mine.constEnd(); ++it) {
		const QString destId = it.value().toString();
		if (!destId.isEmpty())
			links.insert(it.key(), destId);
	}
}

void AitumBridge::saveLinks()
{
	if (linksAccount.isEmpty())
		return;

	QJsonObject mine;
	for (auto it = links.constBegin(); it != links.constEnd(); ++it)
		mine.insert(it.key(), it.value());

	QJsonObject all = readLinksFile();
	if (mine.isEmpty())
		all.remove(linksAccount);
	else
		all.insert(linksAccount, mine);

	char *dir = obs_module_config_path("");
	if (dir) {
		os_mkdirs(dir);
		bfree(dir);
	}
	QSaveFile file(linksPath());
	if (!file.open(QIODevice::WriteOnly)) {
		obs_log(LOG_WARNING, "Aitum links could not be written");
		return;
	}
	file.write(QJsonDocument(all).toJson(QJsonDocument::Compact));
	if (!file.commit())
		obs_log(LOG_WARNING, "Aitum links could not be written");
}
