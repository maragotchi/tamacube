# Mods

Optional extras on top of a game. All of them are **off until the player switches one on**: on the board under *Settings > Mods*, or with the toggles of the
web page's **Mods** tab. There, on is called *installed* and off *removed*. The mods are part of the firmware, so installing one is only its switch, and done
at once. A mod is used on the device; the page gives no points and starts no petting.

A mod has one switch for the whole board, not one per game. It is kept in the settings all the apps share (NVS namespace `tama`: `modpet`, `modezg`, `modreplay`), so it
stays on when another game or another app is started.

| Mod | What it does | Where |
|---|---|---|
| **Tap to pet** | A tap on the screen, and the Tamagotchi comes up to the glass to be stroked | Plus Color, Hexagontchi, Tama-Go, Friends, Meets / On / Some |
| **Ezgotchi** | 9,999 Gotchi Points at a time, as the EZ Gotchi download paid them | every game that has Gotchi Points, in all four apps |
| **Replay** | A circle drawn backwards on the screen saves the last 10 seconds as a GIF | every game, all four apps |

## How it is put together

* `firmware/libraries/TamaBoard/src/board_mods.h`: the list of mods with their names and descriptions, the switches, Ezgotchi's menu row, and the `*` command
  of the web page. Every app uses it.
* `src/app/mods.cpp` in each app tells it about the running game: does it have points, how many, write them, can it be petted.
* The menus: *Settings > Mods* with a box to tick for each, and two lines under the rows that say what the selected one does. *Tap to pet* is only there in the
  Tamagotchi and the Meets app, and only on a board with a touch chip. While Ezgotchi is on, the running game has one row more, **Ezgotchi +9,999**, with
  the points it has now beside it. It stands with the game's own rows, or on the menu itself where the game has no others.
* The web page: `webapp/js/mods.js`, a toggle for each mod. It works whichever app runs. A change made there shows in an open menu at once.

**Another mod** needs: a line in `BoardMod`, `MOD_NAMES`, `MOD_LINES` and `KEYS` (board_mods), its row in `menus.cpp` and `board_app_menu.h`, its place in the
`[mods]` line (`report()`, and `mods()` in `webapp/js/board.js`), on the page an `<article class="mod">` and a line in `TOGGLES`, and its games in `filter()` of `card-mods.js`. The game's code asks
`boardModOn(MOD_...)`, which costs nothing.

## Over the serial port

`*` in all four apps, also while a menu is open. Only digits follow it: a firmware from before the mods ignores them.

| | |
|---|---|
| `*` | how things stand |
| `*10` `*11` | Tap to pet off, on |
| `*20` `*21` | Ezgotchi off, on |
| `*30` `*31` | Replay off, on |
| `*32` | saves a replay now, as if a circle had been drawn |
| `*33` | how much is recorded, and what it costs |

The answer is one line: `[mods] pet=0 ezgotchi=1 replay=0 canpet=1 points=2410 most=99999`. The page reads the first three. The rest is for trying things out: can the
running game be petted, its points now and the most it holds. `points` is `none` for a game without points (the P1, the P2, the Angelgotchi ...) and `later`
while the game has not started far enough to tell.

## Replay

`TamaBoard/board_replay.cpp` records, for all four apps; `replay_core.h` keeps the pictures and makes the GIF, `replay_circle.h` knows the circle. The last
two need nothing of the board and are what the PC tests run. Each app says how its game looks and hands in the picture and the finger: the Tamagotchi and
the Meets / On app in `replay.cpp`, the Smart in `motion.cpp` and `screen.cpp`, the Pix in `shake.cpp` and `screen.cpp`.

* **What is kept.** At most twenty pictures a second while the screen is lit, and of each only what changed: in up to 640 KB of PSRAM in the Tamagotchi and
  the Meets / On app, 256 KB in the Smart and the Pix, less in a game that leaves less. That is over 20 seconds of most games. A game that scrolls all
  the time fills it sooner: then ten or seven pictures a second are kept, and the GIF can be shorter than 10 seconds. A dark screen and an open menu are not
  in it.
