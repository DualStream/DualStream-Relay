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

/* Where the mobile program comes from when Aitum keeps the mobile canvas.
 * Apart from the canvas manager, which owns our canvas and its scenes and
 * has no business with anyone else's. */

#include "vertical-canvas.hpp"

#include "aitum-canvas.hpp"

void VerticalCanvas::connectAitum()
{
	aitum = new AitumCanvas(this);
	connect(aitum, &AitumCanvas::changed, this, &VerticalCanvas::changed);
}

bool VerticalCanvas::deferring() const
{
	return aitum && aitum->present();
}

QString VerticalCanvas::aitumCanvasName() const
{
	return aitum ? aitum->name() : QString();
}

obs_canvas_t *VerticalCanvas::mobileCanvasRef() const
{
	obs_canvas_t *theirs = aitum ? aitum->ref() : nullptr;
	return theirs ? theirs : canvasRef();
}

void VerticalCanvas::rescanAitum()
{
	if (aitum)
		aitum->rescan();
}

void VerticalCanvas::forgetAitum()
{
	if (aitum)
		aitum->clear();
}
