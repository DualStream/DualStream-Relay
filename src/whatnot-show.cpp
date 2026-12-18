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

#include "whatnot-show.hpp"

#include <QMetaObject>

#include <obs-module.h>
#include <plugin-support.h>

#include "encoder-choice.hpp"
#include "relay-limits.h"
#include "uplink-test.hpp"
#include "vertical-audio.hpp"
#include "vertical-canvas.hpp"

WhatnotShow::WhatnotShow(QObject *parent) : QObject(parent) {}

WhatnotShow::~WhatnotShow()
{
	forceStop();
}

bool WhatnotShow::start(const QString &server, const QString &bearerToken, const WhatnotPicture &picture,
			QString *error)
{
	if (output) {
		*error = QString::fromUtf8(obs_module_text("Whatnot.Error.AlreadyLive"));
		return false;
	}

	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (!vertical || !vertical->mobileAvailable()) {
		*error = QString::fromUtf8(obs_module_text("Whatnot.Error.NoMobile"));
		return false;
	}
	vertical->ensureVideo();
	canvas = vertical->mobileCanvasRef();
	video_t *video = canvas ? obs_canvas_get_video(canvas) : nullptr;
	if (!video) {
		obs_log(LOG_WARNING, "whatnot show not started: the mobile canvas has no video mix");
		release();
		*error = QString::fromUtf8(obs_module_text("Whatnot.Error.NoMobile"));
		return false;
	}

	obs_data_t *serviceSettings = obs_data_create();
	obs_data_set_string(serviceSettings, "server", server.toUtf8().constData());
	obs_data_set_string(serviceSettings, "bearer_token", bearerToken.toUtf8().constData());
	service = obs_service_create_private("whip_custom", "dsr_whatnot_service", serviceSettings);
	obs_data_release(serviceSettings);

	/* The same figures the mobile program goes to the relay at. The WHIP
	 * service then takes the B-frames out and repeats the headers, which
	 * is what a WebRTC peer needs. */
	const struct dsr_canvas_limits &limits = dsr_limits_get()->portrait;
	obs_data_t *videoSettings = obs_data_create();
	obs_data_set_int(videoSettings, "bitrate", dsrPortraitVideoKbps());
	obs_data_set_int(videoSettings, "keyint_sec", limits.keyint_sec);
	obs_data_t *audioSettings = obs_data_create();
	obs_data_set_int(audioSettings, "bitrate", limits.audio_kbps);
	if (service)
		obs_service_apply_encoder_settings(service, videoSettings, audioSettings);

	/* The mobile program's own audio, as the relay publish takes it:
	 * Aitum's canvas mixes into the stream's track, ours has one of its
	 * own. */
	const int mixer = vertical->deferring() ? dsrStreamAudioMixer() : dsrVerticalAudioTrack().mixer;
	const char *encoderId = dsrPickH264EncoderId();
	videoEncoder = obs_video_encoder_create(encoderId, "dsr_whatnot_video", videoSettings, nullptr);
	audioEncoder = obs_audio_encoder_create("ffmpeg_opus", "dsr_whatnot_audio", audioSettings, (size_t)mixer,
						nullptr);
	obs_data_release(videoSettings);
	obs_data_release(audioSettings);

	output = obs_output_create("whip_output", "dsr_whatnot_output", nullptr, nullptr);
	if (!service || !videoEncoder || !audioEncoder || !output) {
		obs_log(LOG_ERROR, "whatnot show could not be built (encoder %s)", encoderId);
		release();
		*error = QString::fromUtf8(obs_module_text("Whatnot.Error.Build"));
		return false;
	}

	obs_encoder_set_video(videoEncoder, video);
	obs_encoder_set_audio(audioEncoder, obs_get_audio());
	if (picture.width && picture.height)
		obs_encoder_set_scaled_size(videoEncoder, picture.width, picture.height);
	if (picture.fpsDivisor > 1 && !obs_encoder_set_frame_rate_divisor(videoEncoder, picture.fpsDivisor))
		obs_log(LOG_WARNING, "whatnot show keeps the canvas frame rate: divisor %u refused",
			picture.fpsDivisor);
	obs_output_set_video_encoder(output, videoEncoder);
	obs_output_set_audio_encoder(output, audioEncoder, 0);
	obs_output_set_service(output, service);
	signal_handler_t *handler = obs_output_get_signal_handler(output);
	signal_handler_connect(handler, "start", onOutputStart, this);
	signal_handler_connect(handler, "stop", onOutputStop, this);

	stopWanted = false;
	UplinkTest::stopForOutput();
	if (!obs_output_start(output)) {
		const char *reason = obs_output_get_last_error(output);
		obs_log(LOG_WARNING, "whatnot show failed to start: %s", reason ? reason : "no reason given");
		*error = reason && *reason ? QString::fromUtf8(reason)
					   : QString::fromUtf8(obs_module_text("Whatnot.Error.Build"));
		release();
		return false;
	}

	obs_log(LOG_INFO, "whatnot show connecting (%s, %d kbps, audio track %d)", encoderId, dsrPortraitVideoKbps(),
		mixer + 1);
	return true;
}

