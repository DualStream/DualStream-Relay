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
/* The mobile program on the relay by itself, for Aitum Vertical, whose Stream
 * button is not OBS's. What the relay dock does when OBS starts and stops, it
 * does here when Vertical asks. */

#include "aitum-bridge.hpp"

#include <QMetaObject>
#include <QMutexLocker>

#include <obs-module.h>
#include <plugin-support.h>

#include "aitum-canvas.hpp"
#include "relay-auth.hpp"
#include "vertical-canvas.hpp"

bool AitumBridge::Mobile::operator==(const Mobile &other) const
{
	return state == other.state && detail == other.detail && withStream == other.withStream &&
	       wanted == other.wanted;
}

void AitumBridge::addMobileProcs(proc_handler_t *ph)
{
	proc_handler_add(ph, "void dualstream_relay_client(in string name)", onClient, nullptr);
	proc_handler_add(ph,
			 "void dualstream_relay_mobile(out string state, out string detail, out bool with_stream, "
			 "out bool wanted)",
			 onMobile, nullptr);
	proc_handler_add(ph, "void dualstream_relay_mobile_start(out bool started)", onMobileStart, nullptr);
	proc_handler_add(ph, "void dualstream_relay_mobile_stop(out bool stopped)", onMobileStop, nullptr);
}

void AitumBridge::onClient(void *, calldata_t *cd)
{
	obs_log(LOG_INFO, "%s sends outputs through the relay", calldata_string(cd, "name"));
	dsrSetAitumClient();
}

AitumBridge::Mobile AitumBridge::mobileNow(bool &ready)
{
	Mobile mobile;
	ready = false;
	const QMutexLocker lock(&bridgeMutex);
	if (liveBridge) {
		const QMutexLocker inner(&liveBridge->snapshotMutex);
		mobile = liveBridge->snapshot.mobile;
		ready = liveBridge->snapshot.ready && !liveBridge->snapshot.mobileCanvas.isEmpty();
	}
	return mobile;
}

void AitumBridge::onMobile(void *, calldata_t *cd)
{
	bool ready;
	const Mobile mobile = mobileNow(ready);
	calldata_set_string(cd, "state", mobile.state.isEmpty() ? "off" : mobile.state.toUtf8().constData());
	calldata_set_string(cd, "detail", mobile.detail.toUtf8().constData());
	calldata_set_bool(cd, "with_stream", mobile.withStream);
	calldata_set_bool(cd, "wanted", mobile.wanted);
}

/* Answered at once; the start itself runs on the next pass of the event loop,
 * after the outputs turned on in the same press have been taken in. */
void AitumBridge::onMobileStart(void *, calldata_t *cd)
{
	bool ready;
	const Mobile mobile = mobileNow(ready);
	const bool accepted = ready && mobile.state != QLatin1String("stopping");
	if (accepted) {
		const QMutexLocker lock(&bridgeMutex);
		if (liveBridge)
			QMetaObject::invokeMethod(liveBridge, &AitumBridge::mobileStartRequested, Qt::QueuedConnection);
	}
	calldata_set_bool(cd, "started", accepted);
}

void AitumBridge::onMobileStop(void *, calldata_t *cd)
{
	bool ready;
	const Mobile mobile = mobileNow(ready);
	if (!mobile.withStream) {
		const QMutexLocker lock(&bridgeMutex);
		if (liveBridge)
			QMetaObject::invokeMethod(liveBridge, &AitumBridge::mobileStopRequested, Qt::QueuedConnection);
	}
	calldata_set_bool(cd, "stopped", !mobile.withStream || !mobile.wanted);
}

/* While OBS's stream carries the mobile program, it is only on the air for a
 * destination that takes it. */
AitumBridge::Mobile AitumBridge::mobileView(const QVector<Row> &rows) const
{
	Mobile view;
	view.state = QStringLiteral("off");
	for (const Row &row : rows)
		view.wanted = view.wanted || (row.mobile && row.enabled);

	const VerticalCanvas *vertical = VerticalCanvas::instance();
	if (!vertical)
		return view;
	view.withStream = vertical->streamOnRelay();
	view.detail = vertical->relayProblem();
	const bool publishing = vertical->publishing() && !vertical->publishingDirect();
	const bool solo = vertical->solo() != VerticalCanvas::Solo::Off;
	if (vertical->onRelay() && (solo || view.withStream))
		view.state = solo || vertical->hasPortraitDestinations() ? QStringLiteral("live")
									 : QStringLiteral("off");
	else if (solo || (publishing && view.withStream))
		view.state = QStringLiteral("starting");
	else if (publishing)
		view.state = QStringLiteral("stopping");
	return view;
}
