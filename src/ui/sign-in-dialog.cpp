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

#include "sign-in-dialog.hpp"

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPointer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <initializer_list>

#include "../relay-auth.hpp"
#include "dsr-ui-common.hpp"

namespace {

/* Everything in the window lines up to the fields, so they set its width. */
constexpr int kFieldWidth = 344;

QLineEdit *makeField()
{
	QLineEdit *field = new QLineEdit;
	field->setMinimumHeight(36);
	field->setMinimumWidth(kFieldWidth);
	return field;
}

/* A field with its label above it. The label's line has room on the right
 * for a link that belongs to the field. */
QWidget *makeRow(const char *labelKey, QLineEdit *field, QWidget *aside = nullptr)
{
	QWidget *row = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(row);
	layout->setContentsMargins(0, 0, 0, 14);
	layout->setSpacing(6);

	QHBoxLayout *top = new QHBoxLayout;
	top->setContentsMargins(0, 0, 0, 0);
	QLabel *label = new QLabel(dsrText(labelKey));
	label->setObjectName(QStringLiteral("fieldLabel"));
	label->setBuddy(field);
	field->setAccessibleName(label->text());
	top->addWidget(label);
	top->addStretch();
	if (aside)
		top->addWidget(aside);

	layout->addLayout(top);
	layout->addWidget(field);
	return row;
}

QHBoxLayout *centered(std::initializer_list<QWidget *> widgets)
{
	QHBoxLayout *row = new QHBoxLayout;
	row->setContentsMargins(0, 0, 0, 0);
	row->setSpacing(4);
	row->addStretch();
	for (QWidget *widget : widgets)
		row->addWidget(widget);
	row->addStretch();
	return row;
}

} // namespace

SignInDialog::SignInDialog(RelayAuth *auth, QWidget *parent) : QDialog(parent), auth(auth)
{
	setWindowTitle(dsrBrandTitle());
	setStyleSheet(dsrSharedStyleSheet());

	QVBoxLayout *root = new QVBoxLayout(this);
	root->setContentsMargins(28, 24, 28, 24);
	root->setSpacing(0);
	/* The window follows its contents when the name field comes and goes. */
	root->setSizeConstraint(QLayout::SetFixedSize);

	root->addWidget(dsrMakeBrandHeader());
	root->addSpacing(22);

	heading = new QLabel;
	heading->setObjectName(QStringLiteral("formHeading"));
	root->addWidget(heading);
	if (dsrAitumBranded()) {
		root->addSpacing(4);
		root->addWidget(dsrMakeNote(dsrText("SignIn.AitumNote")));
	}
	root->addSpacing(18);

	name = makeField();
	email = makeField();
	password = makeField();
	password->setEchoMode(QLineEdit::Password);
	forgot = dsrMakeLinkButton(dsrText("SignIn.Forgot"));

	nameRow = makeRow("SignIn.Name", name);
	root->addWidget(nameRow);
	root->addWidget(makeRow("SignIn.Email", email));
	QWidget *passwordRow = makeRow("SignIn.Password", password, forgot);
	hint = dsrMakeNote(dsrText("SignIn.PasswordHint"));
	passwordRow->layout()->addWidget(hint);
	root->addWidget(passwordRow);

	error = new QLabel;
	error->setObjectName(QStringLiteral("formError"));
	error->setWordWrap(true);
	error->setContentsMargins(0, 0, 0, 12);
	error->setVisible(false);
	root->addWidget(error);

	primary = new QPushButton;
	primary->setObjectName(QStringLiteral("primaryButton"));
	primary->setCursor(Qt::PointingHandCursor);
	primary->setDefault(true);
	primary->setMinimumHeight(38);
	root->addWidget(primary);
	root->addSpacing(16);

	switchQuestion = new QLabel;
	switchQuestion->setObjectName(QStringLiteral("mutedText"));
	switchMode = dsrMakeLinkButton(QString());
	root->addLayout(centered({switchQuestion, switchMode}));
	root->addSpacing(8);

	browser = dsrMakeLinkButton(dsrText("SignIn.Browser"));
	root->addLayout(centered({browser}));
	browserNote = dsrMakeNote(QString());
	browserNote->setAlignment(Qt::AlignHCenter);
	browserNote->setContentsMargins(0, 6, 0, 0);
	browserNote->setVisible(false);
	root->addWidget(browserNote);

	connect(primary, &QPushButton::clicked, this, &SignInDialog::submit);
	connect(switchMode, &QPushButton::clicked, this, [this]() { setCreating(!creating); });
	connect(forgot, &QPushButton::clicked, this,
		[this]() { QDesktopServices::openUrl(QUrl(this->auth->webUrl(QStringLiteral("/?login=true")))); });
	connect(browser, &QPushButton::clicked, this, &SignInDialog::useBrowser);
	connect(auth, &RelayAuth::pairingFinished, this, &SignInDialog::pairingFinished);

	setCreating(false);
}

