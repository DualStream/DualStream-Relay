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

#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QVector>

#include <functional>

#include "relay-http.hpp"

/* Result of one API call. transportOk is false when the request never
 * reached the server at all; the dock renders that as the Offline state
 * instead of treating it like a server-side rejection.
 *
 * sessionDead separates the two ways a 401 can end. The session is over only
 * when the refresh credential was itself rejected, or when there was none
 * left to try. A refresh that simply could not be delivered leaves the
 * credential intact and this false, so a dropped packet is never mistaken
 * for a sign-out. */
struct DsrApiResult {
	int status = 0;
	bool transportOk = false;
	bool sessionDead = false;
	QJsonObject body;

	bool ok() const { return transportOk && status >= 200 && status < 300; }
	QString code() const { return body.value(QStringLiteral("code")).toString(); }
};

/* Token store plus the HTTP surface every other component calls through.
 * The transport itself lives in relay-http.cpp; results are delivered back
 * on the UI thread.
 *
 * Sign-in is device pairing: the plugin gets a short code, the code is
 * approved for an account, and the plugin polls for a token. It is approved
 * at dualstream.gg, or from the sign-in window inside OBS, which sends the
 * password to the website's sign-in once and keeps neither it nor the
 * session that comes back. The token lives under the module config
 * directory, never in a scene collection. */
class RelayAuth : public QObject {
	Q_OBJECT

public:
	using Handler = std::function<void(const DsrApiResult &)>;
	/* Told the locale key of what went wrong. Success is the pairing
	 * finishing, which pairingFinished reports. */
	using Failed = std::function<void(const QString &errorKey)>;

	explicit RelayAuth(QObject *parent = nullptr);

	bool signedIn() const { return !accessToken.isEmpty(); }
	QString email() const { return accountEmail; }
	QString webUrl(const QString &path) const;
	QString apiBase() const;

	/* The Authorization header value for the current session, empty when
	 * signed out. For code that has to make its own request, off the UI
	 * thread, with a copy taken here first. */
	QByteArray bearerHeader() const
	{
		return accessToken.isEmpty() ? QByteArray() : ("Bearer " + accessToken.toUtf8());
	}

	bool pairing() const { return !deviceCode.isEmpty(); }
	QString pairingCode() const { return userCode; }
	QString pairingUrl() const { return verifyUrl; }

	/* showPage opens the approval page in the browser; without it the code
	 * waits for the sign-in window to approve it. */
	void startPairing(bool showPage = true);
	void cancelPairing();
	void signInWithPassword(const QString &email, const QString &password, Failed failed);
	/* A new account, then signed in with it. */
	void createAccount(const QString &name, const QString &email, const QString &password, Failed failed);
	/* An address that signs a browser in once, so the account page opens
	 * signed in. The plain account page, which asks for a sign-in, when the
	 * website cannot hand one out. */
	void requestWebHandoff(std::function<void(const QString &url)> done);
	void signOut();

	/* The session died under us: a request came back 401 and the refresh
	 * credential could not bring it back. Unlike signOut this keeps the
	 * cached destination keys, because the account has not changed, only
	 * the session, and pairing again brings the same account back. */
	void sessionExpired();

	/* Refresh ahead of expiry while a stream is running, so the end-stream
	 * call never lands with a stale token. A no-op for device tokens, which
	 * carry no refresh credential. */
	void ensureFreshToken();

	/* A request to a host outside the API, carrying no session token: the
	 * signed storage url a slate's bytes are PUT to. Deliberately not routed
	 * through the authenticated path, because the Authorization header this
	 * plugin sends is a custom one and would travel to that host with it. */
	void sendUnauthenticated(const QByteArray &verb, const QByteArray &url, const QByteArray &payload,
				 const QByteArray &contentType, long timeoutMs,
				 std::function<void(const DsrHttpReply &)> done);

	void get(const QString &path, Handler handler);
	void post(const QString &path, const QJsonObject &body, Handler handler);
	void patch(const QString &path, const QJsonObject &body, Handler handler);
	void del(const QString &path, Handler handler);

signals:
	void stateChanged();
	void pairingChanged();
	void pairingFinished(bool ok, const QString &errorKey);

private:
	void request(const QByteArray &verb, const QString &path, const QJsonObject &body, bool hasBody,
		     Handler handler, bool retried);
	void finishRequest(int status, bool transportOk, const QByteArray &rawBody, const QByteArray &verb,
			   const QString &path, const QJsonObject &body, bool hasBody, Handler handler, bool retried);
	void refreshToken(std::function<void(bool)> done);
	void finishRefresh(int status, bool transportOk, const QByteArray &rawBody);
	bool applyTokens(const QJsonObject &data);
	void loadState();
	void saveState();
	void pollPairing();
	void finishPairing(bool ok, const QString &errorKey);
	void approveOwnCode();
	void dropSignIn();
	QString statePath() const;

	DsrHttpClient http;

	QString accessToken;
	QString refreshValue;
	QString accountEmail;
	qint64 issuedAt = 0;
	qint64 expiresIn = 0;

	bool refreshing = false;
	QVector<std::function<void(bool)>> refreshWaiters;

	QString deviceCode;
	QString userCode;
	QString verifyUrl;
	QTimer pollTimer;
	qint64 pairingDeadlineMs = 0;
	bool pollInFlight = false;
	bool showPairingPage = true;
	/* The website session from a password sign-in, held only until it has
	 * approved this install's code. */
	QByteArray pendingSession;
	Failed pendingFailed;
};
