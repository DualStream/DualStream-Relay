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

/* One YouTube stream for both canvases (website route
 * /api/relay/destinations/:id/youtube-dual). The route finds or creates the
 * channel's two stream keys, schedules the broadcast and keeps its ids on the
 * destination; the creator turns the vertical stream on in YouTube Studio and
 * confirms it here. The widgets are in youtube-dual-view.cpp. */

#include "youtube-dual.hpp"

#include <QComboBox>
#include <QJsonObject>
#include <QLineEdit>
#include <QPointer>
#include <QUrl>

#include <obs-module.h>
#include <plugin-support.h>

#include "dsr-ui-common.hpp"

namespace {

/* The website's DUAL_MOBILE_STREAM_TITLE. */
const char kMobileKey[] = "DualStream Mobile";

QJsonObject youtubeMeta(const DsrDestination &dest)
{
	return dest.metadata.value(QStringLiteral("youtube")).toObject();
}

QByteArray oneStreamFlag(const QString &destinationId)
{
	return QByteArray("youtube_one_stream_") + destinationId.toUtf8();
}

/* Each reason the route can answer with has its own sentence under
 * YouTubeDual.Error.<reason>. Listed so a reason without one is never looked
 * up, since a missing locale key reads back as the key itself. */
const char *const kKnownReasons[] = {
	"invalid_body", "invalid_title",    "invalid_privacy", "not_found",     "not_youtube", "needs_both",
	"no_account",   "reconnect",        "not_waiting",     "not_prepared",  "conflict",    "quota",
	"rate_limited", "live_not_enabled", "live_blocked",    "no_permission", "too_many",    "youtube_error",
	"running",      "server_error",     "db_error",
};

bool knownReason(const QString &reason)
{
	for (const char *known : kKnownReasons) {
		if (reason == QLatin1String(known))
			return true;
	}
	return false;
}

} // namespace

bool dsrYouTubeDualOn(const DsrDestination &dest)
{
	return youtubeMeta(dest).value(QStringLiteral("dual_stream")).toBool();
}

bool dsrYouTubeDualPrepared(const DsrDestination &dest)
{
	const QJsonObject meta = youtubeMeta(dest);
	const auto has = [&meta](const char *key) {
		return !meta.value(QLatin1String(key)).toString().isEmpty();
	};
	return !dsrYouTubeDualOn(dest) && has("scheduled_broadcast_id") && has("landscape_stream_id") &&
	       has("portrait_stream_id");
}

bool dsrYouTubeOneStreamChosen(const QString &destinationId)
{
	return dsrReadFlag(oneStreamFlag(destinationId).constData());
}

void dsrSetYouTubeOneStreamChosen(const QString &destinationId, bool chosen)
{
	const QByteArray key = oneStreamFlag(destinationId);
	if (dsrReadFlag(key.constData()) != chosen)
		dsrWriteFlag(key.constData(), chosen);
}

QString dsrYouTubeDualMobileKey()
{
	return QString::fromLatin1(kMobileKey);
}

QString dsrYouTubeStudioUrl(const QString &broadcastId)
{
	return QStringLiteral("https://studio.youtube.com/video/%1/livestreaming")
		.arg(QString::fromLatin1(QUrl::toPercentEncoding(broadcastId)));
}

YouTubeDualSection::YouTubeDualSection(RelayAuth *auth, RelayDestinations *destinations,
				       const DsrDestination &destination, QWidget *parent)
	: QWidget(parent),
	  auth(auth),
	  destinations(destinations),
	  destination(destination)
{
	build();
	load(false);
}

bool YouTubeDualSection::hasSetup() const
{
	if (phase == Phase::Loading || phase == Phase::Failed)
		return dsrYouTubeDualOn(destination) || dsrYouTubeDualPrepared(destination);
	return phase == Phase::Prepared || phase == Phase::On || phase == Phase::Ended;
}

void YouTubeDualSection::turnOff(std::function<void(bool ok)> done)
{
	send(QJsonObject{{QStringLiteral("action"), QStringLiteral("off")}}, "YouTubeDual.TurningOff", std::move(done));
}

QString YouTubeDualSection::path() const
{
	return QStringLiteral("/api/relay/destinations/%1/youtube-dual")
		.arg(QString::fromLatin1(QUrl::toPercentEncoding(destination.id)));
}

