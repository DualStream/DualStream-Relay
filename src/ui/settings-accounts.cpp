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

/* The Twitch accounts card: which Twitch account this DualStream account
 * streams to, and the saved ones it can switch to (website
 * lib/saved-accounts.ts). The account it replaces is kept, so switching back
 * is one click. Relay destinations follow the switch on the server. Adding an
 * account signs in to Twitch, which happens on the account page. */

#include "settings-dialog.hpp"

#include <QDesktopServices>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonObject>
#include <QLabel>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

#include <obs-frontend-api.h>

#include "dsr-ui-common.hpp"

void SettingsDialog::buildAccountsCard(QVBoxLayout *root)
{
	QVBoxLayout *body = addCard(root, "Accounts.Title");

	accountsInUse = new QLabel;
	accountsInUse->setObjectName(QStringLiteral("settingsValue"));
	accountsInUse->setWordWrap(true);
	body->addWidget(accountsInUse);

	accountsList = new QVBoxLayout;
	accountsList->setContentsMargins(0, 0, 0, 0);
	accountsList->setSpacing(6);
	body->addLayout(accountsList);

	accountsNote = dsrMakeNote(QString());
	accountsNote->setVisible(false);
	body->addWidget(accountsNote);

	QPushButton *add = new QPushButton(dsrText("Accounts.Add"));
	add->setObjectName(QStringLiteral("secondaryButton"));
	add->setCursor(Qt::PointingHandCursor);
	connect(add, &QPushButton::clicked, this,
		[this]() { QDesktopServices::openUrl(QUrl(auth->webUrl(QStringLiteral("/account")))); });
	QHBoxLayout *actions = new QHBoxLayout;
	actions->setContentsMargins(0, 0, 0, 0);
	actions->addWidget(add);
	actions->addStretch();
	body->addLayout(actions);

	loadAccounts();
}

void SettingsDialog::showAccountsNote(const QString &text)
{
	accountsNote->setText(text);
	accountsNote->setVisible(!text.isEmpty());
}

void SettingsDialog::loadAccounts()
{
	if (!auth->signedIn()) {
		accountsInUse->setText(dsrText("Settings.NotSignedIn"));
		return;
	}

	QPointer<SettingsDialog> self(this);
	auth->get(QStringLiteral("/api/user/connected-accounts"), [self](const DsrApiResult &result) {
		if (!self)
			return;
		QString inUse;
		const QJsonArray rows = result.body.value(QStringLiteral("data"))
						.toObject()
						.value(QStringLiteral("connectedAccounts"))
						.toArray();
		for (const QJsonValue &value : rows) {
			const QJsonObject row = value.toObject();
			if (row.value(QStringLiteral("platform")).toString() == QLatin1String("twitch"))
				inUse = row.value(QStringLiteral("platform_username")).toString();
		}
		self->accountsInUse->setText(inUse.isEmpty() ? dsrText("Accounts.NoneInUse")
							     : dsrText("Accounts.InUse").arg(inUse));
	});

	auth->get(QStringLiteral("/api/user/connected-accounts/saved?platform=twitch"),
		  [self](const DsrApiResult &result) {
			  if (!self)
				  return;
			  while (QLayoutItem *item = self->accountsList->takeAt(0)) {
				  if (QWidget *widget = item->widget())
					  widget->deleteLater();
				  delete item;
			  }
			  if (!result.ok())
				  return;
			  const QJsonArray saved = result.body.value(QStringLiteral("accounts")).toArray();
			  for (const QJsonValue &value : saved)
				  self->accountsList->addWidget(self->makeAccountRow(value.toObject()));
		  });
}

