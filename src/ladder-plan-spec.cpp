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

/* What a contribution plan the website answered with is worth to this
 * stream, read into the spec the encoders are built from, and which canvas
 * each rung of a ladder is made from. Nothing here talks to the website or
 * to OBS, so every answer depends on what it is handed alone. */

#include "ladder.h"
#include "ladder-internal.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>

#include <cstring>

namespace {

/* One rendition of a plan. The shared rendition carries the canvas itself
 * and states a ceiling rather than a rate; every other rung is CBR at the
 * figure the plan set for it. */
bool readPlanRendition(const QJsonObject &row, struct dsr_ladder_rendition &out)
{
	const QString codec = row.value(QStringLiteral("codec")).toString();
	const bool hevc = codec == QLatin1String("h265");
	if (!codec.isEmpty() && !hevc && codec != QLatin1String("h264"))
		return false;

	const QJsonValue ceiling = row.value(QStringLiteral("ceilingKbps"));
	const QJsonValue bitrate = row.value(QStringLiteral("bitrateKbps"));

	out.canvas_index = 0;
	out.width = (uint32_t)row.value(QStringLiteral("width")).toInt();
	out.height = (uint32_t)row.value(QStringLiteral("height")).toInt();
	out.fps_num = (uint32_t)row.value(QStringLiteral("fpsNum")).toInt();
	out.fps_den = (uint32_t)row.value(QStringLiteral("fpsDen")).toInt(1);
	out.bitrate_kbps = bitrate.isDouble() ? bitrate.toInt() : ceiling.toInt();
	out.keyint_sec = row.value(QStringLiteral("keyintSec")).toInt(2);
	out.hevc = hevc;
	out.closed_gop = row.value(QStringLiteral("closedGop")).toBool();

	if (out.width == 0 || out.height == 0 || out.fps_num == 0 || out.bitrate_kbps <= 0)
		return false;
	if (out.fps_den == 0)
		out.fps_den = 1;
	if (out.keyint_sec <= 0)
		out.keyint_sec = 2;
	return true;
}

} // namespace

DsrPlanFit dsrLadderPlanFit(const QJsonObject &plan, struct dsr_ladder_spec *out)
{
	memset(out, 0, sizeof(*out));

	const QJsonObject landscape =
		plan.value(QStringLiteral("canvases")).toObject().value(QStringLiteral("landscape")).toObject();
	const QJsonArray rows = landscape.value(QStringLiteral("renditions")).toArray();
	if (rows.isEmpty() || rows.size() > DSR_LADDER_MAX_RENDITIONS)
		return DsrPlanFit::Unreadable;
	const uint32_t canvasWidth = (uint32_t)landscape.value(QStringLiteral("width")).toInt();
	const uint32_t canvasHeight = (uint32_t)landscape.value(QStringLiteral("height")).toInt();

	/* Index order is the contract: rendition i travels on video PID
	 * 0x200 + i and the relay binds the destinations by that order, so a
	 * rung that cannot be read here makes the whole plan unusable rather
	 * than shifting the ones behind it. */
	for (const QJsonValue &value : rows) {
		struct dsr_ladder_rendition &rendition = out->renditions[out->count];
		if (!readPlanRendition(value.toObject(), rendition)) {
			memset(out, 0, sizeof(*out));
			return DsrPlanFit::Unreadable;
		}
		/* A vertical quality Twitch dictated for this canvas comes from
		 * the Mobile canvas. Its ladder was only folded into the plan
		 * when that canvas was open. */
		if (dsrLadderAcrossCanvas(rendition, canvasWidth, canvasHeight))
			rendition.canvas_index = 1;
		out->count++;
	}

	/* One rendition goes out on the plain stream's terms unless it is the
	 * rung Twitch dictated. The shared rendition alone is the canvas in
	 * H.264, which the plain stream already sends. Twitch's rung was held
	 * to this stream's upload figure when the ladder was asked for. Any
	 * other lone rung carries the platform's rate rather than the line's,
	 * and the upload budget steers only the plain stream, so on a thin
	 * line it would send more than the line carries. */
	if (out->count == 1) {
		const QString kind = rows.first().toObject().value(QStringLiteral("kind")).toString();
		if (kind == QLatin1String("eb"))
			return DsrPlanFit::Encode;
		memset(out, 0, sizeof(*out));
		return kind == QLatin1String("shared") ? DsrPlanFit::Plain : DsrPlanFit::Unsized;
	}
	return DsrPlanFit::Encode;
}

bool dsrLadderAcrossCanvas(const struct dsr_ladder_rendition &rendition, uint32_t canvasWidth, uint32_t canvasHeight)
{
	const bool verticalRendition = rendition.height > rendition.width;
	const bool verticalCanvas = canvasHeight > canvasWidth;
	return verticalRendition != verticalCanvas;
}

DsrAcrossFit dsrLadderPlaceAcross(struct dsr_ladder_spec &ladder, const DsrCanvasSpec &main,
				  const DsrCanvasSpec *mobile, size_t &blocked)
{
	for (size_t i = 0; i < ladder.count; i++) {
		struct dsr_ladder_rendition &rung = ladder.renditions[i];
		if (rung.canvas_index != 0 || !dsrLadderAcrossCanvas(rung, main.width, main.height))
			continue;
		blocked = i;
		if (!mobile || dsrLadderAcrossCanvas(rung, mobile->width, mobile->height))
			return DsrAcrossFit::NoMobile;
		/* The Mobile canvas runs at the rung's rate or a whole multiple
		 * of it, which the encoder takes every Nth frame of. */
		const uint64_t canvasRate = (uint64_t)mobile->fpsNum * rung.fps_den;
		const uint64_t rungRate = (uint64_t)rung.fps_num * mobile->fpsDen;
		if (rungRate == 0 || canvasRate < rungRate || canvasRate % rungRate != 0)
			return DsrAcrossFit::MobileRate;
		rung.canvas_index = 1;
	}
	return DsrAcrossFit::Placed;
}