* **Where the work is done.** A colour game's picture is looked at on the core that does not run the game, where it is on its way to the panel anyway, and the
  GIF is made there by a task that everything else goes before. It goes to the card 2 KB at a time, as the screenshots do.
* **The circle** is a whole one, anti-clockwise, at least 80 of the panel's pixels across, drawn within four seconds, anywhere on the screen. The film ends
  where the finger came down. The frame flashes when the circle is seen, and again when the file is on the card (not with *Stretch to fit*: there is no frame).
* **The file** is `/screenshots/<game>_NNNN.gif`, 384 x 384, 50 to 150 KB for most games. An LCD game's shows the dots in the chosen LCD style, but without
  the fading of *Soft LCD*; the Uratama's has its face behind them.
* **Games that use the screen.** While something is being drawn, *Tap to pet* and the 4U's touch wait. The classics with a knock sensor feel the circle as a
  knock. The Pix has its three buttons all over the screen: it sees the one the circle begins on, and no more of that finger once it goes round. The Smart
  sees the first stroke of the circle.
* **The memory.** A menu that needs it gets it: recording starts again when the menu is closed.

## Ezgotchi: where the points are

Nothing is changed in a ROM and no code of the game is run: the number is written into the game's memory, where the game itself adds to it, and the game saves
it with everything else the next time it saves. It is never more than the game's own limit.

| Game | Where its record is in RAM | The points in it | The most |
|---|---|---|---|
| Plus Color / Hexagontchi (Japanese and English) | `84124` / `84128` | +14h | 99,999 |
| iD (2009), iD Lovely Melody | `841A4` | +14h | 99,999 |
| iD (2010), iD L (English) | `84224` | +14h | 99,999 |
| iD L (Japanese) | `84220` | +14h | 99,999 |
| iD L Princess Spacy | `84200` | +14h | 99,999 |
| P's (Japanese and English) | `12A8` | +18h | 99,999 |
| 4U+ / 4U | `119C` / `12A4` | +18h | 99,999 |
| m!x Melody, Dream V1, Dream V2, Spacy / Sanrio | `1504` / `150C` | +20h | 99,999 |
| m!x 20th Anniversary / Gift | `1760` / `175C` | +20h | 99,999 |
| Meets, On, Some: v057, v058, v063 | `F800D864` | +20h | 99,999 |
| Meets, On, Some: v030, v031 / v056 / v047, v055, v062 | `F800D8B0` / `D8B4` / `D834` | +20h | 99,999 |
| Smart (English 1.4) | words 52Ch (low), 52Dh (high) | | 99,999 |
| Pix Party / Pix v3 | `30001468` / `30001360` | +64h / +78h | 99,999 |
| Tama-Go, Friends | `$0320`, 5 bytes | decimal, lowest first | 999,999,999 |
| Uratama | `$0157`, 3 bytes | decimal, lowest first | 99,999 |
| Connection v3 | `$0154`, 2 bytes | decimal, lowest first | 9,999 |

The addresses are not in the firmware. It finds the place itself, so other versions should work as well:

* **Epson games** (Plus Color to m!x): the game copies its record to a page of its flash chip when it saves (`E000`, in the 4 MB games `3FE000`, in the
  m!x `7FE000`). The place in RAM that looks like that page is the record (`boardFindRecord`). Where no place is clearly the one, nothing is written: on the start-up
  screens, and before a new game's first save.
* **Meets, On, Some** and **Pix**: the routine that adds points names the record, the place in it and the limit. It is there exactly once in each version.
* **Tama-Go, Friends, v3, Uratama**: the same, from the piece of program that cuts too many points to all nines.
* **Smart**: fixed, there is one version.

Known gaps: the first Pix version adds up its points in another way and gets no row. No dump of the iD L 15th Anniversary was at hand to try.

## Tap to pet

A tap (or a finger held for 0.6 s) on the picture while the Tamagotchi is at home in its room. It hears it ("!"), comes over and stands at the glass. Stroked, it
leans to the finger. After 2 to 3 seconds of stroking, and then every 3.5 seconds, it is glad: hearts, sparkles or notes, and a little happier. The fourth time is
the last: it jumps for joy and goes home. Which way it comes, what it shows and how it finishes is another one each time, and one of the four finishes makes it a
little happier once more. A or B sends it home, C ends it at once.

