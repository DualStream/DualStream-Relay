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

#include "relay-checkout.hpp"

#include <QJsonArray>
#include <QJsonObject>
#include <QRegularExpression>
#include <QUrl>

#include <obs-module.h>
#include <plugin-support.h>

#include "relay-auth.hpp"

namespace {

/* Host without a leading www, since the site redirects between the two. */
QString bareHost(const QUrl &url)
{
	const QString host = url.host().toLower();
	return host.startsWith(QLatin1String("www.")) ? host.mid(4) : host;
}

} // namespace

void dsrLoadPlans(RelayAuth *auth, std::function<void(bool ok, const DsrPlans &plans)> done)
{
	auth->get(QStringLiteral("/api/stripe/plans"), [done](const DsrApiResult &result) {
		DsrPlans plans;
		if (!result.ok()) {
			obs_log(LOG_WARNING, "premium: plans not loaded (status %d)", result.status);
			done(false, plans);
			return;
		}
		plans.trialDays = result.body.value(QStringLiteral("trialDays")).toInt();
		for (const QJsonValue &value : result.body.value(QStringLiteral("plans")).toArray()) {
			const QJsonObject entry = value.toObject();
			DsrPlan plan;
			plan.interval = entry.value(QStringLiteral("interval")).toString();
			plan.price = entry.value(QStringLiteral("price")).toString();
			plan.perMonth = entry.value(QStringLiteral("perMonth")).toString();
			if (!plan.interval.isEmpty() && !plan.price.isEmpty())
				plans.plans.append(plan);
		}
		done(!plans.plans.isEmpty(), plans);
	});
}

void dsrStartCheckout(RelayAuth *auth, const QString &interval,
		      std::function<void(DsrCheckoutStart start, const QString &url, const QString &sessionId)> done)
{
	QJsonObject body;
	body.insert(QStringLiteral("interval"), interval);
	body.insert(QStringLiteral("uiMode"), QStringLiteral("hosted"));
	auth->post(QStringLiteral("/api/stripe/checkout-session"), body, [done](const DsrApiResult &result) {
		const QString url = result.body.value(QStringLiteral("url")).toString();
		const QString sessionId = result.body.value(QStringLiteral("sessionId")).toString();
		/* Only open an https page, since card details go there. */
		const bool usable = result.ok() && QUrl(url).scheme() == QLatin1String("https") && !sessionId.isEmpty();
		if (usable) {
			done(DsrCheckoutStart::Opened, url, sessionId);
			return;
		}
		obs_log(LOG_WARNING, "premium: checkout not started (status %d)", result.status);
		done(result.status == 409 ? DsrCheckoutStart::Subscribed : DsrCheckoutStart::Failed, QString(),
		     QString());
	});
}

void dsrConfirmCheckout(RelayAuth *auth, const QString &sessionId, std::function<void(DsrCheckoutState state)> done)
{
	const QString path = QStringLiteral("/api/stripe/session-status?session_id=") +
			     QString::fromLatin1(QUrl::toPercentEncoding(sessionId));
	auth->get(path, [done](const DsrApiResult &result) {
		if (!result.ok()) {
			obs_log(LOG_WARNING, "premium: checkout not confirmed (status %d)", result.status);
			done(DsrCheckoutState::Failed);
			return;
		}
		const QString status = result.body.value(QStringLiteral("status")).toString();
		if (status == QLatin1String("complete")) {
			obs_log(LOG_INFO, "premium: checkout complete");
			done(DsrCheckoutState::Complete);
		} else if (status == QLatin1String("open")) {
			done(DsrCheckoutState::Open);
		} else if (status == QLatin1String("expired")) {
			done(DsrCheckoutState::Expired);
		} else {
			done(DsrCheckoutState::Failed);
		}
	});
}

DsrCheckoutReturn dsrCheckoutReturn(const RelayAuth *auth, const QString &url)
{
	const QUrl page(url);
	if (bareHost(page) != bareHost(QUrl(auth->apiBase())))
		return DsrCheckoutReturn::None;

	/* The path may start with a language prefix, such as /fr. */
	static const QRegularExpression ending(
		QStringLiteral("^(?:/[A-Za-z]{2}(?:-[A-Za-z]{2})?)?/checkout/(done|cancelled)/?$"));
	const QRegularExpressionMatch match = ending.match(page.path());
	if (!match.hasMatch())
		return DsrCheckoutReturn::None;
	return match.captured(1) == QLatin1String("done") ? DsrCheckoutReturn::Done : DsrCheckoutReturn::Cancelled;
}
