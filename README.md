<p align="center"><img src="3ds/art/banner-3x.png" alt="Clamshell: a stack of flashcards in an open navy clamshell. Flashcards, Anki-style" width="512"></p>

# Clamshell

An Anki-compatible flashcard client for the New Nintendo 3DS. Clamshell is unofficial: it works with your [Anki](https://apps.ankiweb.net/) collection, but isn't made by the Anki team. It runs Anki's own backend (the Rust code at the heart of desktop Anki, compiled for the 3DS), so your collection is scheduled, rendered and synced by Anki itself; Clamshell adds an interface made for the console and a card renderer that shows cards' HTML, CSS, images, MathJax and template JavaScript.

**Status: 1.0.0.** It works day to day on a New 3DS. Keep backups of your collection as you would with any new client. It needs a New 3DS or New 2DS XL.

<p align="center"><img src="docs/screenshots/overview.png" alt="Deck list, a card with a stacked fraction, a card with an image, and night mode" width="100%"></p>
<p align="center"><img src="docs/screenshots/features.png" alt="The More menu, the stylus scratchpad, the magnifier and button settings" width="100%"></p>

## What it does

- **Anki's own scheduling.** The study queue, FSRS, learning steps, fuzz, the load balancer, sibling burying, daily limits, undo, bury, suspend and flags are all desktop Anki's own code (currently Anki 26.09.4), so a card answered on the 3DS gets exactly the interval desktop would have given it.
- **Two-way sync** with AnkiWeb or your own Anki sync server, using Anki's own protocol. Reviews, card changes, deck limits and studied-today counts all sync, automatically when Clamshell opens and after you finish studying if you like. Images for the cards you're about to study download automatically.
- **Cards look like they do on a phone.** HTML and CSS layout (via litehtml), tables, PNG/JPEG/GIF/WebP/SVG images, Image Occlusion, stacked fractions and common MathJax, night mode, and adjustable text size. Cards are presented the way AnkiDroid and AnkiMobile present them, so templates use their small-screen layouts.
- **Card templates' JavaScript runs** (via QuickJS), so things like Malleus's one-by-one clozes and collapsible resource sections work, driven from the buttons. Emoji (such as the flags on Malleus's country labels) are drawn with bundled Twemoji images.
- **Custom study and filtered decks**, as on desktop: study ahead, cram, review forgotten cards, raise today's limits, preview new cards, and rebuild or empty filtered decks one at a time or all at once.
- **Quick on the console.** While you read a card, its answer and the next card are prepared in the background (images decoded, scripts run, layout done), and an answer is saved in the background while the next card is already on screen. Images that are slow to load are kept as screen-sized copies the first time they're shown, so they load quickly afterwards; **Optimise images** in the deck menu does the same for every image on today's cards (or a whole deck) in one go, with a progress bar, so a morning's optimising keeps the day's reviews quick. Your original images and collection are never changed. If you get ahead of it, the app says "Preparing…" rather than freezing.
- **Made for the console.** Answer with the face buttons, scroll with the circle pad, and set what L, R, ZL, ZR and ◀ ▶ do, either for every note type or per note type. **Hold ZR for a ring of eight actions** (suspend, mark, bury, flag, undo, scratchpad and so on, all customisable): push the circle pad or C-stick towards one and let go. It can be used one-handed: with the right hand, ZR and the C-stick reach the ring while A B X Y rate; the **Left hand** layout rates with the D-pad and puts the ring on ZL. The touch screen has bury, suspend, flags and mark, a magnifier that redraws part of the card at 2× or 3× so small text and figures are readable, and can become a scratchpad for working things out with the stylus. Closing the lid pauses the answer timer. The deck list shows when you last synced and whether reviews are waiting to go.
- **Feels like a 3DS app.** Raised buttons that sink when pressed, screens that slide and fade into each other, a highlight that glides between rows, confetti for a finished deck, and soft clicks and chimes (a different one for each rating). Cards themselves are never animated, so studying is as quick as without them. Settings → Animations and Settings → Sounds turn each off. Sounds need the 3DS's sound firmware on the SD card (`sdmc:/3ds/dspfirm.cdc`, made by running the DSP1 app once), as most homebrew with sound does.
- **Seasonal themes.** Settings → Theme adds a touch of the season to the menus: petals in spring, fireflies in summer, falling leaves in autumn and snow in winter, plus Christmas (fairy lights and snow), New Year (fireworks) and Halloween (bats) around their days. *Seasonal* follows the date and your hemisphere (Settings → Hemisphere), or pick one theme to keep all year. They drift behind the menus' text and never over cards; studying only gets the theme's colour and a faint corner icon. *Off* keeps the plain look.
- **Safe with your data.** It never replaces the server's copy of your collection. If the two sides can't be merged, it will only offer to download the server's copy, and it tells you how many unsynced reviews that would discard.

## Syncing and AnkiWeb

Clamshell syncs with **AnkiWeb**, using Anki's own sync code (the same code desktop Anki uses). Sign in with your usual AnkiWeb email and password and your 3DS syncs alongside your other devices, with nothing to set up.

If you'd rather keep your collection on your own machine, Clamshell also syncs with a **self-hosted sync server**. That server is part of Anki itself ([manual](https://docs.ankiweb.net/sync-server.html)), and desktop Anki, AnkiDroid and AnkiMobile can all use it in place of AnkiWeb. Ways to run one:

- **On your computer while you study**: `tools/run-sync-server.sh` in this repository starts Anki's server on a Mac and prints the address to use (on other systems, `python -m anki.syncserver` does the same; see the manual).
- **Always on**: on a home server, NAS or Raspberry Pi, with `python -m anki.syncserver` from the `anki` Python package, a container, or on NixOS `services.anki-sync-server`. To sync away from home it needs to be reachable over HTTPS with a real certificate.

Then point desktop Anki at it (Preferences → Syncing → Self-hosted sync server; the first time, choose **Upload to server**) and choose **Use my own sync server** on the 3DS.

## Getting started

You need a New 3DS or New 2DS XL with the Homebrew Launcher (any custom firmware set-up, e.g. from [3ds.hacks.guide](https://3ds.hacks.guide/)). The original 3DS and 2DS have not been formally tested and probably don't have the memory or speed for Anki's backend. I don't have any intention on developing support for them.

1. **Install the app.** The quickest way is to scan this QR code with FBI (Remote Install → Scan QR Code). It always fetches the CIA from the latest release, and puts Clamshell on the HOME Menu.

   <p align="center"><img src="docs/qr-cia.png" alt="QR code for the latest clamshell.cia" width="160"></p>

   Or download it from the [latest release](https://github.com/Sabicool/clamshell/releases/latest): install `clamshell.cia` with FBI, or copy `clamshell.3dsx` to `sdmc:/3ds/` to open it from the Homebrew Launcher. FBI's QR install only takes CIAs, so the 3dsx has no QR code.
2. **Sync desktop Anki** so AnkiWeb has your latest reviews.
3. **On the 3DS**, open Clamshell from the Homebrew Launcher, choose **Sign in to AnkiWeb**, and enter your AnkiWeb email and password. It downloads your collection; a large one takes a few minutes over the 3DS's Wi-Fi. (Using your own sync server instead? Choose **Use my own sync server** and enter its address too; see [Syncing and AnkiWeb](#syncing-and-ankiweb).)
4. **Check the clock.** The 3DS has no time zone setting, so the app uses the one desktop Anki recorded (Settings → Time zone, marked *auto*). If the time on the deck list is wrong, fix the 3DS's date and time in System Settings; servers refuse to sync when clocks are more than five minutes apart.

**Updates:** once a day, when it opens, Clamshell looks on GitHub for a newer release and offers to install it, showing what changed. The CIA installs itself and restarts; the 3dsx replaces itself and asks you to open it again. Your collection and settings aren't touched. Settings → Check for updates turns this off, and About → Check for updates looks straight away.

Clamshell syncs when it opens and after you finish studying (Settings → Sync automatically changes this), or press **X** on the deck list any time. If it can't reach the server, for example with no Wi-Fi, it says so on the deck list and you can carry on studying. Anything that goes wrong is written to `sdmc:/3ds/clamshell/log.txt`. For reporting problems, the same folder also has `timing.txt` (how long each step of studying took, including slow images and SD card operations), `net-log.txt` (each sync request's timings) and, if the app ever has to stop, `crash.txt` with the reason.

To just try it without a server, close desktop Anki and copy your `collection.anki2` (and any images, from `collection.media`) into `sdmc:/3ds/clamshell/`. The app opens it directly, but reviews made that way can't be synced back. If you copy more than a few thousand images, run `python3 tools/shard_media.py <card>/3ds/clamshell/collection.media` afterwards with the card still in the computer (see below).

## Controls

| Where                          | Buttons                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                                            |
|--------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| Deck list                      | ↑↓ choose · ◀▶ collapse/expand · L/R page · **A** study · **X** sync · **Y** deck menu · **SELECT** settings · **START** quit (asks first)                                                                                                                                                                                                                                                                                                                                                                                                                                      |
| Deck menu (**Y**)              | Custom study: study ahead, cram, forgotten cards, more new cards or reviews today, preview new cards (◀▶ sets how many). For filtered decks: rebuild and empty, one or all. **Optimise images** for today's cards or the whole deck, and download missing images. Also on the *Congratulations* screen when a deck is finished.                                                                                                                                                                                                                                    |
| Question                       | **A** show answer · ↑↓, circle pad or C-stick scroll · **SELECT** undo · **START** back to decks                                                                                                                                                                                                                                                                                                                                                                                                                                                                   |
| Answer                         | **B** Again · **Y** Hard · **A** Good · **X** Easy, or tap the buttons                                                                                                                                                                                                                                                                                                                                                                                                                                                                                             |
| One-handed                     | Settings → Buttons → **Layout**. *Standard* suits both hands, or the right hand alone (ZR and the C-stick for the ring). *Left hand*: ▶ Good · ▼ Again · ▲ Easy · ◀ Hard (the first press shows the answer), hold **ZL** for the ring and steer with the circle pad, **L** shows the extra sections. A B X Y rate in every layout, and each button can still be changed after choosing one.                                                                                                                                                                        |
| The ring                       | Hold **ZR** (or the button chosen in Settings → Buttons) for a moment: eight actions appear around the bottom screen. Push the circle pad or C-stick towards one and let go of ZR to do it; let go with the stick centred to cancel. A quick tap of ZR still does ZR's own job. The eight slots are set in Settings → Buttons like the other buttons, per note type too.                                                                                                                                                                                           |
| Shoulder buttons and the D-pad | By default: L/R page up/down, ZL sends N to the card (Malleus: next cloze on the front; on the back, the next resource, closing it after the last), ZR shows the sections templates hide behind buttons, ◀ ▶ send ← → (Malleus: hide/reveal one-by-one clozes). Change them in Settings → Buttons, or per note type from **More → Buttons**. ▲ ▼ scroll by default. A button can rate (Again, Hard, Good, Easy), do an app action (scroll, page, extra sections, undo, menu, scratchpad, bury, suspend, mark, a flag colour) or send any keyboard key to the card. |
| Touch screen                   | **Zoom** opens the magnifier. **More**: bury card/note, suspend card/note, flag colours, mark note, scratchpad, zoom, buttons. **SELECT** undoes card actions like answers.                                                                                                                                                                                                                                                                                                                                                                                        |
| Magnifier                      | The bottom screen shows the boxed part of the card at 2× or 3× (tap to switch). Drag with the stylus, or use the circle pad or D-pad to move around; **B** closes it.                                                                                                                                                                                                                                                                                                                                                                                              |
| Scratchpad                     | Draw with the stylus; **Clear** wipes it, and it clears itself for each new card. The face buttons still answer, with the intervals shown along the bottom.                                                                                                                                                                                                                                                                                                                                                                                                        |

## Known limitations

- **No Chinese, Japanese or Korean text yet.** The bundled DejaVu fonts don't include those characters, so they show as placeholder boxes.
- **No audio, no typing in the answer, no card editing**, and animated GIF/WebP images show their first frame.
- **Buttons inside cards can't be tapped**, because cards are on the top screen, which isn't a touch screen. The keys and *Show extra sections* (which appears only on cards that have such sections) cover the common cases (Malleus, AnKing).
- **Images live in 256 subfolders** of `collection.media` (`3f/name.webp`), not in one flat folder as on desktop. The 3DS can't find files past roughly the 7,400th in a single folder of Anki's media, and every lookup reads the folder from the start. Images Clamshell downloads go into subfolders. Images copied onto the card by hand, or by a version before 0.6.1, can be moved with `tools/shard_media.py` on a computer; otherwise *Download missing images* (deck menu) fetches the ones the 3DS can't reach again.
- **The first showing of a large image is slow**: decoding it takes the 3DS up to a second or two. Each image is cached at screen size after that, and **Optimise images** (deck menu) caches a day's images ahead of time. JPEGs and PNGs are shrunk to screen size as they're read, so scanned pages of any size show; images over 60 million pixels, and progressive JPEGs over 8 million, are skipped.
- **Rendering differs from a browser in places**: bordered boxes aren't rounded, semi-bold text may look lighter, and some flexbox layouts aren't supported. `tools/renderdiff.py` puts a card as headless Chrome draws it beside Clamshell's rendering, to find these.
- **MathJax is approximated**: symbols, Greek, sub- and superscripts, stacked fractions, roots and `\ce{}` work; more complex layouts show as plain text.
- The 3DS's maths library can, in rare edge cases, round an interval one day differently from desktop, as AnkiDroid's can.

## How it's tested

On the 3DS, the collection, scheduling and sync are Anki's own code. Clamshell also contains a C++ port of them (`core/`), which the desktop simulator and the tests below run, compared with the official `anki` Python package, which runs the same Rust engine as desktop Anki. Each check uses copies of collections, never the original.

- `tools/difftest.py`: next states for every active card in a collection must match Anki's, field for field, with fuzz on. On a 17,000-card FSRS collection all 9,335 active cards matched. It also studies whole decks, letting each side pick its own cards, and requires the same cards in the same order and identical card and review-log rows afterwards (tested on a 65-card Malleus session, a deck with learning steps and a filtered deck).
- `tools/synctest.py`: starts Anki's sync server, uploads from "desktop", downloads on the 3DS code, studies and edits on both sides, syncs both, and requires cards, notes, review logs and decks to end up identical. It runs with both the desktop network code and the 3DS's own (mbedTLS) network code.
- `tools/opstest.py`: bury, suspend, flags and mark, including edge cases, must give the same rows as Anki.
- `tools/uitest.py`: walks through every screen in a desktop simulator running the real app code.
- `tools/renderdiff.py`: renders cards with desktop Anki's own template code in headless Chrome (as AnkiMobile/AnkiDroid would show them) and with Clamshell, side by side.
- `tools/emutest.py`: runs the real 3DS build in the [Azahar](https://azahar-emu.org/) emulator against a local sync server: sign in, download, study, use the menu and scratchpad, sync, and check the reviews reached desktop. `tools/screenshots.py` takes this page's screenshots the same way, from a small demo collection.

## Building

Every push to GitHub is built and tested by a GitHub Action, and pushing a version tag (`v0.4.0`, matching `core/version.h`) publishes a release with `clamshell.cia` and `clamshell.3dsx` (the build on Anki's backend) attached. The in-app updater downloads these.

Desktop tools and tests (macOS or Linux, with a C++17 compiler and libcurl):

```bash
make -f Makefile.host
```

```bash
python3 -m venv tools/.venv && tools/.venv/bin/pip install anki==26.08 pillow
```

```bash
ANKI_COLLECTION=path/to/collection.anki2 tools/.venv/bin/python tools/difftest.py
```

`synctest.py`, `uitest.py` and `emutest.py` take the same `ANKI_COLLECTION` (or a path argument); `opstest.py` builds its own collection.

## The 3DS app and Anki's backend

The 3DS app runs Anki's real backend, compiled for the console: the collection, scheduling, card templates and sync are upstream Anki code, and Clamshell's renderer, scripts, controls, magnifier, ring and scratchpad sit on top. This builds on [Alex Molina's Anki 3DS](https://github.com/AlexMolina08/anki-3ds), which first got Anki's backend running on the console.

- The backend lives in [Sabicool/clamshell-anki](https://github.com/Sabicool/clamshell-anki), checked out here as the `anki` submodule: Anki's own source (currently 26.09.3) with Alex's 3DS port and a `3ds/clamshell-bridge` crate on top. Its history is Anki's, so following Anki's releases is an ordinary merge from `ankitects/anki`. It also changes the 3DS storage layer for speed (one SD write per saved answer, 32 KB block reads, a write-ahead log kept between sessions) and retries syncs on a lossy Wi-Fi link.
- To build it (Linux or macOS, with devkitPro's 3ds-dev, Python 3.11+, CMake, protoc and rustup):

```bash
git submodule update --init --depth 1 anki
```

```bash
bash anki/3ds/setup.sh
```

```bash
bash anki/3ds/clamshell-bridge/build-3ds.sh
```

```bash
make -C 3ds anki
```

  `setup.sh` installs Rust nightly and `cargo-3ds` and builds mbedTLS and curl; `build-3ds.sh` compiles Anki's backend into `anki/out/3ds/clamshell-bridge/libclamshell_bridge.a` (a first build takes a while); `make` links `3ds/clamshell-anki.3dsx` (released as `clamshell.3dsx`; it uses `sdmc:/3ds/clamshell/`). `BRIDGE=path/to/libclamshell_bridge.a` points it at a bridge built elsewhere, and `make -C 3ds anki-selftest` builds the scripted variant the emulator tests use. CI builds it on every push. Plain `make -C 3ds` builds the app on Clamshell's C++ port instead, which runs on any 3DS but isn't released.
- `app/engine.h` is the seam: `engine_anki.cpp` talks to Anki's backend, `engine_cpp.cpp` to the C++ port (desktop simulator and tests), and the rest of the app is the same for both.
- The backend build is used day to day on a New 3DS with a 17,000-card collection: once a session is warm, an answer saves in about 70 ms and the next card is already on screen. It's about 22 MB, against 10 MB, and needs a New 3DS. In the Azahar emulator it signs in, downloads, studies, undoes, buries, flags, marks and syncs, with reviews arriving on desktop.

## How it works

- `core/` is portable C++17 that builds for both the 3DS and desktop. Its port of Anki (used by the desktop simulator and tests): the collection (SQLite, schema 18), the scheduler (`states.cpp`, `fsrs.cpp`, `rng.cpp`, ported from Anki's `rslib`, the `fsrs` crate and the parts of Rust's `rand` Anki uses, so random choices are bit-identical), the queue builder (`queue.cpp`), sync protocol v11 (`sync.cpp`), templates and media.
- `core/render/` lays out card HTML with [litehtml](https://github.com/litehtml/litehtml) and draws it in software: stb_truetype with Roboto for card text (as on AnkiDroid) and DejaVu for the interface and any characters Roboto lacks, stb_image, libwebp and nanosvg, plus a small MathJax-to-HTML converter.
- `core/js/` runs template JavaScript with [QuickJS-ng](https://github.com/quickjs-ng/quickjs) against a DOM built with gumbo, then hands the resulting HTML to the renderer.
- `app/` is the interface, drawn into two canvases. `3ds/source/` puts them on the screens and provides the SD card, networking (mbedTLS with a bundled CA list, since the console's own TLS is too old) and input. `host/` runs the same app on a desktop for testing.

## Licence

AGPL-3.0-or-later (see [LICENSE](LICENSE)), because it ports code from Anki, which is AGPL-3.0-or-later. Bundled third-party code keeps its own licence: SQLite (public domain), zstd (BSD), mbedTLS (Apache-2.0), litehtml and gumbo (BSD/Apache-2.0), QuickJS-ng (MIT), libwebp (BSD), libjpeg (IJG licence; this software is based in part on the work of the Independent JPEG Group), libspng (BSD-2-Clause), zlib (zlib), curl (curl licence, inside Anki's backend), nlohmann/json (MIT), stb (public domain/MIT), nanosvg (zlib), Roboto (Apache-2.0), DejaVu fonts (Bitstream Vera licence), Twemoji emoji images (CC-BY 4.0, by Twitter and contributors, fetched by `tools/fetch_emoji.py`) and the Mozilla CA bundle (MPL-2.0).

This project isn't made or endorsed by Ankitects or the Anki team.
