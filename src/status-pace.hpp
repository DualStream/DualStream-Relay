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

/* Which ticks of the status timer ask the website. Every one while things
 * are moving: a stream starting, a reconnect, a destination edited, an answer
 * unlike the last. One in kSlowTicks once the answers have stopped changing,
 * so a steady stream asks every fifteen seconds. Only an answer tells a stream
 * that another device has taken the show, so it is not asked any less often.
 *
 * An answer is settled when the session is live and no destination is on its
 * way up. One that stays unsettled, such as a destination that never gets
 * through, slows down too, only later. */
class DsrStatusPace {
public:
	void quicken()
	{
		wait = 0;
		same = 0;
		failures = 0;
	}

	/* Called once per tick. */
	bool due()
	{
		if (wait == 0)
			return true;
		--wait;
		return false;
	}

	void answered(bool changed, bool settled)
	{
		failures = 0;
		if (changed)
			same = 0;
		else if (same < kUnsettledAnswers)
			++same;
		wait = same >= (settled ? kSettledAnswers : kUnsettledAnswers) ? kSlowTicks - 1 : 0;
	}

	/* The first failures are asked again at once, which is what tells an
	 * outage from a blip. After that each gap doubles, so a website that is
	 * down is not met by every live stream at full pace. */
	void failed()
	{
		if (failures < kQuickFailures + kMaxDoublings)
			++failures;
		const int doublings = failures > kQuickFailures ? failures - kQuickFailures : 0;
		const int gap = 1 << doublings;
		wait = (gap < kOutageTicks ? gap : kOutageTicks) - 1;
	}

	static constexpr int kSlowTicks = 5;
	static constexpr int kOutageTicks = 20;
	static constexpr int kSettledAnswers = 10;
	static constexpr int kUnsettledAnswers = 100;
	static constexpr int kQuickFailures = 2;

private:
	static constexpr int kMaxDoublings = 5;

	int wait = 0;
	int same = 0;
	int failures = 0;
};
