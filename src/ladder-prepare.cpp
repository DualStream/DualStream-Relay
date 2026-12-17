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

/* The prepare call that turns the canvases into a Twitch ladder, and what
 * happens when the answer cannot be encoded here. Twitch decides the codec
 * per rung, and for some channels it wants HEVC for the mobile picture
 * whatever the machine offered. A machine with an HEVC encoder simply
 * encodes it. One without is asked for again without the mobile canvas, and
 * failing that streams OBS's own encoder alone. Start Streaming never fails
 * on any of this; the dock is told what was left out. Runs on the output's
 * start thread. */

#include "ladder.h"
#include "ladder-internal.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>

#include <cstring>

#include <obs-module.h>
#include <plugin-support.h>

#include "encoder-choice.hpp"
#include "relay-http.hpp"
#include "relay-limits.h"
#include "twitch-test.h"
#include "vertical-canvas.hpp"

namespace {

const char *kPreparePath = "/api/relay/dual-format/prepare";

/* The most video tracks asked of Twitch. The website accepts eight at most
 * and the output carries ten, so eight bounds the ladder without ever being
 * refused. */
const int kMaxVideoTracks = 8;

/* Tracks a request asks for once it carries a rate cap. Twitch's floor is two
 * per canvas, and left free to add rungs it lifts its own floor past the cap,
 * so the two travel together or neither does. */
const int kSizedVideoTracks = 4;

bool mainCanvas(DsrCanvasSpec &out)
{
	struct obs_video_info ovi;
	if (!obs_get_video_info(&ovi))
		return false;
	out = {ovi.output_width, ovi.output_height, ovi.fps_num, ovi.fps_den};
	return true;
}

bool portraitCanvas(DsrCanvasSpec &out)
{
	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (!vertical)
		return false;
	obs_canvas_t *canvas = vertical->mobileCanvasRef();
	if (!canvas)
		return false;

	struct obs_video_info ovi;
	const bool ok = obs_canvas_get_video_info(canvas, &ovi);
	obs_canvas_release(canvas);
	if (!ok)
		return false;
	out = {ovi.output_width, ovi.output_height, ovi.fps_num, ovi.fps_den};
	return true;
}

QJsonObject canvasJson(const DsrCanvasSpec &canvas)
{
	QJsonObject object;
	object.insert(QStringLiteral("width"), (int)canvas.width);
	object.insert(QStringLiteral("height"), (int)canvas.height);
	object.insert(QStringLiteral("fpsNum"), (int)canvas.fpsNum);
	object.insert(QStringLiteral("fpsDen"), (int)canvas.fpsDen);
	return object;
}

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

/* A rung as the streamer reads it, "1080x1920 at 60 fps". */
QString quality(const struct dsr_ladder_rendition &rung)
{
	const double fps = rung.fps_den ? (double)rung.fps_num / (double)rung.fps_den : 0.0;
	return text("Ladder.Quality").arg(rung.width).arg(rung.height).arg(fps, 0, 'g', 4);
}

/* How one answer from the website ended. */
enum class Asked { Ready, Unencodable, Failed };

struct Answer {
	Asked kind;
	/* Failed: what went wrong, for the streamer. Unencodable: the rung
	 * this machine has no encoder for, as "1080x1920 at 60 fps". */
	QString detail;
	/* The website kept a configuration for this answer, which has to be
	 * taken down if the session does not send it. */
	bool stored;
};

/* One rendition of the response, refused when anything the encoder needs is
 * missing. A codec this machine cannot produce is not a refusal but a rung
 * to be asked about differently. */
bool readRendition(const QJsonObject &row, bool havePortrait, bool hevcAvailable, struct dsr_ladder_rendition &out,
		   QString &unencodable)
{
	const QString codec = row.value(QStringLiteral("codec")).toString();
	const bool hevc = codec == QLatin1String("h265") || codec == QLatin1String("hevc");
	if (!codec.isEmpty() && !hevc && codec != QLatin1String("h264"))
		return false;

	out.canvas_index = row.value(QStringLiteral("canvasIndex")).toInt(0);
	out.width = (uint32_t)row.value(QStringLiteral("width")).toInt();
	out.height = (uint32_t)row.value(QStringLiteral("height")).toInt();
	out.fps_num = (uint32_t)row.value(QStringLiteral("fpsNum")).toInt();
	out.fps_den = (uint32_t)row.value(QStringLiteral("fpsDen")).toInt(1);
	out.bitrate_kbps = row.value(QStringLiteral("bitrateKbps")).toInt();
	out.keyint_sec = row.value(QStringLiteral("keyintSec")).toInt(2);
	out.hevc = hevc;
	/* Twitch's ladder is one broadcast's rungs, never segmented by a
	 * platform that needs the GOP closed. */
	out.closed_gop = false;

	if (out.canvas_index < 0 || out.canvas_index > 1 || (out.canvas_index == 1 && !havePortrait))
		return false;
	if (out.width == 0 || out.height == 0 || out.fps_num == 0 || out.bitrate_kbps <= 0)
		return false;
	if (out.fps_den == 0)
		out.fps_den = 1;
	if (out.keyint_sec <= 0)
		out.keyint_sec = 2;
	if (hevc && !hevcAvailable && unencodable.isEmpty())
		unencodable = quality(out);
	return true;
}

Answer ask(const QJsonArray &canvases, bool havePortrait, bool hevcAvailable, int maxAggregateKbps,
	   const volatile bool *abort_flag, struct dsr_ladder_spec *out)
{
	memset(out, 0, sizeof(*out));

	QJsonObject body;
	body.insert(QStringLiteral("canvases"), canvases);
	body.insert(QStringLiteral("vodTrackAudio"), false);
	/* The relay refuses a ladder asked for under the other setting. */
	body.insert(QStringLiteral("testMode"), dsr_twitch_test_on_air());
	body.insert(QStringLiteral("hevc"), hevcAvailable);
	body.insert(QStringLiteral("maxVideoTracks"), maxAggregateKbps > 0 ? kSizedVideoTracks : kMaxVideoTracks);
	if (maxAggregateKbps > 0)
		body.insert(QStringLiteral("maxAggregateKbps"), maxAggregateKbps);

	QByteArray base;
	QByteArray auth;
	dsrLadderAuth(base, auth);
	if (base.isEmpty() || auth.isEmpty())
		return {Asked::Failed, text("Ladder.NotSignedIn"), false};

	const DsrHttpReply reply = dsrHttpRequestSync("POST", base + kPreparePath,
						      QJsonDocument(body).toJson(QJsonDocument::Compact), true, auth,
						      [abort_flag]() { return abort_flag && *abort_flag; });
	if (!reply.transportOk) {
		obs_log(LOG_WARNING, "dual format prepare could not reach %s: %s", base.constData(),
			reply.transportError.constData());
		return {Asked::Failed, text("Ladder.Unreachable").arg(QString::fromUtf8(reply.transportError)), false};
	}

	const QJsonObject json = QJsonDocument::fromJson(reply.body).object();
	if (reply.status < 200 || reply.status >= 300) {
		QString code = json.value(QStringLiteral("code")).toString();
		if (code.isEmpty())
			code = QString::number(reply.status);
		const QString message = json.value(QStringLiteral("message")).toString().trimmed();
		obs_log(LOG_WARNING, "dual format prepare refused: %s (%s)", code.toUtf8().constData(),
			message.toUtf8().constData());
		/* Twitch's own refusal names what it objected to, in words meant
		 * for the streamer, and is the one that gets shown as is. */
		if (code == QLatin1String("TWITCH_DECLINED") && !message.isEmpty())
			return {Asked::Failed, text("Ladder.Declined").arg(message), false};
		return {Asked::Failed, text("Ladder.Refused").arg(code), false};
	}

	const QJsonObject ladder = json.value(QStringLiteral("ladder")).toObject();
	const QByteArray configId = ladder.value(QStringLiteral("configId")).toString().toUtf8();
	const QJsonArray rows = ladder.value(QStringLiteral("renditions")).toArray();
	if (configId.isEmpty() || rows.isEmpty() || rows.size() > DSR_LADDER_MAX_RENDITIONS)
		return {Asked::Failed, text("Ladder.BadLadder"), true};

	QString unencodable;
	for (const QJsonValue &value : rows) {
		if (!readRendition(value.toObject(), havePortrait, hevcAvailable, out->renditions[out->count],
				   unencodable)) {
			memset(out, 0, sizeof(*out));
			return {Asked::Failed, text("Ladder.BadLadder"), true};
		}
		out->count++;
	}
	strncpy(out->config_id, configId.constData(), sizeof(out->config_id) - 1);
	if (!unencodable.isEmpty()) {
		obs_log(LOG_INFO, "dual format ladder asks for %s in HEVC, which this machine cannot encode",
			unencodable.toUtf8().constData());
		return {Asked::Unencodable, unencodable, true};
	}
	return {Asked::Ready, QString(), true};
}

/* Whether Twitch's ladder beats the picture it receives with no ladder at
 * all, which is the canvas held to what the relay carries.
 *
 * Twitch shows the rungs it was sent and nothing besides, so a ladder whose
 * every rung is smaller or slower than that picture hands each viewer less
 * than the single connection already gives them. It happens on a modest
 * upload: the figure Twitch is given is the budget for the whole ladder, not
 * for one picture, and Twitch divides it, which leaves the tallest rung on a
 * fraction of the upload and sized to match.
 *
 * A lone rung has to be taller than that picture rather than equal to it,
 * since at the same size it is the same stream sent the long way round. */
bool ladderBeatsPlainPicture(const struct dsr_ladder_spec &ladder, const DsrCanvasSpec &main)
{
	const struct dsr_canvas_limits &limits = dsr_limits_get()->landscape;
	const uint32_t canvasShort = main.width < main.height ? main.width : main.height;
	const uint32_t plainShort = canvasShort < limits.max_height ? canvasShort : limits.max_height;
	const double canvasFps = main.fpsDen ? (double)main.fpsNum / (double)main.fpsDen : 0.0;
	const double plainFps = canvasFps < limits.max_fps ? canvasFps : limits.max_fps;

	for (size_t i = 0; i < ladder.count; i++) {
		const struct dsr_ladder_rendition &rung = ladder.renditions[i];
		/* Only the desktop picture's own rungs stand in for it. */
		if (rung.canvas_index != 0)
			continue;
		const uint32_t shortSide = rung.width < rung.height ? rung.width : rung.height;
		const double fps = rung.fps_den ? (double)rung.fps_num / (double)rung.fps_den : 0.0;
		const bool tallEnough = ladder.count == 1 ? shortSide > plainShort : shortSide >= plainShort;
		if (tallEnough && fps >= plainFps - 0.01)
			return true;
	}
	return false;
}

/* A ladder asked for on the desktop canvas alone, with every rung placed on
 * a canvas it can be made from. Twitch can dictate a quality turned the
 * other way from that canvas, a vertical one on a landscape canvas. It is
 * made from the Mobile canvas, as the desktop app makes it, rather than
 * squeezed out of the desktop picture, and a ladder with one that no Mobile
 * canvas here can provide is not one this stream can send. */
Answer placed(const Answer &answer, const DsrCanvasSpec &main, const DsrCanvasSpec *portrait,
	      struct dsr_ladder_spec *out)
{
	if (answer.kind != Asked::Ready)
		return answer;
	size_t blocked = 0;
	const DsrAcrossFit across = dsrLadderPlaceAcross(*out, main, portrait, blocked);
	if (across == DsrAcrossFit::Placed)
		return answer;
	const bool noMobile = across == DsrAcrossFit::NoMobile;
	const QString rung = quality(out->renditions[blocked]);
	obs_log(LOG_INFO, "Twitch's desktop canvas ladder asks for %s, which %s", rung.toUtf8().constData(),
		noMobile ? "needs a Mobile canvas of its shape and none is open"
			 : "the Mobile canvas cannot provide at its frame rate");
	const QString detail = text(noMobile ? "Ladder.NeedsMobile" : "Ladder.MobileRate").arg(rung);
	memset(out, 0, sizeof(*out));
	return {Asked::Failed, detail, answer.stored};
}

/* Twitch's own ladder for the desktop canvas alone, in whatever codec Twitch
 * names it. The mobile picture is what draws an HEVC rung, so a desktop
 * canvas asked for on its own comes back in H.264 on most machines, and that
 * ladder is worth having: without one Twitch shows the contribution as the
 * only quality it has. */
Answer desktopLadder(const DsrCanvasSpec &main, const DsrCanvasSpec *portrait, bool hevcAvailable,
		     const volatile bool *abort_flag, struct dsr_ladder_spec *out)
{
	memset(out, 0, sizeof(*out));
	/* Twitch takes whole-number frame rates only, and the relay refuses a
	 * ladder whose rungs do not divide into the canvas rate. Settled here,
	 * before anything is stored, rather than by a refusal afterwards. */
	if (main.fpsDen == 0 || main.fpsNum % main.fpsDen != 0) {
		const double fps = main.fpsDen ? (double)main.fpsNum / (double)main.fpsDen : 0.0;
		return {Asked::Failed, text("Ladder.WholeFpsNeeded").arg(QString::number(fps, 'f', 2)), false};
	}
	QJsonArray canvases;
	canvases.append(canvasJson(main));
	/* Held to the rate this contribution already carries. Twitch fixes every
	 * rung for the session, so a ladder asked for without a figure is one
	 * the link may never have been able to send. */
	return placed(ask(canvases, false, hevcAvailable, dsr_ladder_uplink_kbps(), abort_flag, out), main, portrait,
		      out);
}

} // namespace