void SignInDialog::setCreating(bool create)
{
	creating = create;
	heading->setText(dsrText(creating ? "SignIn.CreateTitle" : "SignIn.Title"));
	nameRow->setVisible(creating);
	hint->setVisible(creating);
	forgot->setVisible(!creating);
	primary->setText(dsrText(creating ? "SignIn.Create" : "SignIn.Submit"));
	switchQuestion->setText(dsrText(creating ? "SignIn.HaveAccount" : "SignIn.NoAccount"));
	switchMode->setText(dsrText(creating ? "SignIn.ToSignIn" : "SignIn.ToCreate"));
	error->setVisible(false);
	(creating ? name : email)->setFocus();
}

void SignInDialog::submit()
{
	if (!primary->isEnabled())
		return;
	if (email->text().trimmed().isEmpty() || password->text().isEmpty() ||
	    (creating && name->text().trimmed().isEmpty())) {
		showError(QStringLiteral("SignIn.Missing"));
		return;
	}
	error->setVisible(false);
	setBusy(true);
	const QPointer<SignInDialog> guard(this);
	auto failed = [guard](const QString &key) {
		if (!guard)
			return;
		guard->setBusy(false);
		guard->showError(key);
	};
	if (creating)
		auth->createAccount(name->text(), email->text(), password->text(), failed);
	else
		auth->signInWithPassword(email->text(), password->text(), failed);
}

void SignInDialog::useBrowser()
{
	auth->startPairing(true);
	browserNote->setText(auth->pairing() ? dsrText("SignIn.BrowserWaiting").arg(auth->pairingCode())
					     : dsrText("SignIn.BrowserOpening"));
	browserNote->setVisible(true);
	connect(auth, &RelayAuth::pairingChanged, browserNote, [this]() {
		if (auth->pairing())
			browserNote->setText(dsrText("SignIn.BrowserWaiting").arg(auth->pairingCode()));
	});
}

void SignInDialog::setBusy(bool busy)
{
	for (QWidget *widget :
	     {static_cast<QWidget *>(name), static_cast<QWidget *>(email), static_cast<QWidget *>(password),
	      static_cast<QWidget *>(forgot), static_cast<QWidget *>(switchMode), static_cast<QWidget *>(browser),
	      static_cast<QWidget *>(primary)})
		widget->setEnabled(!busy);
	primary->setText(busy ? dsrText(creating ? "SignIn.Creating" : "SignIn.Working")
			      : dsrText(creating ? "SignIn.Create" : "SignIn.Submit"));
}

void SignInDialog::showError(const QString &key)
{
	error->setText(dsrText(key.toUtf8().constData()));
	error->setVisible(true);
}

void SignInDialog::pairingFinished(bool ok, const QString &errorKey)
{
	if (ok) {
		accept();
		return;
	}
	setBusy(false);
	browserNote->setVisible(false);
	showError(errorKey);
}

/* A code left waiting would keep polling after the window is gone. */
void SignInDialog::done(int result)
{
	if (!auth->signedIn())
		auth->cancelPairing();
	QDialog::done(result);
}
