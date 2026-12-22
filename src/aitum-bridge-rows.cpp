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

/* State for the rows Aitum's plugins show: their own outputs sent through the
 * relay, and the account's other destinations with what each is doing and an
 * on/off switch. The relay takes one upload per canvas, so those destinations
 * are where OBS's stream and the mobile program end up. */

#include "aitum-bridge.hpp"

#include <QJsonObject>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPointer>
#include <QUrl>

#include <obs-module.h>
#include <plugin-support.h>

#include "relay-auth.hpp"
#include "relay-destinations.hpp"
#include "relay-status.hpp"
#include "ui/dsr-platform-mark.hpp"
#include "ui/dsr-ui-common.hpp"
#include "vertical-canvas.hpp"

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

QPair<QString, QString> AitumBridge::stateOf(const QString &id) const
{
	const Output output = outputs.value(id);
	if (!output.relay)
		return state("off");
	if (canvasRole(output.canvas).isEmpty())
		return state("unsupported", text("Aitum.CanvasUnsupported"));
	if (!auth->signedIn())
		return state("unavailable", text("Aitum.SignIn"));
	if (!ready)
		return state("unavailable", reason);
	/* Covered: the account's own Twitch row streams it, so Stream Suite
	 * hides the output rather than show it twice. */
	if (isTwitchIngest(output.server)) {
		const DsrDestination *account = twitchAccount();
		return account ? state("covered", dsrStripPlatformPrefix(account->label, account->platform))
			       : state("account", text("Aitum.TwitchConnect"));
	}
	if (failures.contains(id))
		return state("error", failures.value(id));

	const QString destId = links.value(id);
	const DsrDestination *dest = nullptr;
	for (const DsrDestination &candidate : destinations->list()) {
		if (candidate.id == destId) {
			dest = &candidate;
			break;
		}
	}
	if (destId.isEmpty() || !dest)
		return state("pending");

	/* What was pressed stands over what the list says until the list has
	 * been read again, so the button does not flick back while it is. */
	const bool on = output.intentKnown ? output.wantEnabled : dest->enabled;
	if (!on)
		return state("stopped");
	const QPair<QString, QString> waiting = waitingFor(*dest);
	if (!waiting.first.isEmpty())
		return waiting;

	for (const DsrDestStatus &leg : status->destinations()) {
		if (leg.destinationId != destId)
			continue;
		if (leg.state == QLatin1String("live"))
			return state("live");
		if (leg.state == QLatin1String("rejected") || leg.state == QLatin1String("ended"))
			return state("error", refusalText(leg.lastError));
		break;
	}
	return state("connecting");
}

bool AitumBridge::Row::operator==(const Row &other) const
{
	return id == other.id && label == other.label && platform == other.platform && canvas == other.canvas &&
	       canvasName == other.canvasName && enabled == other.enabled && mobile == other.mobile &&
	       switchable == other.switchable && state == other.state && detail == other.detail;
}

QVector<AitumBridge::Row> AitumBridge::buildRows(const QString &mobileCanvas) const
{
	QVector<Row> rows;
	if (!auth->signedIn())
		return rows;

	QSet<QString> fromOutputs;
	for (const QString &destId : links)
		fromOutputs.insert(destId);

	for (const DsrDestination &dest : destinations->list()) {
		if (fromOutputs.contains(dest.id))
			continue;
		Row row;
		row.id = dest.id;
		row.platform = dest.type == QLatin1String("custom") && !dest.customPlatform.isEmpty()
				       ? dest.customPlatform
				       : dest.platform;
		/* The icon already names the platform, so the label is the account,
		 * as in the DualStream dock. */
		row.label = dsrStripPlatformPrefix(dest.label, dest.platform);
		if (row.label.isEmpty())
			row.label = dsrPlatformName(row.platform);
		if (row.label.isEmpty())
			row.label = text("Aitum.CustomRtmp");
		row.canvas = dest.canvas;
		row.mobile = dest.fromMobileIngest();
		/* Aitum names its main canvas itself; only the mobile one has to
		 * be named for it. */
		row.canvasName = dest.canvas == QLatin1String("landscape") ? QString() : mobileCanvas;
		row.enabled = pendingEnabled.value(dest.id, dest.enabled);
		/* The server takes a switch, an edit or a removal from an account
		 * without a plan; only adding one needs it. */
		row.switchable = ready || purchase;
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
	const QPair<QString, QString> waiting = waitingFor(dest);
	if (!waiting.first.isEmpty())
		return waiting;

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

/* Built from the snapshot and handed over; the caller releases it. */
void AitumBridge::onDestinations(void *, calldata_t *cd)
{
	QVector<Row> rows;
	{
		const QMutexLocker lock(&bridgeMutex);
		if (liveBridge) {
			const QMutexLocker inner(&liveBridge->snapshotMutex);
			rows = liveBridge->snapshot.rows;
		}
	}

	obs_data_array_t *list = obs_data_array_create();
	for (const Row &row : rows) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "id", row.id.toUtf8().constData());
		obs_data_set_string(item, "label", row.label.toUtf8().constData());
		obs_data_set_string(item, "platform", row.platform.toUtf8().constData());
		obs_data_set_string(item, "canvas", row.canvas.toUtf8().constData());
		obs_data_set_string(item, "canvas_name", row.canvasName.toUtf8().constData());
		obs_data_set_bool(item, "enabled", row.enabled);
		obs_data_set_bool(item, "switchable", row.switchable);
		obs_data_set_string(item, "state", row.state.toUtf8().constData());
		obs_data_set_string(item, "detail", row.detail.toUtf8().constData());
		obs_data_array_push_back(list, item);
		obs_data_release(item);
	}
	calldata_set_ptr(cd, "destinations", list);
}

