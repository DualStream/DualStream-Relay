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

/* How the dock reacts to what happens around it: OBS's frontend events, the
 * end-stream hotkey, and clicks on the destination rows. */

#include "relay-dock.hpp"

#include <cstring>

#include <QDockWidget>
#include <QEventLoop>
#include <QMainWindow>
#include <QMetaObject>
#include <QMouseEvent>
#include <QTimer>

#include <obs-module.h>
#include <plugin-support.h>

#include "../aitum-canvas.hpp"
#include "../ladder.h"
#include "../relay-output.h"
#include "../relay-profile.h"
#include "../relay-update.hpp"
#include "../twitch-test.h"
#include "../vertical-canvas.hpp"
#ifdef DSR_LADDER_OUTPUT
#include "../uplink-session.h"
#endif
#include "dsr-ui-common.hpp"
#include "relay-dock-text.hpp"

/* A contribution plan the website still holds from an earlier go-live is the
 * layout the relay builds the next session around, whoever asked for it. This
 * stream is not sending one, so the plan has to go before it starts, or the
 * relay binds every destination to renditions that are not there and has to
 * take the program down again once the contribution proves it.
 *
 * Only ever this plugin's own plan: the request names the client, and the
 * website takes down nothing else, so a plan the desktop app is live on is
 * untouched. Asked only where the account could have stored one at all. */
void RelayDock::discardStalePlan()
{
	if (!auth->signedIn() || !dsr_route_is_relay())
		return;
	if (!dsr_ladder_plans_allowed() || dsr_ladder_plans_wanted())
		return;
	auth->del(QStringLiteral("/api/relay/program/prepare"), [](const DsrApiResult &) {});
}

/* Twitch Test Mode is put on the channels by the relay output, before it
 * connects. A stream OBS sends on its own output, as the RTMPS route does,
 * never gets that far and would go live. */
static bool twitchTestCarried()
{
	if (!dsr_twitch_test_wanted())
		return true;
	obs_service_t *service = obs_frontend_get_streaming_service();
	const char *type = service ? obs_service_get_preferred_output_type(service) : nullptr;
	return type && strcmp(type, DSR_LADDER_OUTPUT_ID) == 0;
}