How much happier: in the Plus Color and in the Meets, On and Some as much as from one snack each time, with everything the game itself does then (its most for that
age, a call for being unhappy ends). In the Plus Color the game's own routine does it; in the others `happier()` does the same, tried against the game's routine in
all nine versions. The Tama-Go and the Friends count in five hearts: one for the whole visit. The Hexagontchi has no happiness (Smarts in its place).

* It does not come when it is asleep, ill or starving, or not in its room: the game's own refusal beep.
* The Meets and On put their screen out 31 s after the last key. While the Tamagotchi is at the glass that counter is held at 0. It is found in all nine versions now
  (`find_idle_timer()` in `src/meets/meets_fw.c`); in the two of 2018 it was not, so *Screen: Always on* did nothing there. Now it works.
* All pictures and signs are the game's own, whole and on its own beat (one picture every 500 ms). The Tama-Go has no notes and sparkles, only hearts.
  Characters without a large picture answer with the "!" only.
* `src/app/petting.cpp` (Plus Color, Hexagontchi), `src/tamago/tamago_petting.c` (Tama-Go, Friends), `src/meets/meets_petting.c` (Meets, On, Some).
* For petting the touch chip is only awake while the mod is on and the screen is lit; off, the mod costs no battery.
* The Smart has petting of its own.

## Tested

On the PC, with the firmware's own code compiled for it:

* **The points code** on 22 images of the Epson games, 13 of the Meets / On / Some, the Tama-Go, the Friends, the v3, the Uratama, the Smart and both Pix versions: the right
  place, only the points written, kept by the game and saved with it, and never past the limit. The search for the record on 1,790 saved moments never took a
  wrong place.
* **The scenes** in all five games, with the finger in many patterns, and with C pressed at many moments: each ended with the Tamagotchi back in its room and the
  game going on, after four times of being glad, with as much more happiness as it should have, and no picture shorter than its beat.
* **The same code on Linux** with the compiler's checks for memory and undefined operations, and a finger that touches anywhere, also outside the picture: every
  character of the Plus Color, the Hexagontchi, the Tama-Go and the Friends, and all nine versions of the Meets and On. No wrong access, and every visit ended.
* **The web page** with the pretend board (`?fake`, `?fake&app=pix`, `?fake&app=smart`, `?fake&nomods`).

