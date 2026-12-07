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

#include <QJsonObject>
#include <QString>
#include <QWidget>

#include <functional>

#include "../relay-auth.hpp"
#include "../relay-destinations.hpp"

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

/* What a destination's metadata says about one YouTube stream for both
 * canvases. The website route writes these keys and the relay reads them;
 * the plugin only reads them. */
bool dsrYouTubeDualOn(const DsrDestination &dest);
/* Set up on YouTube with the YouTube Studio step not yet confirmed. Until it
 * is, the relay sends Mobile as its own broadcast. */
bool dsrYouTubeDualPrepared(const DsrDestination &dest);

/* Whether one stream was last chosen on this machine for a destination. A
 * setup serves one stream and the relay clears it when that stream ends, so
 * the choice is kept here to say before the next go-live that it needs
 * setting up again. */
bool dsrYouTubeOneStreamChosen(const QString &destinationId);
void dsrSetYouTubeOneStreamChosen(const QString &destinationId, bool chosen);

/* The stream key the website makes for the vertical stream. */
QString dsrYouTubeDualMobileKey();
/* A broadcast's page in YouTube Studio. */
QString dsrYouTubeStudioUrl(const QString &broadcastId);

/* The steps of one YouTube stream for both canvases, in the edit dialog: create
 * the stream, turn on its vertical stream in YouTube Studio, confirm it here.
 * The YouTube API cannot turn that vertical stream on, so the creator does that
 * step in YouTube Studio. Every action applies on the server at once, apart
 * from the dialog's Save, and the server's answers are the only thing that
 * moves the section from one state to the next. The dialog shows it while one
 * stream is chosen. */
class YouTubeDualSection : public QWidget {
	Q_OBJECT

public:
	/* Shown only while the dialog's Sends is desktop and mobile, so an
	 * action saves that first when it is not what is on file. */
	YouTubeDualSection(RelayAuth *auth, RelayDestinations *destinations, const DsrDestination &destination,
			   QWidget *parent = nullptr);

	/* Whether the website holds a setup, which choosing two streams turns
	 * off. Read from the destination until the website has answered. */
	bool hasSetup() const;
	bool isBusy() const { return busy; }
	/* Turns the setup off. On a failure the reason stays on screen. */
	void turnOff(std::function<void(bool ok)> done);
	/* The privacy a new stream starts with, from the dialog's own field.
	 * Only Public, Unlisted and Private apply; anything else leaves it. */
	void presetPrivacy(const QString &privacy);

signals:
	/* Raised with each answer that names a state. */
	void dualChanged(bool on);
	/* A create or confirm went through. */
	void oneStreamUsed();
	/* Sends was saved on the way to an action. */
	void canvasSaved(const QString &canvas);
	void busyChanged(bool busy);
	/* The steps took a different shape, so the dialog can fit it. */
	void contentChanged();

private:
	enum class Phase { Loading, Failed, Off, Ended, Prepared, On };

	/* The route refuses a title longer than this or carrying angle
	 * brackets, which YouTube does not accept in a title. */
	static constexpr int kTitleMax = 100;

	/* youtube-dual.cpp: talking to the website. */
	void load(bool keepError);
	void prepare();
	void confirm();
	void withSavedCanvas(std::function<void()> next);
	void send(const QJsonObject &body, const char *busyKey, std::function<void(bool ok)> done = nullptr);
	bool apply(const DsrApiResult &result);
	void fail(const DsrApiResult &result, const QString &action);
	void setBusy(const char *busyKey);
	void clearBusy();
	QString path() const;

	static QString reasonOf(const DsrApiResult &result);
	static QString failureText(const DsrApiResult &result);

	/* youtube-dual-view.cpp: the widgets. */
	void build();
	QFrame *makeStep(QVBoxLayout *root, const char *titleKey, QLabel *&donePill, QVBoxLayout *&body);
	void render();

	RelayAuth *auth;
	RelayDestinations *destinations;
	DsrDestination destination;

	Phase phase = Phase::Loading;
	Phase renderedPhase = Phase::Loading;
	bool busy = false;
	QString busyText;
	QString errorText;
	QString studioUrl;
	QString broadcastTitle;
	QString mobileStreamTitle;
	QString sentTitle;
	/* YouTube already holds a broadcast for this setup, made by a create
	 * that failed after making it. Creating again uses it, so a title is no
	 * longer required. */
	bool broadcastHeld = false;

	QLabel *statusLabel = nullptr;
	QLabel *errorLabel = nullptr;
	QPushButton *retryButton = nullptr;

	QFrame *createStep = nullptr;
	QLabel *createDone = nullptr;
	QLabel *endedLabel = nullptr;
	QWidget *createFields = nullptr;
	QLineEdit *titleEdit = nullptr;
	QComboBox *privacyCombo = nullptr;
	QPushButton *createButton = nullptr;
	QLabel *createdLabel = nullptr;

	QFrame *studioStep = nullptr;
	QLabel *studioDone = nullptr;
	QWidget *studioBody = nullptr;
	QLineEdit *keyEdit = nullptr;
	QPushButton *copyButton = nullptr;
	QPushButton *studioButton = nullptr;

	QFrame *confirmStep = nullptr;
	QLabel *confirmDone = nullptr;
	QPushButton *confirmButton = nullptr;

	QWidget *readyBox = nullptr;
	QLabel *readyLabel = nullptr;
	QPushButton *readyStudioButton = nullptr;
};
