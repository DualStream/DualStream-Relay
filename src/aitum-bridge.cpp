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

#include "aitum-bridge.hpp"

#include <QMetaObject>
#include <QMutexLocker>

#include <obs-module.h>
#include <plugin-support.h>

#include "relay-auth.hpp"
#include "relay-destinations.hpp"
#include "relay-status.hpp"
#include "uplink-test.hpp"
#include "vertical-canvas.hpp"

namespace {

bool procsAdded = false;

QString text(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

QString canvasName(obs_canvas_t *canvas)
{
	const char *name = canvas ? obs_canvas_get_name(canvas) : nullptr;
	return name ? QString::fromUtf8(name) : QString();
}

/* The canvas the mobile program is taken from, by name, since that is how
 * Stream Suite names the canvas an output carries. Empty while there is no
 * mobile program. */
QString mobileCanvasName()
{
	VerticalCanvas *vertical = VerticalCanvas::instance();
	obs_canvas_t *canvas = vertical ? vertical->mobileCanvasRef() : nullptr;
	const QString name = canvasName(canvas);
	if (canvas)
		obs_canvas_release(canvas);
	return name;
}

QPair<QString, QString> state(const char *name, const QString &detail = QString())
{
	return qMakePair(QString::fromLatin1(name), detail);
}

} // namespace

QMutex AitumBridge::bridgeMutex;
AitumBridge *AitumBridge::liveBridge = nullptr;

bool AitumBridge::Snapshot::operator==(const Snapshot &other) const
{
	return ready == other.ready && routed == other.routed && purchase == other.purchase && signIn == other.signIn &&
	       route == other.route && reason == other.reason && mobileCanvas == other.mobileCanvas &&
	       notice == other.notice && scope == other.scope && page == other.page && states == other.states &&
	       rows == other.rows && account == other.account;
}

/* A newline cannot be part of an OBS profile name or a Stream Suite output
 * name, so it joins the two without either reading into the other. */
QString AitumBridge::keyFor(const QString &scope, const QString &id)
{
	return scope + QChar('\n') + id;
}

QString AitumBridge::idOf(const QString &key)
{
	return key.section(QChar('\n'), 1);
}

AitumBridge::AitumBridge(RelayAuth *auth, RelayDestinations *destinations, RelayStatus *status, QObject *parent)
	: QObject(parent),
	  auth(auth),
	  destinations(destinations),
	  status(status),
	  uplink(new UplinkTest(auth, this))
{
	{
		const QMutexLocker lock(&bridgeMutex);
		liveBridge = this;
		if (!procsAdded) {
			proc_handler_t *ph = obs_get_proc_handler();
			proc_handler_add(ph,
					 "void dualstream_relay_status(out bool ready, out string reason, "
					 "out string mobile_canvas, out string notice, out bool routed, "
					 "out string icon, out string page, out bool purchase, out bool sign_in, "
					 "out bool route)",
					 onStatus, nullptr);
			proc_handler_add(ph, "void dualstream_relay_destinations(out ptr destinations)",
					 onDestinations, nullptr);
			proc_handler_add(ph,
					 "void dualstream_relay_set_destination(in string id, in bool enabled, "
					 "out bool success)",
					 onSetDestination, nullptr);
			proc_handler_add(ph, "void dualstream_relay_sync_outputs(in string scope, in ptr outputs)",
					 onSyncOutputs, nullptr);
			proc_handler_add(ph, "void dualstream_relay_start_output(in string id, out bool success)",
					 onStartOutput, nullptr);
			proc_handler_add(ph, "void dualstream_relay_stop_output(in string id, out bool success)",
					 onStopOutput, nullptr);
			proc_handler_add(ph,
					 "void dualstream_relay_output_state(in string id, out string state, "
					 "out string detail)",
					 onOutputState, nullptr);
			proc_handler_add(ph, "void dualstream_relay_purchase(out bool opened)", onPurchase, nullptr);
			proc_handler_add(ph, "void dualstream_relay_sign_in(out bool opened)", onSignIn, nullptr);
			proc_handler_add(ph, "void dualstream_relay_route(out bool routed)", onRoute, nullptr);
			signal_handler_add(obs_get_signal_handler(), "void dualstream_relay_changed()");
			addAccountProcs(ph);
			procsAdded = true;
		}
	}

	connect(auth, &RelayAuth::stateChanged, this, [this]() {
		loadLinks();
		reconcileAll();
		refreshAccount();
		recompute();
		offerDirect();
	});
	connect(uplink, &UplinkTest::changed, this, &AitumBridge::recompute);
	connect(destinations, &RelayDestinations::changed, this, &AitumBridge::listRead);
	connect(destinations, &RelayDestinations::loadFailed, this, &AitumBridge::listRead);
	connect(status, &RelayStatus::updated, this, &AitumBridge::recompute);
	if (VerticalCanvas::instance()) {
		connect(VerticalCanvas::instance(), &VerticalCanvas::changed, this, [this]() {
			reconcileAll();
			recompute();
		});
	}
	obs_frontend_add_event_callback(onFrontendEvent, this);

	loadLinks();
	recompute();
}

AitumBridge::~AitumBridge()
{
	obs_frontend_remove_event_callback(onFrontendEvent, this);
	const QMutexLocker lock(&bridgeMutex);
	liveBridge = nullptr;
}

void AitumBridge::setReady(bool isReady, const QString &why, bool isRouted, bool canPurchase)
{
	if (ready == isReady && reason == why && routed == isRouted && purchase == canPurchase)
		return;
	/* The dock found the subscription started or ended. */
	const bool subscriptionMoved = purchase != canPurchase;
	ready = isReady;
	reason = why;
	routed = isRouted;
	purchase = canPurchase;
	if (subscriptionMoved)
		refreshAccount();
	reconcileAll();
	recompute();
}

void AitumBridge::onFrontendEvent(enum obs_frontend_event event, void *data)
{
	AitumBridge *self = static_cast<AitumBridge *>(data);
	switch (event) {
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		self->refreshAccount();
		self->recompute();
		self->offerDirect();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
	case OBS_FRONTEND_EVENT_STREAMING_STOPPED:
		self->recompute();
		break;
	default:
		break;
	}
}

void AitumBridge::onStatus(void *, calldata_t *cd)
{
	Snapshot snap;
	{
		const QMutexLocker lock(&bridgeMutex);
		if (liveBridge) {
			const QMutexLocker inner(&liveBridge->snapshotMutex);
			snap = liveBridge->snapshot;
		}
	}
	calldata_set_bool(cd, "ready", snap.ready);
	calldata_set_string(cd, "reason", snap.reason.toUtf8().constData());
	calldata_set_string(cd, "mobile_canvas", snap.mobileCanvas.toUtf8().constData());
	calldata_set_string(cd, "notice", snap.notice.toUtf8().constData());
	calldata_set_bool(cd, "routed", snap.routed);
	calldata_set_string(cd, "page", snap.page.toUtf8().constData());
	calldata_set_bool(cd, "purchase", snap.purchase);
	calldata_set_bool(cd, "sign_in", snap.signIn);
	calldata_set_bool(cd, "route", snap.route);

	/* Our mark for the row the relay takes over, as a file path so Stream
	 * Suite never has to carry our artwork. */
	char *icon = obs_module_file("images/dualstream.png");
	calldata_set_string(cd, "icon", icon ? icon : "");
	bfree(icon);
}

/* Copied out during the call: the array is the caller's and is gone once it
 * returns. */
void AitumBridge::onSyncOutputs(void *, calldata_t *cd)
{
	const QString scope = QString::fromUtf8(calldata_string(cd, "scope"));
	obs_data_array_t *list = static_cast<obs_data_array_t *>(calldata_ptr(cd, "outputs"));
	QHash<QString, Output> incoming;
	const size_t count = list ? obs_data_array_count(list) : 0;
	for (size_t i = 0; i < count; i++) {
		obs_data_t *item = obs_data_array_item(list, i);
		const QString id = QString::fromUtf8(obs_data_get_string(item, "id"));
		Output output;
		output.server = QString::fromUtf8(obs_data_get_string(item, "server")).trimmed();
		output.key = QString::fromUtf8(obs_data_get_string(item, "key"));
		output.canvas = QString::fromUtf8(obs_data_get_string(item, "canvas"));
		output.relay = true;
		obs_data_release(item);
		if (!id.isEmpty() && !output.server.isEmpty())
			incoming.insert(keyFor(scope, id), output);
	}

	const QMutexLocker lock(&bridgeMutex);
	AitumBridge *self = liveBridge;
	if (self)
		QMetaObject::invokeMethod(self, [self, scope, incoming]() { self->takeOutputs(scope, incoming); },
					  Qt::QueuedConnection);
}

void AitumBridge::onStartOutput(void *, calldata_t *cd)
{
	onStartStop(cd, true);
}

void AitumBridge::onStopOutput(void *, calldata_t *cd)
{
	onStartStop(cd, false);
}

/* Answered at once from the snapshot. The write that follows takes a moment,
 * and the change it makes is announced when it lands. */
void AitumBridge::onStartStop(calldata_t *cd, bool start)
{
	const QString id = QString::fromUtf8(calldata_string(cd, "id"));
	bool accepted = false;
	{
		const QMutexLocker lock(&bridgeMutex);
		AitumBridge *self = liveBridge;
		if (self && !id.isEmpty()) {
			QString key;
			QString current;
			{
				const QMutexLocker inner(&self->snapshotMutex);
				key = keyFor(self->snapshot.scope, id);
				current = self->snapshot.states.value(key).first;
			}
			accepted = !current.isEmpty() && current != QLatin1String("off") &&
				   current != QLatin1String("unsupported") && current != QLatin1String("unavailable");
			if (accepted)
				QMetaObject::invokeMethod(
					self, [self, key, start]() { self->takeStartStop(key, start); },
					Qt::QueuedConnection);
		}
	}
	calldata_set_bool(cd, "success", accepted);
}

void AitumBridge::onOutputState(void *, calldata_t *cd)
{
	const QString id = QString::fromUtf8(calldata_string(cd, "id"));
	QPair<QString, QString> current = state("off");
	{
		const QMutexLocker lock(&bridgeMutex);
		if (liveBridge) {
			const QMutexLocker inner(&liveBridge->snapshotMutex);
			current = liveBridge->snapshot.states.value(keyFor(liveBridge->snapshot.scope, id), current);
		}
	}
	calldata_set_string(cd, "state", current.first.toUtf8().constData());
	calldata_set_string(cd, "detail", current.second.toUtf8().constData());
}

/* Built from the snapshot and handed over; the caller releases it. */
void AitumBridge::onDestinations(void *, calldata_t *cd)
{
	QVector<Row> rows;
	{
		const QMutexLocker lock(&bridgeMutex);
		if (liveBridge) {
			const QMutexLocker inner(&liveBridge->snapshotMutex);
			rows = liveBridge->snapshot.rows;
		}
	}

	obs_data_array_t *list = obs_data_array_create();
	for (const Row &row : rows) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "id", row.id.toUtf8().constData());
		obs_data_set_string(item, "label", row.label.toUtf8().constData());
		obs_data_set_string(item, "platform", row.platform.toUtf8().constData());
		obs_data_set_string(item, "canvas", row.canvas.toUtf8().constData());
		obs_data_set_string(item, "canvas_name", row.canvasName.toUtf8().constData());
		obs_data_set_bool(item, "enabled", row.enabled);
		obs_data_set_string(item, "state", row.state.toUtf8().constData());
		obs_data_set_string(item, "detail", row.detail.toUtf8().constData());
		obs_data_array_push_back(list, item);
		obs_data_release(item);
	}
	calldata_set_ptr(cd, "destinations", list);
}

