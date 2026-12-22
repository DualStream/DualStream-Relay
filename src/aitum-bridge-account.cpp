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

/* What Stream Suite's Outputs dock shows of the account and the upload, and
 * the DualStream windows it opens from there, so the dock can do what the
 * DualStream dock does without it being open. */

#include "aitum-bridge.hpp"

#include <QJsonObject>
#include <QMetaObject>
#include <QMutexLocker>
#include <QPointer>

#include <obs-module.h>
#include <plugin-support.h>

#include "relay-auth.hpp"
#include "relay-output.h"
#include "ui/dsr-ui-common.hpp"
#include "uplink-test.hpp"

namespace {

QWidget *obsWindow()
{
	return static_cast<QWidget *>(obs_frontend_get_main_window());
}

void raiseHandoffReady(const QString &url)
{
	calldata_t cd;
	calldata_init(&cd);
	calldata_set_string(&cd, "url", url.toUtf8().constData());
	signal_handler_signal(obs_get_signal_handler(), "dualstream_relay_handoff_ready", &cd);
	calldata_free(&cd);
}

} // namespace

bool AitumBridge::Account::operator==(const Account &other) const
{
	return paid == other.paid && email == other.email && plan == other.plan && trialDays == other.trialDays &&
	       uplinkState == other.uplinkState && uplinkKbps == other.uplinkKbps && uplinkOpen == other.uplinkOpen &&
	       uplinkAt == other.uplinkAt;
}

void AitumBridge::addAccountProcs(proc_handler_t *ph)
{
	proc_handler_add(ph,
			 "void dualstream_relay_account(out bool paid, out string account, out string plan, "
			 "out int trial_days, out string uplink_state, out int uplink_kbps, out bool uplink_open, "
			 "out int uplink_at)",
			 onAccount, nullptr);
	proc_handler_add(ph, "void dualstream_relay_uplink_test(in int target_kbps, out bool started)", onUplinkTest,
			 nullptr);
	proc_handler_add(ph, "void dualstream_relay_uplink_stop()", onUplinkStop, nullptr);
	proc_handler_add(ph, "void dualstream_relay_sign_out(out bool done)", onSignOut, nullptr);
	proc_handler_add(ph, "void dualstream_relay_add_destination(out bool opened)", onAddDestination, nullptr);
	proc_handler_add(ph, "void dualstream_relay_edit_destination(in string id, out bool opened)", onEditDestination,
			 nullptr);
	proc_handler_add(ph, "void dualstream_relay_remove_destination(in string id, out bool asked)",
			 onRemoveDestination, nullptr);
	proc_handler_add(ph, "void dualstream_relay_open_settings(out bool opened)", onOpenSettings, nullptr);
	proc_handler_add(ph, "void dualstream_relay_manage_account(out bool opened)", onManageAccount, nullptr);
	proc_handler_add(ph, "void dualstream_relay_handoff(out bool started)", onHandoff, nullptr);
	signal_handler_add(obs_get_signal_handler(), "void dualstream_relay_handoff_ready(string url)");
}

void AitumBridge::onAccount(void *, calldata_t *cd)
{
	Account account;
	{
		const QMutexLocker lock(&bridgeMutex);
		if (liveBridge) {
			const QMutexLocker inner(&liveBridge->snapshotMutex);
			account = liveBridge->snapshot.account;
		}
	}
	calldata_set_bool(cd, "paid", account.paid);
	calldata_set_string(cd, "account", account.email.toUtf8().constData());
	calldata_set_string(cd, "plan", account.plan.toUtf8().constData());
	calldata_set_int(cd, "trial_days", account.trialDays);
	calldata_set_string(cd, "uplink_state",
			    account.uplinkState.isEmpty() ? "none" : account.uplinkState.toUtf8().constData());
	calldata_set_int(cd, "uplink_kbps", account.uplinkKbps);
	calldata_set_bool(cd, "uplink_open", account.uplinkOpen);
	calldata_set_int(cd, "uplink_at", account.uplinkAt);
}

/* Answered from what would stop a test; the test itself starts on the next
 * pass of the event loop, as the other buttons' actions do. */
void AitumBridge::onUplinkTest(void *, calldata_t *cd)
{
	const long long asked = calldata_int(cd, "target_kbps");
	const uint32_t target = asked > 0 ? (uint32_t)asked : 0;
	bool accepted = false;
	{
		const QMutexLocker lock(&bridgeMutex);
		AitumBridge *self = liveBridge;
		if (self) {
			{
				const QMutexLocker inner(&self->snapshotMutex);
				accepted = self->snapshot.account.uplinkState != QLatin1String("testing");
			}
			accepted = accepted && !UplinkTest::lineInUse();
			if (accepted)
				QMetaObject::invokeMethod(
					self, [self, target]() { self->uplink->start(target); }, Qt::QueuedConnection);
		}
	}
	calldata_set_bool(cd, "started", accepted);
}

void AitumBridge::onUplinkStop(void *, calldata_t *)
{
	UplinkTest::stopForOutput();
}