/* A prepared configuration this session will not send is taken down at
 * once, so the relay builds the session around what actually arrives. */
void dsr_ladder_discard(const volatile bool *abort_flag)
{
	if (dsrLadderTakeDown(kPreparePath, "dual format configuration", abort_flag))
		dsrLadderSetPreparedPending(false);
}

enum dsr_ladder_outcome dsr_ladder_prepare(struct dsr_ladder_spec *out, const volatile bool *abort_flag)
{
	memset(out, 0, sizeof(*out));

	DsrCanvasSpec main;
	if (!mainCanvas(main)) {
		dsrLadderSetNote(text("Ladder.Fallback").arg(text("Ladder.NoVideo")));
		return DSR_LADDER_NONE;
	}
	DsrCanvasSpec portrait;
	const bool havePortrait = portraitCanvas(portrait);

	const bool hevcAvailable = dsrPickHevcEncoderId() != nullptr;

	/* One session carries one layout of the same contribution. Dual format
	 * is Twitch's ladder across both canvases. A plan is a rendition per
	 * destination on the desktop canvas, with Twitch's rungs folded into it
	 * where Twitch gave any. Twitch alone on that canvas is its ladder and
	 * nothing besides. */
	if (!dsr_ladder_dual_format()) {
		const enum dsr_twitch_desktop twitch = dsr_ladder_twitch_desktop();
		const bool plans = dsr_ladder_plans_wanted();
		if (!plans && twitch != DSR_TWITCH_DESKTOP_ALONE)
			return DSR_LADDER_NONE;

		/* Twitch's ladder is asked for first: a plan has to name the
		 * configuration to fold it in, and every rung's rate is fixed for
		 * the session the moment Twitch dictates it. It is never
		 * required. A desktop canvas with no ladder sends Twitch the one
		 * rendition it always sent. */
		struct dsr_ladder_spec ladder = {};
		Answer answer{Asked::Failed, QString(), false};
		if (twitch != DSR_TWITCH_DESKTOP_NONE) {
			answer = desktopLadder(main, havePortrait ? &portrait : nullptr, hevcAvailable, abort_flag,
					       &ladder);
			if (answer.stored)
				dsrLadderSetPreparedPending(true);
			if (abort_flag && *abort_flag) {
				if (answer.stored)
					dsr_ladder_discard(abort_flag);
				return DSR_LADDER_ABORTED;
			}
		}
		const bool haveLadder = answer.kind == Asked::Ready && ladderBeatsPlainPicture(ladder, main);
		if (twitch != DSR_TWITCH_DESKTOP_NONE && !haveLadder) {
			/* Said once, here, because every way of not getting a
			 * ladder leaves the same stream behind. A ladder that
			 * arrived whole and was turned down names the upload it
			 * was sized against, which is the one thing the streamer
			 * can change. */
			const QString why =
				answer.kind == Asked::Unencodable
					? text("Ladder.CannotEncode").arg(answer.detail)
					: answer.kind == Asked::Ready
						  ? text("Ladder.BelowCanvas").arg(dsr_ladder_uplink_kbps())
						  : (answer.detail.isEmpty() ? text("Ladder.BadLadder")
									     : answer.detail);
			dsrLadderSetNote(text("Ladder.FallbackTwitch").arg(why));
			if (answer.stored)
				dsr_ladder_discard(abort_flag);
		}

		if (plans) {
			/* The plan is the layout from here: it carries the ladder's
			 * rungs for Twitch and a rendition for everything else on
			 * the canvas, so its answer is the answer. */
			const QByteArray configId = haveLadder ? QByteArray(ladder.config_id) : QByteArray();
			const enum dsr_ladder_outcome planned = dsrLadderAskPlan(out, configId, abort_flag);
			if (planned == DSR_LADDER_NONE)
				memset(out, 0, sizeof(*out));
			return planned;
		}

		/* Nothing else is on the canvas, so Twitch's ladder is the whole
		 * layout and without one the stream is the single picture it was
		 * before. */
		if (!haveLadder)
			return DSR_LADDER_NONE;
		*out = ladder;
		dsrLadderSetDesktopLadderActive(true);
		obs_log(LOG_INFO, "Twitch desktop ladder prepared: %zu renditions", out->count);
		return DSR_LADDER_DESKTOP_ONLY;
	}

