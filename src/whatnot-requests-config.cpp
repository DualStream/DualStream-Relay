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

/* Video settings and profiles as Show Tools reads and writes them.
 *
 * The video settings are the mobile canvas's, since that is what the show
 * carries. The canvas keeps its own size and OBS's frame rate; a smaller
 * picture or a whole fraction of the rate is made by the show's encoder, and
 * anything else is refused with the reason on the settings card. */

#include "whatnot-requests.hpp"

#include <cmath>

#include <obs-module.h>
#include <plugin-support.h>

namespace {

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

WhatnotOutcome noMobile(WhatnotLink &link)
{
	link.tell(text("Whatnot.Notice.NoMobile"));
	return WhatnotOutcome::fail(WhatnotStatus::ProcessingFailed,
				    QStringLiteral("DualStream's mobile canvas is off. Turn it on in DualStream's "
						   "settings, then update the profile again."));
}

/* Same shape as the canvas, rounding aside, and no larger. */
bool fitsCanvas(qint64 width, qint64 height, const struct obs_video_info &ovi)
{
	if (width > qint64(ovi.base_width) || height > qint64(ovi.base_height))
		return false;
	const double wanted = double(width) / double(height);
	const double canvas = double(ovi.base_width) / double(ovi.base_height);
	return std::fabs(wanted - canvas) < 0.01;
}

/* One video-changing pair: present only when both halves are, as
 * obs-websocket reads them. */
bool readPair(const QJsonObject &data, const char *first, const char *second, qint64 min, qint64 max, qint64 *a,
	      qint64 *b, bool *present, WhatnotOutcome *failure)
{
	bool hasFirst = false;
	bool hasSecond = false;
	if (!whatnotOptionalNumber(data, first, min, max, a, &hasFirst, failure) ||
	    !whatnotOptionalNumber(data, second, min, max, b, &hasSecond, failure))
		return false;
	*present = hasFirst && hasSecond;
	return true;
}

QString profileName(const QJsonObject &data, WhatnotOutcome *failure, bool *ok)
{
	QString name;
	*ok = whatnotRequiredString(data, "profileName", &name, failure);
	return name;
}

} // namespace

WhatnotOutcome whatnotGetVideoSettings(WhatnotLink &link)
{
	struct obs_video_info ovi = {};
	if (!WhatnotShow::mobileVideoInfo(&ovi))
		return noMobile(link);
	const WhatnotPicture &picture = link.picture();
	const qint64 width = picture.width ? picture.width : ovi.output_width;
	const qint64 height = picture.height ? picture.height : ovi.output_height;
	return WhatnotOutcome::ok({
		{QStringLiteral("fpsNumerator"), qint64(ovi.fps_num)},
		{QStringLiteral("fpsDenominator"), qint64(ovi.fps_den) * qint64(picture.fpsDivisor)},
		{QStringLiteral("baseWidth"), width},
		{QStringLiteral("baseHeight"), height},
		{QStringLiteral("outputWidth"), width},
		{QStringLiteral("outputHeight"), height},
	});
}

WhatnotOutcome whatnotSetVideoSettings(WhatnotLink &link, const QJsonObject &data)
{
	if (link.live())
		return WhatnotOutcome::fail(WhatnotStatus::OutputRunning,
					    QStringLiteral("Video settings cannot be changed while an output is active."));

	WhatnotOutcome failure;
	qint64 fpsNum = 0, fpsDen = 0, baseW = 0, baseH = 0, outW = 0, outH = 0;
	bool hasFps = false, hasBase = false, hasOutput = false;
	if (!readPair(data, "fpsNumerator", "fpsDenominator", 1, 4294967295LL, &fpsNum, &fpsDen, &hasFps, &failure) ||
	    !readPair(data, "baseWidth", "baseHeight", 8, 4096, &baseW, &baseH, &hasBase, &failure) ||
	    !readPair(data, "outputWidth", "outputHeight", 8, 4096, &outW, &outH, &hasOutput, &failure))
		return failure;
	if (!hasFps && !hasBase && !hasOutput)
		return WhatnotOutcome::fail(WhatnotStatus::MissingField,
					    QStringLiteral("You must specify at least one video-changing pair."));

	struct obs_video_info ovi = {};
	if (!WhatnotShow::mobileVideoInfo(&ovi))
		return noMobile(link);

	WhatnotPicture next = link.picture();
	if (hasBase || hasOutput) {
		/* The picture that goes out is the output size; a base alone
		 * stands for it, as it does in OBS with no scaling set. */
		const qint64 width = hasOutput ? outW : baseW;
		const qint64 height = hasOutput ? outH : baseH;
		if (!fitsCanvas(width, height, ovi)) {
			link.tell(text("Whatnot.Notice.CanvasSize")
					  .arg(width)
					  .arg(height)
					  .arg(ovi.base_width)
					  .arg(ovi.base_height));
			return WhatnotOutcome::fail(WhatnotStatus::ProcessingFailed,
						    QStringLiteral("DualStream's mobile canvas is %1x%2 and cannot make a "
								   "%3x%4 picture.")
							    .arg(ovi.base_width)
							    .arg(ovi.base_height)
							    .arg(width)
							    .arg(height));
		}
		const bool native = width == qint64(ovi.output_width) && height == qint64(ovi.output_height);
		next.width = native ? 0 : uint32_t(width);
		next.height = native ? 0 : uint32_t(height);
	}

	if (hasFps) {
		/* The canvas runs at OBS's rate; the encoder can keep every
		 * frame, or every second, third and so on, down to one a
		 * second. */
		const double canvasFps = double(ovi.fps_num) / double(ovi.fps_den);
		const double wantedFps = double(fpsNum) / double(fpsDen);
		const double divisor = canvasFps / wantedFps;
		const double whole = std::round(divisor);
		if (whole < 1.0 || whole > canvasFps || std::fabs(divisor - whole) > 0.001) {
			link.tell(text("Whatnot.Notice.CanvasFps")
					  .arg(QString::number(wantedFps, 'g', 4), QString::number(canvasFps, 'g', 4)));
			return WhatnotOutcome::fail(WhatnotStatus::FieldOutOfRange,
						    QStringLiteral("DualStream's mobile canvas runs at OBS's %1 fps, which "
								   "cannot be divided down to %2 fps.")
							    .arg(QString::number(canvasFps, 'g', 4),
								 QString::number(wantedFps, 'g', 4)));
		}
		next.fpsDivisor = uint32_t(whole);
	}

	link.setPicture(next);
	obs_log(LOG_INFO, "whatnot show picture set to %ux%u, frame rate divided by %u",
		next.width ? next.width : ovi.output_width, next.height ? next.height : ovi.output_height,
		next.fpsDivisor);
	return WhatnotOutcome::ok();
}

