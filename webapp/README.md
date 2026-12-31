# Tamacube web app

A plain web page for the board, from Chrome or Edge on a computer (Web Serial). Five tabs: **Home**, **Load DLC**, **Screenshots**, **Mods** and
**Simulate multiplayer** (beta). They share one connection to the board.

## Running it

```
python webapp/serve.py
```

then open http://127.0.0.1:8210 in Chrome or Edge. `serve.py` is `python -m http.server` with `Cache-Control: no-store`, so the browser always
runs the newest scripts (with the plain server Chrome kept old copies of the page's modules, even after Ctrl+F5). Web Serial needs `https://` or
`localhost` / `127.0.0.1`.

To try the page without a board: http://127.0.0.1:8210/?fake (a pretend board in memory, `js/fake-board.js`); `?fake=tamago`, `?fake=idl`,
`?fake=p1_japan` ... make that game the one "playing"; `?fake&device=lcd154` is a 1.54; `?fake&shots=40` has that many screenshots; with `?fake&app=pix` or `?fake&app=smart`
that app is the one running; `?fake&nomods` is a firmware from before the mods.

## Home

1. **Install Tamacube**: writes the release for the device to it: `firmware/` for the 2.16 and `firmware/lcd154/` for the 1.54 (bootloader,
   partition table, the Tamagotchi, Meets / On, Pix and Smart apps). The chips of
   the two are the same, so the page looks for the small chips around it, which sit on different pins (`js/find-device.js`), and asks "Which
   device do you have?" only when that does not tell. For the update notice the firmware says which one it is (`js/devices.js`). No microSD card is needed for this. Before writing:
   * a board that already reports this release's version (or a newer one) is left alone unless the owner says otherwise;
   * the running game is saved first when the board can confirm that (`S`; not on a Meets / On, where `S` is a test);
   * each part's checksum is read from the chip and only the parts that differ are written (all the same: nothing is written).
   Settings and saves in the chip are never erased.
2. **Add your games**: every game file on the card (each `.bin` in the top folder, `/roms` and the folders of `/roms`) in family order
   (Classic, Tama-Go, Friends, Plus Color, iD L, P's, 4U, Meets / On, Smart, Pix), one line each, with Rename (a game's saves
   move with it) and Delete (its saves and picture go too). A file the board does not know as a game is listed last as "Not recognised".
   The Smart and Pix games are found by the names those apps load (`/smart.bin`, `/pix_party.bin`, `/pix_v3.bin`); they cannot be renamed.
   An uploaded Smart dump is known by its size and header and goes to `/smart.bin`, whatever its name was; a Pix dump, known by a checksum of its program, to `/pix_party.bin` or `/pix_v3.bin`.
   An uploaded ROM goes to `/roms` and, once the board has said what it is, into its family's folder there (`/roms/iD L`, `/roms/Meets` ...:
   the folders the board makes on a new card; a card without them keeps the game in `/roms`). The board leaves out
   a game whose path is longer than 127 bytes (63 before version 0.9.12), so the page does not upload it and says so (`js/rom-names.js`;
   tests: `node --test tools/dev/webapp/rom-names.test.mjs`). Games already on the card stay where they are:
   the board lists a game by what it is, wherever its file lies. The page shows games only: other files are reached with the board's "Load files via USB".
   Downloads, TamaSma Cards, Tama-Go figures and Deco Pierces are not uploaded here: the page knows them by their contents (`js/dlc-files.js`)
   and links to Load DLC.
3. **Border manager**: **Make a border** turns any picture into a border (drag to move, slider or wheel to resize, the game's square and the
   panel's corners drawn over it) and puts it on the card as `/borders/<name>.bdr`; **Manage borders** lists the borders on the card with Rename
   and Delete; **Browse borders** shows the borders that come with the web app (`webapp/borders/`: one `.bdr` each, named in `list.json` with an
   optional `"by"` and `"link"` for who made it: said once in the window when all have the same maker, else under each picture) and puts the ticked ones on the card. The ones the card already has
   (by name) say "Already on your device" over their picture and cannot be added again, and the device lists at most 40: **Select all** ticks no more than still fit.

## Screenshots

The pictures in the card's `/screenshots`, by game and the newest first (`js/screenshots.js`): save them (one as it is, several as one ZIP file:
`js/zip.js`), delete them, see them large.

* With pictures of more than one Tamagotchi on the card, the page asks which one to see, or all, and copies only those. What is copied stays until
  the device is disconnected, so going back to one shows it at once. The bar counts the bytes that have arrived, of all there are to copy. What someone looks at large
  comes first, then what is to be saved, then what is in sight; "Save all" may be pressed at once and waits for the rest.