QWidget *SettingsDialog::makeAccountRow(const QJsonObject &account)
{
	const QString id = account.value(QStringLiteral("id")).toString();
	QString name = account.value(QStringLiteral("platformUsername")).toString();
	if (name.isEmpty())
		name = account.value(QStringLiteral("platformUserId")).toString();

	QWidget *row = new QWidget;
	QHBoxLayout *layout = new QHBoxLayout(row);
	layout->setContentsMargins(0, 0, 0, 0);

	QLabel *label = new QLabel(name);
	layout->addWidget(label, 1);

	QPushButton *switchButton = new QPushButton(dsrText("Accounts.Switch"));
	switchButton->setObjectName(QStringLiteral("secondaryButton"));
	switchButton->setCursor(Qt::PointingHandCursor);
	/* Never under a live stream: the website refuses too. */
	switchButton->setEnabled(!obs_frontend_streaming_active());
	connect(switchButton, &QPushButton::clicked, this, [this, id, name]() { switchAccount(id, name, false); });
	layout->addWidget(switchButton);

	QPushButton *removeButton = new QPushButton(dsrText("Accounts.Remove"));
	removeButton->setObjectName(QStringLiteral("secondaryButton"));
	removeButton->setCursor(Qt::PointingHandCursor);
	connect(removeButton, &QPushButton::clicked, this, [this, id, name]() {
		if (QMessageBox::question(this, dsrText("Accounts.RemoveTitle"),
					  dsrText("Accounts.RemoveConfirm").arg(name)) != QMessageBox::Yes)
			return;
		QPointer<SettingsDialog> self(this);
		auth->del(QStringLiteral("/api/user/connected-accounts/saved/") + id,
			  [self](const DsrApiResult &result) {
				  if (!self)
					  return;
				  if (!result.ok() && result.status != 404)
					  self->showAccountsNote(dsrText("Accounts.RemoveFailed"));
				  self->loadAccounts();
			  });
	});
	layout->addWidget(removeButton);

	return row;
}

void SettingsDialog::switchAccount(const QString &id, const QString &name, bool endOtherStreams)
{
	showAccountsNote(QString());
	const QJsonObject body{
		{QStringLiteral("platform"), QStringLiteral("twitch")},
		{QStringLiteral("savedId"), id},
		{QStringLiteral("endOtherStreams"), endOtherStreams},
	};
	QPointer<SettingsDialog> self(this);
	auth->post(QStringLiteral("/api/user/connected-accounts/switch"), body,
		   [self, id, name](const DsrApiResult &result) {
			   if (!self)
				   return;
			   if (result.ok()) {
				   self->showAccountsNote(dsrText("Accounts.Switched").arg(name));
				   self->loadAccounts();
				   return;
			   }
			   const QString code = result.code();
			   if (code == QLatin1String("SWITCH_WHILE_LIVE")) {
				   if (result.body.value(QStringLiteral("relayOpen")).toBool()) {
					   self->showAccountsNote(dsrText("Accounts.RelayLive"));
					   return;
				   }
				   QStringList devices;
				   for (const QJsonValue &value :
					result.body.value(QStringLiteral("liveOn")).toArray()) {
					   const QString label =
						   value.toObject().value(QStringLiteral("deviceLabel")).toString();
					   devices << (label.isEmpty() ? dsrText("LiveClaim.AnotherDevice") : label);
				   }
				   if (QMessageBox::question(self, dsrText("Accounts.EndTitle"),
							     dsrText("Accounts.EndConfirm").arg(devices.join(QStringLiteral(", ")))) ==
				       QMessageBox::Yes)
					   self->switchAccount(id, name, true);
				   return;
			   }
			   if (code == QLatin1String("RECONNECT_NEEDED"))
				   self->showAccountsNote(dsrText("Accounts.Reconnect").arg(name));
			   else if (code == QLatin1String("LINKED_ELSEWHERE"))
				   self->showAccountsNote(dsrText("Accounts.LinkedElsewhere").arg(name));
			   else if (code != QLatin1String("NOT_FOUND"))
				   self->showAccountsNote(dsrText("Accounts.SwitchFailed"));
			   self->loadAccounts();
		   });
}
