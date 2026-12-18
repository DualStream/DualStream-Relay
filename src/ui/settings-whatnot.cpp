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

/* The Whatnot Show Tools card: the connection's switch and password, what it
 * is doing right now, and the steps on Whatnot's side. Everything shown
 * follows the link's own statusChanged, so the card is right whether the
 * change came from here or from Show Tools. */

#include "settings-dialog.hpp"

#include <QCheckBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include "../vertical-canvas.hpp"
#include "../whatnot-link.hpp"
#include "dsr-ui-common.hpp"

namespace {

struct WhatnotStatusText {
	const char *pillState;
	const char *pillKey;
	QString line;
};

WhatnotStatusText describe(const WhatnotLink *link)
{
	const QString port = QString::number(WhatnotLink::kPort);
	if (link->live())
		return {"live", "Whatnot.Pill.Live", dsrText("Whatnot.Status.Live")};
	if (link->outputState() == WhatnotOutput::Starting)
		return {"ready", "Whatnot.Pill.Starting", dsrText("Whatnot.Status.Starting")};
	if (!link->enabled())
		return {"", "Whatnot.Pill.Off", dsrText("Whatnot.Status.Off")};

	switch (link->problem()) {
	case WhatnotLink::Problem::PasswordRequired:
		return {"warn", "Whatnot.Pill.Off", dsrText("Whatnot.Status.Password")};
	case WhatnotLink::Problem::PortInUse:
		return {"error", "Whatnot.Pill.Blocked", dsrText("Whatnot.Status.Port").arg(port)};
	case WhatnotLink::Problem::Failed:
		return {"error", "Whatnot.Pill.Blocked", dsrText("Whatnot.Status.Failed")};
	case WhatnotLink::Problem::None:
		break;
	}

	if (link->clients() > 0)
		return {"onair", "Whatnot.Pill.Connected",
			dsrText(link->showReady() ? "Whatnot.Status.Ready" : "Whatnot.Status.Connected")};
	return {"ready", "Whatnot.Pill.Waiting", dsrText("Whatnot.Status.Waiting").arg(port)};
}

} // namespace

