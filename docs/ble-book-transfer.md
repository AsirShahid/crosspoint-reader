# Bluetooth book transfer (fork feature)

`docs/ble-sync.md` describes the progress relay: the phone performs the reader's two KOSync calls and the
reader never sends credentials. This document adds the second half, **book transfer**, so a reader with no
WiFi in range can pull books from the sync server through the phone.

## Why a second protocol version

Protocol 1 caps a message at 4096 bytes (`MAX_MESSAGE`) because every payload it carries is a progress
record or a small JSON answer. A book is tens of megabytes and even a library listing is ~60 KB, so the
existing request/response shape cannot carry either. Version 2 adds **streamed transfers** on the same GATT
link, framed exactly like a message but with the receiver told the total length up front.

Version 1 clients and firmware keep working: the reader only offers v2 when `Sync Connection` is set to
Phone *and* the user opens **Sync Books**, and the phone that does not answer v2 falls back to the v1
progress relay path with an on-screen "update the app" message.

## Messages

Everything is UTF-8 JSON except a transfer's chunks, which are raw bytes. All of it uses the framing in
`docs/ble-sync.md`: byte 0 carries the last-frame bit and a 7-bit index.

### A transfer, in order

1. **Reader → phone: `{"t":"get","id":<n>,"p":"<path>","off":0}`** — ask the phone to fetch `path` (always
   under `/inbox/`, always relative) and stream the body back under this id. `off` is the byte offset to
   start from, so a dropped transfer resumes instead of restarting.
2. **Phone → reader: `{"t":"meta","id":<n>,"s":<status>,"len":<bytes|null>}`** — the HTTP status and, for a
   2xx, the body length when the server sent `Content-Length`. `len: null` means unknown; the reader then
   only trusts the `end` message.
3. **Phone → reader: `{"t":"data","id":<n>,"o":<offset>,"d":"<base64>"}`** — one chunk, base64 so the
   payload stays inside a JSON message. Chunks are sequential; `o` is the byte offset of the decoded data,
   which the reader checks against what it has written and uses to ask for a resume after a gap.
4. **Phone → reader: `{"t":"end","id":<n>,"n":<total bytes>}`** — the body is complete and `n` bytes were
   sent from offset 0. The reader flushes and renames the file into place.
   or **`{"t":"err","id":<n>,"s":<status>}`** — the fetch failed; `s` is the HTTP status or `0` when the
   server was unreachable, `-2` when the phone refused the path.

### Resume and the size cap

The reader writes into `<dest>.part` and remembers how many bytes it has. On a gap or a dropped link it
re-asks with `off` set to that count, so a 40 MB book survives a page of interference. Two limits bound it:

- `n` in the `end` message must match the bytes received, and `len` from `meta` must match when the phone
  knew it. A mismatch deletes the partial file; the book stays missing and the next Sync Books retries it.
- The phone refuses a `get` for any path outside `/inbox/`, any path containing `..`, and any non-GET. It
  relays only what the reader's own Sync Books would have fetched over WiFi.

## What the phone needs

Only the sync login it already uses for progress. The app sends the same `x-auth-user` / `x-auth-key`
headers for `/inbox/*` requests, so there is no separate token to enter. The server also accepts the
Bearer `INBOX_TOKEN` (used by the reader's sleep-push plugin) and HTTP Basic with the sync login (used by
the reader's own WiFi Sync Books).

## Protocol 3: only the books meant for the reader

With protocol 2 the reader asks for `/inbox/manifest`, which used to be the whole server library.
Which books the reader gets is now a choice kept **on the server** (`shelf.json` in the reader-inbox
service): everything, or only the picked books. `/inbox/manifest` returns exactly that set, so a
Wi-Fi sync and a Bluetooth sync hand the reader the same list. The choice is made in CrossPoint Relay's
**Books** tab (`GET /inbox/library`, `PUT /inbox/shelf`).

1. **Reader → phone: `{"t":"plan","id":<n>}`** — sent instead of `get /inbox/manifest` when the phone's
   hello said `"v":3` (`bleSyncLink::supportsPlan()`). It carries no path and no offset.
2. **Phone → reader:** the same `meta`, `data` and `end` messages as a book (or `err`), whose body is the
   server's manifest. The phone only enforces the reader's limits on it (at most 512 books and 240 KiB; a
   book that would overflow is left for the next sync). `err` status `-3` means the server's answer was
   not a manifest.
3. The reader then does what it always did with a manifest: diff against the SD card, download what is
   missing with `get`.

Picks with nothing ticked give an empty manifest, so Sync Books reports up to date instead of falling
back to the whole library. A v2 phone never sees a plan request, and a v3 phone talking to a v2 reader is
never asked for one, so the versions mix freely.

When a book's `end` message has been written to the reader, the phone tells the server
(`PUT /inbox/sent`). A book the reader fetches itself over Wi-Fi is recorded by the server when the
download completes. That record is what the app shows as **Sent**. It is a record of deliveries, not an
inventory of the card: a book deleted on the reader still reads Sent until the next sync fetches it again.

## Flow control and time limits

- The reader's inbox holds one message. A finished message waits (up to 5 s) for the main task to take
  the previous one, and because the phone writes with response, that wait is what paces the phone.
  Before 2.1.0-ble.4 a finished message overwrote an unread one and the lost chunk failed the book.
- The reader gives up on a transfer after 90 s of silence, not after a fixed total (it was 10 minutes
  for the whole book, which a large book could not meet).
- The phone no longer ends a session after 2 minutes (CrossPoint Relay 0.4.0); before that, any book
  that took longer was cut off part-way.
- Back on the reader cancels the transfer in progress, and so does a power-button press that puts the
  reader to sleep. The reader reads its buttons after every chunk and about every 50 ms while it waits
  for the next one (from 2.1.0-ble.8; earlier builds did not read them during a sync).

## Limits

- Bluetooth is slow. Each frame is a write with response and chunks travel as base64 inside JSON.
  Measured on hardware on 2026-12-06 (X4 Pro, Pixel phone, relay 0.4.0, times from the server's log):
  930,581 bytes in 247 s and 567,414 bytes in 150 s, both 3.8 KB/s. The same reader on 2.1.0-ble.4 then
  pulled three books (7.9 MB) over Wi-Fi in 57 s, about 139 KB/s, roughly 37 times faster. So a novel is
  minutes over Bluetooth and the whole library (about 500 MB) is around 37 hours against about an hour
  on Wi-Fi. Use Bluetooth for reading position and a few small books. The reader shows the transfer in
  the Sync Books screen like a Wi-Fi download, and the app shows both estimates for the waiting books.
- The radio must stay up for the whole transfer, so Sync Books over Bluetooth is an awake, user-initiated
  action only; the sleep path still syncs progress, not books.
- Two complete book transfers over Bluetooth were confirmed on hardware on 2026-12-06 (relay 0.4.0): the
  app reported each hand-over, and one of the two was in the list of a Wi-Fi sync minutes later, where
  the reader did not ask for it again, so it was on the card. Earlier attempts (relay 0.3.0 and before) were cut off by the phone's 2-minute
  session limit.
- The reader takes its list when a sync starts and, from 2.1.0-ble.7, asks again each time the list
  runs out, so a book picked in the app during a sync joins the same run. A pick removed during a sync
  does not stop a book that is already queued. Back on the reader stops the running sync (from
  2.1.0-ble.8).
