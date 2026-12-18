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

#include <QObject>
#include <QString>

#include <obs.h>

/* The picture Show Tools asked for. The mobile canvas has one size and runs
 * at OBS's frame rate, so a smaller picture or a lower rate is made by the
 * show's own encoder, scaling and dropping every nth frame. Zero sizes mean
 * the canvas's own. */
struct WhatnotPicture {
	uint32_t width = 0;
	uint32_t height = 0;
	uint32_t fpsDivisor = 1;
};

/* A Whatnot show's video: the mobile program, sent over WHIP with OBS's own
 * WHIP output to the server and token Show Tools handed over.
 *
 * It has encoders of its own rather than sharing the relay's mobile ones.
 * Whatnot's WebRTC ingest takes no B-frames and only Opus audio, and the
 * relay publish wants neither restriction, so one encoder could not serve
 * both. */
class WhatnotShow : public QObject {
	Q_OBJECT

public:
	explicit WhatnotShow(QObject *parent = nullptr);
	~WhatnotShow() override;

	/* Builds the output and asks it to connect. False, with the reason in
	 * `error`, when it could not even begin; otherwise started() or
	 * stopped() follows. */
	bool start(const QString &server, const QString &bearerToken, const WhatnotPicture &picture,
		   QString *error);

	/* A stop asked for while the output is still connecting is carried out
	 * once it has connected: libobs offers no clean way to stop an output
	 * before then. */
	void stop();

	/* Asked to start and not yet seen to stop. */
	bool running() const { return output != nullptr; }

	/* Immediate, for OBS closing or the mobile canvas going away. */
	void forceStop();

	/* What the output has sent so far; false when there is no output. */
	bool counters(uint64_t *bytes, int *droppedFrames, int *totalFrames) const;

	/* The mobile canvas's video settings, its mix restored first if it was
	 * loaded without one. False when there is no mobile canvas. */
	static bool mobileVideoInfo(struct obs_video_info *ovi);

signals:
	void started();
	/* `failed` is true for anything but a stop that was asked for. */
	void stopped(bool failed, const QString &detail);

private:
	static void onOutputStart(void *data, calldata_t *params);
	static void onOutputStop(void *data, calldata_t *params);
	void release(bool settleCanvas = true);

	obs_output_t *output = nullptr;
	obs_service_t *service = nullptr;
	obs_encoder_t *videoEncoder = nullptr;
	obs_encoder_t *audioEncoder = nullptr;
	obs_canvas_t *canvas = nullptr;
	bool stopWanted = false;
};