void YouTubeDualSection::setBusy(const char *busyKey)
{
	busy = true;
	busyText = dsrText(busyKey);
	emit busyChanged(true);
}

void YouTubeDualSection::clearBusy()
{
	busy = false;
	emit busyChanged(false);
}

/* keepError leaves a failed action's sentence in place while the state it
 * failed against is read again. */
void YouTubeDualSection::load(bool keepError)
{
	if (!keepError)
		errorText.clear();
	if (phase == Phase::Failed)
		phase = Phase::Loading;
	setBusy("YouTubeDual.Loading");
	render();

	QPointer<YouTubeDualSection> self(this);
	auth->get(path(), [self](const DsrApiResult &result) {
		if (!self)
			return;
		self->clearBusy();
		if (result.ok() && result.body.value(QStringLiteral("success")).toBool(true)) {
			if (!self->apply(result)) {
				self->phase = Phase::Failed;
				self->errorText = dsrText("YouTubeDual.Error.UnknownState");
			}
		} else {
			obs_log(LOG_WARNING, "youtube dual state could not be read: %s (HTTP %d)",
				reasonOf(result).toUtf8().constData(), result.status);
			self->phase = Phase::Failed;
			self->errorText = failureText(result);
		}
		self->render();
	});
}

void YouTubeDualSection::prepare()
{
	const QString title = titleEdit->text().trimmed();
	/* The route's own rule, checked here first so the answer is
	 * immediate. A broadcast YouTube already holds for this setup makes
	 * the title optional, because creating again uses it. */
	const bool badChars = title.contains(QLatin1Char('<')) || title.contains(QLatin1Char('>'));
	if ((title.isEmpty() && !broadcastHeld) || badChars || title.size() > kTitleMax) {
		errorText = dsrText("YouTubeDual.Error.invalid_title");
		render();
		return;
	}

	QJsonObject body{{QStringLiteral("action"), QStringLiteral("prepare")},
			 {QStringLiteral("privacyStatus"), privacyCombo->currentData().toString()}};
	if (!title.isEmpty())
		body.insert(QStringLiteral("title"), title);
	sentTitle = title;
	withSavedCanvas([this, body]() { send(body, "YouTubeDual.Preparing"); });
}

void YouTubeDualSection::confirm()
{
	withSavedCanvas([this]() {
		send(QJsonObject{{QStringLiteral("action"), QStringLiteral("confirm")}}, "YouTubeDual.Confirming");
	});
}

/* The route reads Sends as saved, so a desktop and mobile choice not saved
 * yet is saved first. Adding Mobile to a destination needs no warning, live
 * or not (DestinationDialog::confirmCanvasChangeWhileLive). */
void YouTubeDualSection::withSavedCanvas(std::function<void()> next)
{
	const QString both = QStringLiteral("both");
	if (destination.canvas == both) {
		next();
		return;
	}

	errorText.clear();
	setBusy("YouTubeDual.SavingCanvas");
	render();
	QPointer<YouTubeDualSection> self(this);
	destinations->modify(destination.id, QJsonObject{{QStringLiteral("canvas"), both}},
			     [self, both, next](bool ok, QString errorKey) {
				     if (!self)
					     return;
				     self->clearBusy();
				     if (!ok) {
					     obs_log(LOG_WARNING, "youtube dual: saving Sends failed: %s",
						     errorKey.toUtf8().constData());
					     self->errorText = dsrText(errorKey.toUtf8().constData());
					     self->render();
					     return;
				     }
				     self->destination.canvas = both;
				     emit self->canvasSaved(both);
				     next();
			     });
}

void YouTubeDualSection::send(const QJsonObject &body, const char *busyKey, std::function<void(bool ok)> done)
{
	errorText.clear();
	setBusy(busyKey);
	render();

	const QString action = body.value(QStringLiteral("action")).toString();
	QPointer<YouTubeDualSection> self(this);
	auth->post(path(), body, [self, action, done](const DsrApiResult &result) {
		if (!self)
			return;
		self->clearBusy();
		if (!result.ok() || !result.body.value(QStringLiteral("success")).toBool(true)) {
			self->fail(result, action);
			if (done)
				done(false);
			return;
		}
		const QString state = result.body.value(QStringLiteral("state")).toString();
		obs_log(LOG_INFO, "youtube dual %s: now %s", action.toUtf8().constData(), state.toUtf8().constData());
		if (!self->apply(result))
			self->errorText = dsrText("YouTubeDual.Error.UnknownState");
		else if (action == QLatin1String("prepare"))
			self->broadcastHeld = false;
		if (action == QLatin1String("prepare") || action == QLatin1String("confirm"))
			emit self->oneStreamUsed();
		/* The route wrote the destination's metadata, and the dock reads
		 * its notes from the cached copy. */
		self->destinations->refresh();
		self->render();
		if (done)
			done(true);
	});
}