void AitumBridge::onSetDestination(void *, calldata_t *cd)
{
	const QString id = QString::fromUtf8(calldata_string(cd, "id"));
	const bool enabled = calldata_bool(cd, "enabled");
	bool accepted = false;
	{
		const QMutexLocker lock(&bridgeMutex);
		AitumBridge *self = liveBridge;
		if (self && !id.isEmpty()) {
			{
				const QMutexLocker inner(&self->snapshotMutex);
				for (const Row &row : self->snapshot.rows) {
					if (row.id == id) {
						accepted = row.switchable;
						break;
					}
				}
			}
			if (accepted)
				QMetaObject::invokeMethod(
					self, [self, id, enabled]() { self->takeSetDestination(id, enabled); },
					Qt::QueuedConnection);
		}
	}
	calldata_set_bool(cd, "success", accepted);
}

QPair<QString, QString> AitumBridge::waitingFor(const DsrDestination &dest) const
{
	if (routed && obs_frontend_streaming_active())
		return {};
	const VerticalCanvas *vertical = VerticalCanvas::instance();
	const bool mobile = dest.fromMobileIngest();
	if (vertical && vertical->solo() != VerticalCanvas::Solo::Off)
		return mobile ? QPair<QString, QString>() : state("waiting", text("Aitum.WaitingMain"));
	/* Vertical's Stream button starts the mobile ones by themselves, so
	 * where OBS's own stream goes does not hold them up. */
	if (routed || (mobile && obs_get_module("vertical-canvas")))
		return state("waiting", text("Aitum.Waiting"));
	return state("waiting", text("Aitum.NotRouted"));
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
		obs_log(LOG_WARNING, "destination could not be switched from Aitum (%s)",
			errorKey.toUtf8().constData());
		guard->recompute();
	});
}

QString AitumBridge::ingestPlatform(const QString &server)
{
	QString host = QUrl(server.trimmed()).host().toLower();
	if (host.endsWith(QChar('.')))
		host.chop(1);
	const auto within = [&host](const char *domain) {
		const QString name = QString::fromLatin1(domain);
		return host == name || host.endsWith(QChar('.') + name);
	};
	/* Twitch's hosts are the ones the website refuses as a Twitch ingest
	 * (lib/relay/twitch-ingest.ts). Kick's ingest sits on the same video
	 * network under its own name. */
	if (within("twitch.tv") || host.endsWith(QLatin1String(".contribute.live-video.net")) ||
	    host == QLatin1String("ingest.global-contribute.live-video.net"))
		return QStringLiteral("twitch");
	if (host == QLatin1String("fa723fc1b171.global-contribute.live-video.net"))
		return QStringLiteral("kick");
	if (within("youtube.com"))
		return QStringLiteral("youtube");
	if (within("facebook.com"))
		return QStringLiteral("facebook");
	if (within("pscp.tv"))
		return QStringLiteral("x");
	return QString();
}

bool AitumBridge::isTwitchIngest(const QString &server)
{
	return ingestPlatform(server) == QLatin1String("twitch");
}

const DsrDestination *AitumBridge::twitchAccount() const
{
	for (const DsrDestination &dest : destinations->list()) {
		if (dest.type == QLatin1String("oauth") && dest.platform == QLatin1String("twitch"))
			return &dest;
	}
	return nullptr;
}