* About 5 MB a minute: 50 pictures of today's kind (PNG, 10 to 30 KB) take seconds, one BMP from before 30 November (442 KB) takes two or three.
* A screenshot taken while the page is open appears by itself (the device prints `[shake] screenshot saved ...`).
* Delete asks first ("Sure?") and deletes only what it asked about: when another picture comes into view, the question is taken back. The device uses
  the number of a deleted picture again, so the card is read before a delete, and a file that is another one by now stays.
* The whole page works whatever is played, the Pix and the Smart too, with firmware from after 0.9.11. The Pix's and the Smart's apps before that do
  not know its commands: the page then says to go to another game.

## Mods

Optional extras of the device (`js/mods.js`): **Tap to pet**, **Ezgotchi** and **Replay**, each with its description, a picture and one toggle, on: installed, off:
removed. They are part of the firmware, so a toggle only tells the device to switch the mod on or off, and that is done at once. They are used on the device,
not from the page. The device keeps the switches (its own menu has them under *Settings*, *Mods*), so the page asks which are on when the tab is opened or
another game was started. A firmware without mods says nothing to the question: the page then says to
update. What they do and how: `docs/MODS.md`.

All mods stand in one grid, the firmware's own two first, then the verified ones and those the player added (`js/card-mods.js`): a picture, the name, a switch
and one line. Pressing the picture opens the mod's window: more about it, its maker, its games, *Remove*. *Show* can leave only the mods for the running game.

The pictures are from the games themselves: `pics/mod-petting-still.png` (`mod-petting.gif` in its window), `pics/mod-ezgotchi.png`, `pics/mod-replay-still.png` (`mod-replay.gif` in its window), and `mods/*.png` for the
verified mods. They are 512 x 512, every dot of the game's drawn 4 x 4, so the browser can shrink them evenly to any width. A mod without one says "No picture".

**Make a mod** (`#make-mod`, no tab, linked from the Mods tab): `js/make-mod.js` is the page, `js/mod-maker.js` makes the file, the same bytes as `tools/mod_tool.py make`.
It needs no device, so it also works in a browser that cannot reach one.

## Load DLC

Puts downloads on the card where each game's download menu looks (`js/dlc.js`; the sorting is `tools/dlc_card.py`'s, done in the browser).
Connect, say which Tamagotchi they are for (the one being played is picked to start with, but any can be) and choose a folder or files.
The page then shows how many of each kind it found and what it leaves out, and **Put on the device** writes them:

* P's downloads and VDP pierces (`.jpg`) to `/dlc`, iD L downloads to `/dlc_idl`, iD downloads to `/dlc_id`, 4U and 4U+ downloads (`.bin`, or the `.jpg` they came in)
  to `/dlc_4u`: each into the folder of its kind there (Meals, Snacks, Items ...), its name added to the `names.txt` at the top
  of the game's folder;
* Tama-Go figures (`.bin`) to `/figures`, as they are.

A file already on the card with the same size is not sent again.

## Simulate multiplayer (beta)

In beta: not finished.

Links the board with a Tamagotchi emulated in the browser (`js/multiplayer.js`, taken from `web/js/app.js`): Plus Color, iD L, iD L E, P's,
Tama-Go and Friends. Connect from this tab: if the board plays another game the page says so and lets go; if it plays one of these, the game file
is copied into the browser inside the same progress bar (kept in IndexedDB, so the next time is quick), and only then are the link controls shown.
Connected from Home, the copy is made when this tab is opened. When the board restarts (a game switch), the page notices its boot line and reads
the board again.

How a link goes (`js/partner-link.js`; for the Tama-Go and Friends `js/tamago-link.js`):

* **Start link** can be pressed before or after going to the link screen on the board. The page puts the board in USB link mode and waits, for as long
  as it takes, until the game is on that screen and calls. After a link that failed it waits for the next try by itself.
* The other Tamagotchis stand still on their own link screens until the board's first infrared byte arrives. For the P's there are always three of
  them: the board decides how many it invites, and only those show.
* The other one is the Tamagotchi saved in the game file, made ready for a link: well, awake (its clock says noon) and not on its birthday. When the
  file has none it is a small save that comes with the page (`js/starter-saves.js`). Each of the P's friends has an ID of its own, because the
  host finds them by it.
