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

/* The encoders behind a Twitch ladder. One per rendition, on the canvas the
 * rendition belongs to, scaled on the GPU to the rendition's size, all in
 * one encoder group so every rendition's keyframes land on the same frame.
 * They replace OBS's own stream encoder on the output for the session, in
 * ladder order, and go away with it. */

#include "ladder.h"

#include <QString>

#include <cmath>
#include <cstdio>
#include <cstring>

#include <obs-module.h>
#include <plugin-support.h>
#include <util/dstr.h>

#include "encoder-choice.hpp"
#include "ladder-internal.hpp"
#include "relay-limits.h"
#include "vertical-canvas.hpp"

struct dsr_ladder_encoders {
	obs_encoder_group_t *group = nullptr;
	obs_encoder_t *encoders[DSR_LADDER_MAX_RENDITIONS] = {};
	size_t count = 0;
	/* The mobile canvas the portrait rungs read, held so its mix outlives
	 * them even when the canvas is Aitum's. */
	obs_canvas_t *portrait = nullptr;
};

namespace {

/* The mix a canvas index names. Canvas 0 is OBS's program; canvas 1 is the
 * mobile canvas, Aitum's or ours. */
video_t *canvasVideo(int canvasIndex, obs_video_info &info, dsr_ladder_encoders *set)
{
	if (canvasIndex == 0)
		return obs_get_video_info(&info) ? obs_get_video() : nullptr;

	if (!set->portrait) {
		VerticalCanvas *vertical = VerticalCanvas::instance();
		set->portrait = vertical ? vertical->mobileCanvasRef() : nullptr;
	}
	if (!set->portrait)
		return nullptr;
	return obs_canvas_get_video_info(set->portrait, &info) ? obs_canvas_get_video(set->portrait) : nullptr;
}

/* The encoder type OBS's own stream encoder uses, when it is an H.264 one,
 * so every rendition runs on the same hardware the user already picked. */
const char *h264EncoderIdFor(obs_output_t *output)
{
	obs_encoder_t *primary = obs_output_get_video_encoder2(output, 0);
	const char *id = primary ? obs_encoder_get_id(primary) : nullptr;
	const char *codec = id ? obs_get_encoder_codec(id) : nullptr;
	if (codec && strcmp(codec, "h264") == 0)
		return id;
	return dsrPickH264EncoderId();
}

/* The rate OBS's own stream encoder sends, read the way the relay service
 * reads it at stream start: target quality at its cap, and a quality mode,
 * which sends no rate of its own, at the rate the relay is tuned for. Never
 * above what the relay serves its platforms at. */
long long plainRateKbps(obs_data_t *from, const dsr_canvas_limits &limits)
{
	const char *rateControl = obs_data_get_string(from, "rate_control");
	long long kbps = obs_data_get_int(from, "bitrate");
	if (astrcmpi(rateControl, "CQVBR") == 0 && obs_data_get_int(from, "max_bitrate") > 0)
		kbps = obs_data_get_int(from, "max_bitrate");
	const bool quality = astrcmpi(rateControl, "CQP") == 0 || astrcmpi(rateControl, "CRF") == 0 ||
			     astrcmpi(rateControl, "ICQ") == 0 || astrcmpi(rateControl, "Lossless") == 0;
	if (quality || kbps <= 0)
		kbps = limits.video_kbps;
	return kbps > limits.cap_kbps ? limits.cap_kbps : kbps;
}

/* H.264 goes out as 8-bit 4:2:0 SDR. A canvas in any other format, or in
 * HDR, is converted for this encoder alone on the GPU, which OBS does only
 * for an encoder that scales there; NVENC refuses to open on such a canvas
 * otherwise. True when the canvas needed it. */
bool convertForH264(obs_encoder_t *encoder)
{
	const video_output_info *canvas = video_output_get_info(obs_get_video());
	if (!canvas)
		return false;
	const bool hdr = canvas->colorspace == VIDEO_CS_2100_PQ || canvas->colorspace == VIDEO_CS_2100_HLG;
	if (!hdr && (canvas->format == VIDEO_FORMAT_NV12 || canvas->format == VIDEO_FORMAT_I420))
		return false;
	obs_encoder_set_preferred_video_format(encoder, VIDEO_FORMAT_NV12);
	if (hdr)
		obs_encoder_set_preferred_color_space(encoder, VIDEO_CS_709);
	if (!obs_encoder_gpu_scaling_enabled(encoder))
		obs_encoder_set_gpu_scale_type(encoder, OBS_SCALE_BICUBIC);
	return true;
}

/* An H.264 encoder in the place of `source`, OBS's own stream encoder: its
 * rate, at constant bitrate, and its keyframe cadence where the relay's gate
 * allows it, with parameter sets on every keyframe; its size, scaling and
 * frame rate. The rest follows the encoder's defaults, as it does for the
 * ladder. Null when none could be made. */
obs_encoder_t *plainH264For(obs_encoder_t *source, const char *encoderId, bool &converted)
{
	const dsr_canvas_limits &limits = dsr_limits_get()->landscape;
	obs_data_t *from = obs_encoder_get_settings(source);
	const long long kbps = plainRateKbps(from, limits);
	long long keyint = obs_data_get_int(from, "keyint_sec");
	obs_data_release(from);
	if (keyint <= 0 || keyint > limits.keyint_max_sec)
		keyint = limits.keyint_sec;

	obs_data_t *settings = obs_data_create();
	obs_data_set_int(settings, "bitrate", kbps);
	obs_data_set_int(settings, "max_bitrate", kbps);
	obs_data_set_int(settings, "keyint_sec", keyint);
	obs_data_set_string(settings, "rate_control", "CBR");
	obs_data_set_string(settings, "profile", "high");
	obs_data_set_bool(settings, "repeat_headers", true);
	obs_encoder_t *encoder = obs_video_encoder_create(encoderId, "dsr_plain_h264", settings, nullptr);
	obs_data_release(settings);
	if (!encoder)
		return nullptr;

	obs_encoder_set_video(encoder, obs_get_video());
	if (obs_encoder_scaling_enabled(source))
		obs_encoder_set_scaled_size(encoder, obs_encoder_get_width(source), obs_encoder_get_height(source));
	if (obs_encoder_gpu_scaling_enabled(source))
		obs_encoder_set_gpu_scale_type(encoder, obs_encoder_get_scale_type(source));
	converted = convertForH264(encoder);
	const uint32_t divisor = obs_encoder_get_frame_rate_divisor(source);
	if (divisor > 1)
		obs_encoder_set_frame_rate_divisor(encoder, divisor);
	return encoder;
}

/* Said after whatever the session's note already says, such as why dual
 * format is off, and once however many times the stream reconnects. */
void addNote(const QString &text)
{
	char existing[2048];
	const QString note = dsr_ladder_note(existing, sizeof(existing)) ? QString::fromUtf8(existing) : QString();
	if (note.contains(text))
		return;
	dsrLadderSetNote(note.isEmpty() ? text : note + QLatin1Char(' ') + text);
}

void setError(char *error, size_t errorLen, const QString &text)
{
	if (!error || errorLen == 0)
		return;
	const QByteArray utf8 = text.toUtf8();
	strncpy(error, utf8.constData(), errorLen - 1);
	error[errorLen - 1] = '\0';
}

void release(dsr_ladder_encoders *set)
{
	for (size_t i = 0; i < set->count; i++)
		obs_encoder_release(set->encoders[i]);
	if (set->group)
		obs_encoder_group_destroy(set->group);
	if (set->portrait)
		obs_canvas_release(set->portrait);
	delete set;
}

} // namespace

