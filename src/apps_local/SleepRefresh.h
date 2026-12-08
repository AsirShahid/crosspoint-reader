#pragma once

// Refresh Apps On Sleep, the device side. The rule (what is due, the interval,
// the budget) is SleepRefreshCore.h; main.cpp decides WHETHER this runs (the
// setting, an attended sleep, the radio allowed) and owns the Wi-Fi join, the
// same joinWifiForSleep() Sync On Sleep and plugin delivery use.
//
// Covered: HOOPS, RSS and Weather -- the online apps that keep what they read
// on the card and open on it. Not covered, on purpose:
//   Hacker News  keeps no front page on the card (it is fetched into RAM each
//                time the app opens), so there is nothing to have ready.
//   Instapaper   syncs both ways: reading positions and archiving go to the
//                account. Writing to someone's account from a sleeping device
//                is a different decision from reading a feed, and stays a tap.
//   Live         has its own sleep-time check and wake timer already.

class GfxRenderer;
class MappedInputManager;

namespace sleeprefresh {

// Any covered app due now. Reads a few small files on the card, never the
// radio, so a sleep with nothing due costs nothing it did not cost before.
bool anyDue(GfxRenderer& renderer, MappedInputManager& mappedInput);

// Every due app, in order of cost (Weather's one small request first, so a
// slow network still yields the forecast), within kBudgetMs from now. The
// radio must already be up. Draws nothing.
void run(GfxRenderer& renderer, MappedInputManager& mappedInput);

}  // namespace sleeprefresh