* The Tama-Go's and the Friends' other one is made from the save next to the game (`.sav`), which the board writes at that moment (`S`), whatever is on
  its screen. So the other one goes back to its room first and then on to its link screen. The game's own rules hold for it: one that is asleep or ill does
  not link, and the Friends links five times at most between one night's sleep and the next. The page says which it is.
* A link is done when all of its bytes have gone by (`WHOLE_LINK` in `js/partner.js`: the number is the same every time), and has failed when nothing came for three
  seconds of the game's time.
* How long it takes depends on how quickly the two answer each other: each side may only run a few milliseconds ahead of the other. So the page
  passes everything on at once and does not wait for a timer (`js/link-clock.js` is a clock that is not slowed down in a background tab).

## Borders on the card

The firmware has no borders of its own: every border is a file in `/borders` on the card, and Settings > Border on the board lists them (a list
like Game selection, with a picture of the selected one). A border file is `TBDR`, then width 480 and frame 48 (16-bit little-endian), then the
48 px frame's four strips in RGB565 little-endian: top 480x48, bottom 480x48, left 48x384, right 48x384 (165,896 bytes). `firmware/tama/src/app/
bezel.cpp` reads them. The borders the firmware used to draw itself are in the repository's `borders/` folder, one `.bdr` each: copy the ones
you want into `/borders` on the card (the web app's file browser, or `tools/sdput.py`). A game whose setting was one of the old built-in borders
picks up the card file of the same name.

## Progress and messages

Each section has its own bar ("Reading your games", "Reading your borders", "Connecting to your device", "Uploading", "Removing" ... and a
percentage) and its own message line; nothing shows anywhere else. The bar only moves forward and glides; when the work is done it reaches 100 %
and then what was loaded is shown; when it fails it stops at once and the message says why. While the browser's port window is open the page
shows nothing of its own: the bar starts once a port is picked.

The board answers the page's commands (`v`, `J`, `l`, `f`, `F`, `E`, `m`) also while one of its menus is open (`consoleServeFromMenu` in
`firmware/tama/src/app/console.cpp`).

## Where "latest version" comes from

`config.json` names the GitHub folder: `https://raw.githubusercontent.com/<repo>/<branch>/<path>/manifest.json`, here `maragotchi/tamacube`,
`main`, `webapp/firmware`. That works only while the repository is **public**: a page cannot read a private repository's files. Until then (or
offline) the page uses the copy next to it, `webapp/firmware/manifest.json`.

To publish a release: build (`tools/build.py`), run `python tools/webapp_release.py` (it fills `webapp/firmware/` with the images and a manifest
with their checksums) and push. The page compares the version in the manifest with the one the board reports (`TAMA_EMU32_VERSION` in
`firmware/tama/src/app/version.h`), so **raise that number for every published build**. Tamacube's own numbers start at 0.9.0 and 1.0.0 is the first release: the third number goes up
with every published build, the second with new features or toys, the first when an update needs a fresh install. Builds from before 0.9.0 all
said 1.2.0 (Tama-emu32's last number); the page tells them by their build time and treats them as older (`fromBeforeOwnNumbers` in `js/board.js`).

## What is in it

* `index.html`, `style.css`: the page. `serve.py`: the local server.
* `js/files.js`: the connection, the progress bars, the update line and the games / file browser.
* `js/install.js`: Install. `js/flasher.js` + `vendor/esptool-js.js`: writing the chip.
* `js/borders.js`: Border manager (make, list, rename, delete, browse).
* `js/dlc.js`: Load DLC. `js/screenshots.js` with `zip.js`: Screenshots. `js/mods.js`: Mods.
* `js/multiplayer.js` with `partner.js`, `partner-link.js`, `tamago-link.js`, `link-frames.js`, `link-clock.js`, `wasm-modules.js`,
  `starter-saves.js`, `ps-characters.js`, `idl-characters.js`, `wasm/partner.wasm`, `wasm/tamago.wasm`: Simulate multiplayer.
* `js/board.js`, `js/serial-link.js`, `js/usb-port.js`, `js/checksums.js`, `js/updates.js`: the board's serial protocol and the update source.
* `js/tabs.js`: the five tabs. `js/fake-board.js`: the pretend board for `?fake`.
* `img/*-characters.png` (not in the repository: cut from the game files, see below) for the character pickers. Make them from your own dumps with
  `node tools/make_art.mjs` (P's, iD L, Plus Color) and `python tools/make_tamago_art.py` (Tama-Go), then copy `web/img/*.png` here. Without
  them the pickers show names only.