	QJsonArray canvases;
	canvases.append(canvasJson(main));
	if (havePortrait)
		canvases.append(canvasJson(portrait));

	/* A plan this plugin stored for an earlier go-live would be the layout
	 * the relay builds this session around, in place of the ladder, and
	 * the dock leaves plans alone whenever the canvas wants one. */
	if (dsr_ladder_plans_wanted())
		dsrLadderTakeDownPlan(abort_flag);

	/* A configuration the website kept is pending from the moment it
	 * exists, whatever becomes of this start: the dock takes it down when
	 * the stream stops if nothing here does first. */
	Answer answer = ask(canvases, havePortrait, hevcAvailable, 0, abort_flag, out);
	bool stored = answer.stored;
	if (stored)
		dsrLadderSetPreparedPending(true);
	if (abort_flag && *abort_flag)
		return DSR_LADDER_ABORTED;
	if (answer.kind == Asked::Ready) {
		obs_log(LOG_INFO, "dual format ladder prepared: %zu renditions across %d canvas(es)", out->count,
			havePortrait ? 2 : 1);
		return DSR_LADDER_READY;
	}

	/* The mobile picture is what draws an HEVC rung. Asked for the desktop
	 * canvas alone, Twitch answers in H.264 and the desktop viewers keep
	 * their ladder; the mobile picture is what this stream does without. */
	if (answer.kind == Asked::Unencodable && havePortrait) {
		const QString cannot = text("Ladder.CannotEncode").arg(answer.detail);
		QJsonArray desktopOnly;
		desktopOnly.append(canvasJson(main));
		const Answer again =
			placed(ask(desktopOnly, false, hevcAvailable, 0, abort_flag, out), main, &portrait, out);
		stored = stored || again.stored;
		if (stored)
			dsrLadderSetPreparedPending(true);
		if (abort_flag && *abort_flag)
			return DSR_LADDER_ABORTED;
		if (again.kind == Asked::Ready) {
			/* A vertical quality Twitch gave in H.264 instead still
			 * carries the mobile picture. */
			bool mobileCarried = false;
			for (size_t i = 0; i < out->count; i++)
				mobileCarried = mobileCarried || out->renditions[i].canvas_index == 1;
			if (!mobileCarried)
				dsrLadderSetNote(text("Ladder.FallbackMobile").arg(cannot));
			obs_log(LOG_INFO, "dual format ladder prepared for the desktop canvas only: %zu renditions",
				out->count);
			return DSR_LADDER_DESKTOP_ONLY;
		}
		if (again.kind == Asked::Unencodable)
			answer =
				Answer{Asked::Unencodable, again.detail.isEmpty() ? answer.detail : again.detail, true};
		else
			answer = again;
	}

	memset(out, 0, sizeof(*out));
	if (stored) {
		dsr_ladder_discard(abort_flag);
		if (abort_flag && *abort_flag)
			return DSR_LADDER_ABORTED;
	}
	if (answer.kind == Asked::Unencodable)
		dsrLadderSetNote(text("Ladder.Fallback").arg(text("Ladder.CannotEncode").arg(answer.detail)));
	else
		dsrLadderSetNote(text("Ladder.Fallback").arg(answer.detail));
	obs_log(LOG_WARNING, "dual format is off for this session: %s", answer.detail.toUtf8().constData());
	return DSR_LADDER_NONE;
}