struct dsr_ladder_encoders *dsr_ladder_attach(obs_output_t *output, const struct dsr_ladder_spec *spec, char *error,
					      size_t error_len)
{
	const char *h264Id = h264EncoderIdFor(output);
	const char *hevcId = dsrPickHevcEncoderId();
	dsr_ladder_encoders *set = new dsr_ladder_encoders;
	set->group = obs_encoder_group_create();

	for (size_t i = 0; i < spec->count; i++) {
		const dsr_ladder_rendition &rendition = spec->renditions[i];
		const char *encoderId = rendition.hevc ? hevcId : h264Id;
		if (!encoderId) {
			setError(error, error_len,
				 QString::fromUtf8(obs_module_text("Ladder.EncoderFailed")).arg("HEVC"));
			release(set);
			return nullptr;
		}

		obs_video_info info;
		video_t *video = canvasVideo(rendition.canvas_index, info, set);
		if (!video) {
			setError(error, error_len, QString::fromUtf8(obs_module_text("Ladder.CanvasMissing")));
			release(set);
			return nullptr;
		}

		/* Constant bitrate at the dictated figure, the keyframe cadence
		 * Twitch asked for, and parameter sets on every keyframe so a
		 * rendition can be joined at any of them. The rest follows the
		 * encoder's own defaults, as it does for the stream encoder. */
		obs_data_t *settings = obs_data_create();
		obs_data_set_int(settings, "bitrate", rendition.bitrate_kbps);
		obs_data_set_int(settings, "keyint_sec", rendition.keyint_sec);
		obs_data_set_string(settings, "rate_control", "CBR");
		obs_data_set_string(settings, "profile", rendition.hevc ? "main" : "high");
		obs_data_set_bool(settings, "repeat_headers", true);
		/* A rung serving a platform that segments on keyframes must not
		 * reference across one. x264 is the encoder that has to be told;
		 * NVENC, AMF and QSV emit an IDR at every keyframe already. */
		if (rendition.closed_gop && strcmp(encoderId, "obs_x264") == 0)
			obs_data_set_string(settings, "x264opts", "open-gop=0");

		char name[32];
		snprintf(name, sizeof(name), "dsr_ladder_%zu", i);
		obs_encoder_t *encoder = obs_video_encoder_create(encoderId, name, settings, nullptr);
		obs_data_release(settings);
		if (!encoder) {
			setError(error, error_len,
				 QString::fromUtf8(obs_module_text("Ladder.EncoderFailed")).arg(encoderId));
			release(set);
			return nullptr;
		}
		set->encoders[set->count++] = encoder;

		obs_encoder_set_video(encoder, video);
		if (rendition.width != info.output_width || rendition.height != info.output_height) {
			obs_encoder_set_scaled_size(encoder, rendition.width, rendition.height);
			obs_encoder_set_gpu_scale_type(encoder, OBS_SCALE_BICUBIC);
		}

		/* A rendition at a lower frame rate takes every Nth frame when
		 * the canvas rate is a whole multiple of it. */
		const double canvasFps = info.fps_den ? (double)info.fps_num / (double)info.fps_den : 0.0;
		const double renditionFps = rendition.fps_den ? (double)rendition.fps_num / (double)rendition.fps_den
							      : 0.0;
		if (canvasFps > 0.0 && renditionFps > 0.0 && canvasFps > renditionFps) {
			const double ratio = canvasFps / renditionFps;
			const uint32_t divisor = (uint32_t)std::llround(ratio);
			if (divisor > 1 && std::fabs(ratio - (double)divisor) < 0.01)
				obs_encoder_set_frame_rate_divisor(encoder, divisor);
		}

		if (!obs_encoder_set_group(encoder, set->group)) {
			setError(error, error_len, QString::fromUtf8(obs_module_text("Ladder.GroupFailed")));
			release(set);
			return nullptr;
		}
	}

	for (size_t i = 0; i < set->count; i++)
		obs_output_set_video_encoder2(output, set->encoders[i], i);

	obs_log(LOG_INFO, "dual format ladder attached: %zu renditions on %s%s%s", set->count, h264Id,
		hevcId ? " and " : "", hevcId ? hevcId : "");
	return set;
}

