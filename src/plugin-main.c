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

#include <obs-module.h>
#include <plugin-support.h>

#include "ladder.h"
#include "relay-output.h"
#include "relay-profile.h"

/* Implemented in ui/relay-module.cpp. The module entry points stay in C; all
 * Qt work lives behind these calls. */
extern bool dsr_frontend_init(void);
extern void dsr_frontend_post_load(void);
extern void dsr_frontend_shutdown(void);

#ifdef DSR_LADDER_OUTPUT
#include "uplink-session.h"
void dsr_ladder_output_register(void);
#endif

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

MODULE_EXPORT const char *obs_module_name(void)
{
	return obs_module_text("Plugin.Name");
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return obs_module_text("Plugin.Description");
}

bool obs_module_load(void)
{
	/* Registered before the frontend loads the profile's service, so a
	 * profile saved on the relay's own service type comes back as one. */
	dsr_service_register();
#ifdef DSR_LADDER_OUTPUT
	dsr_ladder_output_register();
#endif

	/* OBS builds its outputs for the profile right after the modules load,
	 * and a profile routed to the relay must not still carry a platform's
	 * Enhanced Broadcasting switch when it does. */
	if (dsr_profile_service_names_relay())
		dsr_profile_clear_enhanced_broadcasting(false);

	if (!dsr_frontend_init()) {
		obs_log(LOG_ERROR, "frontend setup failed");
		return false;
	}

	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_post_load(void)
{
	dsr_frontend_post_load();
}

void obs_module_unload(void)
{
	dsr_frontend_shutdown();
#ifdef DSR_LADDER_OUTPUT
	dsr_uplink_session_shutdown();
#endif
	obs_log(LOG_INFO, "plugin unloaded");
}
