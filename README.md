# CrossPoint, with CrossPlay's shelf

Upstream CrossPoint 2.1.0 plus two things on top:

- **Bluetooth LE progress sync and book delivery** for the Xteink X4 Pro, with
  the CrossPoint Relay Android app in `companion/android`. See
  [docs/ble-sync.md](docs/ble-sync.md) and [docs/ble-book-transfer.md](docs/ble-book-transfer.md).
- **CrossPlay's shelf**: 25 games and 12 apps, merged from
  [ma-r-s/crossplay](https://github.com/ma-r-s/crossplay) `xteink` at `57c9d6e`
  (2026-12-05). Their code lives in `src/apps_local/`, which is what keeps the
  next merge with either upstream small.

| Games | Apps |
| --- | --- |
| Chess, Battleship, Connections, Solitaire, Hearts, D&Diagrams, Insider, Jaipur, Sea Salt, Murdle, Checkers, Connect Four, Yahtzee, Knucklebones, Minesweeper, Sudoku, Picross, Toy Battle, Forehead, Trivia, Wavelength, Go, Hex, Underhand, Wordle | Study (Anki/FSRS), Hacker News, xkcd, Instapaper, Wallpapers, Wikipedia, Calculator, Notes, RSS, Weather, Reading Stats |

Games that say "plays nearby" use two devices over ESP-NOW with nothing to set
up; everything else runs on one device, and the party games pass a single panel
round a table.

Releases here are `<upstream version>-ble.<n>` X4 Pro builds; the reader's update
check follows this fork (`OtaUpdater.cpp`). The FreeInk SDK is a merged fork,
`AsirShahid/freeink-sdk` branch `sdk-merge` (upstream `main` plus CrossPlay's
header, list, keyboard, SD and frontlight changes).

**Building.** GitHub Actions, `.github/workflows/release.yml`: dispatch it (or
push a `*-ble.*` tag) and it builds `x4pro-gh_release`, names the OTA image
`crosspoint-<version>-x4pro.bin`, merges a full USB image, builds the Relay APK
and publishes. The repository is public, so these runs do not spend the
account's private-repo minutes. Locally: `pio run -e x4pro-gh_release`.

> **Installing over an older build.** This tree uses CrossPlay's partition table
> for the 16MB chip: two 7.94MB app slots and no spiffs. A reader still on the
> old table (any build up to `2.1.0-ble.13`) cannot take this image over Wi-Fi.
> Flash `crosspoint-<version>-x4pro-full.bin` over USB once with
> `esptool.py --chip esp32s3 write_flash 0x0 crosspoint-<version>-x4pro-full.bin`
> and Wi-Fi updates work again from the next build on.

Credit: CrossPoint is MIT. CrossPlay is Mario's fork, also MIT, and this
repository keeps its commit history rather than re-implementing it; upstream's
own README is kept at [docs/crosspoint-readme.md](docs/crosspoint-readme.md).
The sections below are CrossPlay's, kept verbatim so the next merge stays clean.

The **Xteink X4 Pro**, **Seeed reTerminal Sticky**, and **M5Stack PaperMono / Lite** are e-ink
devices with an 800x480 panel, capacitive touch and two physical buttons
(three on the Sticky; the design uses the two shared buttons), and
[CrossPoint](https://crosspointreader.com/) already makes them good at reading.
CrossPlay is firmware that keeps all of that and adds the other things a screen
that holds still is good at: **25 games and 12 apps**,
spaced-repetition flashcards, comics, a read-later queue, and two devices that
play together with nothing to set up.

## Try it without a device

[**crossplay.ma-r-s.com**](https://crossplay.ma-r-s.com) runs the real firmware
in the browser: the same `src/` and `lib/` the device build compiles, put
through `em++` instead of `g++`, against an SD card of its own. Click the screen
in the hero, or ask for two devices and watch them find each other.

It is the real thing rather than a video, with three things faked, all listed
in [site/README.md](site/README.md): the network answers from a snapshot,
Study's headword font is a smaller cut standing in for the large one, and sleep
is off. The snapshot is also what put Connections in the browser at all: the
build answers its archive fetch from a 40-puzzle slice of the real thing, so
the import lands a real pack instead of failing on an unreachable host.

## What is on it

### Games

|                  |                                                                              |
| ---------------- | ---------------------------------------------------------------------------- |
| **Chess**        | A full engine on the device, or a board between two of them.                 |
| **Battleship**   | Lay out a fleet, then hunt someone else's.                                   |
| **Connections**  | The daily word grid, with an archive of past boards.                         |
| **Solitaire**    | Klondike, turned sideways because that is the shape of a tableau.            |
| **Hearts**       | Duck the tricks. Every heart costs one and the queen of spades costs 13.     |
| **D&Diagrams**   | A nonogram whose clues are a dungeon. 64 of them.                            |
| **Insider**      | A party game for a table and one device.                                     |
| **Jaipur**       | The two-player trading game, solo or nearby.                                 |
| **Murdle**       | A logic grid built through the solver, so you never have to guess.           |
| **Checkers**     | English draughts, where taking is compulsory and the board says so.          |
| **Connect Four** | Drop a disc, get four in a line. Seven columns, one tap each.                |
| **Yahtzee**      | Thirteen boxes, three rolls a turn, and the Joker rules in full.             |
| **Knucklebones** | Cult of the Lamb's dice game. Matching dice multiply; yours destroy theirs.  |
| **Minesweeper**  | Tap to dig, hold to flag, tap a finished number to chord its neighbours.     |
| **Sudoku**       | Generated on the device and graded by the technique it needs, not the clues. |
| **Picross**     | Fill the grid from the clues and a picture appears. Wrong fills lock in.     |
| **Sea Salt**     | Sea Salt & Paper: collect duos, bet on STOP or LAST CHANCE.                  |
| **Toy Battle**   | Nine boards of bases and paths. Hold regions, take medals, solo or nearby.   |
| **Forehead**     | Screen against your forehead, the room shouts clues, sixty seconds.          |
| **Trivia**       | 50,000 questions off 42 years of Jeopardy. Read them out, or play alone.     |
| **Wavelength**   | A hidden point on a spectrum, one clue, and the whole table arguing.         |
| **Go**           | 9x9, 13x13 or 19x19, against the device or someone next to you. It counts.   |
| **Hex**          | Join your two edges before they join theirs. No captures, and no draws.      |
| **Underhand**    | The 2017 cult card game: bribe, sacrifice, dodge the police, summon a god.   |
| **Wordle**       | Six guesses for the day's word, with every past day in an archive.           |

### Apps

|                 |                                                                          |
| --------------- | ------------------------------------------------------------------------ |
| **Study**       | Anki decks with the FSRS scheduler, offline.                             |
| **Hacker News** | The front page in a reading serif; top articles read ahead on sleep.     |
| **xkcd**        | The archive, packed for the card and drawn one to one.                   |
| **Instapaper**  | Your read-later queue, synced both ways: reading position and archiving. |
| **Wallpapers**  | Pick an image on the card as the sleep screen, one tap to set it.        |
| **Wikipedia**   | Fifty thousand articles on the card, read like a book, no internet.      |
| **Calculator**  | A calculator with keys the size of a thumb, and the sums you already did. |
| **Notes**       | Lists you tick with one hand, kept as plain text files on the card.      |
| **RSS**         | The sites you read, newest first, as text. Feeds are added from a phone. |
| **Weather**     | Today and the next six days for your city, read only when you open it.   |
| **Reading Stats** | Minutes read a day, this week's total, your streak, and the books you finished this year. |
| **Hoops**       | Basketball writing worth reading, newest first: The Ringer, Tom Ziller, Josh Lloyd and more, seeded and editable. |

Don't want all of them? Tap GAMES or APPS at the top of the list on your device and
untick what you don't play.

And the reader is still CrossPoint's reader: the EPUB engine, sync and the file
browser are theirs and stay theirs.

### Two devices, nothing to type

Eleven of the games play over **PLAY NEARBY**: Chess, Checkers, Connect Four,
Yahtzee, Knucklebones, Battleship, Jaipur, Sea Salt, Toy Battle, Go and Hex. Put
two devices next to each other and they find one another. No pairing screen, no
room code, no account, no router, no internet.

### Why it is shaped like this

The decisions are written down rather than remembered. Each of these is the
short version of one of them:

- [docs/identity.md](docs/identity.md) -- why a screen that holds still is the
  point rather than a limitation. The rest is downstream of it.
- [docs/design-language.md](docs/design-language.md) -- what that means on a
  1-bit panel, and the ink budget that governs it.
- [docs/buttons.md](docs/buttons.md) -- how the two physical buttons are used,
  and why there are only two.
- [docs/games-at-scale.md](docs/games-at-scale.md) -- how a game gets built, and
  the critic agents that tear it apart before it ships.
- [docs/apps/](docs/apps/) -- per-game rules, state machines and the decisions
  behind each one.

## Install it

> **The X4 Pro is not the X4.** CrossPlay is for the Xteink **X4 Pro** and the
> Seeed reTerminal Sticky and M5Stack PaperMono / Lite, all ESP32-S3. The plain **X4** and the **X3** are
> ESP32-C3, and writing an S3 image to one of those used to brick it. Install
> [CrossPoint](https://crosspointreader.com/) on those instead: it is excellent,
> and it is what this is built on.
>
> **You do not have to work out which you have.** The browser installer below
> reads the chip off the device before it writes anything, and stops with
> "Nothing was written" if it is a C3. Between the supported S3 devices every image
> carries its board name and both updaters refuse an image built for the other
> board.

Open [**crossplay.ma-r-s.com/#get**](https://crossplay.ma-r-s.com/#get) in
Chrome or Edge on a computer, plug the device in, wake it, and press **Install**.
The page downloads the current release and writes it over USB itself; there is
nothing to install first and no command to type. Safari and Firefox have no Web
Serial, and no phone or tablet does either, so the button says so rather than
failing when pressed.

You do not need to have installed CrossPoint first. Flashing replaces the
firmware, not the SD card: your library, your reading positions and your fonts
are left alone, and installing stock CrossPoint over the top puts the device
back where it was.

[**docs/install.md**](docs/install.md) covers the rest: installing by hand with
esptool, updating a device you already flashed, a **USB-locked X4 Pro** (the
Xteink Unlocker to CrossPoint, then our `firmware.bin` from the SD card), and
Developer Mode, which reflashes over Wi-Fi with no cable. If a flash goes wrong,
[docs/fix-bricked-xteink.md](docs/fix-bricked-xteink.md) is the way back.

Once it is running, [USER_GUIDE.md](USER_GUIDE.md) is the guide to the device
itself: the controls, the reader, the web server and what to do when something
goes wrong. It is upstream's guide with this fork's hardware folded in, so it
covers several boards at once: where it names Left or Right, that is the older
X4, which had a front button row the X4 Pro dropped. Back here is a swipe and
Confirm exists only on the Sticky, which
[docs/buttons.md](docs/buttons.md) explains.

### BOOX Picco (experimental)

The **BOOX Picco** (BOOX Tiles) is an ESP32-S3 with the same 800x480 panel
class, but it keeps its maker's partition table: one app slot at `0xE0000`
beside a `safeboot` recovery partition. CrossPlay writes that one slot and
nothing else, as CrossPoint does, so each release carries `firmware-picco.bin`
for it and no `-full.bin`. Write it with
[CrossPoint's web flasher](https://crosspointreader.com/) (BOOX Picco, then
Custom .bin), which writes only the app slot, or with esptool once the Picco is
in its ROM bootloader (device off, hold Power and Volume Up together while
connecting USB, for about ten seconds):

    esptool.py --chip esp32s3 --baud 921600 write_flash 0xE0000 firmware-picco.bin

Back up the whole flash first, once, and keep the file:
`esptool.py --chip esp32s3 read_flash 0 0x1000000 picco-stock.bin`. From a
source checkout, `pio run -e gh_release_picco -t upload` makes the same write
and refuses to run if any other offset, an erase or a filesystem would be
written. With one slot the Picco cannot update itself: Check for updates and
the SD-card update are not offered on it, Developer Mode's Wi-Fi flash and
`scripts_local/usb-flash.sh` refuse it, the site's Install button reads its
partition table and stops, and every update is that same write.

Nobody working on CrossPlay owns one. An earlier build ran on one contributor's
Picco for two weeks; this one has not been on a Picco at all. Its side keys
page like the X4 Pro's, Back is the same left-edge swipe, Home is an up-swipe
from the bottom edge (it has no Home key, like the Sticky), and
**Settings > Controls > Slide Switch** binds the slide switch to the
frontlight, night mode or the reader's touch controls.
[docs/picco.md](docs/picco.md) has what is and is not known, and
`CROSSPOINT_SIM_ENV=simulator_picco ./scripts_local/sim-shot.sh` runs the
desktop simulator's Picco profile.

Every release is flashed to a real X4 Pro and a real Sticky before it ships.
That is still a small field record, so if you install it, please
[say what happened](https://github.com/ma-r-s/crossplay/issues), either way.

## What it does over the network

Most of the shelf never touches the network. Of the parts that do:

- **Reading positions sync to CrossPoint's own server by default.** That is
  upstream's infrastructure rather than this fork's, inherited so that flashing
  CrossPlay over CrossPoint does not orphan an existing sync. The address is a
  setting and can be pointed at any KOSync server.
- **Connections, Wordle, xkcd, Trivia and Instapaper**
  fetch what you ask them for, when you ask. Connections downloads the
  published puzzle archive in one go when you press the button for it, from a
  GitHub mirror rather than from the New York Times, and CrossPlay ships none
  of the puzzles. Wordle does the same from another mirror, and asks the New
  York Times itself only for the day or two that mirror has not caught up with,
  never for a day after today; Trivia's question pack and xkcd's comics are downloaded once onto
  the card.
- **Hacker News articles are read through a third party, by the project's server.**
  The front page, the comment threads and the article text are all fetched from
  `crossplay.asir.dev` (one front-page file, one file holding every article, one
  file per thread), a mirror the project's server refreshes every 20 minutes from
  the public [Algolia API](https://hn.algolia.com/api) and from
  [r.jina.ai](https://r.jina.ai), which turns a link into readable text. So that
  service learns the address of every link on the front page, whether or not you
  open it, and the project's server sees which front page, thread or article your
  reader asked for. Your reader no longer sends a link to either of them. If the
  mirror cannot answer, the reader asks Algolia and r.jina.ai itself, one article
  at a time, and then r.jina.ai learns what you open (and, with **Settings >
  System > Refresh Apps On Sleep** on, the top stories' links while the reader
  sleeps). It is a choice, not an accident, which is why it is written here.
- **Developer Mode is off** until you turn it on. While it is on the device
  will not deep-sleep, and the panel says so.

## Build it

```bash
git submodule update --init --recursive   # freeink-sdk, and nothing builds without it
pio run -e x4pro                          # the firmware
pio run -e simulator_x4_pro               # a desktop simulator, SDL2 + a FreeRTOS shim
./scripts_local/check.sh                  # host tests and both builds
```

Always name an environment. A bare `pio run` builds `[env:default]`, which is
upstream's ESP32-C3 target: the chip the install warning above says not to
write an S3 image to. [docs/contributing/](docs/contributing/) is the long
version of all of this -- prerequisites, the clone, the hooks, what CI checks
and how a branch lands.

The apps live in `src/apps_local/`, which is what keeps the merge with upstream
close to conflict-free. Read [LOCAL_SCOPE.md](LOCAL_SCOPE.md) for what the fork
owns and what it turns down, [docs/shelf.md](docs/shelf.md) for the shelf
contract, and [docs/building-apps.md](docs/building-apps.md) for how an app is
put together. [docs/README.md](docs/README.md) indexes the rest, including
[docs/workflow/](docs/workflow/), which is how the work itself is run.
`site/` is the static website and the browser build;
[site/README.md](site/README.md) says how to serve it.

## Credit and licence

CrossPlay is MIT, like the project it forks. This repository is a GitHub fork
of
[crosspoint-reader/crosspoint-reader](https://github.com/crosspoint-reader/crosspoint-reader),
shares its commit history, and merges upstream continuously rather than
re-implementing it. It stands on CrossPoint and the
[FreeInk SDK](https://freeink.org/); upstream's own README is kept at
[docs/crosspoint-readme.md](docs/crosspoint-readme.md).

xkcd comics are by Randall Munroe, [CC BY-NC 2.5](https://xkcd.com/license.html),
fetched by the device from [xkcd.com](https://xkcd.com). Connections puzzles are
the New York Times'; CrossPlay ships none of them and fetches the archive, when
you ask it to, from the community mirror at
[Eyefyre/NYT-Connections-Answers](https://github.com/Eyefyre/NYT-Connections-Answers).
Wordle's answers and its list of accepted guesses are the New York Times' too;
CrossPlay ships none of them and fetches them, when you ask, from
[mfilej/wrdl](https://github.com/mfilej/wrdl) and, for the newest days, from
the Times' own daily answer.
Trivia's questions are built from the community
[Jeopardy! clue dataset](https://github.com/jwolle1/jeopardy_clue_dataset).
Underhand's cards are the text of Underhand (Spoopy Squad, Cornell GDIAC, 2017),
used with its authors' permission; none of its art or sound is.
Type is Jersey 25 and Instrument Serif, both SIL OFL. The Calculator's
arithmetic is IBM's [decNumber](https://speleotrove.com/decimal/decnumber.html),
under the ICU License (ICU 1.8.1 and later), vendored at `lib/decNumber` with
its notice; it is there so the calculator answers 0.1 + 0.2 - 0.3 with zero,
which a binary one cannot.

Where a game on the shelf carries the name of a published game, that name is
its owner's trademark and is used to say what the thing is; game mechanics are
not copyrightable. Sea Salt & Paper was designed by Bruno Cathala and Theo
Riviere and is published by Bombyx. Toy Battle was designed by Paolo Mori and
Alessandro Zucchini and is published by Repos Production. CrossPlay implements
the games; it is not affiliated with, endorsed by or sponsored by any of their
owners.

Every third-party notice in one place, including what is knowingly outstanding:
[THIRD-PARTY-NOTICES.md](THIRD-PARTY-NOTICES.md). To report a security problem,
[SECURITY.md](SECURITY.md).
