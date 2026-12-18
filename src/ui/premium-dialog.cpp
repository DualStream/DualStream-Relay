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

#include "premium-dialog.hpp"

#include <QApplication>
#include <QButtonGroup>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPointer>
#include <QPushButton>
#include <QRadioButton>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <obs-module.h>

#include "../relay-auth.hpp"
#include "dsr-ui-common.hpp"

namespace {

const char *titleKey()
{
	return dsrInStreamSuite() ? "Premium.TitleAitum" : "Premium.Title";
}

QPushButton *makeButton(const QString &text, const char *objectName)
{
	QPushButton *button = new QPushButton(text);
	button->setObjectName(QLatin1String(objectName));
	button->setCursor(Qt::PointingHandCursor);
	return button;
}

/* Label for a plan. Empty for an interval this version doesn't know, so it
 * gets skipped instead of showing a raw code. */
QString planText(const DsrPlan &plan)
{
	if (plan.interval == QLatin1String("monthly"))
		return dsrText("Premium.Monthly").arg(plan.price);
	if (plan.interval == QLatin1String("annual"))
		return plan.perMonth.isEmpty() ? dsrText("Premium.Annual").arg(plan.price)
					       : dsrText("Premium.AnnualPerMonth").arg(plan.price, plan.perMonth);
	return QString();
}

} // namespace

PremiumDialog::PremiumDialog(RelayAuth *auth, QWidget *parent) : QDialog(parent), auth(auth)
{
	setWindowTitle(dsrText(titleKey()));
	setMinimumWidth(440);
	setStyleSheet(dsrSharedStyleSheet());

	QVBoxLayout *root = new QVBoxLayout(this);
	stack = new QStackedWidget;
	root->addWidget(stack);

	buildChoosePage();
	buildPayPage();
	buildMessagePage();

	connect(qApp, &QGuiApplication::applicationStateChanged, this, &PremiumDialog::applicationStateChanged);

	showChoose();
	loadPlans();
}

void PremiumDialog::buildChoosePage()
{
	choosePage = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(choosePage);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(10);

	layout->addWidget(dsrMakeSectionHeader(titleKey()));
	QLabel *body = new QLabel(dsrText(dsrInStreamSuite() ? "Premium.UpsellAitum" : "Direct.Upsell"));
	body->setObjectName(QStringLiteral("bodyText"));
	body->setWordWrap(true);
	layout->addWidget(body);

	planCard = new QFrame;
	planCard->setObjectName(QStringLiteral("settingsCard"));
	planCard->setVisible(false);
	planList = new QVBoxLayout(planCard);
	planList->setContentsMargins(14, 12, 14, 12);
	planList->setSpacing(8);
	planGroup = new QButtonGroup(this);
	layout->addWidget(planCard);

	trialLabel = dsrMakeNote(QString());
	trialLabel->setVisible(false);
	layout->addWidget(trialLabel);

	chooseStatus = new QLabel;
	chooseStatus->setWordWrap(true);
	layout->addWidget(chooseStatus);

	layout->addStretch();

	QHBoxLayout *buttons = new QHBoxLayout;
	retryButton = makeButton(dsrText("Button.Retry"), "secondaryButton");
	connect(retryButton, &QPushButton::clicked, this, &PremiumDialog::loadPlans);
	buttons->addWidget(retryButton);
	buttons->addStretch();
	QPushButton *close = makeButton(dsrText("Button.Close"), "secondaryButton");
	connect(close, &QPushButton::clicked, this, &QDialog::reject);
	buttons->addWidget(close);
	continueButton = makeButton(dsrText("Premium.Continue"), "primaryButton");
	connect(continueButton, &QPushButton::clicked, this, &PremiumDialog::startCheckout);
	buttons->addWidget(continueButton);
	layout->addLayout(buttons);

	stack->addWidget(choosePage);
}

/* The browser is inserted between the note and the buttons when a page
 * opens. */
void PremiumDialog::buildPayPage()
{
	payPage = new QWidget;
	payLayout = new QVBoxLayout(payPage);
	payLayout->setContentsMargins(0, 0, 0, 0);
	payLayout->setSpacing(8);
	payLayout->addWidget(dsrMakeNote(dsrText("Premium.PayNote")));

	QHBoxLayout *buttons = new QHBoxLayout;
	QPushButton *back = makeButton(dsrText("Premium.Back"), "secondaryButton");
	connect(back, &QPushButton::clicked, this, [this]() {
		closeBrowser();
		showChoose();
	});
	buttons->addWidget(back);
	buttons->addStretch();
	payLayout->addLayout(buttons);

	stack->addWidget(payPage);
}

