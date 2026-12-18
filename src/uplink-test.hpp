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

#include <QMutex>
#include <QObject>
#include <QString>

#include <cstdint>
#include <thread>

#include <obs-frontend-api.h>

class RelayAuth;
struct dsr_srt_link;

/* How much the upload carries, measured with no sign-in, for Stream Suite to
 * show an account that streams to each platform on its own.
 *
 * The website hands out a token good for one connection to a relay's
 * throwaway path, and one pass of the stream-start probe sends filler there:
 * about seven seconds, never more than 8 MB. A relayed stream's own probe
 * records its reading here too, so an account on the relay gets a fresh
 * number without a test of its own.
 *
 * Never beside a stream or a recording, which need the line: a test asked
 * for then is refused, and one under way stops when either starts. That
 * includes the mobile stream, a Whatnot show and Stream Suite's own streams,
 * which go out apart from OBS's own. A stream from any other plugin is only
 * known once it is up, so it refuses a test but does not stop one. The last
 * reading is kept across restarts. */
class UplinkTest : public QObject {
	Q_OBJECT

public:
	enum class State {
		/* Never measured. */
		None,
		Testing,
		/* The reading below is the line's. */
		Done,
		/* The last test could not be run: the website or the relay
		 * turned it away, or the line carried nothing. Says nothing
		 * new about the line; an earlier reading still stands below. */
		Unavailable,
	};

	/* The last reading taken stands in kbps, open and at whatever the
	 * state, so a test under way or turned away still shows it. */
	struct Reading {
		State state = State::None;
		/* What the line carried, kbps. */
		uint32_t kbps = 0;
		/* The test never reached the line's limit, so kbps is a floor
		 * of it. */
		bool open = false;
		/* Unix seconds the reading was taken; 0 when there is none. */
		qint64 at = 0;
	};

	explicit UplinkTest(RelayAuth *auth, QObject *parent = nullptr);
	~UplinkTest() override;

	/* Measures against the rate the outputs need, kept within what one
	 * light test can carry. False when a test is under way already, or
	 * the line is in use. */
	bool start(uint32_t targetKbps);
	Reading reading() const;

	static const char *stateName(State state);
	/* A reading from anywhere, on the UI thread. */
	void record(uint32_t kbps, bool open);

	/* Something that needs the line is out or on its way: OBS's stream
	 * or recording, the mobile stream, a Whatnot show, or any plugin's
	 * stream. On the UI thread. */
	static bool lineInUse();

	/* For the streams OBS says nothing of, about to go out: the mobile
	 * stream, a Whatnot show and Stream Suite's own. Each stops a test
	 * under way itself. On the UI thread. */
	static void stopForOutput();

signals:
	void changed();

private:
	static void onFrontendEvent(enum obs_frontend_event event, void *data);

	void run(QByteArray tokenUrl, uint32_t targetKbps);
	/* Done with a reading, Unavailable, or None for a test stopped by a
	 * stream, which leaves the last reading as it was. */
	void finish(State outcome, uint32_t kbps, bool open);
	void stop();
	void joinWorker();
	void load();
	void save() const;

	RelayAuth *auth;
	Reading current;
	/* The last reading taken, Done or None. */
	Reading kept;

	std::thread worker;
	volatile bool aborting = false;
	QMutex linkMutex;
	dsr_srt_link *link = nullptr;
};