void AitumBridge::onSetDestination(void *, calldata_t *cd)
{
	const QString id = QString::fromUtf8(calldata_string(cd, "id"));
	const bool enabled = calldata_bool(cd, "enabled");
	bool accepted = false;
	{
		const QMutexLocker lock(&bridgeMutex);
		AitumBridge *self = liveBridge;
		if (self && !id.isEmpty()) {
			{
				const QMutexLocker inner(&self->snapshotMutex);
				for (const Row &row : self->snapshot.rows) {
					if (row.id == id) {
						accepted = row.state != QLatin1String("unavailable");
						break;
					}
				}
			}
			if (accepted)
				QMetaObject::invokeMethod(
					self, [self, id, enabled]() { self->takeSetDestination(id, enabled); },
					Qt::QueuedConnection);
		}
	}
	calldata_set_bool(cd, "success", accepted);
}

/* A button Stream Suite shows while the status offers it. Called from Stream
 * Suite on the UI thread; what it opens opens on the next pass of the event
 * loop, not inside Stream Suite's click handler. */
void AitumBridge::offer(calldata_t *cd, const char *answer, bool Snapshot::*offered, void (AitumBridge::*request)())
{
	const QMutexLocker lock(&bridgeMutex);
	AitumBridge *self = liveBridge;
	bool accepted = false;
	if (self) {
		const QMutexLocker inner(&self->snapshotMutex);
		accepted = self->snapshot.*offered;
	}
	if (accepted)
		QMetaObject::invokeMethod(self, request, Qt::QueuedConnection);
	calldata_set_bool(cd, answer, accepted);
}

