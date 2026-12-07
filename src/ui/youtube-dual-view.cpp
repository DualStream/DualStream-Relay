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

/* The widgets of one YouTube stream for both canvases: three steps, each on
 * its own card and marked Done once it is, then what is set up. */

#include "youtube-dual.hpp"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QDesktopServices>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <obs-frontend-api.h>

#include "../relay-output.h"
#include "dsr-ui-common.hpp"

namespace {

QPushButton *makeButton(const char *key, bool primary)
{
	QPushButton *button = new QPushButton(dsrText(key));
	button->setObjectName(primary ? QStringLiteral("primaryButton") : QStringLiteral("secondaryButton"));
	button->setCursor(Qt::PointingHandCursor);
	return button;
}

/* Plain text, because a broadcast title is whatever YouTube holds and must
 * never be read as markup. */
QLabel *makeLine(const QString &text = QString())
{
	QLabel *label = new QLabel(text);
	label->setTextFormat(Qt::PlainText);
	label->setWordWrap(true);
	return label;
}

QLabel *makeMuted(const QString &text = QString())
{
	QLabel *label = makeLine(text);
	label->setObjectName(QStringLiteral("mutedText"));
	return label;
}

/* At the button's own width rather than the column's. */
void addButton(QVBoxLayout *layout, QPushButton *button)
{
	layout->addWidget(button, 0, Qt::AlignLeft);
}

bool openable(const QString &url)
{
	const QUrl parsed(url);
	return parsed.isValid() && parsed.scheme() == QLatin1String("https");
}

} // namespace

/* One card per step, the way the settings dialog shows one per topic, with
 * the step's title and a Done mark beside it. Returns the card; its contents
 * go in body. */
QFrame *YouTubeDualSection::makeStep(QVBoxLayout *root, const char *titleKey, QLabel *&donePill, QVBoxLayout *&body)
{
	QFrame *card = new QFrame;
	card->setObjectName(QStringLiteral("settingsCard"));
	body = new QVBoxLayout(card);
	body->setContentsMargins(14, 12, 14, 12);
	body->setSpacing(8);

	QHBoxLayout *header = new QHBoxLayout;
	header->setContentsMargins(0, 0, 0, 0);
	QLabel *title = dsrMakeSectionHeader(titleKey);
	title->setWordWrap(true);
	header->addWidget(title, 1);
	donePill = new QLabel(dsrText("YouTubeDual.Done"));
	donePill->setObjectName(QStringLiteral("statusPill"));
	donePill->setProperty("state", QStringLiteral("onair"));
	header->addWidget(donePill, 0, Qt::AlignTop);
	body->addLayout(header);

	root->addWidget(card);
	return card;
}

void YouTubeDualSection::build()
{
	QVBoxLayout *root = new QVBoxLayout(this);
	root->setContentsMargins(0, 0, 0, 0);
	root->setSpacing(8);

	statusLabel = makeMuted();
	root->addWidget(statusLabel);
	errorLabel = makeLine();
	errorLabel->setStyleSheet(QStringLiteral("color: #EF4444;"));
	root->addWidget(errorLabel);
	retryButton = makeButton("Button.Retry", false);
	addButton(root, retryButton);

	QVBoxLayout *body = nullptr;
	createStep = makeStep(root, "YouTubeDual.StepCreate", createDone, body);
	endedLabel = makeMuted(dsrText("YouTubeDual.Ended"));
	body->addWidget(endedLabel);
	createFields = new QWidget;
	QFormLayout *form = new QFormLayout(createFields);
	form->setContentsMargins(0, 0, 0, 0);
	const QJsonObject meta = destination.metadata.value(QStringLiteral("youtube")).toObject();
	QString title = meta.value(QStringLiteral("landscape_title")).toString().trimmed();
	if (title.isEmpty())
		title = destination.label;
	titleEdit = new QLineEdit(title.left(kTitleMax));
	titleEdit->setMaxLength(kTitleMax);
	form->addRow(dsrText("YouTubeDual.StreamTitle"), titleEdit);
	/* A new broadcast has no privacy of its own on YouTube yet, so there is
	 * nothing to inherit: Public is what the route uses without one. */
	privacyCombo = new QComboBox;
	privacyCombo->addItem(dsrText("Destinations.Privacy.Public"), QStringLiteral("public"));
	privacyCombo->addItem(dsrText("Destinations.Privacy.Unlisted"), QStringLiteral("unlisted"));
	privacyCombo->addItem(dsrText("Destinations.Privacy.Private"), QStringLiteral("private"));
	presetPrivacy(meta.value(QStringLiteral("privacy_status")).toString());
	form->addRow(dsrText("Destinations.YouTubePrivacy"), privacyCombo);
	body->addWidget(createFields);
	createButton = makeButton("YouTubeDual.Create", true);
	addButton(body, createButton);
	createdLabel = makeMuted();
	body->addWidget(createdLabel);

	studioStep = makeStep(root, "YouTubeDual.StepStudio", studioDone, body);
	studioBody = new QWidget;
	QVBoxLayout *steps = new QVBoxLayout(studioBody);
	steps->setContentsMargins(0, 0, 0, 0);
	steps->setSpacing(6);
	steps->addWidget(makeLine(dsrText("YouTubeDual.StudioIntro")));
	for (const char *key : {"YouTubeDual.StudioTurnOn", "YouTubeDual.StudioEncoder", "YouTubeDual.StudioKey"}) {
		QLabel *line = makeLine(dsrText(key));
		line->setContentsMargins(12, 0, 0, 0);
		steps->addWidget(line);
	}
	/* The key as text the creator can select or copy, since it has to be
	 * matched by name in YouTube Studio's key list. */
	keyEdit = new QLineEdit;
	keyEdit->setReadOnly(true);
	keyEdit->setMaximumWidth(320);
	QFont keyFont = keyEdit->font();
	keyFont.setBold(true);
	keyEdit->setFont(keyFont);
	copyButton = makeButton("Button.Copy", false);
	QHBoxLayout *keyRow = new QHBoxLayout;
	keyRow->setContentsMargins(12, 0, 0, 0);
	keyRow->addWidget(keyEdit);
	keyRow->addWidget(copyButton);
	keyRow->addStretch(1);
	steps->addLayout(keyRow);
	QLabel *warning = makeLine(dsrText("YouTubeDual.StudioKeyWarning"));
	warning->setStyleSheet(QStringLiteral("color: #E8981C;"));
	steps->addWidget(warning);
	studioButton = makeButton("YouTubeDual.OpenStudio", false);
	addButton(steps, studioButton);
	body->addWidget(studioBody);

	confirmStep = makeStep(root, "YouTubeDual.StepConfirm", confirmDone, body);
	confirmButton = makeButton("YouTubeDual.Confirm", true);
	addButton(body, confirmButton);

	readyBox = new QWidget;
	QVBoxLayout *ready = new QVBoxLayout(readyBox);
	ready->setContentsMargins(0, 0, 0, 0);
	ready->setSpacing(6);
	readyLabel = makeLine();
	ready->addWidget(readyLabel);
	ready->addWidget(makeMuted(dsrText("YouTubeDual.FieldsNote")));
	readyStudioButton = makeButton("YouTubeDual.OpenStudio", false);
	addButton(ready, readyStudioButton);
	root->addWidget(readyBox);

	connect(retryButton, &QPushButton::clicked, this, [this]() { load(false); });
	connect(createButton, &QPushButton::clicked, this, &YouTubeDualSection::prepare);
	connect(confirmButton, &QPushButton::clicked, this, &YouTubeDualSection::confirm);
	connect(copyButton, &QPushButton::clicked, this,
		[this]() { QApplication::clipboard()->setText(keyEdit->text()); });
	const auto openStudio = [this]() {
		if (openable(studioUrl))
			QDesktopServices::openUrl(QUrl(studioUrl));
	};
	connect(studioButton, &QPushButton::clicked, this, openStudio);
	connect(readyStudioButton, &QPushButton::clicked, this, openStudio);
}