bool YouTubeDualSection::apply(const DsrApiResult &result)
{
	const QString state = result.body.value(QStringLiteral("state")).toString();
	if (state == QLatin1String("off"))
		phase = Phase::Off;
	else if (state == QLatin1String("ended"))
		phase = Phase::Ended;
	else if (state == QLatin1String("prepared"))
		phase = Phase::Prepared;
	else if (state == QLatin1String("on"))
		phase = Phase::On;
	else
		return false;

	const QJsonObject broadcast = result.body.value(QStringLiteral("broadcast")).toObject();
	broadcastTitle = broadcast.value(QStringLiteral("title")).toString();
	studioUrl = result.body.value(QStringLiteral("studioUrl")).toString();
	mobileStreamTitle = result.body.value(QStringLiteral("mobileStreamTitle")).toString();
	emit dualChanged(phase == Phase::On);
	return true;
}

void YouTubeDualSection::fail(const DsrApiResult &result, const QString &action)
{
	const QString reason = reasonOf(result);
	obs_log(LOG_WARNING, "youtube dual %s refused: %s (HTTP %d)", action.toUtf8().constData(),
		reason.toUtf8().constData(), result.status);
	errorText = failureText(result);

	/* A create can make the broadcast on YouTube and then fail. That
	 * broadcast is the setup's own and creating again uses it, which is
	 * worth saying rather than leaving the creator to find a stray
	 * broadcast in YouTube Studio. */
	if (action == QLatin1String("prepare")) {
		const QJsonObject made = result.body.value(QStringLiteral("broadcast")).toObject();
		if (!made.isEmpty()) {
			broadcastHeld = true;
			QString title = made.value(QStringLiteral("title")).toString();
			if (title.isEmpty())
				title = sentTitle;
			errorText += QStringLiteral("\n") + dsrText("YouTubeDual.PartialBroadcast").arg(title);
			destinations->refresh();
		}
	}

	/* These say the saved state moved under the action, so the section
	 * reads it again with the sentence kept on screen. */
	if (reason == QLatin1String("not_waiting") || reason == QLatin1String("not_prepared") ||
	    reason == QLatin1String("conflict")) {
		load(true);
		return;
	}
	render();
}

QString YouTubeDualSection::reasonOf(const DsrApiResult &result)
{
	const QString reason = result.body.value(QStringLiteral("reason")).toString();
	return reason.isEmpty() ? result.code() : reason;
}

QString YouTubeDualSection::failureText(const DsrApiResult &result)
{
	if (!result.transportOk)
		return dsrText("Error.Network");
	if (result.sessionDead)
		return dsrText("Error.SessionExpired");

	/* A reason the website names is the answer whatever the status: its
	 * 401 for a YouTube connection that needs renewing is not the end of
	 * the DualStream session. */
	const QString reason = reasonOf(result);
	const QString message = result.body.value(QStringLiteral("message")).toString().trimmed();
	if (knownReason(reason)) {
		const QByteArray key = QByteArray("YouTubeDual.Error.") + reason.toLatin1();
		QString text = dsrText(key.constData());
		if (reason == QLatin1String("youtube_error") && !message.isEmpty())
			text += QStringLiteral(" ") + dsrText("YouTubeDual.YouTubeSaid").arg(message);
		return text;
	}
	/* Any other 401 is one the refresh could not get past, which is the
	 * network; a finished session is caught above. */
	if (result.status == 401)
		return dsrText("Error.Network");
	/* No reason at all on a 404 is the route itself missing, which is the
	 * website not offering this yet rather than anything the creator did. */
	if (reason.isEmpty() && result.status == 404)
		return dsrText("YouTubeDual.Error.Unavailable");
	return dsrText("YouTubeDual.Error.Unknown").arg(reason.isEmpty() ? QString::number(result.status) : reason);
}
