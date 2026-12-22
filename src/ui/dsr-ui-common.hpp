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

#include <QString>

class QFrame;
class QLabel;
class QPushButton;
class QWidget;

/* Helpers every dock in this plugin needs. They live here so the docks share
 * one implementation rather than each carrying its own copy. */

QString dsrText(const char *key);

/* Display name of a destination's canvas: "landscape", "portrait" or "both". */
QString dsrCanvasDisplay(const QString &canvas);

/* Plain words for a code the relay puts on a destination's status row, or
 * empty for a code without them. */
QString dsrDestErrorText(const QString &code);

/* What to say under a destination the relay is not carrying, refused or
 * ended: the code's plain words, or for a code without them a plain
 * sentence naming it. Empty for no code, and for a code about a running
 * stream, which says nothing true of a destination the relay is not
 * carrying. */
QString dsrDestRefusalText(const QString &code);

/* Whether a code describes a stream that is running, as opposed to why a
 * destination was refused. */
bool dsrDestErrorAboutRunning(const QString &code);

/* Horizontal rule between sections of a dialog. */
QFrame *dsrMakeSeparator();

/* Bold section heading from a locale key. */
QLabel *dsrMakeSectionHeader(const char *key);

/* Quiet wrapped line under a control, explaining what it does. */
QLabel *dsrMakeNote(const QString &text);

/* Inside Aitum Stream Suite, whose look the windows take. */
bool dsrInStreamSuite();
/* Beside any Aitum plugin that shows the relay it is sold as Aitum Relay, so
 * the windows that name it say so. Stripe's page, the receipts and the
 * website stay DualStream's. */
bool dsrAitumBranded();
QString dsrBrandTitle();

/* The product's name at the top of a window, with "Powered by DualStream"
 * under it where it is sold as Aitum Relay. */
QWidget *dsrMakeBrandHeader();

/* A button that reads as a link: no box, the accent color. */
QPushButton *dsrMakeLinkButton(const QString &text);

/* Re-evaluate a widget's style after a dynamic property changed. */
void dsrRepolish(QWidget *widget);

/* Boolean flags in the module's settings.json. Read-modify-write, because
 * several docks keep their own keys in the same file. */
bool dsrReadFlag(const char *key);
void dsrWriteFlag(const char *key, bool value);

/* Style rules shared by every dock: scroll bars, muted and body text. */
QString dsrSharedStyleSheet();

/* The buttons and state colours of the shared sheet: DualStream's own, or
 * Aitum Stream Suite's when the plugin runs inside it. The relay dock adds
 * the suite's colours for its banner and destination states. */
QString dsrBrandStyleSheet();
QString dsrSuiteStyleSheet();
QString dsrSuiteRelayStyleSheet();
