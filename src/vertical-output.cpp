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

/* The portrait publish. Split from the canvas manager because scene
 * management and encoding share nothing but the canvas pointer. */

#include "vertical-canvas.hpp"

#include <QMetaObject>

#include <algorithm>
#include <cstring>

#include <obs-module.h>
#include <plugin-support.h>

#include "encoder-choice.hpp"
#include "ladder.h"
#include "relay-host.h"
#include "relay-limits.h"
#include "relay-output.h"
#include "uplink-law.h"
#include "ui/dsr-ui-common.hpp"
#include "uplink-test.hpp"
#include "vertical-audio.hpp"

namespace {

const int kReconnectRetries = 25;
const int kReconnectDelaySec = 2;

/* Beside OBS's stream the portrait program goes to the box that stream is
 * on: one session carries both canvases, and a session lives on one box. The
 * target may have been read again since and name another. */
QString relayServerBesideStream(const QString &target)
{
	char *current = dsr_route_current_server();
	const QString server = dsr_ingest_same(current, target.toUtf8().constData()) ? QString::fromUtf8(current)
										     : target;
	bfree(current);
	return server;
}

void onOutputReconnect(void *, calldata_t *)
{
	dsr_stream_note_reconnect();
}

} // namespace

/* Portrait is the same pixel count rotated, so it goes out at the bitrate the
 * desktop stream is tuned to, as the desktop app does; the relay's figure for
 * the canvas is the ceiling. The uplink then carries twice the desktop rate
 * with both canvases on, not the desktop rate plus a fixed 6000, which no
 * ordinary upload takes. On the relay that is the most it sends; the upload
 * budget holds it lower when the line needs it to. */
int dsrPortraitVideoKbps()
{
	const struct dsr_canvas_limits &limits = dsr_limits_get()->portrait;
	const int desktopKbps = dsr_get_configured_bitrate_kbps();
	return desktopKbps > 0 ? std::min(desktopKbps, limits.video_kbps) : limits.video_kbps;
}

/* A mobile program already on the relay by itself is on the line when OBS's
 * stream measures it, so there is nothing more to leave room for. */
int VerticalCanvas::plannedRelayKbps() const
{
	if (!mobileAvailable() || !hasPortraitDests || soloState == Solo::On)
		return 0;
	return dsrPortraitVideoKbps();
}

/* obs_output_start returning true only means the request was accepted. The
 * output is not on air until it has connected, which is what this announces,
 * so nothing has to guess from a return value that arrives too early. */
void VerticalCanvas::onOutputStarted(void *data, calldata_t *)
{
	VerticalCanvas *self = static_cast<VerticalCanvas *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (self->directPublish)
				self->setDirectPhase(DirectPhase::Live);
			self->connected = self->publishing();
			emit self->publishingChanged(true);
			emit self->relayPublishMoved();
		},
		Qt::QueuedConnection);
}

void VerticalCanvas::onOutputStopped(void *data, calldata_t *cd)
{
	VerticalCanvas *self = static_cast<VerticalCanvas *>(data);
	const bool failed = calldata_int(cd, "code") != OBS_OUTPUT_SUCCESS;
	const QString error = QString::fromUtf8(calldata_string(cd, "last_error"));
	QMetaObject::invokeMethod(
		self,
		[self, failed, error]() {
			if (failed && !self->directPublish)
				self->problem = error.isEmpty() ? dsrText("Mobile.RelayStopped") : error;
			self->soloState = Solo::Off;
			self->releaseOutput();
			emit self->relayPublishMoved();
			/* The canvas's mix is idle again, which is what a deferred
			 * replacement was waiting for. */
			self->retryDeferredWork();
		},
		Qt::QueuedConnection);
}

/* Start the relay publish once everything it needs is true: the canvas exists,
 * the target is known, and either it was asked for by itself or OBS is
 * streaming, the landscape output points at the relay and an enabled
 * destination takes the portrait canvas. Called from every place one of those
 * can flip, so a destination enabled mid-stream still brings the portrait
 * feed up. */
void VerticalCanvas::maybeStartOutput()
{
	if (!mobileAvailable() || publishing())
		return;
	if (portraitServer.isEmpty() || portraitKey.isEmpty())
		return;
	const bool withStream = hasPortraitDests && obs_frontend_streaming_active() && dsr_route_is_relay();
	if (!withStream && soloState != Solo::On)
		return;

	startOutput(withStream ? relayServerBesideStream(portraitServer) : portraitServer, portraitKey, true);
}

void VerticalCanvas::askSolo()
{
	if (publishing() || soloState != Solo::Off)
		return;
	problem.clear();
	soloState = Solo::Asked;
	emit relayPublishMoved();
}

void VerticalCanvas::startSolo()
{
	if (soloState != Solo::Asked)
		return;
	soloState = Solo::On;
	maybeStartOutput();
	if (!publishing())
		stopSolo(dsrText("Mobile.RelayNotStarted"));
}

