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

#pragma once

#include <QByteArray>
#include <QString>

class QJsonObject;

/* Shared between the ladder's state and its prepare flow, both of which run
 * off the UI thread. */

/* The website and the bearer the dock last pushed. */
void dsrLadderAuth(QByteArray &apiBase, QByteArray &bearer);

/* Removes what this account has on file at `path` on the website, named
 * `what` in the log. Runs on the calling thread, which the flag releases
 * early. True once the website confirms it. */
bool dsrLadderTakeDown(const char *path, const char *what, const volatile bool *abort_flag);

/* Removes this plugin's own contribution plan from the website, if it holds
 * one. Implemented in ladder-plan.cpp. */
void dsrLadderTakeDownPlan(const volatile bool *abort_flag);

/* The dock's notes for this session, and whether a prepared configuration
 * is on the website waiting to be taken down once the session ends. */
void dsrLadderSetNote(const QString &note);
void dsrLadderSetEncoderNote(const QString &note);
void dsrLadderSetPreparedPending(bool pending);
void dsrLadderSetDesktopLadderActive(bool active);

/* Ask the relay for a contribution plan for OBS's own canvas and fill the
 * spec from it. Implemented in ladder-plan.cpp. Anything short of a plan
 * worth carrying answers DSR_LADDER_NONE, which publishes one picture as
 * before, so a refusal never costs a go-live. `ebConfigId` names a Twitch
 * ladder already prepared for the desktop canvas, which the relay folds into
 * the plan for the Twitch destinations on that canvas; empty asks for no
 * ladder. A plan that never arrives or cannot be carried is taken down
 * before the stream connects, along with the named configuration. */
enum dsr_ladder_outcome dsrLadderAskPlan(struct dsr_ladder_spec *out, const QByteArray &ebConfigId,
					 const volatile bool *abort_flag);

/* What a plan the website answered with asks of this stream. */
enum class DsrPlanFit {
	/* Renditions to encode, now in the spec. */
	Encode,
	/* The canvas alone, which the plain stream already is, so the plan on
	 * file describes the stream as it goes out. */
	Plain,
	/* One rung the upload budget could not steer: the plain stream goes
	 * out instead, and the plan, which does not describe it, must not stay
	 * on file. */
	Unsized,
	/* A plan that cannot be read whole, which must not stay on file. */
	Unreadable,
};

/* Implemented in ladder-plan-spec.cpp. The spec is filled only for
 * DsrPlanFit::Encode. */
DsrPlanFit dsrLadderPlanFit(const QJsonObject &plan, struct dsr_ladder_spec *out);

/* Whether a rendition's picture is turned the other way from the canvas it
 * was asked for on: a vertical quality on a landscape canvas, or the
 * reverse. Such a rendition is made from the Mobile canvas, never squeezed
 * out of this one. Implemented in ladder-plan-spec.cpp. */
bool dsrLadderAcrossCanvas(const struct dsr_ladder_rendition &rendition, uint32_t canvasWidth, uint32_t canvasHeight);

/* A canvas's output size and frame rate. */
struct DsrCanvasSpec {
	uint32_t width;
	uint32_t height;
	uint32_t fpsNum;
	uint32_t fpsDen;
};

/* Where the rungs of a ladder asked for on the desktop canvas alone are
 * made. */
enum class DsrAcrossFit {
	/* Every rung has a canvas it can be made from. */
	Placed,
	/* A rung turned the other way from the desktop canvas, and no Mobile
	 * canvas of the rung's own shape to make it from. */
	NoMobile,
	/* A rung turned the other way, and a Mobile canvas whose frame rate is
	 * neither the rung's nor a whole multiple of it. */
	MobileRate,
};

/* Puts every rung turned the other way from `main` onto the Mobile canvas,
 * `mobile` when one is open. Anything but Placed names the rung that could
 * not be placed in `blocked`. Implemented in ladder-plan-spec.cpp. */
DsrAcrossFit dsrLadderPlaceAcross(struct dsr_ladder_spec &ladder, const DsrCanvasSpec &main,
				  const DsrCanvasSpec *mobile, size_t &blocked);
