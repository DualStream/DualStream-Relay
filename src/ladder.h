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

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <obs.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Twitch dual format through the relay.
 *
 * Twitch dictates a ladder of renditions across the landscape and portrait
 * canvases, the plugin encodes every one of them, and all of them travel in
 * one MPEG-TS contribution over one SRT connection to the relay's landscape
 * ingest. The relay binds renditions by ascending video PID and hands them to
 * Twitch as one Enhanced Broadcasting session.
 *
 * This header is the boundary between the C output that carries the
 * contribution and the C++ side that knows the account, the canvases and the
 * dock. */

#define DSR_LADDER_OUTPUT_ID "dsr_ladder_output"
#define DSR_LADDER_MAX_RENDITIONS 10

struct dsr_ladder_rendition {
	/* 0 = landscape (OBS's own program), 1 = the portrait canvas. */
	int canvas_index;
	uint32_t width;
	uint32_t height;
	uint32_t fps_num;
	uint32_t fps_den;
	int bitrate_kbps;
	int keyint_sec;
	/* Twitch dictates the codec per rung: H.264, or HEVC where it wants
	 * one and the machine offered it. */
	bool hevc;
	/* The rung must close every GOP. A contribution plan asks for it on a
	 * rung serving a platform that segments on keyframes; Twitch's own
	 * ladder never does. */
	bool closed_gop;
};

/* One prepared ladder. Rendition order is the contract: index i travels on
 * video PID 0x200 + i and becomes Enhanced RTMP track i. */
struct dsr_ladder_spec {
	char config_id[128];
	struct dsr_ladder_rendition renditions[DSR_LADDER_MAX_RENDITIONS];
	size_t count;
};

/* Whether this build carries the multi-rendition output at all. */
bool dsr_ladder_available(void);

/* Set by the dock from everything it knows: signed in, an enabled Twitch
 * destination on both canvases, the portrait canvas on. The relay service
 * reads it when OBS asks which output to build for the next stream. */
void dsr_ladder_set_dual_format(bool wanted);
bool dsr_ladder_dual_format(void);

/* Whether the relay grants this account a contribution plan at all. Pushed
 * by the dock, which is the only thing that knows the account and the route,
 * and which hears about a change to either. */
void dsr_ladder_set_plans_allowed(bool allowed);
bool dsr_ladder_plans_allowed(void);

/* Whether the next stream should ask for a plan: granted, and the canvas
 * about to go out is one the relay cannot hand to every platform whole.
 * The canvas is read here rather than pushed, because nothing in OBS
 * announces a video settings change and a dock the user has closed is not
 * watching for one. */
bool dsr_ladder_plans_wanted(void);

/* Whether a Twitch destination takes the desktop canvas and nothing else
 * this session, and whether anything else takes that canvas too. Twitch
 * serves such a destination one rendition unless it is given a ladder, and
 * what that ladder can be depends on what shares the canvas: alone on it,
 * Twitch's own ladder is the whole layout; sharing it, the renditions have to
 * come from a plan, because every other destination on that canvas needs one
 * of its own. Pushed by the dock, the only thing that knows the
 * destinations. */
enum dsr_twitch_desktop {
	DSR_TWITCH_DESKTOP_NONE = 0,
	DSR_TWITCH_DESKTOP_SHARED,
	DSR_TWITCH_DESKTOP_ALONE,
};
void dsr_ladder_set_twitch_desktop(enum dsr_twitch_desktop state);
enum dsr_twitch_desktop dsr_ladder_twitch_desktop(void);

/* The video rate this contribution is meant to carry, kbps: the figure the
 * streamer set in OBS. That one encoder is the whole contribution today, so a
 * ladder held to the same figure leaves the upload where they put it instead
 * of asking Twitch for a ladder sized to nobody. Zero where the profile never
 * set one, which asks for whatever Twitch likes, as before. Pushed by the dock
 * as a stream starts, because nothing announces a settings change. */
void dsr_ladder_set_uplink_kbps(int kbps);
int dsr_ladder_uplink_kbps(void);

/* Whether the next stream needs the multi-rendition output at all, which is
 * any of the layouts. Read by the relay service as OBS sets the stream up. */
bool dsr_ladder_wanted(void);

/* Every press of Start Streaming opens a session; a reconnect does not. The
 * output prepares one ladder per session and keeps it across reconnects,
 * and this counter is how it tells the two apart. */
uint64_t dsr_ladder_begin_session(void);
uint64_t dsr_ladder_current_session(void);

/* Credentials for the prepare call, copied. Pushed by the dock whenever they
 * change, so the output's own thread never touches the account object. */
void dsr_ladder_set_auth(const char *api_base, const char *bearer);

/* What preparing a session's ladder came to. The stream starts whatever the
 * answer: a ladder that could not be had, in whole or in part, means less
 * goes to Twitch, never that Start Streaming fails. */
