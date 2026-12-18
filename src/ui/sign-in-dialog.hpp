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

class QLabel;
class QLineEdit;
class QPushButton;
class QWidget;
class RelayAuth;

/* Signing in, or making an account, without leaving OBS. The browser stays
 * an option for anyone who would rather approve the code there. */
class SignInDialog : public QDialog {
	Q_OBJECT

public:
	explicit SignInDialog(RelayAuth *auth, QWidget *parent = nullptr);

protected:
	void done(int result) override;

private:
	void setCreating(bool creating);
	void submit();
	void useBrowser();
	void setBusy(bool busy);
	void showError(const QString &key);
	void pairingFinished(bool ok, const QString &errorKey);

	RelayAuth *auth;
	bool creating = false;
	QLabel *heading = nullptr;
	QWidget *nameRow = nullptr;
	QLineEdit *name = nullptr;
	QLineEdit *email = nullptr;
	QLineEdit *password = nullptr;
	QLabel *hint = nullptr;
	QLabel *error = nullptr;
	QLabel *browserNote = nullptr;
	QLabel *switchQuestion = nullptr;
	QPushButton *primary = nullptr;
	QPushButton *switchMode = nullptr;
	QPushButton *forgot = nullptr;
	QPushButton *browser = nullptr;
};
