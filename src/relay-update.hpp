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

#include <QObject>
#include <QString>

class RelayAuth;

/* Whether a newer release of this plugin is out. Asked once per launch, of the
 * public release list, with nothing about the account or the install in the
 * request. An answer that does not come is no news. */
class UpdateCheck : public QObject {
	Q_OBJECT

public:
	explicit UpdateCheck(RelayAuth *auth, QObject *parent = nullptr);

	void ask();
	/* The newer version, empty when there is none. */
	QString version() const { return newer; }
	/* Where to get it. */
	static QString page();

signals:
	void found();

private:
	RelayAuth *auth;
	QString newer;
};