enum dsr_ladder_outcome {
	/* The spec holds the ladder Twitch dictated, both canvases. */
	DSR_LADDER_READY,
	/* The spec holds a ladder for the desktop canvas alone: either a
	 * Twitch destination takes that canvas by itself, or Twitch asked for
	 * a mobile picture this machine cannot encode and was asked again
	 * without the mobile canvas. */
	DSR_LADDER_DESKTOP_ONLY,
	/* No ladder: OBS's own encoder goes out alone this session. */
	DSR_LADDER_NONE,
	/* The start was called off while asking. */
	DSR_LADDER_ABORTED,
};

/* Ask the website for the ladder. Blocking, meant for the output's start
 * thread; abort_flag ends the wait early. Anything short of READY leaves a
 * note for the dock, in words fit for the streamer, saying what was left
 * out and why. */
enum dsr_ladder_outcome dsr_ladder_prepare(struct dsr_ladder_spec *out, const volatile bool *abort_flag);

/* Take a prepared configuration down again, because the session will not
 * send the ladder after all. Blocking, abortable like the prepare. */
void dsr_ladder_discard(const volatile bool *abort_flag);

/* Take down everything a prepare may have left on file, this plugin's
 * contribution plan as well as the configuration, because the session goes
 * out as one plain picture after all. Blocking, abortable like the prepare,
 * and done before the stream connects so the relay never builds the
 * session around renditions that will not arrive. */
void dsr_ladder_withdraw(const volatile bool *abort_flag);

/* The note the last prepare left for this session, empty when there is
 * none. Cleared when a session begins. */
size_t dsr_ladder_note(char *buf, size_t len);

/* Which H.264 encoder this session's plain stream went out on in place of
 * OBS's own, empty when it went out on OBS's own. Cleared when a session
 * begins. */
size_t dsr_ladder_encoder_note(char *buf, size_t len);

/* The encoders behind a ladder: one per rendition, on the right canvas, at
 * the right size, all keyframing together. Attached to the output in ladder
 * order. Freed by detach. */
struct dsr_ladder_encoders;
struct dsr_ladder_encoders *dsr_ladder_attach(obs_output_t *output, const struct dsr_ladder_spec *spec, char *error,
					      size_t error_len);
void dsr_ladder_detach(obs_output_t *output, struct dsr_ladder_encoders *set);

/* A plain stream goes out in H.264 whatever codec OBS's own stream encoder
 * makes: Twitch's plain ingest decodes H.264 alone, and the relay passes the
 * contribution's codec through. The H.264 encoder is held while it is on the
 * output, and OBS's own with it, which goes back if the H.264 one will not
 * start. A session it would not start in stays on OBS's own. */
struct dsr_plain_h264 {
	obs_encoder_t *encoder;
	obs_encoder_t *replaced;
	bool declined;
	uint64_t declined_session;
};

/* Called on every start of the desktop output, with whether the stream is
 * plain rather than a ladder. OBS puts its own encoder back in slot 0
 * whenever it sets a stream up, and leaves the swapped one there across its
 * reconnects. True when slot 0 now holds an encoder it did not hold before.
 * Where no H.264 encoder can be made, OBS's stays and the session note says
 * what that costs. */
bool dsr_plain_h264_keep(obs_output_t *output, struct dsr_plain_h264 *plain, bool wanted);

/* The output's encoders would not start with the H.264 encoder in slot 0:
 * OBS's own goes back there for the rest of the session. False when there
 * was nothing to give back. */
bool dsr_plain_h264_give_back(obs_output_t *output, struct dsr_plain_h264 *plain);
void dsr_plain_h264_release(struct dsr_plain_h264 *plain);

/* Let go of the encoders a finished session left on the stream output.
 * They point at the mobile canvas's video mix, so the canvas calls this
 * before that mix goes. An output that is not the ladder's, or one with a
 * session under way, is left alone. */
void dsr_ladder_output_forget_session(obs_output_t *output);

/* What the output is doing, for the dock. A prepared ladder leaves a
 * configuration on the website that must be removed once the session it
 * was made for is over. A fallback after the ladder was prepared, when its
 * encoders could not be made, is reported the same way a prepare that
 * fell short is. */
void dsr_ladder_report_active(size_t renditions, const struct dsr_ladder_spec *spec);
void dsr_ladder_report_fallback(const char *reason);
/* The contribution's keyframes carry no parameter sets, so the relay admits
 * none of its video. Said in the dock because the stream is live and sound
 * everywhere else it is measured. Holds until the next session begins. */
void dsr_ladder_report_no_parameter_sets(void);
bool dsr_ladder_parameter_sets_missing(void);
size_t dsr_ladder_active_renditions(void);

/* Whether what is on air is Twitch's own ladder for the desktop canvas
 * alone. It reads to a streamer as neither dual format nor a plan: one
 * platform, several qualities, one canvas. */
bool dsr_ladder_desktop_ladder_active(void);

/* The tallest and shortest rendition on air, for a dock that would rather
 * name the sizes than count them. False where the session carries one size,
 * or where the spec and the encoders disagreed about how many. */
bool dsr_ladder_active_heights(uint32_t *tallest, uint32_t *shortest);
void dsr_ladder_note_prepared(bool prepared);
bool dsr_ladder_prepared_pending(void);

#ifdef __cplusplus
}
#endif
