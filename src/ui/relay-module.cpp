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

/* Module registration: the docks, the frontend event fan-out, and the
 * end-stream hotkey. */

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <QMetaObject>

#include "../relay-output.h"
#include "../vertical-canvas.hpp"
#include "../whatnot-link.hpp"
#include "dsr-ui-common.hpp"
#include "relay-dock.hpp"
#include "vertical-dock.hpp"
#include "vertical-sources-dock.hpp"

#include <QDockWidget>

static RelayDock *dockInstance = nullptr;
static VerticalCanvas *verticalManager = nullptr;
static WhatnotLink *whatnotLink = nullptr;
static VerticalDock *verticalDockInstance = nullptr;
static obs_hotkey_id endHotkeyId = OBS_INVALID_HOTKEY_ID;

void dsrShowVerticalDock()
{
	if (!verticalDockInstance)
		return;
	/* The frontend wraps the widget in a QDockWidget it owns; the parent
	 * is the only handle a plugin gets to it. */
	QDockWidget *dock = qobject_cast<QDockWidget *>(verticalDockInstance->parentWidget());
	if (dock) {
		dock->setVisible(true);
		dock->raise();
	}
}

static void tools_menu_cb(void *)
{
	if (dockInstance)
		dockInstance->showDockWindow();
}

/* Aitum's plugins say they show the relay from their own post-load, which
 * can run after ours, so the menus get their names once loading is done.
 * The Docks menu entry follows the dock's title. */
static void name_menus()
{
	const bool aitum = dsrAitumBranded();
	if (aitum) {
		QDockWidget *dock = qobject_cast<QDockWidget *>(dockInstance->parentWidget());
		if (dock)
			dock->setWindowTitle(dsrText("Dock.TitleAitum"));
	}
	obs_frontend_add_tools_menu_item(obs_module_text(aitum ? "Dock.TitleAitum" : "Menu.ShowDock"), tools_menu_cb,
					 nullptr);
}

static void frontend_event_cb(enum obs_frontend_event event, void *)
{
	if (event == OBS_FRONTEND_EVENT_FINISHED_LOADING)
		name_menus();

	/* A Whatnot show encodes from the mobile canvas, so it lets go first.
	 * Then the manager: the relay dock reads its state, and on teardown
	 * events the manager must let go of libobs objects before anything
	 * else reacts. */
	if (whatnotLink)
		whatnotLink->handleFrontendEvent(event);
	if (verticalManager)
		verticalManager->handleFrontendEvent(event);
	if (dockInstance)
		dockInstance->handleFrontendEvent(event);
}

static void end_hotkey_cb(void *, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (pressed && dockInstance)
		QMetaObject::invokeMethod(dockInstance, "endStreamHotkey", Qt::QueuedConnection);
}

extern "C" bool dsr_frontend_init(void)
{
	verticalManager = new VerticalCanvas();
	whatnotLink = new WhatnotLink();

	dockInstance = new RelayDock();
	if (!obs_frontend_add_dock_by_id("dsr_relay_dock", obs_module_text("Dock.Title"), dockInstance)) {
		delete dockInstance;
		dockInstance = nullptr;
		delete whatnotLink;
		whatnotLink = nullptr;
		delete verticalManager;
		verticalManager = nullptr;
		return false;
	}

	obs_frontend_add_event_callback(frontend_event_cb, nullptr);
	endHotkeyId = obs_hotkey_register_frontend("dsr_end_stream", obs_module_text("Hotkey.EndStream"), end_hotkey_cb,
						   nullptr);
	return true;
}

/* Every module is loaded by now, whatever order they came in, and OBS
 * restores the dock layout after this, so these docks still land where they
 * were left. Aitum Vertical keeps the mobile canvas when it is here, and ours
 * would only be two more docks pointing at it. */
extern "C" void dsr_frontend_post_load(void)
{
	if (obs_get_module("vertical-canvas")) {
		obs_log(LOG_INFO, "Aitum Vertical keeps the mobile canvas, so the mobile docks are left out");
		return;
	}

	VerticalDock *verticalDock = new VerticalDock(verticalManager);
	if (obs_frontend_add_dock_by_id("dsr_vertical_dock", obs_module_text("Vertical.DockTitle"), verticalDock))
		verticalDockInstance = verticalDock;
	else
		delete verticalDock;

	VerticalSourcesDock *verticalSources = new VerticalSourcesDock(verticalManager);
	if (!obs_frontend_add_dock_by_id("dsr_vertical_sources_dock", obs_module_text("Vertical.SourcesTitle"),
					 verticalSources))
		delete verticalSources;
}

extern "C" void dsr_frontend_shutdown(void)
{
	if (endHotkeyId != OBS_INVALID_HOTKEY_ID) {
		obs_hotkey_unregister(endHotkeyId);
		endHotkeyId = OBS_INVALID_HOTKEY_ID;
	}
	obs_frontend_remove_event_callback(frontend_event_cb, nullptr);
	/* Normally disarmed on the exit event; repeated here so a missed event
	 * can never leave a signal handler connected to a dying output. The
	 * clear releases the captured error text, which would otherwise show
	 * up in libobs's shutdown leak count. */
	dsr_stream_watch_disarm();
	dsr_stream_watch_clear();
	/* The dock widgets belong to the OBS main window and are destroyed
	 * with it. The manager and the Whatnot link hold libobs references, so
	 * they go now, the link first since its show encodes from the manager's
	 * canvas. */
	delete whatnotLink;
	whatnotLink = nullptr;
	delete verticalManager;
	verticalManager = nullptr;
	verticalDockInstance = nullptr;
	dockInstance = nullptr;
}
