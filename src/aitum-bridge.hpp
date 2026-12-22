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
#include <QWidget>

#include <functional>

#include <obs-frontend-api.h>

class RelayAuth;
class RelayDestinations;
class RelayStatus;
class UplinkTest;
struct DsrDestination;

/* The relay as a destination type inside Aitum's plugins: Stream Suite,
 * Vertical and Multistream.
 *
 * Each keeps its outputs and their settings. An output marked "Send through
 * Aitum Relay" is handed over here with its server, key and canvas, and
 * becomes a custom destination on this account: the stream goes up once, like
 * the rest of it, and the relay publishes that output. Its start and stop
 * buttons turn the destination on and off.
 *
 * The plugins talk through OBS's global proc handler and one core signal, so
 * neither links against the other and each runs on its own:
 *
 *   dualstream_relay_client(in string name), said once by Vertical or
 *                           Multistream after OBS has loaded its modules:
 *                           it sends outputs through the relay, which then
 *                           goes by Aitum Relay and shows its dock the
 *                           first time
 *   dualstream_relay_status(out bool ready, out string reason,
 *                           out string mobile_canvas, out string notice,
 *                           out bool routed, out string icon,
 *                           out string page, out bool purchase,
 *                           out bool sign_in, out bool route), routed
 *                           while OBS's own stream output points at the
 *                           relay; icon is the path of DualStream's mark and
 *                           page the website page Stream Suite shows as its
 *                           DualStream tab: the account's page when signed
 *                           in, the page about the relay in Stream Suite
 *                           when not; purchase is true when the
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
 *                               another profile's rows; Vertical and
 *                               Multistream each have scopes of their own.
 *   dualstream_relay_start_output(in string id, in string scope,
 *                                 out bool success)
 *   dualstream_relay_stop_output(in string id, in string scope,
 *                                out bool success)
 *   dualstream_relay_output_state(in string id, in string scope,
 *                                 out string state, out string detail)
 *       With no scope these three mean the one last synced.
 *   dualstream_relay_mobile(out string state, out string detail,
 *                           out bool with_stream, out bool wanted), the
 *                           mobile program on the relay: state is off,
 *                           starting, live or stopping, detail why the last
 *                           one ended by itself, with_stream true while OBS's
 *                           own stream is on the relay and carries it, and
 *                           wanted true when a destination that no Aitum
 *                           output stands for takes it
 *   dualstream_relay_mobile_start(out bool started), puts the mobile program
 *                           on the relay by itself, whatever OBS's own
 *                           stream is doing
 *   dualstream_relay_mobile_stop(out bool stopped), false when OBS's own
 *                           stream still carries it to other destinations
 *   dualstream_relay_destinations(out ptr destinations), an
 *                               obs_data_array_t the caller releases: this
 *                               account's destinations as rows for the
 *                               caller's dock, each { id, label, platform,
 *                               canvas, canvas_name, enabled, switchable,
 *                               state, detail }, switchable when it can be
 *                               switched, edited and removed. Those made
 *                               from an Aitum output are left out; it has
 *                               its row.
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
 *   dualstream_relay_account(out bool paid, out string account,
 *                            out string plan, out int trial_days,
 *                            out string uplink_state, out int uplink_kbps,
 *                            out bool uplink_open, out int uplink_at),
 *                            account is the signed-in email; plan is free,
 *                            trial or premium, empty while signed out or
 *                            not yet known; trial_days the free days a
 *                            new subscription would start with. The upload
 *                            reading is the last one taken: uplink_kbps
 *                            what the line carried, a floor of it when
 *                            uplink_open, at unix seconds uplink_at, 0 for
 *                            none; uplink_state is none, testing, done or
 *                            unavailable (a test could not be had, and the
 *                            reading before it still stands).
 *   dualstream_relay_uplink_test(in int target_kbps, out bool started),
 *                               measures the upload against what the
 *                               outputs need, with no sign-in: about seven
 *                               seconds, under 8 MB. Refused while a test
 *                               runs or anything streams or records, and
 *                               stopped when any of them starts.
 *   dualstream_relay_uplink_stop(), ends a test under way, for one of
 *                               Stream Suite's streams about to go out
 *   dualstream_relay_sign_out(out bool done)
 *   dualstream_relay_add_destination(out bool opened)
 *   dualstream_relay_edit_destination(in string id, out bool opened)
 *   dualstream_relay_remove_destination(in string id, out bool asked), asks
 *                                      before it removes anything
 *   dualstream_relay_open_settings(out bool opened), DualStream's settings:
 *                                  disconnect protection, standby screen,
 *                                  limits
 *       Each of these four opens DualStream's own window over OBS's, and
 *       answers false while no account is signed in.
 *   dualstream_relay_manage_account(out bool opened), the account page in
 *                                   the system browser, signed in
 *   dualstream_relay_handoff(out bool started), asks for an address that
 *                            signs a browser in to this account once,
 *                            within a minute, and raises
 *                            dualstream_relay_handoff_ready with it. For
 *                            Stream Suite's DualStream tab, whose browser
 *                            has its own sign-in.
 *   signal dualstream_relay_changed(), raised when any of the above would
 *   answer differently
 *   signal dualstream_relay_handoff_ready(string url), the address asked
 *   for, or the plain account page when none could be had
 *
 * An output's state is one of off, unsupported, unavailable, pending, stopped,
 * waiting, connecting, live, error, covered or account. Waiting, connecting
 * and live are the ones whose button shows as started. */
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

	/* The platform an ingest server belongs to, named the way destinations
	 * name it, for the platforms the relay streams to. Empty for any other
	 * server. */
	static QString ingestPlatform(const QString &server);

