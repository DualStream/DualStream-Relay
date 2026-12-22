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

#include "account-dialog.hpp"

#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonObject>
#include <QLabel>
#include <QLocale>
#include <QPointer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <obs-module.h>

#include "../relay-auth.hpp"
#include "dsr-ui-common.hpp"

namespace {

QPushButton *makeButton(const QString &text, const char *objectName)
{
	QPushButton *button = new QPushButton(text);
	button->setObjectName(QLatin1String(objectName));
	button->setCursor(Qt::PointingHandCursor);
	return button;
}

QString dayOf(const QString &iso)
{
	const QDateTime when = QDateTime::fromString(iso, Qt::ISODate);
	return when.isValid() ? QLocale().toString(when.toLocalTime().date(), QStringLiteral("MMM d, yyyy"))
			      : QString();
}

} // namespace

AccountDialog::AccountDialog(RelayAuth *auth, QWidget *parent) : QDialog(parent), auth(auth)
{
	setWindowTitle(dsrBrandTitle());
	setMinimumWidth(400);
	setStyleSheet(dsrSharedStyleSheet());

	QVBoxLayout *root = new QVBoxLayout(this);
	root->setContentsMargins(28, 24, 28, 24);
	root->setSpacing(12);
	root->addWidget(dsrMakeBrandHeader());
	root->addSpacing(10);
	QLabel *heading = new QLabel(dsrText("Account.Title"));
	heading->setObjectName(QStringLiteral("formHeading"));
	root->addWidget(heading);

	QFrame *card = new QFrame;
	card->setObjectName(QStringLiteral("settingsCard"));
	QVBoxLayout *body = new QVBoxLayout(card);
	body->setContentsMargins(14, 12, 14, 12);
	body->setSpacing(4);
	QLabel *email = new QLabel(auth->email().isEmpty() ? dsrText("Settings.SignedIn") : auth->email());
	email->setObjectName(QStringLiteral("settingsValue"));
	email->setTextInteractionFlags(Qt::TextSelectableByMouse);
	body->addWidget(email);
	planLine = new QLabel(dsrText("Account.Loading"));
	planLine->setObjectName(QStringLiteral("mutedText"));
	body->addWidget(planLine);
	root->addWidget(card);

	planButton = makeButton(QString(), "primaryButton");
	planButton->setVisible(false);
	root->addWidget(planButton);

	status = dsrMakeNote(QString());
	status->setVisible(false);
	root->addWidget(status);

	QHBoxLayout *buttons = new QHBoxLayout;
	buttons->setContentsMargins(0, 0, 0, 0);
	QPushButton *signOut = makeButton(dsrText("Settings.SignOut"), "secondaryButton");
	QPushButton *close = makeButton(dsrText("Button.Close"), "secondaryButton");
	buttons->addWidget(signOut);
	buttons->addStretch();
	buttons->addWidget(close);
	root->addLayout(buttons);

	connect(planButton, &QPushButton::clicked, this, [this]() {
		if (paid) {
			openBilling();
		} else {
			emit upgradeRequested();
			accept();
		}
	});
	connect(signOut, &QPushButton::clicked, this, [this]() {
		this->auth->signOut();
		accept();
	});
	connect(close, &QPushButton::clicked, this, &QDialog::reject);

	load();
}

void AccountDialog::load()
{
	const QPointer<AccountDialog> guard(this);
	auth->get(QStringLiteral("/api/auth/user"), [guard](const DsrApiResult &result) {
		if (!guard)
			return;
		if (!result.ok()) {
			guard->planLine->setText(dsrText("Account.Unread"));
			return;
		}
		guard->showPlan(result.body.value(QStringLiteral("data")).toObject());
	});
}

void AccountDialog::showPlan(const QJsonObject &user)
{
	const QJsonObject subscription = user.value(QStringLiteral("subscription")).toObject();
	const QString state = subscription.value(QStringLiteral("status")).toString();
	const QString until = dayOf(subscription.value(QStringLiteral("currentPeriodEnd")).toString());
	const bool ending = subscription.value(QStringLiteral("cancelAtPeriodEnd")).toBool();
	paid = user.value(QStringLiteral("isPaidUser")).toBool();

	QString line = dsrText("Account.Free");
	if (state == QLatin1String("trialing"))
		line = until.isEmpty() ? dsrText("Account.Trial") : dsrText("Account.TrialEnds").arg(until);
	else if (paid && until.isEmpty())
		line = dsrText("Account.Premium");
	else if (paid)
		line = dsrText(ending ? "Account.PremiumEnds" : "Account.PremiumRenews").arg(until);
	planLine->setText(line);

	planButton->setText(paid ? dsrText("Account.Billing")
				 : dsrText(dsrAitumBranded() ? "Account.UpgradeAitum" : "Account.Upgrade"));
	planButton->setObjectName(QLatin1String(paid ? "secondaryButton" : "primaryButton"));
	dsrRepolish(planButton);
	planButton->setVisible(true);
}

/* Stripe's own page, reached through a session the website opens for this
 * account. Store subscriptions have no Stripe customer, and are managed
 * where they were bought. */
void AccountDialog::openBilling()
{
	planButton->setEnabled(false);
	QJsonObject body;
	body.insert(QStringLiteral("returnUrl"), auth->webUrl(QStringLiteral("/account")));
	const QPointer<AccountDialog> guard(this);
	auth->post(QStringLiteral("/api/stripe/customer-portal"), body, [guard](const DsrApiResult &result) {
		if (!guard)
			return;
		guard->planButton->setEnabled(true);
		const QString url = result.body.value(QStringLiteral("portalUrl")).toString();
		if (result.ok() && !url.isEmpty()) {
			QDesktopServices::openUrl(QUrl(url));
			guard->showStatus(dsrText("Account.BillingOpened"));
			return;
		}
		guard->showStatus(dsrText(!result.transportOk    ? "Error.Network"
					  : result.status == 400 ? "Account.NoBilling"
								 : "Account.BillingFailed"));
	});
}

void AccountDialog::showStatus(const QString &text)
{
	status->setText(text);
	status->setVisible(!text.isEmpty());
}
