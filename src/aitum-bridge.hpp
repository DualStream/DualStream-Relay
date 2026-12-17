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

#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QString>
#include <QVector>

#include <obs-frontend-api.h>

class RelayAuth;
class RelayDestinations;
class RelayStatus;
struct DsrDestination;

/* The relay as a destination type inside Aitum Stream Suite.
 *
 * Stream Suite keeps its outputs and their settings. An output marked "Send
 * through DualStream Relay" is handed over here with its server, key and
 * canvas, and becomes a custom destination on this account: the stream goes
 * up once, like the rest of it, and the relay publishes that output. Its start
 * and stop buttons in Stream Suite turn the destination on and off.
 *
 * The two plugins talk through OBS's global proc handler and one core signal,
 * so neither links against the other and each runs on its own:
 *
 *   dualstream_relay_status(out bool ready, out string reason,
 *                           out string mobile_canvas, out string notice,
 *                           out bool routed, out string icon,
 *                           out string page, out bool purchase,
 *                           out bool sign_in, out bool route), routed
 *                           while OBS's own stream output points at the
 *                           relay; icon is the path of DualStream's mark and
 *                           page the address of the account's page on the
 *                           website, which Stream Suite shows as its
 *                           DualStream tab; purchase is true when the
 *                           account is signed in without a subscription;
 *                           sign_in is true while no account is signed in;
 *                           route is true when the account can relay, OBS's
 *                           own stream output does not point at the relay
 *                           yet, and no stream is under way
 *   dualstream_relay_sync_outputs(in string scope, in ptr outputs), an
 *                               obs_data_array_t of { id, server, key,
 *                               canvas }: every output in scope marked for
 *                               the relay, at once. One missing from it is
 *                               not relayed. Stream Suite keeps outputs per
 *                               OBS profile and passes the profile as the
 *                               scope, so switching profiles never touches
 *                               another profile's rows. The other calls name
 *                               outputs of the scope last synced.
 *   dualstream_relay_start_output(in string id, out bool success)
 *   dualstream_relay_stop_output(in string id, out bool success)
 *   dualstream_relay_output_state(in string id, out string state,
 *                                 out string detail)
 *   dualstream_relay_destinations(out ptr destinations), an
 *                               obs_data_array_t the caller releases: this
 *                               account's destinations as rows for Stream
 *                               Suite's Outputs dock, each { id, label,
 *                               platform, canvas, canvas_name, enabled,
 *                               state, detail }. Those made from a Stream
 *                               Suite output are left out; it has its row.
 *   dualstream_relay_set_destination(in string id, in bool enabled,
 *                                    out bool success)
 *   dualstream_relay_purchase(out bool opened), opens DualStream's Premium
 *                             window, which takes payment through Stripe.
 *                             opened is false when status has purchase
 *                             false.
 *   dualstream_relay_sign_in(out bool opened), starts the sign-in the
 *                            DualStream dock offers: the browser opens on
 *                            DualStream's page for this OBS, or opens on it
 *                            again while that sign-in is still waiting.
 *                            opened is false when status has sign_in false.
 *   dualstream_relay_route(out bool routed), points OBS's own stream output
 *                          at the relay, as the dock's Route button does,
 *                          with the same questions about encoder settings.
 *                          routed is true when that was started, and status
 *                          reports routed once it is done; false when status
 *                          has route false.
 *   signal dualstream_relay_changed(), raised when any of the above would
 *   answer differently
 *
 * An output's state is one of off, unsupported, unavailable, pending, stopped,
 * waiting, connecting, live or error. Waiting, connecting and live are the
 * ones whose button shows as started. */
class AitumBridge : public QObject {
	Q_OBJECT

public:
	AitumBridge(RelayAuth *auth, RelayDestinations *destinations, RelayStatus *status, QObject *parent = nullptr);
	~AitumBridge() override;

	/* Pushed by the relay dock, which is what knows the subscription state:
	 * whether this account can relay right now and, when it cannot, why,
	 * whether OBS's stream output points at the relay, and whether the
	 * account is signed in without a subscription. */
	void setReady(bool ready, const QString &reason, bool routed, bool purchase);

signals:
	/* Stream Suite's Get Premium button was pressed. The dock owns the
	 * Premium window and opens it. */
	void purchaseRequested();
	/* Stream Suite's Sign in and Route buttons, for the dock to act on as
	 * it does for its own. */
	void signInRequested();
	void routeRequested();

private:
	struct Output {
		QString server;
		QString key;
		QString canvas;
		bool relay = false;
		/* Started or stopped in Stream Suite since OBS opened. Until then
		 * the row's own enabled flag is what stands. */
		bool intentKnown = false;
		bool wantEnabled = false;
	};

