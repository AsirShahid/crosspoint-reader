#pragma once

// Refresh Apps On Sleep: the rule, freestanding so host-tests/sleeprefresh can
// drive it on a laptop. The device side is SleepRefresh.h.
//
// When the reader is put to sleep, the sleep screen goes up first and then,
// behind it, the online apps that keep what they read on the card (HOOPS, RSS,
// Weather, Hacker News) fetch again, so each opens on today's posts, forecast
// or front page instead of waiting on the radio. Hacker News also reads its
// top articles ahead, so they open with no radio at all. It rides the same sleep-time join as Sync On Sleep and
// Live (main.cpp joinWifiForSleep): saved networks in range only, never below
// 20% battery, given up quietly when nothing joins.
//
// What keeps it cheap is that it is rarely due. Each app is refreshed at most
// once every kIntervalSeconds, measured from that app's last refresh however it
// happened -- opening the app counts -- and a sleep where nothing is due does
// not touch the radio at all. Weather's own comment records why the forks that
// refreshed on a timer drained batteries; this has no timer: it only ever runs
// on a sleep the person asked for, and the RTC is never armed for it.

#include <cstdint>

namespace sleeprefresh {

// Six hours: a morning, an afternoon and an evening read each find a fresh
// list, and a reader put down twenty times a day refreshes four times at most.
constexpr uint32_t kIntervalSeconds = 6u * 60u * 60u;

// The whole refresh, every app, from the join onwards. A feed still downloading
// at the deadline is abandoned and keeps the posts it had (RssActivity treats
// it as a refresh stopped by hand: not marked failed). Nine HOOPS feeds read
// about 2.4 MB; the budget leaves room for a slow network without letting one
// that hangs hold the device awake indefinitely.
constexpr uint32_t kBudgetMs = 90u * 1000u;

// Whether an app last refreshed at `lastRefreshed` (Unix seconds, 0 for never)
// is due at `now` (Unix seconds, 0 when the clock is not trusted).
//
// An unknown clock counts as due. The alternative -- skipping until the clock
// is known -- never refreshes on a reader whose clock is only set by a join,
// and the join this triggers is what sets it (joinWifiForSleep starts the time
// sync), so the next sleep measures properly. A stamp from the future (the
// clock went back) is also due, rather than silently suppressing refreshes
// until the clock catches up with it.
constexpr bool due(const uint32_t now, const uint32_t lastRefreshed, const uint32_t interval = kIntervalSeconds) {
  if (now == 0 || lastRefreshed == 0) return true;
  if (now < lastRefreshed) return true;
  return now - lastRefreshed >= interval;
}

}  // namespace sleeprefresh