/* While OBS's stream is on the relay as well, the mobile program belongs to
 * that stream and stays with it. */
void VerticalCanvas::stopSolo(const QString &why)
{
	if (soloState == Solo::Off)
		return;
	soloState = Solo::Off;
	problem = why;
	if (!streamCarried)
		stopOutput(false);
	emit relayPublishMoved();
}

void VerticalCanvas::streamStarted()
{
	streamCarried = dsr_route_is_relay();
	maybeStartOutput();
	emit relayPublishMoved();
}

/* OBS's stream takes the relay publish with it, unless the mobile program is
 * on the relay by itself and that stream went somewhere else. */
void VerticalCanvas::streamStopping()
{
	if (soloState != Solo::Off && !streamCarried)
		return;
	soloState = Solo::Off;
	stopOutput(false);
}

/* A stream OBS ended by itself, its reconnects run out, raises no stopping
 * event first. The relay publish goes with it; a direct one runs on its
 * own. */
void VerticalCanvas::streamStopped()
{
	if (!directPublish)
		streamStopping();
	streamCarried = false;
	maybeStartOutput();
	emit relayPublishMoved();
}

/* Publish the portrait program straight to an RTMP server, with no relay in
 * the path and nothing required of OBS's own stream output. This is the only
 * way the portrait canvas can reach anywhere on its own: OBS's Start Streaming
 * always carries the main canvas, so a portrait-only destination has to be
 * driven from here. */
bool VerticalCanvas::startDirect(const QString &server, const QString &key)
{
	if (!mobileAvailable() || publishing() || server.isEmpty() || key.isEmpty())
		return false;

	/* Set after the attempt, because starting tears down any previous one
	 * and that teardown resets the phase. */
	if (!startOutput(server, key, false))
		return false;

	setDirectPhase(DirectPhase::Starting);
	return true;
}

void VerticalCanvas::stopDirect()
{
	if (directPhaseValue == DirectPhase::Idle)
		return;

	setDirectPhase(DirectPhase::Stopping);
	stopOutput(false);
}

void VerticalCanvas::setDirectPhase(DirectPhase phase)
{
	if (directPhaseValue == phase)
		return;
	directPhaseValue = phase;
	emit directPhaseChanged();
}

/* The publish itself, shared by both paths. Transport decides the muxer: the
 * relay speaks SRT, which rides MPEG-TS, and a plain RTMP server takes OBS's
 * own RTMP output. */