void WhatnotShow::stop()
{
	if (!output)
		return;
	if (obs_output_active(output))
		obs_output_stop(output);
	else
		stopWanted = true;
}

void WhatnotShow::forceStop()
{
	if (output && obs_output_active(output))
		obs_output_force_stop(output);
	release(false);
}

bool WhatnotShow::counters(uint64_t *bytes, int *droppedFrames, int *totalFrames) const
{
	if (!output)
		return false;
	*bytes = obs_output_get_total_bytes(output);
	*droppedFrames = obs_output_get_frames_dropped(output);
	*totalFrames = obs_output_get_total_frames(output);
	return true;
}

bool WhatnotShow::mobileVideoInfo(struct obs_video_info *ovi)
{
	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (!vertical || !vertical->mobileAvailable())
		return false;
	vertical->ensureVideo();
	obs_canvas_t *mobile = vertical->mobileCanvasRef();
	const bool known = mobile && obs_canvas_get_video_info(mobile, ovi);
	if (mobile)
		obs_canvas_release(mobile);
	return known;
}

/* Both arrive on libobs threads and are carried over to this object's
 * thread, where the output may be released. */
void WhatnotShow::onOutputStart(void *data, calldata_t *)
{
	WhatnotShow *self = static_cast<WhatnotShow *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (!self->output)
				return;
			if (self->stopWanted) {
				obs_output_stop(self->output);
				return;
			}
			obs_log(LOG_INFO, "whatnot show is live");
			emit self->started();
		},
		Qt::QueuedConnection);
}

void WhatnotShow::onOutputStop(void *data, calldata_t *params)
{
	WhatnotShow *self = static_cast<WhatnotShow *>(data);
	const int code = (int)calldata_int(params, "code");
	const char *reason = self->output ? obs_output_get_last_error(self->output) : nullptr;
	const QString detail = reason ? QString::fromUtf8(reason) : QString();
	QMetaObject::invokeMethod(
		self,
		[self, code, detail]() {
			if (!self->output)
				return;
			const bool failed = code != OBS_OUTPUT_SUCCESS;
			if (failed)
				obs_log(LOG_WARNING, "whatnot show stopped with code %d: %s", code,
					detail.isEmpty() ? "no reason given" : detail.toUtf8().constData());
			else
				obs_log(LOG_INFO, "whatnot show stopped");
			self->release();
			emit self->stopped(failed, detail);
		},
		Qt::QueuedConnection);
}

void WhatnotShow::release(bool settleCanvas)
{
	if (output) {
		signal_handler_t *handler = obs_output_get_signal_handler(output);
		signal_handler_disconnect(handler, "start", onOutputStart, this);
		signal_handler_disconnect(handler, "stop", onOutputStop, this);
		obs_output_release(output);
		output = nullptr;
	}
	if (videoEncoder) {
		obs_encoder_release(videoEncoder);
		videoEncoder = nullptr;
	}
	if (audioEncoder) {
		obs_encoder_release(audioEncoder);
		audioEncoder = nullptr;
	}
	if (service) {
		obs_service_release(service);
		service = nullptr;
	}
	if (canvas) {
		obs_canvas_release(canvas);
		canvas = nullptr;
	}
	stopWanted = false;
	/* The mobile canvas may have been waiting for this output to let go
	 * of its mix. Not while OBS is closing, when the canvas is on its way
	 * out too. */
	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (settleCanvas && vertical)
		vertical->retryDeferredWork();
}