On the board (25 December, the owner's 2.16 board, all four apps with the mods):

* **Ezgotchi** on a P's: switched on and off with the menu closed and open, the row there at once and gone at once, one press gave 83,400 to 93,399 points.
* **Tap to pet** on a Plus Color, with a pretend finger over the serial port (`:` a tap, `;` a finger that strokes for 6 s): it came to the glass four times, each time another way, and went back to
  its room; stroked for 2 seconds it showed a sign and was one happier; stroked in the room it made hearts. While it calls for food it does not come.
* The Tama-Go and the Tamagotchi ON start with both mods on and say they can be petted. The Smart and the Pix start and know the switches.
* **Not yet:** a real finger, petting on the Tama-Go, the Friends and the Meets, points in the other games.

# Mods people make themselves

A mod file (`.tmod`) holds small changes to a game. They are made in memory each time the game starts; the game's file on the card keeps every byte of its
own. For the color games from the Plus Color to the m!x, and the Meets, On and Some. The files are in `/mods` on the card, at most eight. The web page puts
them there (*Mods > Add your own mod*), and on the device they are in *Settings > Mods*, under the two that are part of the firmware.

## Verified and unverified

A mod is **Tamacube Verified** when its content is on the web page's list, `webapp/mods/verified.json`, which also has the file itself. That list only
changes by a pull request that one of us has reviewed. The page compares checksums, so a file that only calls itself verified, or was changed since, is not.
Any other mod is **Unverified**, and the page asks before it installs one. Both kinds have the same limits. The device itself does not say which is which.

Before a mod goes on the list: play its game with it for a while, let the game save, start it again, link two devices where the game can, and switch the mod off again.
Then `python tools/mod_tool.py verify MyMod.tmod`, and a pull request with the files. Its picture on the page is
`webapp/mods/MyMod.png`, 512 x 512: the game's screen with every dot drawn 4 x 4. Put it there first, then run `verify`. Without one the page says "No picture".

## Making one

On the web page: *Make a mod*, linked at the end of the Mods tab (`#make-mod`). Choose the original game and the changed game, fill in the name, press **Make mod**. It works
in the browser alone: no device needed, and the files stay on the computer. The same from the command line, and the same file, byte for byte:

    python tools/mod_tool.py make original.bin changed.bin -o MyMod.tmod --name "My mod" --author "Me" --about "One line about it"
    python tools/mod_tool.py show MyMod.tmod original.bin

Both take the differences between a game and a changed copy of it. Both copies must come from the same file, with no playing in between. `--also` (*Add another version of the game* on the page) adds another
version of the game (Japanese and English, say) to the same mod. A changed game that needs new room can use an empty part of its flash.

## What keeps them harmless

* **The right game only.** The file has checksums of the game's start-up code and of what stands around each change. When one is different, the mod stays out.
* **Room.** All mods in a game together have 256 KB. Changing what is there costs only the file's own size, filling an empty part of the game 64 KB each. A mod
  of more than 32 KB only goes in when 1.6 MB stay free: never in the largest games, such as the m!x. A mod that does not fit stays out, and
  the game starts without it. In a Meets, On or Some, a mod can change the parts above 3 MB only where a 64 KB part is full or empty.
* **Empty parts.** A game may have put downloads into a part that is empty in the dump. A mod that fills it is then left out as a clash.
* **Saves.** A mod cannot change the part of the flash where its game saves. Some games also rewrite whole 64 KB blocks elsewhere, so every page on its way to
  the card gets the game's own bytes back wherever a mod's still stand (`cardModsPage`).
* **A copy.** Before a game gets its first mod, its file is copied to `/mods/backup`. Without the copy the mod stays out.
* **Crashes.** When the device crashes with mods in the running game, they are off at the next start. A message says so
  before the game goes on, and the Mods page keeps a note at each until it is switched on again.
  Every crash, with mods or without, is written to `/crashlog.txt` on the card (the newest 5): the web app's `#crash-log` page reads it.
  Its `Calls` are looked up with `xtensa-esp32s3-elf-addr2line -pfC -e tama.ino.elf` in the very build named under `Version` (the start of the elf file's SHA-256).
* **Switching** one on or off starts its game again with a reset, as changing games does: the saved moment may stand in code that is different now.

A mod can change the game's program, and so it can still make a mess of the game it is for, its save included. That is what the copy is for, and the warning.

## The file

Little-endian. Header (160 bytes): `TMOD`, u8 format 1, u8 versions, u16 0, u32 bytes of header and tables, u32 bytes in all, u32 CRC-32 of the data, name[28], author[28],
about[48], version[12], zeros. Texts are printable ASCII without `|`, ended with a zero.

Then for each version of the game (1 to 8): device[16] (`src/core/device.c`), u16 checks (1 to 8), u16 changes, u32 where its data starts, and an entry for each check and then each
change: u32 offset in the game, u32 length, u32 CRC-32 of the original bytes there. An entry lies within one 64 KB piece; changes are in order. The data
of all changes follows the tables. The file has checksums of the game's bytes, never the bytes.

`src/app/mod_file.h` reads it (plain C++), `src/app/card_mods.cpp` has the card, the switches and the limits, `webapp/js/mod-file.js` and `card-mods.js` are the page's side.

## Over the serial port

In the Tamagotchi and the Meets / On app; the `[mods]` line above follows each answer.

| | |
|---|---|
| `*3` | the list: `[mod] id=.. on=0 used=0 fit=0 crash=0 bytes=.. sha=.. /mods/x.tmod\|name\|author\|version\|about\|clash` for each, then `[mod] end: <count>, restart=0`. Count -1: the running game takes no mods. `fit` is `ModFit` in `mod_file.h`, `clash` the name of the mod in the game that changes the same bytes |
| `*41<id>` `*40<id>` | on, off: `[mod] <id> on, restart=1`, or `[mod] <id> no: <why>` |
| `*5` | starts the game again when its mods were switched: `[mod] restart=1` |
