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

## Protocol 3: the phone chooses the books

With protocol 2 the reader asks for `/inbox/manifest`, so every Sync Books pulled the whole server
library. Protocol 3 lets the phone decide. The app has a **Books for the reader** section: send
everything (the default, same as before) or only the books ticked in **Choose books**.

1. **Reader → phone: `{"t":"plan","id":<n>}`** — sent instead of `get /inbox/manifest` when the phone's
   hello said `"v":3` (`bleSyncLink::supportsPlan()`). It carries no path and no offset.
2. **Phone → reader:** the same `meta`, `data` and `end` messages as a book (or `err`), whose body is a
   manifest in exactly the shape of `/inbox/manifest` with only the chosen books. The phone fetches the
   current library listing from the server, keeps the chosen ids in manifest order, and passes each book
   object through untouched. An id the server no longer lists is dropped. At most 512 books and 240 KiB,
   inside the reader's own manifest limits; a book that would overflow is left for the next sync.
   `err` status `-3` means the server's answer was not a manifest.
3. The reader then does what it always did with a manifest: diff against the SD card, download what is
   missing with `get`. Nothing else changed, so a plan can only ever be smaller than the full manifest.

"Only the books I choose" with nothing ticked sends an empty plan, so Sync Books reports up to date
instead of falling back to the whole library. A v2 phone never sees a plan request, and a v3 phone talking
to a v2 reader is never asked for one, so the versions mix freely.

## Limits

- BLE throughput is roughly 20-60 KB/s in practice, so a novel takes a few seconds and a large illustrated
  book a few minutes. The reader shows the transfer in the Sync Books screen like a WiFi download.
- The radio must stay up for the whole transfer, so Sync Books over Bluetooth is an awake, user-initiated
  action only; the sleep path still syncs progress, not books.
- Untested on hardware at the time of writing.
