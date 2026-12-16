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

/* What the dock says when something stands between OBS and the relay: a
 * setup the relay cannot carry, a connected account working against the
 * route, a stream with nowhere to go, and why the last one ended. */

#include "relay-dock.hpp"

#include <obs-module.h>

#include <cstring>

#include "../relay-limits.h"
#include "dsr-ui-common.hpp"

namespace {

/* Whether the next stream runs on this plugin's own output, which sends a
 * plain stream in H.264 whatever OBS's stream encoder makes and a ladder on
 * encoders of its own. OBS's own output sends that encoder's codec. */
bool ownOutputCarriesStream()
{
	obs_service_t *service = obs_frontend_get_streaming_service();
	const char *type = service ? obs_service_get_preferred_output_type(service) : nullptr;
	return type && strcmp(type, DSR_LADDER_OUTPUT_ID) == 0;
}

} // namespace

/* How long a live stream may show no session before it is worth saying. The
 * session row appears within a second or two of the publish; this is wide
 * enough that a slow go-live or one status poll going missing never raises
 * it, and short enough that nobody streams to nowhere for long. */
static const qint64 kNoSessionGraceMs = 30 * 1000;

QString RelayDock::publishingWithoutSessionNote() const
{
	if (!auth->signedIn() || !dsr_route_is_relay() || !obs_frontend_streaming_active())
		return QString();
	/* An unreachable status API cannot tell a missing session from an
	 * unanswered question, and saying the stream is lost on the strength
	 * of an outage would be worse than saying nothing. */
	if (!status->reachable() || status->hasSession() || status->ending())
		return QString();
	if (localStreamStartMs == 0 ||
	    QDateTime::currentMSecsSinceEpoch() - localStreamStartMs < kNoSessionGraceMs)
		return QString();
	return dsrText("Warning.StreamNotOnThisAccount");
}

QString RelayDock::blockingSetupIssue() const
{
	if (!dsr_route_is_relay())
		return QString();

	/* The relay takes H.264 video with AAC audio and nothing else. OBS
	 * will refuse to start on AV1 by itself, but it will happily send
	 * HEVC or Opus over SRT, the relay's pipeline decodes neither, and
	 * every platform then sits on the standby screen while OBS reports a
	 * healthy stream. Better said before the stream starts than
	 * discovered from the platforms. This plugin's own output never sends
	 * OBS's encoder in another codec, so there is nothing to say there. */
	char *codec = dsr_get_stream_video_codec();
	if (codec) {
		const QString name = QString::fromUtf8(codec);
		bfree(codec);
		if (name != QLatin1String("h264") && !ownOutputCarriesStream())
			return QString(dsrText("Warning.VideoCodec")).arg(name.toUpper());
	}

	char *audio = dsr_get_stream_audio_codec();
	if (audio) {
		const QString name = QString::fromUtf8(audio);
		bfree(audio);
		if (name != QLatin1String("aac"))
			return QString(dsrText("Warning.AudioCodec")).arg(name.toUpper());
	}

	/* Twitch dictates its ladder and takes whole-number frame rates only.
	 * Dual format has nothing to fall back on and is worth stopping for.
	 * A destination on the desktop canvas quietly gets the one rendition
	 * it always got, and the session note says so afterwards, so there is
	 * nothing to hold up a start for. */
	if (ladderWanted()) {
		struct obs_video_info video;
		if (obs_get_video_info(&video) && video.fps_den > 0 && video.fps_num % video.fps_den != 0) {
			const double fps = (double)video.fps_num / (double)video.fps_den;
			return QString(dsrText("Warning.FractionalFps")).arg(QString::number(fps, 'f', 2));
		}
	}

	/* The relay's own gates. A keyframe more than a few seconds apart or a
	 * bitrate over the refusal line drops the stream to the relay's
	 * re-encode for the whole session. Where the relay service gets to set
	 * a figure at stream start nothing needs saying; where the profile
	 * runs its own, that figure is what gets checked. */
	const struct dsr_canvas_limits &limits = dsr_limits_get()->landscape;
	struct dsr_encoder_settings encoder;
	if (!dsr_encoder_read(&encoder))
		return QString();

	if (!dsr_route_applies_bitrate_cap() && encoder.video_bitrate_kbps > limits.unfit_kbps)
		return QString(dsrText("Warning.BitrateTooHigh")).arg(encoder.video_bitrate_kbps).arg(limits.unfit_kbps);

	if (!dsr_route_applies_keyint() && encoder.advanced &&
	    (encoder.keyint_sec <= 0 || encoder.keyint_sec > limits.keyint_max_sec)) {
		const QString interval = encoder.keyint_sec <= 0 ? dsrText("Warning.KeyintAuto")
								 : QString::number(encoder.keyint_sec);
		return QString(dsrText("Warning.KeyintTooLong")).arg(interval).arg(limits.keyint_sec);
	}

	return QString();
}

/* A connected account overwrites the relay key at every stream start. The
 * repair at the streaming-starting event undoes that, so it is a note rather
 * than a blocker, but it stays worth a word: the account also points other
 * OBS behavior (bandwidth tests, stream pages) at itself, and disconnecting
 * it removes the tug of war entirely. */
QString RelayDock::connectedAccountNote() const
{
	if (!dsr_route_is_relay())
		return QString();

	char *account = dsr_get_connected_account();
	if (!account)
		return QString();
	const QString name = QString::fromUtf8(account);
	bfree(account);
	return QString(dsrText("Warning.ConnectedAccount")).arg(name);
}

/* Why the last stream ended, when it ended on an error. The stop code and
 * the transport's own message are captured on the output's stop signal; the
 * code maps to a plain sentence and the message rides along verbatim, since
 * it is the most specific fact available. */
QString RelayDock::streamStopNotice() const
{
	/* The watch follows whatever output OBS started, which is not always
	 * one this plugin pointed anywhere. Reporting a stream that went
	 * straight to a platform would name the relay for a refusal it had no
	 * part in. */
	if (!dsr_route_is_relay())
		return QString();

	int code = 0;
	char *errorRaw = NULL;
	if (!dsr_stream_last_stop(&code, &errorRaw))
		return QString();

	const QString detail = QString::fromUtf8(errorRaw ? errorRaw : "");
	bfree(errorRaw);

	const char *reasonKey;
	switch (code) {
	case OBS_OUTPUT_CONNECT_FAILED:
	case OBS_OUTPUT_BAD_PATH:
		reasonKey = "StreamStop.ConnectFailed";
		break;
	case OBS_OUTPUT_DISCONNECTED:
		reasonKey = "StreamStop.Disconnected";
		break;
	case OBS_OUTPUT_INVALID_STREAM:
	case OBS_OUTPUT_UNSUPPORTED:
		reasonKey = "StreamStop.InvalidStream";
		break;
	case OBS_OUTPUT_ENCODE_ERROR:
		reasonKey = "StreamStop.EncodeError";
		break;
	default:
		reasonKey = "StreamStop.Error";
		break;
	}

	return QString(dsrText("Warning.StreamStopped")).arg(dsrText(reasonKey)).arg(detail).trimmed();
}