void RelayDock::handleFrontendEvent(enum obs_frontend_event event)
{
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		/* Normally cleared at module load, before OBS built this
		 * profile's outputs; done again here for a profile that could
		 * not be read that early, with the restart note that entails. */
		if (dsr_route_is_relay())
			dsr_profile_clear_enhanced_broadcasting(true);
		firstRunShow();
		refreshAll();
		updates->ask();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING: {
		auth->ensureFreshToken();
		pushLadderAuth();
		/* The rate this profile is set to send. A Twitch ladder is held to
		 * it, so turning one on never asks the link for more than it was
		 * already carrying. Read here because a profile may have been
		 * edited since the dock last looked. */
		struct dsr_encoder_settings encoder;
		dsr_ladder_set_uplink_kbps(dsr_encoder_read(&encoder) ? encoder.video_bitrate_kbps : 0);
#ifdef DSR_LADDER_OUTPUT
		/* The mobile publish starts once this stream is up, on the same
		 * line, so the upload probe asks for both. */
		{
			VerticalCanvas *vertical = VerticalCanvas::instance();
			const int mobileKbps = vertical && dsr_route_is_relay() ? vertical->plannedRelayKbps() : 0;
			dsr_uplink_set_mobile_plan(mobileKbps > 0 ? (uint32_t)mobileKbps : 0);
		}
#endif
		discardStalePlan();
		if (dsr_route_is_relay())
			status->claimLive();
		dsr_ladder_begin_session();
		dsr_stream_watch_clear();
		dsr_stream_watch_arm();
		/* True only across this handler. OBS hands the service to the
		 * output the moment the event returns, so this is the last
		 * point at which writing the key is still safe. */
		streamStarting = true;
		/* OBS applies a connected account's own stream key to the
		 * service between the Start press and the output starting,
		 * silently replacing the relay key. This event lands after
		 * that write and before the connection opens, so it is the one
		 * moment the key can be put right for this stream. */
		repairStreamKey();
		/* Nothing may publish to the relay on a key this account
		 * cannot be shown to own. A key left behind by the previous
		 * account is accepted by the relay, opens a session under that
		 * account, and serves its destinations, so OBS reports a
		 * healthy stream that none of these destinations receives.
		 * The start is refused instead, and the fetch below brings
		 * back the key that makes the next one work. */
		/* Not knowing is not the same as knowing it is wrong. A
		 * profile whose key has never been checked against this
		 * account is left alone, so an unreachable API never costs a
		 * stream; a key fetched for someone else is refused. */
		const bool otherAccount = !targetAccount.isEmpty() && targetAccount != auth->email();
		const bool relayStart = auth->signedIn() && dsr_route_is_relay();
		const bool wrongKey = relayStart && (otherAccount || keyMismatch());
		/* Signed out or not: a stream to the relay on a route that
		 * cannot set Test Mode would go live. */
		if (wrongKey || (dsr_route_is_relay() && !twitchTestCarried())) {
			startRefusal = dsrText(wrongKey ? "Warning.IngestNotThisAccount" : "Warning.TwitchTestRoute");
			obs_log(LOG_WARNING, "refusing to start: %s",
				wrongKey ? "the stream key is not this account's relay ingest"
					 : "Twitch Test Mode cannot be applied on the RTMPS route");
			QMetaObject::invokeMethod(this, []() { obs_frontend_streaming_stop(); }, Qt::QueuedConnection);
		} else {
			startRefusal.clear();
		}
		/* The ingest key can have been rotated since it was last
		 * fetched, from the web or from another install. This answer
		 * arrives after the output has the service, so it cannot
		 * correct this stream; it makes the next one right and lets
		 * the dock say what went wrong with this one. */
		fetchIngestTarget([this](bool ok) {
			if (ok)
				repairStreamKey();
		});
		streamStarting = false;
		break;
	}
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		dsr_stream_watch_arm();
		localStreamStartMs = QDateTime::currentMSecsSinceEpoch();
		status->setLivePolling(true);
		status->pollNow();
		refreshUi();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
		/* The single most important call in the plugin: without it the
		 * relay reads a stop as a connection drop and holds every
		 * platform on the standby slate for the grace window. A mobile
		 * program on the relay by itself is not part of this stream and
		 * keeps its session. */
		if (auth->signedIn() && !mobileAlone())
			status->requestEnd();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		dsr_stream_watch_disarm();
		streamStarting = false;
		localStreamStartMs = 0;
		if (!mobileAlone()) {
			mobileSession = false;
			status->setLivePolling(false);
			/* Backstop for a missed STOPPING event, and the poll
			 * that clears the Ending state. Before the release,
			 * which waits for the end to be answered. */
			if (auth->signedIn() && status->hasSession() && !status->ending())
				status->requestEnd();
			status->releaseLive();
		}
		/* requestEnd polls as soon as the end call is acknowledged, so
		 * nothing needs to wait a fixed interval for confirmation. */
		refreshUi();
		/* A ladder prepared for this stream stays on file for hours,
		 * and the relay would build the next session around it even
		 * if that session carried a single rendition. It is removed
		 * the moment the stream it was made for is over. */
		if (dsr_ladder_prepared_pending() && auth->signedIn()) {
			dsr_ladder_note_prepared(false);
			auth->del(QStringLiteral("/api/relay/dual-format/prepare"), [](const DsrApiResult &result) {
				if (!result.ok())
					obs_log(LOG_WARNING, "prepared dual format ladder could not be removed (%d)",
						result.status);
			});
		}
		/* Queued rather than called here. This event is delivered from
		 * inside the output's own teardown, which is still reading the
		 * service's strings; writing the service now would pull them
		 * out from under the rest of that unwind. Once it has finished
		 * the service is free to be put right for the next stream. */
		QMetaObject::invokeMethod(
			this,
			[this]() {
				repairStreamKey();
				refreshUi();
			},
			Qt::QueuedConnection);
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		/* OBS has already rebuilt its outputs for the new profile by
		 * the time this lands: any restart the old profile was waiting
		 * on has happened in effect, and a switch found on here is
		 * cleared for the next launch with a fresh restart note. */
		dsr_profile_restart_satisfied();
		if (dsr_route_is_relay())
			dsr_profile_clear_enhanced_broadcasting(true);
		refreshUi();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		dsr_stream_watch_disarm();
		streamStarting = false;
		if (auth->signedIn() && (obs_frontend_streaming_active() || mobileSession) && !status->ending())
			status->requestEnd();
		if (status->ending()) {
			/* Give the end call a bounded window to reach the
			 * server before the process goes away. */
			QEventLoop loop;
			QTimer::singleShot(1500, &loop, &QEventLoop::quit);
			connect(status, &RelayStatus::endPosted, &loop, &QEventLoop::quit);
			loop.exec();
		}
		break;
	default:
		break;
	}
}

