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

/* The contribution plan: the renditions the relay wants this stream to carry
 * so each destination can be served the largest picture it accepts. A canvas
 * the relay cannot pass to every platform as one picture, a 4K one with a
 * Twitch destination on it, becomes the canvas itself plus a rung below it,
 * and the relay hands each destination the rendition that fits.
 *
 * Twitch's own ladder, when one was prepared next door, travels inside the
 * plan as its last rungs: that one is Twitch's layout for one broadcast,
 * this one is the relay's layout across destinations. Runs on the output's
 * start thread. */

#include "ladder.h"
#include "ladder-internal.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <cstring>

#include <obs.h>
#include <obs-module.h>
#include <plugin-support.h>

#include "relay-audio-buses.hpp"
#include "relay-http.hpp"

namespace {

const char *kPlanPath = "/api/relay/program/prepare";

/* The canvas the plan is asked for. Only OBS's own program: the portrait
 * canvas publishes separately, and its renditions would have to travel on
 * that publish rather than this one. */
bool programCanvas(QJsonObject &out, uint32_t &height)
{
	obs_video_info info;
	if (!obs_get_video_info(&info) || info.output_width == 0 || info.output_height == 0 || info.fps_num == 0)
		return false;
	out.insert(QStringLiteral("canvas"), QStringLiteral("landscape"));
	out.insert(QStringLiteral("width"), (int)info.output_width);
	out.insert(QStringLiteral("height"), (int)info.output_height);
	out.insert(QStringLiteral("fpsNum"), (int)info.fps_num);
	out.insert(QStringLiteral("fpsDen"), (int)(info.fps_den ? info.fps_den : 1));
	height = info.output_height < info.output_width ? info.output_height : info.output_width;
	return true;
}

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

/* How asking for a plan ended. */
enum class PlanAnswer {
	/* A plan to encode, in the spec. */
	Encode,
	/* A plan the plain stream already honours. */
	Plain,
	/* No plan this stream can carry. One may still be on file. */
	Nothing,
	Aborted,
};

PlanAnswer askPlan(struct dsr_ladder_spec *out, const QByteArray &ebConfigId, const volatile bool *abort_flag)
{
	QJsonObject canvas;
	uint32_t shortSide = 0;
	if (!programCanvas(canvas, shortSide))
		return PlanAnswer::Nothing;

	QJsonArray canvases;
	canvases.append(canvas);
	/* The buses this contribution will carry, which is one per audio track
	 * OBS sends. The relay names buses 0 to 3, so a fifth or sixth track
	 * travels without being nameable here. */
	QJsonArray buses;
	for (const DsrAudioBus &bus : dsrSelectableAudioBuses())
		buses.append(bus.bus);
	if (buses.isEmpty())
		buses.append(0);

	QJsonObject body;
	body.insert(QStringLiteral("canvases"), canvases);
	body.insert(QStringLiteral("audioBuses"), buses);
	/* The encoder session budget is the desktop app's measurement; without
	 * one the website plans against no limit, and a rung this machine
	 * cannot open fails at encoder creation with its own message. */
	body.insert(QStringLiteral("encoderSessionsAvailable"), QJsonValue());
	/* A Twitch ladder already prepared for this canvas is folded in by
	 * naming it here. The relay checks it against the canvas and refuses
	 * the plan outright rather than planning around rungs that cannot be
	 * encoded from it. */
	body.insert(QStringLiteral("ebConfigId"),
		    ebConfigId.isEmpty() ? QJsonValue() : QJsonValue(QString::fromUtf8(ebConfigId)));
	body.insert(QStringLiteral("mode"), QStringLiteral("replace"));

	QByteArray base;
	QByteArray bearer;
	dsrLadderAuth(base, bearer);
	if (base.isEmpty() || bearer.isEmpty())
		return PlanAnswer::Nothing;

	const DsrHttpReply reply = dsrHttpRequestSync("POST", base + kPlanPath,
						      QJsonDocument(body).toJson(QJsonDocument::Compact), true, bearer,
						      [abort_flag]() { return abort_flag && *abort_flag; });
	if (abort_flag && *abort_flag)
		return PlanAnswer::Aborted;

	if (!reply.transportOk) {
		obs_log(LOG_WARNING, "contribution plan could not reach %s: %s", base.constData(),
			reply.transportError.constData());
		return PlanAnswer::Nothing;
	}

	const QJsonObject json = QJsonDocument::fromJson(reply.body).object();
	if (reply.status < 200 || reply.status >= 300) {
		const QString code = json.value(QStringLiteral("code")).toString();
		/* Refusals here are all "not for this account, not today": the
		 * stream goes out as one picture, which is what it did before
		 * plans existed. Nothing is said to the streamer about it. */
		obs_log(LOG_INFO, "contribution plan not granted (%s); publishing a single picture",
			code.isEmpty() ? QByteArray::number(reply.status).constData() : code.toUtf8().constData());
		return PlanAnswer::Nothing;
	}

	switch (dsrLadderPlanFit(json.value(QStringLiteral("plan")).toObject(), out)) {
	case DsrPlanFit::Encode:
		break;
	case DsrPlanFit::Plain:
		obs_log(LOG_INFO, "contribution plan is the canvas alone; publishing it as a single picture");
		return PlanAnswer::Plain;
	case DsrPlanFit::Unsized:
		obs_log(LOG_INFO, "contribution plan is one rung at a fixed rate; publishing the canvas, which the "
				  "upload budget can steer");
		return PlanAnswer::Nothing;
	case DsrPlanFit::Unreadable:
		obs_log(LOG_WARNING, "contribution plan could not be read whole; publishing a single picture");
		return PlanAnswer::Nothing;
	}

	dsrLadderSetPreparedPending(true);
	obs_log(LOG_INFO, "contribution plan prepared: %zu rendition(s) on the desktop canvas", out->count);
	return PlanAnswer::Encode;
}

} // namespace

/* The website removes only a plan this plugin stored, so a plan the desktop
 * app is live on is never touched from here. */
void dsrLadderTakeDownPlan(const volatile bool *abort_flag)
{
	dsrLadderTakeDown(kPlanPath, "contribution plan", abort_flag);
}

enum dsr_ladder_outcome dsrLadderAskPlan(struct dsr_ladder_spec *out, const QByteArray &ebConfigId,
					 const volatile bool *abort_flag)
{
	memset(out, 0, sizeof(*out));
	switch (askPlan(out, ebConfigId, abort_flag)) {
	case PlanAnswer::Encode:
		return DSR_LADDER_READY;
	case PlanAnswer::Aborted:
		return DSR_LADDER_ABORTED;
	case PlanAnswer::Plain:
		break;
	case PlanAnswer::Nothing:
		/* The website stores a plan the moment it answers with one,
		 * and the relay builds the session around whatever plan it
		 * holds when the contribution arrives, whether or not this
		 * stream sends it. Any plan of this plugin's still on file is
		 * taken down before the stream connects. */
		dsrLadderTakeDownPlan(abort_flag);
		break;
	}
	/* A Twitch ladder prepared for a plan that does not carry it goes too:
	 * left on file, the relay would look for rungs this session never
	 * sends. */
	if (!ebConfigId.isEmpty())
		dsr_ladder_discard(abort_flag);
	return DSR_LADDER_NONE;
}

void dsr_ladder_withdraw(const volatile bool *abort_flag)
{
	dsrLadderTakeDownPlan(abort_flag);
	dsr_ladder_discard(abort_flag);
}
