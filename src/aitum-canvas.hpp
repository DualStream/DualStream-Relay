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

#include <QMutex>
#include <QObject>
#include <QString>

#include <obs.h>

/* Aitum Vertical or Aitum Stream Suite is loaded. */
bool dsrAitumInstalled();

/* An Aitum plugin has said it shows the relay in its own dock. */
bool dsrAitumClient();
void dsrSetAitumClient();

/* The mobile canvas Aitum Vertical or Aitum Stream Suite keeps. Someone who
 * already builds their mobile picture in Aitum has no use for a second one,
 * so the mobile program is taken from theirs.
 *
 * Only the video is taken. Their scenes, transitions and outputs stay theirs
 * and nothing here touches them. */
class AitumCanvas : public QObject {
	Q_OBJECT

public:
	explicit AitumCanvas(QObject *parent = nullptr);
	~AitumCanvas() override;

	/* Referenced; the caller releases it. NULL when Aitum keeps none. */
	obs_canvas_t *ref() const;
	bool present() const;
	QString name() const;

	void rescan();

	/* Lets go of the canvas without looking for another, for the moment
	 * the scene collection that holds it is about to close. */
	void clear();

signals:
	void changed();

private:
	static void onCanvasSignal(void *data, calldata_t *cd);
	void replace(obs_canvas_t *next);

	mutable QMutex mutex;
	obs_canvas_t *canvas = nullptr;
	QString canvasName;
};