void SettingsDialog::buildWhatnotCard(QVBoxLayout *root)
{
	WhatnotLink *link = WhatnotLink::instance();
	QVBoxLayout *body = addCard(root, "Whatnot.Header");
	QWidget *host = body->parentWidget();

	body->addWidget(dsrMakeNote(dsrText("Whatnot.Intro")));

	QHBoxLayout *statusRow = new QHBoxLayout;
	statusRow->setContentsMargins(0, 0, 0, 0);
	QLabel *pill = new QLabel;
	pill->setObjectName(QStringLiteral("statusPill"));
	statusRow->addWidget(pill);
	QLabel *status = new QLabel;
	status->setObjectName(QStringLiteral("bodyText"));
	status->setWordWrap(true);
	statusRow->addWidget(status, 1);
	body->addLayout(statusRow);

	QLabel *notice = dsrMakeNote(QString());
	notice->setVisible(false);
	body->addWidget(notice);

	QPushButton *stop = new QPushButton(dsrText("Whatnot.StopHere"));
	stop->setObjectName(QStringLiteral("endButton"));
	stop->setCursor(Qt::PointingHandCursor);
	connect(stop, &QPushButton::clicked, this, [link]() { link->stopFromHere(); });
	QHBoxLayout *stopRow = new QHBoxLayout;
	stopRow->setContentsMargins(0, 0, 0, 0);
	stopRow->addWidget(stop);
	stopRow->addStretch();
	body->addLayout(stopRow);

	QCheckBox *toggle = new QCheckBox(dsrText("Whatnot.Toggle"));
	connect(toggle, &QCheckBox::toggled, this, [link](bool on) { link->setEnabled(on); });
	body->addWidget(toggle);

	QLabel *passwordLabel = new QLabel(dsrText("Whatnot.PasswordLabel"));
	passwordLabel->setObjectName(QStringLiteral("bodyText"));
	body->addWidget(passwordLabel);
	QHBoxLayout *passwordRow = new QHBoxLayout;
	passwordRow->setContentsMargins(0, 0, 0, 0);
	QLineEdit *password = new QLineEdit;
	password->setEchoMode(QLineEdit::Password);
	password->setPlaceholderText(dsrText("Whatnot.PasswordPlaceholder").arg(WhatnotLink::kMinPasswordLength));
	passwordRow->addWidget(password, 1);
	QPushButton *save = new QPushButton(dsrText("Whatnot.PasswordSave"));
	save->setObjectName(QStringLiteral("secondaryButton"));
	save->setCursor(Qt::PointingHandCursor);
	passwordRow->addWidget(save);
	body->addLayout(passwordRow);
	QLabel *passwordNote = dsrMakeNote(QString());
	body->addWidget(passwordNote);

	auto savePassword = [link, password, passwordNote]() {
		const QString value = password->text();
		if (value.size() < WhatnotLink::kMinPasswordLength) {
			passwordNote->setText(dsrText("Whatnot.PasswordShort").arg(WhatnotLink::kMinPasswordLength));
			return;
		}
		if (!link->setPassword(value)) {
			passwordNote->setText(dsrText("Whatnot.PasswordSaveFailed"));
			return;
		}
		password->clear();
		passwordNote->setText(dsrText("Whatnot.PasswordSaved"));
	};
	connect(save, &QPushButton::clicked, this, savePassword);
	connect(password, &QLineEdit::returnPressed, this, savePassword);

	VerticalCanvas *vertical = VerticalCanvas::instance();
	QLabel *mobileNote = dsrMakeNote(dsrText("Whatnot.NeedsMobile"));
	body->addWidget(mobileNote);

	/* Whatnot's side of it, in the order it happens. */
	QString steps;
	int number = 0;
	for (const char *key : {"Whatnot.Step.Connect", "Whatnot.Step.Chrome", "Whatnot.Step.Password",
				"Whatnot.Step.Start", "Whatnot.Step.End"})
		steps += QStringLiteral("%1. %2\n").arg(++number).arg(dsrText(key));
	QLabel *stepList = dsrMakeNote(steps.trimmed());
	body->addWidget(stepList);

	auto refresh = [link, vertical, pill, status, notice, stop, toggle, password, save, passwordNote,
			mobileNote]() {
		const WhatnotStatusText text = describe(link);
		pill->setText(dsrText(text.pillKey));
		pill->setProperty("state", QString::fromLatin1(text.pillState));
		dsrRepolish(pill);
		status->setText(text.line);

		notice->setText(link->notice());
		notice->setVisible(!link->notice().isEmpty());
		stop->setVisible(link->outputState() != WhatnotOutput::Stopped);

		/* A running show went out with these settings, so they hold
		 * still until it ends. */
		const bool locked = link->outputState() != WhatnotOutput::Stopped;
		const QSignalBlocker block(toggle);
		toggle->setChecked(link->enabled());
		toggle->setEnabled(!locked);
		password->setEnabled(!locked);
		save->setEnabled(!locked);
		if (locked)
			passwordNote->setText(dsrText("Whatnot.Locked"));
		else if (passwordNote->text().isEmpty() || passwordNote->text() == dsrText("Whatnot.Locked"))
			passwordNote->setText(link->passwordSet() ? dsrText("Whatnot.PasswordSaved") : QString());
		passwordNote->setVisible(!passwordNote->text().isEmpty());

		mobileNote->setVisible(link->enabled() && (!vertical || !vertical->mobileAvailable()));
	};
	connect(link, &WhatnotLink::statusChanged, host, refresh);
	if (vertical)
		connect(vertical, &VerticalCanvas::changed, host, refresh);
	refresh();
}