bool VerticalCanvas::startOutput(const QString &server, const QString &key, bool srt)
{
	ensureVideo();
	obs_canvas_t *source = mobileCanvasRef();
	video_t *video = source ? obs_canvas_get_video(source) : nullptr;
	if (!video) {
		if (source)
			obs_canvas_release(source);
		obs_log(LOG_WARNING, "portrait output skipped: canvas has no video mix");
		return false;
	}

	releaseOutput();
	outputCanvas = source;

	/* The relay publish runs on this plugin's own output, as the desktop
	 * stream does, so the two share one upload budget. A build without that
	 * output, and the direct RTMP publish, use OBS's own. */
#ifdef DSR_LADDER_OUTPUT
	const bool ownOutput = srt;
#else
	const bool ownOutput = false;
#endif

	obs_data_t *serviceSettings = obs_data_create();
	obs_data_set_string(serviceSettings, "server", server.toUtf8().constData());
	obs_data_set_string(serviceSettings, "key", key.toUtf8().constData());
	obs_data_set_bool(serviceSettings, "use_auth", false);
	service = obs_service_create_private(ownOutput ? DSR_SERVICE_ID : "rtmp_custom", "dsr_vertical_service",
					     serviceSettings);
	obs_data_release(serviceSettings);

	const struct dsr_canvas_limits &limits = dsr_limits_get()->portrait;
	const int videoKbps = dsrPortraitVideoKbps();
	obs_data_t *videoSettings = obs_data_create();
	obs_data_set_int(videoSettings, "bitrate", videoKbps);
	obs_data_set_int(videoSettings, "keyint_sec", limits.keyint_sec);

	obs_data_t *audioSettings = obs_data_create();
	obs_data_set_int(audioSettings, "bitrate", limits.audio_kbps);

	obs_service_apply_encoder_settings(service, videoSettings, audioSettings);
	/* OBS's custom service asks for these over SRT; the relay's own leaves
	 * the audio raw, which this plugin's muxer frames itself. */
	if (ownOutput)
		obs_data_set_bool(videoSettings, "repeat_headers", true);

	/* The vertical stream's own track, so a source switched off in the
	 * vertical sources panel is left out here and nowhere else. Aitum's
	 * canvas has no such panel and mixes its sources into every track, so
	 * its program carries the stream's audio. */
	const bool aitumAudio = deferring();
	const DsrVerticalAudioTrack track = aitumAudio ? DsrVerticalAudioTrack{dsrStreamAudioMixer(), false}
						       : dsrVerticalAudioTrack();
	const char *encoderId = dsrPickH264EncoderId();
	videoEncoder = obs_video_encoder_create(encoderId, "dsr_vertical_video", videoSettings, nullptr);
	audioEncoder = obs_audio_encoder_create("ffmpeg_aac", "dsr_vertical_audio", audioSettings, (size_t)track.mixer,
						nullptr);
	obs_data_release(videoSettings);
	obs_data_release(audioSettings);

	if (!videoEncoder || !audioEncoder) {
		obs_log(LOG_ERROR, "portrait encoders could not be created (%s)", encoderId);
		releaseOutput();
		return false;
	}
	const char *why = track.dedicated ? "" : " (shared with the stream; every track is in use)";
	if (aitumAudio)
		why = " (the stream's own, for Aitum's canvas)";
	obs_log(LOG_INFO, "portrait output takes audio track %d%s", track.mixer + 1, why);

	obs_encoder_set_video(videoEncoder, video);
	obs_encoder_set_audio(audioEncoder, obs_get_audio());

#ifdef DSR_LADDER_OUTPUT
	const char *outputType = ownOutput ? DSR_LADDER_OUTPUT_ID : "rtmp_output";
#else
	const char *outputType = srt ? "ffmpeg_mpegts_muxer" : "rtmp_output";
#endif
	obs_data_t *outputSettings = obs_data_create();
	obs_data_set_int(outputSettings, "leg", DSR_UPLINK_MOBILE);
	obs_data_set_bool(outputSettings, "solo", soloState == Solo::On && !streamCarried);
	output = obs_output_create(outputType, "dsr_vertical_output", outputSettings, nullptr);
	obs_data_release(outputSettings);
	if (!output) {
		obs_log(LOG_ERROR, "portrait output could not be created");
		releaseOutput();
		return false;
	}

	obs_output_set_video_encoder(output, videoEncoder);
	obs_output_set_audio_encoder(output, audioEncoder, 0);
	obs_output_set_service(output, service);
	/* Mirrors the frontend's own defaults; reconnecting is what lets a
	 * dropped uplink resume into the relay's protection window. */
	obs_output_set_reconnect_settings(output, kReconnectRetries, kReconnectDelaySec);
	signal_handler_connect(obs_output_get_signal_handler(output), "start", onOutputStarted, this);
	signal_handler_connect(obs_output_get_signal_handler(output), "stop", onOutputStopped, this);
	signal_handler_connect(obs_output_get_signal_handler(output), "reconnect", onOutputReconnect, nullptr);
	signal_handler_connect(obs_output_get_signal_handler(output), "reconnect_success", onOutputReconnect, nullptr);

	/* Set after releaseOutput above, which clears it: the teardown runs as
	 * part of starting, so recording the kind any earlier loses it. */
	directPublish = !srt;

	UplinkTest::stopForOutput();
	if (!obs_output_start(output)) {
		obs_log(LOG_WARNING, "portrait output failed to start: %s", obs_output_get_last_error(output));
		releaseOutput();
		return false;
	}

	obs_log(LOG_INFO, "portrait output starting (%s, %d kbps)", encoderId, videoKbps);
	if (srt) {
		problem.clear();
		emit relayPublishMoved();
	}
	return true;
}

void VerticalCanvas::stopOutput(bool force)
{
	if (!output)
		return;
	if (force) {
		obs_output_force_stop(output);
	} else if (obs_output_active(output)) {
		obs_output_stop(output);
	} else {
		/* Not on air yet, so no stop signal is coming to unwind this.
		 * Tear it down here rather than wait for one that never
		 * arrives. */
		releaseOutput();
	}
}

void VerticalCanvas::releaseOutput()
{
	if (output && obs_output_active(output))
		obs_output_force_stop(output);

	if (output) {
		signal_handler_disconnect(obs_output_get_signal_handler(output), "start", onOutputStarted, this);
		signal_handler_disconnect(obs_output_get_signal_handler(output), "stop", onOutputStopped, this);
		signal_handler_disconnect(obs_output_get_signal_handler(output), "reconnect", onOutputReconnect,
					  nullptr);
		signal_handler_disconnect(obs_output_get_signal_handler(output), "reconnect_success", onOutputReconnect,
					  nullptr);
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
	if (outputCanvas) {
		obs_canvas_release(outputCanvas);
		outputCanvas = nullptr;
	}

	directPublish = false;
	connected = false;
	setDirectPhase(DirectPhase::Idle);
	emit publishingChanged(false);
}

/* The canvas is going, and everything encoding from it with it. */
void VerticalCanvas::dropOutput()
{
	soloState = Solo::Off;
	stopOutput(true);
	releaseOutput();
	emit relayPublishMoved();
}