/* Runs on a start, while the output is inactive, so the slots take the
 * change. Slot 0 is left alone: OBS put its own stream encoder back there
 * when it set the stream up, and the next attach replaces it again. Every
 * slot above it is cleared, not only the ones this ladder used, so a shorter
 * ladder can never leave an earlier one's rendition behind. */
void dsr_ladder_detach(obs_output_t *output, struct dsr_ladder_encoders *set)
{
	if (!set)
		return;
	for (size_t i = 1; i < MAX_OUTPUT_VIDEO_ENCODERS; i++)
		obs_output_set_video_encoder2(output, nullptr, i);
	release(set);
}

bool dsr_plain_h264_keep(obs_output_t *output, struct dsr_plain_h264 *plain, bool wanted)
{
	obs_encoder_t *current = obs_output_get_video_encoder2(output, 0);
	if (!current || current == plain->encoder)
		return false;
	/* OBS set a stream up again and put its own encoder back, or a ladder
	 * took the slot: the encoder swapped in for an earlier stream is on
	 * the output no longer. */
	dsr_plain_h264_release(plain);
	const char *codec = wanted ? obs_encoder_get_codec(current) : nullptr;
	if (!codec || strcmp(codec, "h264") == 0)
		return false;
	if (plain->declined && plain->declined_session == dsr_ladder_current_session())
		return false;

	const QString from = QString::fromUtf8(codec).toUpper();
	const char *currentId = obs_encoder_get_id(current);
	const char *encoderId = dsrPickH264EncoderIdFor(currentId);
	bool converted = false;
	obs_encoder_t *encoder = plainH264For(current, encoderId, converted);
	if (!encoder) {
		/* OBS's encoder stays: the stream still reaches every platform
		 * that takes its codec, and the dock says which do not. */
		obs_log(LOG_WARNING, "plain stream stays on the %s stream encoder: no H.264 encoder could be made (%s)",
			codec, encoderId);
		addNote(QString::fromUtf8(obs_module_text("Ladder.PlainH264Failed")).arg(from));
		return false;
	}
	obs_log(LOG_INFO, "plain stream on %s in place of the %s stream encoder (%s)%s", encoderId, codec, currentId,
		converted ? ", converted to 8-bit SDR" : "");
	plain->encoder = encoder;
	plain->replaced = obs_encoder_get_ref(current);
	obs_output_set_video_encoder2(output, encoder, 0);

	QString note = QString::fromUtf8(obs_module_text("Ladder.PlainH264"))
			       .arg(from, QString::fromUtf8(obs_encoder_get_display_name(encoderId)));
	if (converted)
		note += QLatin1Char(' ') + QString::fromUtf8(obs_module_text("Ladder.PlainH264Converted"));
	dsrLadderSetEncoderNote(note);
	return true;
}

bool dsr_plain_h264_give_back(obs_output_t *output, struct dsr_plain_h264 *plain)
{
	if (!plain->encoder || !plain->replaced || obs_output_get_video_encoder2(output, 0) != plain->encoder)
		return false;
	const char *codec = obs_encoder_get_codec(plain->replaced);
	const char *why = obs_encoder_get_last_error(plain->encoder);
	obs_log(LOG_WARNING, "plain stream back on the %s stream encoder: %s would not start (%s)", codec,
		obs_encoder_get_id(plain->encoder), why ? why : "no reason given");
	const QString from = QString::fromUtf8(codec).toUpper();
	obs_output_set_video_encoder2(output, plain->replaced, 0);
	dsr_plain_h264_release(plain);
	plain->declined = true;
	plain->declined_session = dsr_ladder_current_session();
	dsrLadderSetEncoderNote(QString());
	addNote(QString::fromUtf8(obs_module_text("Ladder.PlainH264Failed")).arg(from));
	return true;
}

void dsr_plain_h264_release(struct dsr_plain_h264 *plain)
{
	obs_encoder_release(plain->encoder);
	obs_encoder_release(plain->replaced);
	plain->encoder = nullptr;
	plain->replaced = nullptr;
}
