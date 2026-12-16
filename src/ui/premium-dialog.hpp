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
#include <QString>

#include "../relay-checkout.hpp"

class QButtonGroup;
class QFrame;
class QLabel;
class QPushButton;
class QStackedWidget;
class QVBoxLayout;
struct QCefCookieManager;
class QCefWidget;
class RelayAuth;

/* Buy Premium without leaving OBS: pick a plan, pay on Stripe's page in
 * OBS's built-in browser, get a confirmation. Without the built-in browser
 * the page opens in the default browser, and the payment is checked when OBS
 * comes back to the foreground. */
class PremiumDialog : public QDialog {
	Q_OBJECT

public:
	explicit PremiumDialog(RelayAuth *auth, QWidget *parent = nullptr);
	~PremiumDialog() override;

signals:
	/* The subscription went through. The dock then checks access with the
	 * relay itself. */
	void purchased();

private slots:
	/* Connected with SIGNAL()/SLOT() strings, since QCefWidget's meta
	 * object lives in obs-browser. */
	void browserUrlChanged(const QString &url);

private:
	enum MessageButton {
		CheckAgain = 1,
		Back = 2,
		Account = 4,
	};

	void buildChoosePage();
	void buildPayPage();
	void buildMessagePage();

	void loadPlans();
	void showPlans(const DsrPlans &plans);
	void setChooseStatus(const QString &text, bool retry);
	void startCheckout();
	void showChoose(const QString &status = QString());
	void showMessage(const QString &text, int buttons);
	void confirm();

	/* Defined in premium-browser.cpp, along with the destructor. */
	void openCheckout(const QString &url);
	void createBrowser(const QString &url);
	void openSystemBrowser(const QString &url);
	void closeBrowser();
	void applicationStateChanged(Qt::ApplicationState state);

	RelayAuth *auth;
	QStackedWidget *stack = nullptr;

	QWidget *choosePage = nullptr;
	/* Hidden until there are plans to put in it. */
	QFrame *planCard = nullptr;
	QVBoxLayout *planList = nullptr;
	QButtonGroup *planGroup = nullptr;
	QLabel *trialLabel = nullptr;
	QLabel *chooseStatus = nullptr;
	QPushButton *retryButton = nullptr;
	QPushButton *continueButton = nullptr;

	QWidget *payPage = nullptr;
	QVBoxLayout *payLayout = nullptr;
	QCefWidget *browser = nullptr;
	QCefCookieManager *cookies = nullptr;

	QWidget *messagePage = nullptr;
	QLabel *messageLabel = nullptr;
	QPushButton *checkAgainButton = nullptr;
	QPushButton *backButton = nullptr;
	QPushButton *accountButton = nullptr;

	QString sessionId;
	/* Set while paying in the default browser. OBS regaining focus then
	 * triggers a check. */
	bool inSystemBrowser = false;
	bool confirming = false;
};