void AitumBridge::onPurchase(void *, calldata_t *cd)
{
	offer(cd, "opened", &Snapshot::purchase, &AitumBridge::purchaseRequested);
}

void AitumBridge::onSignIn(void *, calldata_t *cd)
{
	offer(cd, "opened", &Snapshot::signIn, &AitumBridge::signInRequested);
}

void AitumBridge::onRoute(void *, calldata_t *cd)
{
	offer(cd, "routed", &Snapshot::route, &AitumBridge::routeRequested);
}

void AitumBridge::takeOutputs(const QString &scope, const QHash<QString, Output> &incoming)
{
	currentScope = scope;
	const QString prefix = keyFor(scope, QString());
	for (auto it = outputs.begin(); it != outputs.end(); ++it) {
		if (it->relay && it.key().startsWith(prefix) && !incoming.contains(it.key())) {
			obs_log(LOG_INFO, "Stream Suite output '%s' no longer goes through the relay",
				idOf(it.key()).toUtf8().constData());
			it->relay = false;
			it->intentKnown = false;
			it->wantEnabled = false;
		}
	}
	for (auto it = incoming.constBegin(); it != incoming.constEnd(); ++it) {
		Output &output = outputs[it.key()];
		if (!output.relay)
			obs_log(LOG_INFO, "Stream Suite output '%s' now goes through the relay",
				idOf(it.key()).toUtf8().constData());
		output.server = it->server;
		output.key = it->key;
		output.canvas = it->canvas;
		output.relay = true;
	}
	suiteSynced = true;

	/* A fresh word from Stream Suite is the one thing that retries a write
	 * that failed; anything else would retry it on every refresh. */
	failures.clear();
	reconcileAll();
	recompute();
}

