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

/* The edit dialog's YouTube part: whether Mobile goes out as the vertical
 * stream of one YouTube stream with Desktop or as a stream of its own, and
 * what each of those needs. Each shows only its own fields. */

#include "destination-dialog.hpp"

#include <QComboBox>
#include <QFormLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QList>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include "dsr-ui-common.hpp"
#include "youtube-dual.hpp"

void DestinationDialog::buildYouTubeUi(QVBoxLayout *layout)
{
	layout->addWidget(dsrMakeSeparator());
	layout->addWidget(dsrMakeSectionHeader("Destinations.YouTubeMeta"));
	ytDualOn = dsrYouTubeDualOn(existing);
	const QJsonObject meta = existing.metadata.value(QStringLiteral("youtube")).toObject();

	/* One stream is set up through the account the destination is
	 * connected with, so a stream-key destination has no such choice. */
	if (existing.type == QLatin1String("oauth")) {
		ytModeBox = new QWidget;
		QVBoxLayout *modeLayout = new QVBoxLayout(ytModeBox);
		modeLayout->setContentsMargins(0, 0, 0, 0);
		QFormLayout *modeForm = new QFormLayout;
		ytMode = new QComboBox;
		ytMode->addItem(dsrText("YouTubeDual.ModeOne"), true);
		ytMode->addItem(dsrText("YouTubeDual.ModeTwo"), false);
		const bool one = ytDualOn || dsrYouTubeDualPrepared(existing) || dsrYouTubeOneStreamChosen(existing.id);
		ytMode->setCurrentIndex(one ? 0 : 1);
		modeForm->addRow(dsrText("YouTubeDual.ModeLabel"), ytMode);
		modeLayout->addLayout(modeForm);
		ytModeNote = new QLabel;
		ytModeNote->setObjectName(QStringLiteral("mutedText"));
		ytModeNote->setWordWrap(true);
		modeLayout->addWidget(ytModeNote);
		layout->addWidget(ytModeBox);
	}

	ytScheduled = new QLabel(dsrText("Destinations.YouTubeScheduled"));
	ytScheduled->setObjectName(QStringLiteral("mutedText"));
	ytScheduled->setWordWrap(true);
	layout->addWidget(ytScheduled);

	ytForm = new QFormLayout;
	ytLandscapeTitle = new QLineEdit(meta.value(QStringLiteral("landscape_title")).toString());
	ytForm->addRow(dsrText("Destinations.YouTubeLandscapeTitle"), ytLandscapeTitle);
	ytPortraitTitle = new QLineEdit(meta.value(QStringLiteral("portrait_title")).toString());
	ytForm->addRow(dsrText("Destinations.YouTubePortraitTitle"), ytPortraitTitle);
	ytDescription = new QPlainTextEdit(meta.value(QStringLiteral("description")).toString());
	ytDescription->setMaximumHeight(72);
	ytForm->addRow(dsrText("Destinations.YouTubeDescription"), ytDescription);
	ytPrivacy = new QComboBox;
	ytPrivacy->addItem(dsrText("Destinations.Privacy.Inherit"), QString());
	ytPrivacy->addItem(dsrText("Destinations.Privacy.Public"), QStringLiteral("public"));
	ytPrivacy->addItem(dsrText("Destinations.Privacy.Unlisted"), QStringLiteral("unlisted"));
	ytPrivacy->addItem(dsrText("Destinations.Privacy.Private"), QStringLiteral("private"));
	const int index = ytPrivacy->findData(meta.value(QStringLiteral("privacy_status")).toString());
	if (index >= 0)
		ytPrivacy->setCurrentIndex(index);
	ytForm->addRow(dsrText("Destinations.YouTubePrivacy"), ytPrivacy);
	layout->addLayout(ytForm);

	if (ytMode) {
		ytDual = new YouTubeDualSection(auth, destinations, existing);
		connect(ytDual, &YouTubeDualSection::dualChanged, this, [this](bool on) { ytDualOn = on; });
		connect(ytDual, &YouTubeDualSection::oneStreamUsed, this,
			[this]() { dsrSetYouTubeOneStreamChosen(existing.id, true); });
		connect(ytDual, &YouTubeDualSection::canvasSaved, this,
			[this](const QString &canvas) { existing.canvas = canvas; });
		/* A switch to two streams while the section is still talking to
		 * the website would race its answer. */
		connect(ytDual, &YouTubeDualSection::busyChanged, this,
			[this](bool busy) { ytMode->setEnabled(!busy); });
		ytMode->setEnabled(!ytDual->isBusy());
		connect(ytDual, &YouTubeDualSection::contentChanged, this, &DestinationDialog::fitToContent);
		layout->addWidget(ytDual);
		connect(ytMode, &QComboBox::currentIndexChanged, this, &DestinationDialog::chooseYouTubeMode);
	}

	connect(canvasCombo, &QComboBox::currentIndexChanged, this, [this]() {
		updateYouTubeMode();
		fitToContent();
	});
	updateYouTubeMode();
}

/* The choice applies only while Sends is desktop and mobile. One stream hides
 * the fields that name broadcasts DualStream creates, since that stream keeps
 * its own in YouTube Studio. */
void DestinationDialog::updateYouTubeMode()
{
	const bool both = canvasCombo->currentData().toString() == QLatin1String("both");
	const bool one = ytMode && both && ytMode->currentData().toBool();
	if (ytModeBox) {
		ytModeBox->setVisible(both);
		ytModeNote->setText(dsrText(one ? "YouTubeDual.ModeOneNote" : "YouTubeDual.ModeTwoNote"));
	}
	ytScheduled->setVisible(!one);
	const QList<QWidget *> fields{ytLandscapeTitle, ytPortraitTitle, ytDescription, ytPrivacy};
	for (QWidget *field : fields)
		ytForm->setRowVisible(field, !one);
	if (ytDual)
		ytDual->setVisible(one);
}

/* Two streams turns off a setup the website holds, or the relay would still
 * send one stream. Refused while that stream is live, in which case the
 * choice goes back to one stream with the reason on screen. */
void DestinationDialog::chooseYouTubeMode()
{
	const bool one = ytMode->currentData().toBool();
	if (!one && ytDual->hasSetup()) {
		QPointer<DestinationDialog> self(this);
		ytDual->turnOff([self](bool ok) {
			if (!self)
				return;
			if (ok) {
				dsrSetYouTubeOneStreamChosen(self->existing.id, false);
			} else {
				const QSignalBlocker block(self->ytMode);
				self->ytMode->setCurrentIndex(0);
			}
			self->updateYouTubeMode();
			self->fitToContent();
		});
		return;
	}
	updateYouTubeMode();
	fitToContent();
}

/* Hidden rows leave their space behind, so the window is fitted to what it
 * shows once the layout has settled. */
void DestinationDialog::fitToContent()
{
	QTimer::singleShot(0, this, [this]() { adjustSize(); });
}
