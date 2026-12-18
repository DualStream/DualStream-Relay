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

/* Signing in from OBS's own window. The password goes to the website's
 * sign-in, and the session it answers with approves this install's pairing
 * code, so the device token arrives the same way a browser approval sends
 * it. */

#include "relay-auth.hpp"

#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>

#include <obs-module.h>
#include <plugin-support.h>

namespace {

QString loginErrorKey(const DsrApiResult &result)
{
	if (!result.transportOk)
		return QStringLiteral("Error.Network");
	if (result.code() == QLatin1String("email_not_confirmed"))
		return QStringLiteral("SignIn.Unconfirmed");
	if (result.status == 429)
		return QStringLiteral("SignIn.TooMany");
	/* The website answers 400 for a password too short to be anyone's, which
	 * to the person typing it is the same wrong password. */
	if (result.status == 401 || result.status == 400)
		return QStringLiteral("SignIn.Wrong");
	return QStringLiteral("SignIn.Failed");
}

QString signupErrorKey(const DsrApiResult &result)
{
	if (!result.transportOk)
		return QStringLiteral("Error.Network");
	const QString code = result.code();
	if (code == QLatin1String("duplicate_email"))
		return QStringLiteral("SignIn.EmailTaken");
	if (code == QLatin1String("rate_limited"))
		return QStringLiteral("SignIn.TooMany");
	if (code == QLatin1String("password_compromised"))
		return QStringLiteral("SignIn.PasswordCompromised");
	if (code == QLatin1String("email_invalid"))
		return QStringLiteral("SignIn.EmailInvalid");
	if (code == QLatin1String("validation_rejected")) {
		const QJsonArray issues = result.body.value(QStringLiteral("issues")).toArray();
		for (const QJsonValue &issue : issues) {
			if (issue.toString() == QLatin1String("email_invalid"))
				return QStringLiteral("SignIn.EmailInvalid");
			if (issue.toString() == QLatin1String("name_too_short"))
				return QStringLiteral("SignIn.NameShort");
		}
		return QStringLiteral("SignIn.PasswordRules");
	}
	return QStringLiteral("SignIn.Failed");
}

} // namespace

void RelayAuth::signInWithPassword(const QString &email, const QString &password, Failed failed)
{
	QJsonObject body;
	body.insert(QStringLiteral("email"), email.trimmed());
	body.insert(QStringLiteral("password"), password);
	post(QStringLiteral("/api/auth/login"), body, [this, failed](const DsrApiResult &result) {
		const QString session =
			result.ok() ? result.body.value(QStringLiteral("data")).toObject().value(QStringLiteral("token")).toString()
				    : QString();
		if (session.isEmpty()) {
			failed(result.ok() ? QStringLiteral("SignIn.Failed") : loginErrorKey(result));
			return;
		}
		pendingSession = "Bearer " + session.toUtf8();
		pendingFailed = failed;
		if (pairing())
			approveOwnCode();
		else
			startPairing(false);
	});
}

void RelayAuth::createAccount(const QString &name, const QString &email, const QString &password, Failed failed)
{
	QJsonObject body;
	body.insert(QStringLiteral("name"), name.trimmed());
	body.insert(QStringLiteral("email"), email.trimmed());
	body.insert(QStringLiteral("password"), password);
	post(QStringLiteral("/api/auth/signup"), body, [this, email, password, failed](const DsrApiResult &result) {
		if (!result.ok()) {
			failed(signupErrorKey(result));
			return;
		}
		obs_log(LOG_INFO, "account created from the sign-in window");
		signInWithPassword(email, password, failed);
	});
}

/* The approval is the website's own, made with the session the password
 * bought, which is then forgotten. A poll right after picks the token up
 * without waiting out the interval. */
void RelayAuth::approveOwnCode()
{
	const QByteArray bearer = pendingSession;
	pendingSession.clear();
	QJsonObject body;
	body.insert(QStringLiteral("user_code"), userCode);
	const QByteArray url = (apiBase() + QStringLiteral("/api/auth/device/approve")).toUtf8();
	const QPointer<RelayAuth> self(this);
	http.send("POST", url, QJsonDocument(body).toJson(QJsonDocument::Compact), true, bearer,
		  [self](const DsrHttpReply &reply) {
			  if (!self)
				  return;
			  const Failed failed = std::move(self->pendingFailed);
			  self->pendingFailed = nullptr;
			  if (reply.transportOk && reply.status >= 200 && reply.status < 300) {
				  self->pollPairing();
				  return;
			  }
			  obs_log(LOG_INFO, "sign-in could not approve this install (status %d)", reply.status);
			  self->cancelPairing();
			  if (failed)
				  failed(reply.transportOk ? QStringLiteral("SignIn.Failed")
							   : QStringLiteral("Error.Network"));
		  });
}

void RelayAuth::dropSignIn()
{
	pendingSession.clear();
	pendingFailed = nullptr;
}

/* The address is a credential for a minute, so it is never logged. */
void RelayAuth::requestWebHandoff(std::function<void(const QString &url)> done)
{
	const QPointer<RelayAuth> self(this);
	post(QStringLiteral("/api/relay/web-handoff"), QJsonObject(), [self, done](const DsrApiResult &result) {
		if (!self)
			return;
		QString url = result.ok() ? result.body.value(QStringLiteral("url")).toString() : QString();
		if (url.isEmpty()) {
			obs_log(LOG_INFO, "web sign-in hand-off unavailable (status %d)", result.status);
			url = self->webUrl(QStringLiteral("/account"));
		}
		done(url);
	});
}