void AitumBridge::takeStartStop(const QString &id, bool start)
{
	auto found = outputs.find(id);
	if (found == outputs.end() || !found->relay)
		return;
	found->intentKnown = true;
	found->wantEnabled = start;
	failures.remove(id);
	reconcile(id);
	recompute();
}

QString AitumBridge::canvasRole(const QString &name) const
{
	obs_canvas_t *main = obs_get_main_canvas();
	const QString mainName = canvasName(main);
	if (main)
		obs_canvas_release(main);
	if (name.isEmpty() || name == mainName)
		return QStringLiteral("landscape");

	const QString mobile = mobileCanvasName();
	if (!mobile.isEmpty() && name == mobile)
		return QStringLiteral("portrait");
	return QString();
}

void AitumBridge::recompute()
{
	Snapshot next;
	next.ready = auth->signedIn() && ready;
	next.reason = auth->signedIn() ? reason : text("Aitum.SignIn");
	next.mobileCanvas = mobileCanvasName();
	next.notice = text("Aitum.Notice");
	next.scope = currentScope;
	next.routed = routed;
	next.purchase = auth->signedIn() && purchase;
	next.signIn = !auth->signedIn();
	/* The dock refuses to change the route once a stream is under way, so
	 * it is not offered then; the streaming events below recompute this. */
	next.route = next.ready && !routed && !obs_frontend_streaming_active();
	next.page = auth->webUrl(auth->signedIn() ? QStringLiteral("/account") : QStringLiteral("/aitum"));
	next.account = accountView();
	next.rows = buildRows(next.mobileCanvas);
	for (auto it = outputs.constBegin(); it != outputs.constEnd(); ++it)
		next.states.insert(it.key(), stateOf(it.key()));

	{
		const QMutexLocker lock(&snapshotMutex);
		if (snapshot == next)
			return;
		snapshot = next;
	}

	/* Raised with no lock held, since Stream Suite answers it by asking
	 * for the new state straight away. */
	calldata_t cd;
	calldata_init(&cd);
	signal_handler_signal(obs_get_signal_handler(), "dualstream_relay_changed", &cd);
	calldata_free(&cd);
}