	struct Row {
		QString id;
		QString label;
		QString platform;
		QString canvas;
		QString canvasName;
		bool enabled = false;
		QString state;
		QString detail;

		bool operator==(const Row &other) const;
	};

	struct Snapshot {
		bool ready = false;
		bool routed = false;
		bool purchase = false;
		bool signIn = false;
		bool route = false;
		QVector<Row> rows;
		QString reason;
		QString mobileCanvas;
		QString notice;
		QString page;
		QString scope;
		QHash<QString, QPair<QString, QString>> states;

		bool operator==(const Snapshot &other) const;
	};

	static void onStatus(void *data, calldata_t *cd);
	static void onSyncOutputs(void *data, calldata_t *cd);
	static void onStartOutput(void *data, calldata_t *cd);
	static void onStopOutput(void *data, calldata_t *cd);
	static void onOutputState(void *data, calldata_t *cd);
	static void onDestinations(void *data, calldata_t *cd);
	static void onSetDestination(void *data, calldata_t *cd);
	static void onPurchase(void *data, calldata_t *cd);
	static void onSignIn(void *data, calldata_t *cd);
	static void onRoute(void *data, calldata_t *cd);
	static void offer(calldata_t *cd, const char *answer, bool Snapshot::*offered, void (AitumBridge::*request)());
	static void onStartStop(calldata_t *cd, bool start);
	static void onFrontendEvent(enum obs_frontend_event event, void *data);

	void takeOutputs(const QString &scope, const QHash<QString, Output> &incoming);
	void takeStartStop(const QString &id, bool start);

	/* Where Stream Suite's canvas goes on the relay: landscape for OBS's
	 * own, portrait for the one the mobile program is taken from, empty
	 * for any other, which the relay has no room for. */
	QString canvasRole(const QString &canvasName) const;
	void recompute();

	/* In aitum-bridge-rows.cpp: row state for Stream Suite's relayed outputs
	 * and for the account's destinations under its built-in stream. */
	QPair<QString, QString> stateOf(const QString &id) const;
	QVector<Row> buildRows(const QString &mobileCanvas) const;
	QPair<QString, QString> rowState(const DsrDestination &dest) const;
	void takeSetDestination(const QString &id, bool enabled);
	static QString refusalText(const QString &code);

	/* In aitum-bridge-sync.cpp: bringing each output's destination in line
	 * with what Stream Suite last said. */
	void reconcileAll();
	void reconcile(const QString &id);
	void createRow(const QString &id, const Output &output, const QString &role);
	void updateRow(const QString &id, const QString &destId, const Output &output, const QString &role);
	void setRowEnabled(const QString &id, const QString &destId, bool enabled);
	void removeRow(const QString &id, const QString &destId);
	void finish(const QString &id, bool ok, const QString &errorKey);
	static QString keyFor(const QString &scope, const QString &id);
	static QString idOf(const QString &key);
	void listRead();
	void loadLinks();
	void saveLinks();

	RelayAuth *auth;
	RelayDestinations *destinations;
	RelayStatus *status;

	bool ready = false;
	QString reason;
	bool routed = false;
	bool purchase = false;
	/* Turned on or off from Stream Suite, kept until the list says so, so
	 * the row does not flick back while the write is out. */
	QHash<QString, bool> pendingEnabled;

	/* Keyed by scope and output id together, joined by keyFor. */
	QHash<QString, Output> outputs;
	QString currentScope;
	/* Stream Suite has sent its list since OBS opened, so a linked row for
	 * an output missing from it is one to delete rather than one it has
	 * yet to mention. */
	bool suiteSynced = false;
	/* Output id to destination id, for the account signed in now. */
	QHash<QString, QString> links;
	QString linksAccount;
	/* What each row was last given, so a change is sent once and not on
	 * every refresh. Kept in memory only: it is derived from stream keys. */
	QHash<QString, QByteArray> synced;
	QHash<QString, QString> failures;
	/* A write is out for these. */
	QSet<QString> inFlight;
	/* A write came back and the list it changed has not yet been read
	 * again; acting on the old list would send the same write twice. */
	QSet<QString> settling;

	mutable QMutex snapshotMutex;
	Snapshot snapshot;
};
