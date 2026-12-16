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

#include <QString>
#include <QVector>

#include <functional>

class RelayAuth;

/* Buying Premium from inside OBS. Prices come from the website and Stripe
 * takes the payment on its own page, so the plugin never holds a price or
 * sees card details. It lists the plans, opens the checkout page Stripe
 * returns, and asks the website to confirm the payment once the buyer lands
 * back on our site. */

struct DsrPlan {
	/* monthly or annual, as the website names its billing intervals. */
	QString interval;
	/* Already formatted by the website, currency included. */
	QString price;
	/* Monthly equivalent of a longer plan. Empty for the monthly plan. */
	QString perMonth;
};

struct DsrPlans {
	QVector<DsrPlan> plans;
	/* Free days before the first charge. Zero when there are none. */
	int trialDays = 0;
};

enum class DsrCheckoutStart {
	Opened,
	/* The account already has a subscription (card or app store), so a
	 * second one would bill twice. */
	Subscribed,
	Failed,
};

enum class DsrCheckoutState {
	Complete,
	/* The page is still open: the buyer has not paid yet. */
	Open,
	/* The page expired unpaid. A new session is needed. */
	Expired,
	/* No answer, or one that could not be read. */
	Failed,
};

/* The website's own pages a checkout ends on. */
enum class DsrCheckoutReturn {
	None,
	Done,
	Cancelled,
};

void dsrLoadPlans(RelayAuth *auth, std::function<void(bool ok, const DsrPlans &plans)> done);

/* A Stripe-hosted payment page for the signed-in account. */
void dsrStartCheckout(RelayAuth *auth, const QString &interval,
		      std::function<void(DsrCheckoutStart start, const QString &url, const QString &sessionId)> done);

/* Asks the website for the session's status. The website reads it from
 * Stripe and updates the subscription straight away instead of waiting for
 * the webhook. */
void dsrConfirmCheckout(RelayAuth *auth, const QString &sessionId, std::function<void(DsrCheckoutState state)> done);

/* Whether a URL is one of the pages a checkout ends on. */
DsrCheckoutReturn dsrCheckoutReturn(const RelayAuth *auth, const QString &url);
