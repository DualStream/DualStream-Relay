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

/* The payment page: Stripe Checkout, shown in the browser obs-browser
 * already runs for OBS's docks. Card details stay between the buyer and
 * Stripe. Checkout finishes on /checkout/done or /checkout/cancelled on our
 * site, and the dialog moves on when the browser lands on either. */

#include "premium-dialog.hpp"

#include <QApplication>
#include <QDesktopServices>
#include <QPointer>
#include <QScreen>
#include <QStackedWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <thread>

#include <obs-module.h>
#include <plugin-support.h>

#include "../relay-auth.hpp"
#include "dsr-ui-common.hpp"
#include "obs-browser-panel.hpp"

namespace {

/* Created once and kept: obs_browser_init_panel returns a new object on
 * every call. Null when obs-browser isn't loaded, and on Wayland, where OBS
 * turns off its own browser docks too. */
QCef *checkoutBrowser()
{
	static QCef *cef = QGuiApplication::platformName() == QLatin1String("wayland") ? nullptr
										       : obs_browser_init_panel();
	return cef;
}

} // namespace

PremiumDialog::~PremiumDialog()
{
	closeBrowser();
	delete cookies;
}

void PremiumDialog::openCheckout(const QString &url)
{
	QCef *cef = checkoutBrowser();
	if (!cef) {
		openSystemBrowser(url);
		return;
	}
	if (cef->init_browser()) {
		createBrowser(url);
		return;
	}

	/* CEF starts lazily, so it may only be starting now. Wait for it off the
	 * UI thread like OBS does for its docks, then create the page back on
	 * the UI thread. The guard covers the dialog closing in the meantime. */
	QPointer<PremiumDialog> guard(this);
	std::thread([cef, guard, url]() {
		const bool started = cef->wait_for_browser_init();
		QMetaObject::invokeMethod(
			qApp,
			[guard, url, started]() {
				if (!guard)
					return;
				if (started)
					guard->createBrowser(url);
				else
					guard->openSystemBrowser(url);
			},
			Qt::QueuedConnection);
	}).detach();
}

void PremiumDialog::createBrowser(const QString &url)
{
	QCef *cef = checkoutBrowser();
	/* Separate cookie store, so the payment page shares nothing with OBS's
	 * browser docks. */
	if (!cookies)
		cookies = cef->create_cookie_manager("dualstream_checkout", false);
	browser = cef->create_widget(payPage, url.toStdString(), cookies);
	if (!browser) {
		obs_log(LOG_WARNING, "premium: could not create the browser widget, using the system browser");
		openSystemBrowser(url);
		return;
	}
	connect(browser, SIGNAL(urlChanged(QString)), this, SLOT(browserUrlChanged(QString)));
	payLayout->insertWidget(1, browser, 1);
	stack->setCurrentWidget(payPage);

	/* Big enough for Stripe's page without scrolling, but no taller than
	 * 90% of the screen. */
	const QRect area = screen()->availableGeometry();
	resize(qMin(qMax(width(), 560), area.width()), qMin(qMax(height(), 760), area.height() * 9 / 10));
}

void PremiumDialog::openSystemBrowser(const QString &url)
{
	inSystemBrowser = true;
	QDesktopServices::openUrl(QUrl(url));
	showMessage(dsrText("Premium.InBrowser"), CheckAgain | Back);
}

void PremiumDialog::closeBrowser()
{
	if (!browser)
		return;
	/* Usually called from the browser's own signal, so the widget is
	 * deleted later rather than from inside it. */
	browser->disconnect(this);
	browser->closeBrowser();
	browser->deleteLater();
	browser = nullptr;
}

void PremiumDialog::browserUrlChanged(const QString &url)
{
	switch (dsrCheckoutReturn(auth, url)) {
	case DsrCheckoutReturn::Done:
		closeBrowser();
		confirm();
		break;
	case DsrCheckoutReturn::Cancelled:
		closeBrowser();
		sessionId.clear();
		showChoose(dsrText("Premium.Cancelled"));
		break;
	case DsrCheckoutReturn::None:
		break;
	}
}

/* There is no URL to watch when paying in the default browser, so check
 * when OBS comes back to the foreground. */
void PremiumDialog::applicationStateChanged(Qt::ApplicationState state)
{
	if (state == Qt::ApplicationActive && inSystemBrowser)
		confirm();
}
