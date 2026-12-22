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

#include "aitum-canvas.hpp"

#include <QMetaObject>

#include <atomic>
#include <cstring>

#include <obs-module.h>
#include <plugin-support.h>

namespace {

/* Every canvas of ours starts with this, including the copy Stream Suite
 * makes when told to add a canvas under a name one of ours already holds. */
const char kOwnPrefix[] = "DualStream Vertical";

const char *const kCanvasSignals[] = {"canvas_create", "canvas_remove", "canvas_destroy", "canvas_video_reset",
				      "canvas_rename"};

/* The names Aitum gives the canvas it makes: Vertical's own, which Stream
 * Suite keeps when it finds a canvas by that name, and Stream Suite's
 * default. A canvas under one of them is Aitum's before it has a video mix,
 * which matters because Vertical creates its canvas first and gives it a mix
 * later. */
bool aitumName(const char *name)
{
	return strcmp(name, "Aitum Vertical") == 0 || strcmp(name, "Vertical") == 0;
}

std::atomic<bool> aitumClient{false};

struct Found {
	obs_canvas_t *named = nullptr;
	obs_canvas_t *other = nullptr;
};

bool consider(void *param, obs_canvas_t *canvas)
{
	const uint32_t flags = obs_canvas_get_flags(canvas);
	if ((flags & (MAIN | EPHEMERAL)) || !(flags & ACTIVATE) || obs_canvas_removed(canvas))
		return true;

	const char *name = obs_canvas_get_name(canvas);
	if (!name || strncmp(name, kOwnPrefix, sizeof(kOwnPrefix) - 1) == 0)
		return true;

	Found *found = static_cast<Found *>(param);
	if (aitumName(name)) {
		if (!found->named)
			found->named = obs_canvas_get_ref(canvas);
		return true;
	}

	/* Renamed in Aitum, so known only by its shape. */
	struct obs_video_info ovi;
	if (!found->other && obs_canvas_get_video_info(canvas, &ovi) && ovi.base_height > ovi.base_width)
		found->other = obs_canvas_get_ref(canvas);
	return true;
}

} // namespace

/* Stream Suite replaces Vertical and refuses to load beside it, so at most
 * one of the two is here. */
bool dsrAitumInstalled()
{
	return obs_get_module("aitum-stream-suite") != nullptr || obs_get_module("vertical-canvas") != nullptr;
}

bool dsrAitumClient()
{
	return aitumClient;
}

void dsrSetAitumClient()
{
	aitumClient = true;
}

AitumCanvas::AitumCanvas(QObject *parent) : QObject(parent)
{
	for (const char *signal : kCanvasSignals)
		signal_handler_connect(obs_get_signal_handler(), signal, onCanvasSignal, this);
}

AitumCanvas::~AitumCanvas()
{
	for (const char *signal : kCanvasSignals)
		signal_handler_disconnect(obs_get_signal_handler(), signal, onCanvasSignal, this);
	if (canvas)
		obs_canvas_release(canvas);
}

/* Raised on whichever thread made the change, so the look happens on the UI
 * thread once the change is complete. */
void AitumCanvas::onCanvasSignal(void *data, calldata_t *)
{
	AitumCanvas *self = static_cast<AitumCanvas *>(data);
	QMetaObject::invokeMethod(self, [self]() { self->rescan(); }, Qt::QueuedConnection);
}

obs_canvas_t *AitumCanvas::ref() const
{
	const QMutexLocker lock(&mutex);
	return canvas ? obs_canvas_get_ref(canvas) : nullptr;
}

bool AitumCanvas::present() const
{
	const QMutexLocker lock(&mutex);
	return canvas != nullptr;
}

QString AitumCanvas::name() const
{
	const QMutexLocker lock(&mutex);
	return canvasName;
}

void AitumCanvas::rescan()
{
	Found found;
	if (dsrAitumInstalled())
		obs_enum_canvases(consider, &found);

	/* A canvas under Aitum's own name beats one recognised by its shape. */
	obs_canvas_t *next = found.named ? found.named : found.other;
	if (found.named && found.other)
		obs_canvas_release(found.other);
	replace(next);
}

void AitumCanvas::clear()
{
	replace(nullptr);
}

/* Takes over the reference to next. */
void AitumCanvas::replace(obs_canvas_t *next)
{
	const QString nextName = next ? QString::fromUtf8(obs_canvas_get_name(next)) : QString();

	obs_canvas_t *drop = next;
	bool moved = false;
	{
		const QMutexLocker lock(&mutex);
		if (next != canvas) {
			drop = canvas;
			canvas = next;
			moved = true;
		}
		if (nextName != canvasName) {
			canvasName = nextName;
			moved = true;
		}
	}
	if (drop)
		obs_canvas_release(drop);
	if (!moved)
		return;

	if (next)
		obs_log(LOG_INFO, "mobile picture comes from Aitum's canvas '%s'", nextName.toUtf8().constData());
	else
		obs_log(LOG_INFO, "no Aitum canvas; the mobile picture is this plugin's own");
	emit changed();
}
