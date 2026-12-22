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
/* The mobile program on the relay without OBS's stream: Aitum Vertical has a
 * Stream button of its own, and what it starts may be the only thing going
 * out through the relay. The relay session is then the mobile program's, so
 * the claim, the polling and the end call follow it instead of OBS. */

#include "relay-dock.hpp"

#include <obs-module.h>
#include <plugin-support.h>

#include "../relay-output.h"
#include "../vertical-canvas.hpp"
#include "dsr-ui-common.hpp"

/* Keep the vertical side current on whether anything wants the portrait
 * canvas on its own ingest; it gates the second output. A Twitch destination
 * on both canvases is served from the landscape contribution as dual format.
 * Publishing straight to an RTMP server is what an account without a
 * subscription gets instead of the relay. */
void RelayDock::tellMobile(bool directAllowed)
{
	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (!vertical)
		return;
	bool portrait = false;
	bool dual = false;
	for (const DsrDestination &dest : destinations->list()) {
		if (!dest.enabled)
			continue;
		portrait = portrait || dest.fromMobileIngest();
		dual = dual || (dest.platform == QLatin1String("twitch") && dest.canvas == QLatin1String("both"));
	}
	vertical->setHasPortraitDestinations(portrait);
	vertical->setHasDualFormatDestination(dual);
	vertical->setDirectAllowed(directAllowed);
}

/* Whether the mobile program is on the relay, or on its way there, with OBS's
 * stream not part of it. */
bool RelayDock::mobileAlone() const
{
	const VerticalCanvas *vertical = VerticalCanvas::instance();
	return vertical && vertical->solo() != VerticalCanvas::Solo::Off && !vertical->streamOnRelay();
}

void RelayDock::startMobile()
{
	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (!vertical || !auth->signedIn() || vertical->publishing() || vertical->solo() != VerticalCanvas::Solo::Off)
		return;
	/* OBS's own stream is going through the relay and takes the mobile
	 * program along as soon as a destination wants it. Reading the target
	 * again brings back one that ran out of reconnects. */
	if (dsr_stream_on_relay()) {
		fetchIngestTarget(nullptr);
		return;
	}

	obs_log(LOG_INFO, "mobile program asked for by itself");
	mobileSession = true;
	vertical->askSolo();
	auth->ensureFreshToken();
	pushLadderAuth();
	status->claimLive(true);
	/* Read again for every start, since the ingest key can be changed from
	 * the web and nothing else refreshes it while the dock is closed. */
	fetchIngestTarget([this](bool ok) {
		VerticalCanvas *canvas = VerticalCanvas::instance();
		if (!canvas || canvas->solo() != VerticalCanvas::Solo::Asked)
			return;
		if (ok || targetUsable())
			canvas->startSolo();
		else
			canvas->stopSolo(dsrText("Aitum.Offline"));
	});
}

void RelayDock::stopMobile()
{
	if (!mobileAlone())
		return;
	/* Before the video drops, so the relay ends the session instead of
	 * holding every platform on the standby screen. There is none yet while
	 * the start is still being prepared, and a stream OBS is connecting to
	 * the relay takes the open one over. */
	VerticalCanvas *vertical = VerticalCanvas::instance();
	if (auth->signedIn() && vertical->solo() == VerticalCanvas::Solo::On && !dsr_stream_on_relay())
		status->requestEnd();
	vertical->stopSolo();
}

void RelayDock::mobilePublishMoved()
{
	const VerticalCanvas *vertical = VerticalCanvas::instance();
	if (mobileSession && vertical && !dsr_stream_on_relay()) {
		if (vertical->solo() == VerticalCanvas::Solo::Off && !vertical->publishing()) {
			mobileSession = false;
			status->setLivePolling(obs_frontend_streaming_active());
			/* It went down by itself, out of reconnects. */
			if (auth->signedIn() && status->hasSession() && !status->ending())
				status->requestEnd();
			status->releaseLive();
		} else if (vertical->onRelay()) {
			status->setLivePolling(true);
			status->pollNow();
		}
	}
	refreshUi();
}