/* End the broadcast from the dock. OBS can still believe it is connected
 * while the relay has fallen back to the standby screen, so stop the output
 * first and let the streaming-stopping handler end the session in the usual
 * order; only end directly when OBS has already stopped. A stream OBS sends
 * somewhere else is not part of the broadcast and carries on. */
void RelayDock::endEverything()
{
	const bool alone = mobileAlone();
	stopMobile();
	if (dsr_stream_on_relay())
		obs_frontend_streaming_stop();
	else if (!alone)
		status->requestEnd();
}

void RelayDock::endStreamHotkey()
{
	if (current == State::Live || current == State::Protected)
		endEverything();
}

/* Vertical and Multistream leave the relay to this dock, so it opens docked
 * beside OBS's Controls, where the stream is started, instead of floating over
 * the main window. One that is already showing stays where it is. */
static void dockBesideControls(QDockWidget *dock)
{
	QMainWindow *main = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (!dock || !main || !dock->isHidden())
		return;
	QDockWidget *controls = main->findChild<QDockWidget *>(QStringLiteral("controlsDock"));
	if (controls && !controls->isHidden() && !controls->isFloating()) {
		main->addDockWidget(main->dockWidgetArea(controls), dock);
		main->splitDockWidget(controls, dock, Qt::Horizontal);
	} else {
		main->addDockWidget(Qt::BottomDockWidgetArea, dock);
	}
	dock->setFloating(false);
	dock->show();
}

void RelayDock::firstRunShow()
{
	if (firstRunHandled)
		return;
	firstRunHandled = true;

	/* Stream Suite's Outputs dock is where the relay is used there, so this
	 * one waits in the Docks menu. */
	if (dsrInStreamSuite() || dsrReadFlag(kFirstRunFlag))
		return;
	dsrWriteFlag(kFirstRunFlag, true);
	if (dsrAitumClient())
		dockBesideControls(qobject_cast<QDockWidget *>(parentWidget()));
	else
		showDockWindow();
}

bool RelayDock::eventFilter(QObject *watched, QEvent *event)
{
	if (event->type() == QEvent::MouseButtonRelease) {
		QWidget *row = qobject_cast<QWidget *>(watched);
		if (row) {
			const QVariant id = row->property("destId");
			QMouseEvent *me = static_cast<QMouseEvent *>(event);
			if (id.isValid() && me->button() == Qt::LeftButton &&
			    row->rect().contains(me->position().toPoint())) {
				openEditDialog(id.toString());
				return true;
			}
		}
	}
	return QWidget::eventFilter(watched, event);
}
