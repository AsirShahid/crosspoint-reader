# Bluetooth progress sync (fork feature)

This fork (`AsirShahid/crosspoint-reader`, branch `ble-sync`) lets the X4 Pro sync reading progress
through a phone over Bluetooth LE instead of joining WiFi. The phone app, **CrossPoint Relay**
(`companion/android`), holds the sync-server login and performs the two KOSync progress calls for the
reader. The server sees the same requests the reader would send over WiFi.

Book transfer over the same link is documented separately in [ble-book-transfer.md](ble-book-transfer.md).

## What syncs

| Trigger | Over Bluetooth |
| --- | --- |
| Sync Progress (reader menu or Menu long-press) | Yes. Waits up to 45 s for the phone. |
| Sync On Sleep | Yes. Advertises up to 20 s after the sleep screen is up; skipped below 10% battery. |
| Sync On Book Open (off by default) | Yes. Waits up to 10 s, then opens the book anyway. Also works over WiFi. |
| Sync Books (Settings > Connectivity) | Yes, with a v2 phone. Sends whole books, not progress. |
| Bookmarks, clippings, reading sessions | No. These still need a WiFi sync. |

Smart sync, the XPath mapping and the "never move the server backwards on sleep" rule are upstream's
code paths unchanged; only the transport differs.

## Setup

1. Flash the fork's `crosspoint-<version>-x4pro.bin` (later updates arrive through Settings > System > Check for
   Updates, which this fork points at its own releases).
2. Reader: Settings > Connectivity > **CrossPoint Sync** > **Sync Connection: Phone (Bluetooth)**. Server
   Type, Document Matching and Send Metadata keep their meaning. Username and password on the reader are
   not used in this mode.
3. Phone: install CrossPoint Relay, enter the server URL and login, **Save and check**.
4. Reader: open a book, choose **Sync Progress**. While it shows *Waiting for phone*, tap **Pair reader** in
   the app and pick *CrossPoint*. The first sync runs right after pairing.
5. Optional: turn on **Sync On Sleep** and **Sync On Book Open** on the reader. Sync On Book Open works
   over WiFi as well; over Bluetooth it keeps the short wait for the phone.
6. Optional, books: Settings > Connectivity > **Sync Books** pulls missing books through the phone using the
   same login, with no extra setup. See [ble-book-transfer.md](ble-book-transfer.md).

After pairing the app wakes by itself: Android's companion-device presence callback and a filtered
background scan both start a short foreground session when the reader advertises.

## Protocol (version 2)

GATT service `15775fd0-4c21-4d3d-bb7c-43f7af860001`, advertised only while a sync waits for the phone.

| Characteristic | UUID suffix | Properties | Direction |
| --- | --- | --- | --- |
| Info | `...0002` | Read | `{"v":2,"fw":"<version>"}` |
| TX | `...0003` | Notify | reader to phone |
| RX | `...0004` | Write, Write without response | phone to reader |

Version 1 (progress relay only) is unchanged and still accepted; version 2 adds the streamed book
transfer messages (`get`/`meta`/`data`/`end`) described in
[ble-book-transfer.md](ble-book-transfer.md). The reader answers with its own version and enables book
transfer only when the phone's hello said `v >= 2`.

Messages are UTF-8 JSON, at most 4096 bytes, split into frames. Byte 0 of each frame: bit 7 set on the last
frame of a message, bits 0-6 count the frames of the message from 0 (mod 128). The rest of the frame is the
next slice of the message. A receiver expects each frame's index to follow the previous one; index 0 where
another index was expected starts a new message (the earlier one was abandoned), while index 0 where 0 is
expected continues a message whose count wrapped. Half-received messages are dropped on disconnect. The
reader prefers an ATT MTU of 247.

Session:

1. Phone connects, requests MTU 247, subscribes to TX, writes `{"t":"hello","v":1,"app":"<version>"}`.
2. Reader answers `{"t":"hello","v":1,"fw":"<version>"}`.
3. Reader sends requests: `{"t":"req","id":<n>,"m":"GET"|"PUT","p":"<path>","b":<json body>}` with the
   KOSync paths `/syncs/progress/<document>?position_kinds=locator,percentage` (GET) and `/syncs/progress`
   (PUT).
4. Phone answers each with `{"t":"res","id":<n>,"s":<status>,"b":<json body or null>}`. `s` is the HTTP
   status, `0` when the server was unreachable, `-2` when the phone refused the path. The reader treats
   anything below 1 as a network error.
5. Reader sends `{"t":"bye"}`, disconnects and stops advertising.

The phone relays only the progress paths (and `/users/auth` for its own login check). The link is not
encrypted; it carries the progress record and the book's title and author when Send Metadata is on, never
credentials.

## Firmware layout

- `src/sync/BleSyncLink.{h,cpp}`: the NimBLE GATT server, framing and request/response wait. Built only
  with `CROSSPOINT_BLE_SYNC` (X4 Pro envs); elsewhere it is a stub.
- `lib/KOReaderSync/KOReaderSyncClient`: `setRelay()` swaps HTTPS for the relay in `getProgress` and
  `updateProgress`.
- `src/activities/reader/KOReaderSyncActivity`: waits for the phone instead of joining WiFi; auto mode for
  Sync On Book Open.
- `src/main.cpp` `syncBookOnSleepViaPhone()`: Sync On Sleep over Bluetooth.
- `platformio.ini` `[ble_sync]`: the X4 Pro keeps the prebuilt Arduino core, whose NimBLE has every role;
  the page-turner flags that compile the server role out are removed for these envs.
- The page turner owns the radio while a book is on screen. Both sync paths stop it first
  (`bleturner::stopNow`) and shut NimBLE down afterwards, so the remote reconnects as before.

## Limits

- No background sync while asleep: the radio is off in deep sleep. Syncs happen on sleep, open and manual.
- Sync On Book Open shows a short *Waiting for phone* screen on every open and wake (two extra e-ink
  refreshes). Leave it off if that bothers you more than tapping Sync Progress.
- Over WiFi, Sync On Book Open joins a saved network by itself, syncs, and restarts the reader back
  into the book (every use of WiFi ends with that restart, to give the memory back). It never opens
  the Wi-Fi Networks screen: with no saved network in range, or one that refuses, the book opens
  (`src/network/QuietWifiJoin.h`; one saved network is joined directly, several are scanned for and
  the last-used one tried first, two attempts at most, 10 s each; Back stops the wait). The
  restart remains, so it still costs several seconds on every open and wake, at home or away. Phone
  (Bluetooth) is the lighter choice for this setting. Before 2.1.0-ble.12 it went through the Wi-Fi
  Networks screen and stopped on its list when away from the saved network.
- An automatic sync with nothing to ask goes straight back to the book: no "already synced" or
  "uploaded" screen (both transports, from 2.1.0-ble.12). A sync started by hand still shows them.
- 2.1.0-ble.3 to ble.10: with Sync On Book Open on and Sync Connection on Wi-Fi the reader synced and
  restarted without end, because the restart counted as the book being opened again. Fixed in
  2.1.0-ble.11 (`syncEngine::noteInternalRestartIntoBook()`, `test/test_sync_on_open_restart.py`).
- Untested on hardware at the time of writing; first syncs should be checked in the app's activity list and
  on the server.