void YouTubeDualSection::presetPrivacy(const QString &privacy)
{
	const int index = privacyCombo->findData(privacy);
	if (index >= 0)
		privacyCombo->setCurrentIndex(index);
}

void YouTubeDualSection::render()
{
	/* Read here rather than kept: the dialog can be open across the
	 * stream starting or stopping. */
	const bool streaming = obs_frontend_streaming_active() && dsr_route_is_relay();
	const bool settled = phase != Phase::Loading && phase != Phase::Failed;
	const bool offLike = phase == Phase::Off || phase == Phase::Ended;
	const bool prepared = phase == Phase::Prepared;
	const bool on = phase == Phase::On;
	const bool created = prepared || on;
	const bool liveNow = on && streaming;

	statusLabel->setText(busyText);
	statusLabel->setVisible(busy);
	errorLabel->setText(errorText);
	errorLabel->setVisible(!errorText.isEmpty());
	retryButton->setVisible(phase == Phase::Failed);

	/* Live, the steps are history: what remains is which broadcast it is. */
	for (QFrame *step : {createStep, studioStep, confirmStep})
		step->setVisible(settled && !liveNow);
	createDone->setVisible(created);
	studioDone->setVisible(on);
	confirmDone->setVisible(on);

	endedLabel->setVisible(phase == Phase::Ended);
	createFields->setVisible(offLike);
	createButton->setVisible(offLike);
	createdLabel->setText(broadcastTitle.isEmpty() ? dsrText("YouTubeDual.CreatedUntitled")
						       : dsrText("YouTubeDual.Created").arg(broadcastTitle));
	createdLabel->setVisible(created);

	keyEdit->setText(mobileStreamTitle.isEmpty() ? dsrYouTubeDualMobileKey() : mobileStreamTitle);
	studioBody->setVisible(prepared);
	confirmButton->setVisible(prepared);

	if (on) {
		const char *key =
			liveNow ? (broadcastTitle.isEmpty() ? "YouTubeDual.LiveUntitled" : "YouTubeDual.Live")
				: (broadcastTitle.isEmpty() ? "YouTubeDual.ReadyUntitled" : "YouTubeDual.Ready");
		readyLabel->setText(broadcastTitle.isEmpty() ? dsrText(key) : dsrText(key).arg(broadcastTitle));
	}
	readyBox->setVisible(on);

	const bool studio = openable(studioUrl);
	titleEdit->setEnabled(!busy);
	privacyCombo->setEnabled(!busy);
	createButton->setEnabled(!busy);
	confirmButton->setEnabled(!busy);
	retryButton->setEnabled(!busy);
	studioButton->setEnabled(studio);
	readyStudioButton->setEnabled(studio);

	if (phase != renderedPhase) {
		renderedPhase = phase;
		emit contentChanged();
	}
}