WhatnotOutcome whatnotProfileRequest(WhatnotLink &link, const QString &requestType, const QJsonObject &data)
{
	WhatnotProfiles &store = link.profiles();
	WhatnotOutcome failure;
	bool ok = false;

	if (requestType == QLatin1String("GetProfileList"))
		return WhatnotOutcome::ok({{QStringLiteral("currentProfileName"), store.current},
					   {QStringLiteral("profiles"), QJsonArray::fromStringList(store.profiles.keys())}});

	if (requestType == QLatin1String("GetProfileParameter") || requestType == QLatin1String("SetProfileParameter")) {
		QString category;
		QString name;
		if (!whatnotRequiredString(data, "parameterCategory", &category, &failure) ||
		    !whatnotRequiredString(data, "parameterName", &name, &failure))
			return failure;
		WhatnotProfiles::Parameters &parameters = store.profiles[store.current];
		const QPair<QString, QString> key{category, name};
		if (requestType == QLatin1String("GetProfileParameter")) {
			const QJsonValue value = parameters.contains(key) ? QJsonValue(parameters.value(key))
									  : QJsonValue(QJsonValue::Null);
			return WhatnotOutcome::ok({{QStringLiteral("parameterValue"), value},
						   {QStringLiteral("defaultParameterValue"), QJsonValue::Null}});
		}
		const QJsonValue value = data.value(QStringLiteral("parameterValue"));
		if (value.isUndefined())
			return WhatnotOutcome::fail(WhatnotStatus::MissingField,
						    QStringLiteral("Your request is missing the `parameterValue` field."));
		if (value.isNull())
			parameters.remove(key);
		else if (value.isString())
			parameters.insert(key, value.toString());
		else
			return WhatnotOutcome::fail(
				WhatnotStatus::InvalidFieldType,
				QStringLiteral("The field value of `parameterValue` must be a string or null."));
		link.persist();
		return WhatnotOutcome::ok();
	}

	const QString name = profileName(data, &failure, &ok);
	if (!ok)
		return failure;

	if (requestType == QLatin1String("SetCurrentProfile")) {
		if (!store.profiles.contains(name))
			return WhatnotOutcome::fail(WhatnotStatus::NotFound,
						    QStringLiteral("No profile was found by that name."));
		store.current = name;
	} else if (requestType == QLatin1String("CreateProfile")) {
		if (store.profiles.contains(name))
			return WhatnotOutcome::fail(WhatnotStatus::AlreadyExists,
						    QStringLiteral("A profile already exists by that name."));
		/* obs-websocket switches to a profile it creates. */
		store.profiles.insert(name, {});
		store.current = name;
	} else {
		if (!store.profiles.contains(name))
			return WhatnotOutcome::fail(WhatnotStatus::NotFound,
						    QStringLiteral("No profile was found by that name."));
		if (store.profiles.size() < 2)
			return WhatnotOutcome::fail(WhatnotStatus::InvalidState,
						    QStringLiteral("There must be at least one profile."));
		store.profiles.remove(name);
		if (store.current == name)
			store.current = store.profiles.firstKey();
	}
	link.persist();
	return WhatnotOutcome::ok();
}
