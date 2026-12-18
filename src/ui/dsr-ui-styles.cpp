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

/* The two looks the plugin's controls take: DualStream's own, and Aitum
 * Stream Suite's when it runs inside the suite. */

#include "dsr-ui-common.hpp"

QString dsrBrandStyleSheet()
{
	return QStringLiteral(R"(
/* The one primary action per view, in brand orange. */
#primaryButton {
	background-color: #F3490E;
	color: #FFFFFF;
	border: none;
	border-radius: 8px;
	padding: 8px 16px;
	font-weight: 500;
	font-size: 13px;
}
#primaryButton:hover   { background-color: #FF5A1F; }
#primaryButton:pressed { background-color: #D63F0C; }
#primaryButton:disabled { background-color: rgba(243, 73, 14, 80); color: rgba(255, 255, 255, 120); }

#secondaryButton {
	background: rgba(255, 255, 255, 16);
	color: palette(text);
	border: none;
	border-radius: 8px;
	padding: 7px 14px;
	font-weight: 500;
	font-size: 12px;
}
#secondaryButton:hover   { background: rgba(255, 255, 255, 30); }
#secondaryButton:pressed { background: rgba(255, 255, 255, 42); }

/* Destructive action, wherever one is offered. */
#endButton {
	background: rgba(239, 68, 68, 26);
	color: #F87171;
	border: none;
	border-radius: 8px;
	padding: 7px 14px;
	font-weight: 500;
	font-size: 12px;
}
#endButton:hover   { background: rgba(239, 68, 68, 48); }
#endButton:pressed { background: rgba(239, 68, 68, 66); }

QPushButton#linkButton { color: #F3490E; }
)");
}

/* Stream Suite's theme draws the buttons, so only their colours are set
 * here: its accent purple for the one main action and its red for an end.
 * A state reads in the colour the suite's Outputs panel gives it, and of
 * the plugin's surfaces only the destination rows are filled, as the
 * Outputs panel's cards are. The values are the Aitum theme's. */
QString dsrSuiteStyleSheet()
{
	return QStringLiteral(R"(
#primaryButton { background-color: #B5B8FF; border-color: #B5B8FF; color: #12151C; font-weight: 600; }
#primaryButton:hover   { background-color: #CACCFF; border-color: #CACCFF; }
#primaryButton:pressed { background-color: #9EA2F0; border-color: #9EA2F0; }
#primaryButton:disabled { background-color: rgba(181, 184, 255, 80); border-color: transparent; color: rgba(18, 21, 28, 140); }

#endButton { background-color: rgba(239, 68, 68, 26); border-color: transparent; color: #EF4444; }
#endButton:hover   { background-color: rgba(239, 68, 68, 48); }
#endButton:pressed { background-color: rgba(239, 68, 68, 66); }

QPushButton#linkButton { color: #B5B8FF; }

#statusPill { border-radius: 9px; padding: 1px 8px; color: rgb(140, 140, 150); background: rgba(140, 140, 150, 38); }
#statusPill[state="live"], #statusPill[state="onair"] { color: #00D299; background: rgba(0, 210, 153, 38); }
#statusPill[state="ready"] { color: rgb(140, 140, 150); background: rgba(140, 140, 150, 38); }
#statusPill[state="protected"], #statusPill[state="warn"] { color: #E8981C; background: rgba(232, 152, 28, 38); }
#statusPill[state="error"] { color: #EF4444; background: rgba(239, 68, 68, 38); }
#formError { color: #EF4444; }

#settingsCard, #accountRow, #accountRow[added="true"] { background: transparent; }
#destRow { background: rgba(127, 127, 127, 20); border-radius: 6px; }
)");
}

QString dsrSuiteRelayStyleSheet()
{
	return QStringLiteral(R"(
#banner[kind="protect"], #banner[kind="info"] { color: #B5B8FF; background: rgba(181, 184, 255, 26); }
#banner[kind="warn"]  { color: #E8981C; background: rgba(232, 152, 28, 30); }
#banner[kind="error"] { color: #EF4444; background: rgba(239, 68, 68, 28); }
#destState[state="live"]     { color: #00D299; }
#destState[state="rejected"] { color: #EF4444; }
#destError { color: #EF4444; }
)");
}