bool AitumBridge::whenSignedIn(std::function<void(AitumBridge *)> act)
{
	const QMutexLocker lock(&bridgeMutex);
	AitumBridge *self = liveBridge;
	bool signedIn = false;
	if (self) {
		const QMutexLocker inner(&self->snapshotMutex);
		signedIn = !self->snapshot.signIn;
	}
	if (signedIn)
		QMetaObject::invokeMethod(self, [self, act]() { act(self); }, Qt::QueuedConnection);
	return signedIn;
}

void AitumBridge::onSignOut(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "done", whenSignedIn([](AitumBridge *self) { self->auth->signOut(); }));
}

/* Only an account with a plan can add one, so any other is shown the plans. */
void AitumBridge::onAddDestination(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "opened", whenSignedIn([](AitumBridge *self) {
				  if (!self->ready && self->purchase)
					  emit self->purchaseRequested();
				  else
					  emit self->addDestinationRequested(obsWindow());
			  }));
}

void AitumBridge::onEditDestination(void *, calldata_t *cd)
{
	const QString id = QString::fromUtf8(calldata_string(cd, "id"));
	calldata_set_bool(cd, "opened", !id.isEmpty() && whenSignedIn([id](AitumBridge *self) {
				  emit self->editDestinationRequested(id, obsWindow());
			  }));
}

void AitumBridge::onRemoveDestination(void *, calldata_t *cd)
{
	const QString id = QString::fromUtf8(calldata_string(cd, "id"));
	calldata_set_bool(cd, "asked", !id.isEmpty() && whenSignedIn([id](AitumBridge *self) {
				  emit self->removeDestinationRequested(id, obsWindow());
			  }));
}

void AitumBridge::onOpenSettings(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "opened",
			  whenSignedIn([](AitumBridge *self) { emit self->settingsRequested(obsWindow()); }));
}

void AitumBridge::onManageAccount(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "opened",
			  whenSignedIn([](AitumBridge *self) { emit self->accountRequested(obsWindow()); }));
}

void AitumBridge::onHandoff(void *, calldata_t *cd)
{
	calldata_set_bool(cd, "started",
			  whenSignedIn([](AitumBridge *self) { self->auth->requestWebHandoff(raiseHandoffReady); }));
}

/* The trial is asked for as Aitum's, which is what a sign-up from one of its
 * plugins gets: the website gives an install paired from Aitum its own trial
 * length, and before any sign-in there is no pairing to tell it. */
void AitumBridge::refreshAccount()
{
	/* Only Aitum's plugins show any of this. Every module is loaded by the
	 * time OBS finishes loading, which is the first time this is asked. */
	if (!dsrAitumBranded())
		return;
	const QPointer<AitumBridge> guard(this);
	auth->get(QStringLiteral("/api/stripe/plans?integration=aitum"), [guard](const DsrApiResult &result) {
		if (!guard || !result.ok())
			return;
		guard->trialDays = result.body.value(QStringLiteral("trialDays")).toInt();
		guard->recompute();
	});

	if (!auth->signedIn()) {
		paid = false;
		plan.clear();
		recompute();
		return;
	}
	auth->get(QStringLiteral("/api/auth/user"), [guard](const DsrApiResult &result) {
		if (!guard)
			return;
		if (!result.ok()) {
			obs_log(LOG_INFO, "account details not read (status %d)", result.status);
			return;
		}
		const QJsonObject user = result.body.value(QStringLiteral("data")).toObject();
		const QString subscription =
			user.value(QStringLiteral("subscription")).toObject().value(QStringLiteral("status")).toString();
		guard->paid = user.value(QStringLiteral("isPaidUser")).toBool();
		guard->plan = subscription == QLatin1String("trialing") ? QStringLiteral("trial")
			      : guard->paid                             ? QStringLiteral("premium")
									: QStringLiteral("free");
		guard->recompute();
	});
}

AitumBridge::Account AitumBridge::accountView() const
{
	Account account;
	const bool signedIn = auth->signedIn();
	account.paid = signedIn && paid;
	account.email = signedIn ? auth->email() : QString();
	account.plan = signedIn ? plan : QString();
	account.trialDays = trialDays;
	const UplinkTest::Reading reading = uplink->reading();
	account.uplinkState = QString::fromLatin1(UplinkTest::stateName(reading.state));
	account.uplinkKbps = reading.kbps;
	account.uplinkOpen = reading.open;
	account.uplinkAt = reading.at;
	return account;
}

/* Signed out, the relay turns OBS's stream away while Stream Suite still
 * shows it going there. When the settings from before the relay were kept,
 * the stream goes back to them until an account is signed in again. Never
 * while live, and never outside Stream Suite, where the dock says it. */
void AitumBridge::offerDirect()
{
	if (!obs_get_module("aitum-stream-suite") || auth->signedIn())
		return;
	if (obs_frontend_streaming_active() || !dsr_route_is_relay() || !dsr_route_have_snapshot())
		return;
	obs_log(LOG_INFO, "signed out in Stream Suite: stream goes back to its previous settings");
	emit directRequested();
}
