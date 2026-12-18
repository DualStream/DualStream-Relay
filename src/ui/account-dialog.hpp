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

class QJsonObject;
class QLabel;
class QPushButton;
class RelayAuth;

/* The account, inside OBS: who is signed in, the plan and when it renews,
 * billing, and signing out. Billing itself is Stripe's page, the one part
 * that has to open in the browser. */
class AccountDialog : public QDialog {
	Q_OBJECT

public:
	explicit AccountDialog(RelayAuth *auth, QWidget *parent = nullptr);

signals:
	void upgradeRequested();

private:
	void load();
	void showPlan(const QJsonObject &user);
	void openBilling();
	void showStatus(const QString &text);

	RelayAuth *auth;
	bool paid = false;
	QLabel *planLine = nullptr;
	QLabel *status = nullptr;
	QPushButton *planButton = nullptr;
};