signals:
	/* Stream Suite's Get Premium button was pressed. The dock owns the
	 * Premium window and opens it. */
	void purchaseRequested();
	/* Stream Suite's Sign in and Route buttons, for the dock to act on as
	 * it does for its own. */
	void signInRequested();
	void routeRequested();
	/* Aitum Vertical's Stream button. */
	void mobileStartRequested();
	void mobileStopRequested();
	/* DualStream's own windows, opened over the given one. */
	void addDestinationRequested(QWidget *over);
	void editDestinationRequested(const QString &id, QWidget *over);
	void removeDestinationRequested(const QString &id, QWidget *over);
	void settingsRequested(QWidget *over);
	void accountRequested(QWidget *over);
	/* Stream Suite with nobody signed in: OBS's stream should go back to
	 * where it went before the relay. */
	void directRequested();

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
		bool mobile = false;
		/* Its switch, edit and remove work: signed in, with a plan or
		 * without one. */
		bool switchable = false;
		QString state;
		QString detail;

		bool operator==(const Row &other) const;
	};

	struct Mobile {
		QString state;
		QString detail;
		bool withStream = false;
		bool wanted = false;

		bool operator==(const Mobile &other) const;
	};

	struct Account {
		bool paid = false;
		QString email;
		QString plan;
		int trialDays = 0;
		QString uplinkState;
		uint32_t uplinkKbps = 0;
		bool uplinkOpen = false;
		qint64 uplinkAt = 0;

		bool operator==(const Account &other) const;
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
		Account account;
		Mobile mobile;

		bool operator==(const Snapshot &other) const;
	};

	/* libobs cannot take a proc back once it is added, so they are added
	 * once and find the bridge through this, cleared when the bridge goes.
	 * A call that comes in after that is answered as though the relay were
	 * unavailable. */
	static QMutex bridgeMutex;
	static AitumBridge *liveBridge;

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
	/* The output a call names, in the scope it names or the last synced. */
	static QString askedKey(const Snapshot &snapshot, calldata_t *cd);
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
	/* Twitch only takes the relay from the connected Twitch account, so a
	 * Twitch stream key in Stream Suite is never sent to the server. */
	static bool isTwitchIngest(const QString &server);
	const DsrDestination *twitchAccount() const;
	QVector<Row> buildRows(const QString &mobileCanvas) const;
	QPair<QString, QString> rowState(const DsrDestination &dest) const;
	/* What a destination that is on waits for while nothing feeds it. An
	 * empty state once something does. */
	QPair<QString, QString> waitingFor(const DsrDestination &dest) const;
	void takeSetDestination(const QString &id, bool enabled);
	static QString refusalText(const QString &code);

	/* In aitum-bridge-mobile.cpp: the mobile program by itself, and the
	 * plugins that ask for it. */
	static void addMobileProcs(proc_handler_t *ph);
	static void onClient(void *data, calldata_t *cd);
	static void onMobile(void *data, calldata_t *cd);
	static void onMobileStart(void *data, calldata_t *cd);
	static void onMobileStop(void *data, calldata_t *cd);
	static Mobile mobileNow(bool &ready);
	Mobile mobileView(const QVector<Row> &rows) const;

	/* In aitum-bridge-account.cpp: the account and upload for Stream
	 * Suite's Outputs dock, and DualStream's windows it opens. */
	static void addAccountProcs(proc_handler_t *ph);
	static void onAccount(void *data, calldata_t *cd);
	static void onUplinkTest(void *data, calldata_t *cd);
	static void onUplinkStop(void *data, calldata_t *cd);
	static void onSignOut(void *data, calldata_t *cd);
	static void onAddDestination(void *data, calldata_t *cd);
	static void onEditDestination(void *data, calldata_t *cd);
	static void onRemoveDestination(void *data, calldata_t *cd);
	static void onOpenSettings(void *data, calldata_t *cd);
	static void onManageAccount(void *data, calldata_t *cd);
	static void onHandoff(void *data, calldata_t *cd);
	/* Queued to the UI thread while an account is signed in; false, and
	 * nothing queued, when none is. */
	static bool whenSignedIn(std::function<void(AitumBridge *)> act);
	Account accountView() const;
	void refreshAccount();
	void offerDirect();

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
	UplinkTest *uplink;

	/* From the website, read again on sign-in and whenever the dock finds
	 * the subscription changed. */
	bool paid = false;
	QString plan;
	int trialDays = 0;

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
	/* The scopes sent since OBS opened, so a linked row for an output
	 * missing from one of them is one to delete rather than one its plugin
	 * has yet to mention. */
	QSet<QString> syncedScopes;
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
