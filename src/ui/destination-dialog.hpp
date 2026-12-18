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

#include <QDialog>

#include "../relay-auth.hpp"
#include "../relay-destinations.hpp"
#include "../relay-secrets.hpp"

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QVBoxLayout;
class YouTubeDualSection;

/* Add or edit one relay destination. Connected accounts come first because
 * one click there beats pasting a stream key. Twitch and Kick lock the
 * canvas selector to landscape; the relay cannot deliver portrait to either
 * platform and a destination configured that way would never go live. */
class DestinationDialog : public QDialog {
	Q_OBJECT

public:
	/* Add mode. */
	DestinationDialog(RelayAuth *auth, RelayDestinations *destinations, QWidget *parent = nullptr);
	/* Edit mode. */
	DestinationDialog(RelayAuth *auth, RelayDestinations *destinations, const DsrDestination &existing,
			  QWidget *parent = nullptr);

private:
	/* Implemented in destination-dialog-add.cpp. */
	void buildAddUi();
	QWidget *buildAccountsPage();
	QWidget *buildStreamKeyPage();
	void loadSuggestions();
	QWidget *makeAccountRow(const DsrSuggestion &suggestion);
	static QString suggestionName(const DsrSuggestion &suggestion);
	void applyPreset();
	void submitCustom();

	void buildEditUi();
	void submitEdit();
	/* Implemented in destination-dialog-youtube.cpp. */
	void buildYouTubeUi(QVBoxLayout *layout);
	void updateYouTubeMode();
	void chooseYouTubeMode();
	void fitToContent();
	bool confirmCanvasChangeWhileLive(const QString &canvas);
	void showError(const QString &errorKey);

	static QStringList allowedCanvases(const QString &platform);
	static void fillCanvasCombo(QComboBox *combo, const QString &platform, const QString &selected, QLabel *note);
	static void fillAudioCombo(QComboBox *combo, int selected);
	void updateAudioRow();

	RelayAuth *auth;
	RelayDestinations *destinations;

	bool editMode = false;
	DsrDestination existing;

	/* Edit mode: the server and key this machine has on file for the
	 * destination, so an untouched field is not mistaken for a change. */
	DsrRtmpTarget cached;

	QVBoxLayout *suggestionLayout = nullptr;
	QLabel *suggestionEmptyLabel = nullptr;
	QCheckBox *termsCheck = nullptr;
	QLabel *errorLabel = nullptr;

	QComboBox *presetCombo = nullptr;
	QLineEdit *labelEdit = nullptr;
	QLineEdit *serverEdit = nullptr;
	QLineEdit *keyEdit = nullptr;
	QComboBox *canvasCombo = nullptr;
	QComboBox *heightCombo = nullptr;
	QComboBox *audioCombo = nullptr;
	QComboBox *vodCombo = nullptr;
	QLabel *canvasNote = nullptr;
	QLabel *audioNote = nullptr;
	QLabel *presetNote = nullptr;
	QPushButton *customAddButton = nullptr;

	/* The server URL a preset last put in the field, so switching presets
	 * replaces its own value but never one the user typed. */
	QString filledServer;

	QLineEdit *ytLandscapeTitle = nullptr;
	QLineEdit *ytPortraitTitle = nullptr;
	QPlainTextEdit *ytDescription = nullptr;
	QComboBox *ytPrivacy = nullptr;
	QLabel *ytScheduled = nullptr;
	QFormLayout *ytForm = nullptr;
	/* One stream or two, offered on an account-connected destination
	 * while Sends is desktop and mobile. */
	QWidget *ytModeBox = nullptr;
	QComboBox *ytMode = nullptr;
	QLabel *ytModeNote = nullptr;
	YouTubeDualSection *ytDual = nullptr;
	/* One YouTube broadcast carries both canvases, so Mobile is its
	 * vertical feed rather than a broadcast of its own. */
	bool ytDualOn = false;
};