void PremiumDialog::buildMessagePage()
{
	messagePage = new QWidget;
	QVBoxLayout *layout = new QVBoxLayout(messagePage);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(10);

	layout->addWidget(dsrMakeSectionHeader(titleKey()));
	messageLabel = new QLabel;
	messageLabel->setObjectName(QStringLiteral("bodyText"));
	messageLabel->setWordWrap(true);
	layout->addWidget(messageLabel);
	layout->addStretch();

	QHBoxLayout *buttons = new QHBoxLayout;
	backButton = makeButton(dsrText("Premium.Back"), "secondaryButton");
	connect(backButton, &QPushButton::clicked, this, [this]() {
		inSystemBrowser = false;
		showChoose();
	});
	buttons->addWidget(backButton);
	buttons->addStretch();
	accountButton = makeButton(dsrText("Settings.OpenAccount"), "secondaryButton");
	connect(accountButton, &QPushButton::clicked, this,
		[this]() { QDesktopServices::openUrl(QUrl(this->auth->webUrl(QStringLiteral("/account")))); });
	buttons->addWidget(accountButton);
	QPushButton *close = makeButton(dsrText("Button.Close"), "secondaryButton");
	connect(close, &QPushButton::clicked, this, &QDialog::accept);
	buttons->addWidget(close);
	checkAgainButton = makeButton(dsrText("Premium.CheckAgain"), "primaryButton");
	connect(checkAgainButton, &QPushButton::clicked, this, &PremiumDialog::confirm);
	buttons->addWidget(checkAgainButton);
	layout->addLayout(buttons);

	stack->addWidget(messagePage);
}

void PremiumDialog::loadPlans()
{
	setChooseStatus(dsrText("Premium.Loading"), false);
	continueButton->setEnabled(false);
	QPointer<PremiumDialog> guard(this);
	dsrLoadPlans(auth, [guard](bool ok, const DsrPlans &plans) {
		if (!guard)
			return;
		if (ok)
			guard->showPlans(plans);
		else
			guard->setChooseStatus(dsrText("Premium.LoadFailed"), true);
	});
}

void PremiumDialog::showPlans(const DsrPlans &plans)
{
	for (QAbstractButton *old : planGroup->buttons()) {
		planGroup->removeButton(old);
		delete old;
	}
	for (const DsrPlan &plan : plans.plans) {
		const QString text = planText(plan);
		if (text.isEmpty())
			continue;
		QRadioButton *option = new QRadioButton(text);
		option->setProperty("interval", plan.interval);
		option->setCursor(Qt::PointingHandCursor);
		planGroup->addButton(option);
		planList->addWidget(option);
	}
	planCard->setVisible(!planGroup->buttons().isEmpty());
	if (planGroup->buttons().isEmpty()) {
		setChooseStatus(dsrText("Premium.LoadFailed"), true);
		return;
	}
	planGroup->buttons().first()->setChecked(true);

	trialLabel->setText(dsrText("Premium.Trial").arg(plans.trialDays));
	trialLabel->setVisible(plans.trialDays > 0);
	setChooseStatus(QString(), false);
	continueButton->setEnabled(true);
}

void PremiumDialog::setChooseStatus(const QString &text, bool retry)
{
	chooseStatus->setText(text);
	chooseStatus->setVisible(!text.isEmpty());
	retryButton->setVisible(retry);
}

void PremiumDialog::startCheckout()
{
	QAbstractButton *chosen = planGroup->checkedButton();
	if (!chosen)
		return;
	continueButton->setEnabled(false);
	setChooseStatus(dsrText("Premium.Opening"), false);

	QPointer<PremiumDialog> guard(this);
	dsrStartCheckout(auth, chosen->property("interval").toString(),
			 [guard](DsrCheckoutStart start, const QString &url, const QString &id) {
				 if (!guard)
					 return;
				 if (start == DsrCheckoutStart::Opened) {
					 guard->sessionId = id;
					 guard->openCheckout(url);
					 return;
				 }
				 guard->continueButton->setEnabled(true);
				 if (start == DsrCheckoutStart::Subscribed)
					 guard->showMessage(dsrText("Premium.Subscribed"), Back | Account);
				 else
					 guard->setChooseStatus(dsrText("Premium.OpenFailed"), false);
			 });
}

void PremiumDialog::showChoose(const QString &status)
{
	setChooseStatus(status, false);
	continueButton->setEnabled(planGroup->checkedButton() != nullptr);
	stack->setCurrentWidget(choosePage);
}

void PremiumDialog::showMessage(const QString &text, int buttons)
{
	messageLabel->setText(text);
	checkAgainButton->setVisible(buttons & CheckAgain);
	backButton->setVisible(buttons & Back);
	accountButton->setVisible(buttons & Account);
	stack->setCurrentWidget(messagePage);
}

/* Asks the website (which asks Stripe) whether the session is paid. Runs
 * once when the payment page finishes and again on Check again. */
void PremiumDialog::confirm()
{
	if (confirming || sessionId.isEmpty())
		return;
	confirming = true;
	showMessage(dsrText("Premium.Checking"), 0);

	QPointer<PremiumDialog> guard(this);
	dsrConfirmCheckout(auth, sessionId, [guard](DsrCheckoutState state) {
		if (!guard)
			return;
		guard->confirming = false;
		switch (state) {
		case DsrCheckoutState::Complete:
			guard->inSystemBrowser = false;
			guard->sessionId.clear();
			guard->showMessage(dsrText(dsrInStreamSuite() ? "Premium.DoneAitum" : "Premium.Done"), 0);
			emit guard->purchased();
			break;
		case DsrCheckoutState::Open:
			guard->showMessage(dsrText(guard->inSystemBrowser ? "Premium.InBrowser" : "Premium.NotPaid"),
					   CheckAgain | Back);
			break;
		case DsrCheckoutState::Expired:
			guard->inSystemBrowser = false;
			guard->sessionId.clear();
			guard->showMessage(dsrText("Premium.Expired"), Back);
			break;
		case DsrCheckoutState::Failed:
			guard->showMessage(dsrText("Premium.CheckFailed"), CheckAgain | Back | Account);
			break;
		}
	});
}
