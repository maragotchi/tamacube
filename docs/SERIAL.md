# Serial commands

USB serial, 115200 baud, 8N1. `python tools/console.py` is a terminal; any other terminal works too. Commands are single characters; type **h**
to get the list for the running game (this file is the same list). Some commands read more characters up to the end of the line.

`*` = only for the Epson-core games (Plus Color, iD L, P's ...), `#` = only for the Meets.

| Key | | What it does |
|---|---|---|
| `h` | | the list |
| `v` | | version, build time and the running game; also how often the USB port had to be started again, if it had |
| `a` `b` `c` | | press key A / B / C for 150 ms |
| `Z` | | hold C for 3.5 s: opens the menu |
| `L` | | screenshot of the handheld's picture: a `[lcd] w h#` line, then w*h RGB565 little-endian pixels (`console.py :shot`) |
| `$` | * | screenshot of the panel's 384x384 picture area including the petting hearts (`console.py :pshot`) |
| `J` | | list the ROMs the board recognises on the card (`[roms] microSD: N` says how many lines follow; they wait for room in the USB buffer, so none is lost), the folder of `/roms` each belongs in (`[family] path = iD L`), then every file in `/`, `/roms` and its folders |
| `F` | | `F/path,bytes` + the raw bytes: store a file on the card; one `.` is sent back per 4 KB (`tools/sdput.py`) |
| `f` | | `f/path`: the card file comes back in 4 KB pieces, one for each `n` sent (a few in flight), then `[sdget] done ... crc` (web page: backing a game up with its save, screenshots). Any other letter ends the file: up to 0.9.11 it started the wait for the next `n` again, so a page that came back in the middle of a file got no answer until it had been quiet for 5 s |
| `E` | | `E/path`: delete a file (not the running ROM) or an empty folder |
| `@` | * | `@1` / `@0`: the web manager is connected / gone. While connected the screen shows "Connected to the website" and the board does not light-sleep; the page repeats `@1` every 2 s, without it the notice goes after 8 s. The web page no longer sends it (the notice got in the way of linking); the command stays in the firmware |
| `T` | | log every tone event |
| `K` | | print the touch calibration |
| `V` | * | battery and power-chip status |
| `U` | * | `U<n>`: pretend battery for 10 minutes (0-100 discharging, 101-201 charging at n-101) |
| `u` | * | the totals kept while on battery |
| `t` | | the board clock (RTC): registers and time; `t2026 11 14 13 52 0` sets it |
| `j` | * | allow light sleep for 40 s even on USB (can wedge the USB port — avoid) |
| `S` | * | save a snapshot now |
| `W` | * | `W!` wipes the running game's saved snapshot and restarts (the save inside the ROM file stays) |
| `^` | * | save and restart |
| `B` `z` `x` | * | short press of B / hold B for 2.5 s / B and C together |
| `:` `\|` `;` | * | pretend tap / long press / 6 s left-right rub (Tap to pet on the Plus Color, while that mod is on); `:` in a 4U game: a finger on the screen (a store point) |
| `O` | * | the picture objects Plus Color is drawing |
| `Y` `Q` `y` `I` `R` `G` `+` | * | board-link diagnostics: mode, radio or USB (a change closes an open link; back to the radio by itself when the cable is out), health report, tolerance, IR byte log, pulse log, fast paths, timeline |
| `P` | * | tone and key event log |
| `*` | | the mods, in every app and while a menu is open: `*` how they stand, `*11` / `*10` Tap to pet on / off, `*21` / `*20` Ezgotchi on / off, `*31` / `*30` Replay on / off, `*32` a replay now, `*33` what it costs; `*3`, `*4`, `*5` the mods added by the player, in the Tamagotchi and the Meets / On app ([MODS.md](MODS.md)) |
| `X` `H` `%` | * | polling-loop skipping on/off, native renderer on/off, `%<percent>` redraw cost |
| `p` `k` | * | `p AAAAAA=VV` poke a byte; `k FFFFFF:AA` call a ROM function when the CPU is idle |
| `N` `w` `M` `D` | * | the game's clock, LCD registers, disassemble the IR helpers, CPU state |
| `&` `=` | * | P's, iD L, iD, 4U and m!x downloads: `&/path` installs the download in that file on the card; `=` lists the stores |
| `d` `g` | * | iD L downloads: dump the store / write a page (`tools/dev/dlc`) |
| `E` | * | P's, 4U and 4U+: record search native / verify (the real code runs and is compared) / off, until the next restart |
| `@` | * | iD, iD L, P's, 4U: the firmware's flash writes native / verify / off, until the next restart |
| `M` `S` `G` | # | Meets: speed test, mark a save page changed, dump the save area |
| `M` | | Tama-Go / Friends: core speed test on a copy of the game (3 s of toy time from power-on and from the running game) |
| `N` | # | Meets: the three hot functions done natively (found by the code search on every build, their real time counted): verify (the real code runs and is compared) / off / on, until the next restart; on at start |
| `E` | # | Meets: Mara's native save loop (builds with the en v058 save code) on / verify (the real code writes and the flash is compared) / off, until the next restart; off at start, saves then go through the flash-write shortcut on every build |

While the board is waiting for a ROM only `F`, `f`, `E`, `J`, `v` and `h` work.

## The Smart app

The Smart app (app1) has its own set. `P`, `X`, `F`, `O`, `Z`, `B` and `H` also work while it has no ROM.

| Key | What it does |
|---|---|
| `v` `J` `l` `f` `F` `E` `m` `w` `*` | the web app's, below (`J`, `E` and `m` with nothing after them, `J0` and `J1` are other things here, but for `J` alone) |
| `o` | a screenshot onto the card, as shaking the board takes one (not while a shaking game plays) |
| `~` | hold C: opens the menu. In the open menu (all three apps): `a` `b` `c` its keys, `C` hold C (back), `t` the time from each key to the panel (`[menu] answered in X ms`) on / off |
| `S` | status: game state, sleep, cache, frames; power and battery; the last hang and the last chip restart by the game; stack use |
| `L` | screenshot of the 128x128 picture (`[lcd] 128 128 …#` + RGB565) |
| `O` | `O/path`: send a card file to the PC with flow control and a CRC; saves changed pages first (`tools/sdget.py`) |
| `V` | the TamaSma Card slot and the cards in `/dlc_smart` (`tools/smart_cards.py` reads this); `V/name` puts that card in, `V-` takes it out |
| `X` | save and switch to the Tamagotchi app (as *Game selection* in the menu) |
| `I` `K` `T` `W` | `I<mask>,<ms>` the game's input; `K<keys>,<ms>` keys A=1 B=2 C=4; `T<x>,<y>,<ms>` a touch; `W<x0>,<y0>,<x1>,<y1>,<ms>` a swipe (panel pixels) |
| `m` | the motion sensor's reading and the steps of the day; `m<hz>,<tenths of a g>,<ms>`: as if the board were shaken (`m4,20,10000` wins Shake to Wash) |
| `M` | mute / sound on |
| `D` | `D<ms>,<skip>`: a picture every so many ms (0, as it starts: one for every step of the game), and skipping of unchanged ones |
| `J0` `J1` | draw from live memory / from the copy taken when the game has done its step (as it starts) |
| `A` | `A<ms>`: capture the sound |
| `E` `P` | benchmark (`E` alone); profile |
| `Q` `R` `q` | frame / step / sound-beat counts and the picture registers; the clock and timer registers; 30 s of trace lines (steps, instructions, where the game is) |
| `G` | `G<addr>,<words>` (hex): memory as the picture chip and DMA see it (RAM, then the flash image from 0x9000) |
| `N` `n` | start a log of the game's flash-chip commands (not status reads) and DMA into registers or above 0x9000, with the save's source pointer; print it as `[io]` lines |
| `H` | internal RAM: total, free, largest block; DMA-capable and PSRAM free |
| `Z` | `Z<rounds>,<pages>`: card stress test, re-saving cached pages unchanged and reading others, timed |
| `B` | `B<pages>`: reads that many pages of the ROM twice, through the file system and straight from the card, and prints both times (only reads) |
| `C` | restarts the card as a failed read or save does, while the game runs, and prints the `[card]` line (needs the ROM running) |
| `Y` | `YFORMAT`: give a card the board cannot read a FAT32 file system (erases it) |

At start-up the Smart prints `[mem] <step> took …` for each step, and its stats every 5 s include the internal RAM free. In the stats: `pages` of the
ROM in memory, `loads` from the card (and the longest one), those read `ahead` of the game, how many pages are kept `spare`, and how many a picture
asked for and did not get (`not to be had`: each is a white or black patch); of the sound, windows slowed down or empty; and how far the game was
`furthest behind` real time. See `docs/HANDOVER-2026-11.md` for what these were added for.

Streaming binary data at the board can turn stray bytes into commands (a `W` once wiped a game). That is why `W` needs `W!`, `p`/`k` lines are
validated strictly, and only harmless commands are accepted for 3 s after a link frame from the PC bridge.

## The Pix app: the card over USB

These are the ones `tools/cardcopy.py` uses to copy the whole card to the PC and onto another card without a card reader; all need the toy
switched off, but for `l`.

| Key | What it does |
|---|---|
| `l` | every file and folder on the card: `[ls] <bytes> <path>`, `[ls] dir <path>`, `[ls] end: <n> files, <bytes> bytes` |
| `O` | `O/path`: the file to the PC, as the Smart app's (`tools/sdget.py` reads it too) |
| `o` | `o/path`: `[sdcrc] <bytes> <crc> <path>`, the file's size and checksum as the card gives it back |
| `F` | `F/path,bytes` + the raw bytes: a file onto the card, in place of one of its name (never the game being played); `F/folder/,0` makes a folder |
| `H` | holds the toy still, everything it changed written back first; `H` again, or 15 minutes without a serial byte, lets it go on |
| `E` / `m` | lets go of the card / starts the card in the slot (the toy must be held, or the app stopped) |
| `D` | `D/path`: removes one of the board's own logs (`/pix_battery.csv`, `/pix_battery_old.csv`, `/pix_power.txt`) or a `/cardcopy_*` test file, nothing else |
| `Q` | restart, only when the app has stopped |

Others of the Pix's: `v` which app and build; `S` status; `~` hold C (the menu); `o` alone a screenshot onto the card; `K<buttons>,<ms>` the toy's buttons A=1 B=2 C=4
shutter=8, or the board's own keys A=16 B=32 C=64; `T<x>,<y>,<ms>` a finger on the panel, in the menu too; `R` a picture of `/pix_camera` at random, at any time;
`V` the key pins; `L` the battery log; `u` a survey of the power, about 90 s with the charger switched off and on (not for a quick look).

## The web app's commands

They work whichever app runs: the Smart and the Pix answer these as the Tamagotchi app does (TamaBoard `board_files.h`, `board_mods.h`), an open menu
included, and the game stands still meanwhile. The file of the game being played is never written over, renamed or deleted.

| Key | What it does |
|---|---|
| `v` | `[smart] TamaCube 0.9.11, built …` / `[pix] TamaCube …` (the Tamagotchi app: `[tama] Tama-emu32 …`): the page needs to know that it is a TamaCube |
| `l` | every file and folder on the card, as above |
| `f` | `f/path`: a file, 4 KB for each `n` |
| `J` | the games: `[roms] now playing …`, `[roms] playing file …`, `[roms] microSD: <n> .bin file(s)`, a line for each ROM, `[family]` (its folder of `/roms`), `[card]` (every file) |
| `F` | `F/path,bytes` + the raw bytes: a file onto the card, with its folders; a `.` back for every 4 KB |
| `m` | `m/from,/to`: renames or moves a file or folder |
| `E` | `E/path`: deletes a file or an empty folder |
| `w` | the Smart and the Pix: saves the game before an update (`[state] saved the game`); the Tamagotchi app has `S` |
| `o` | takes a screenshot; the line `[shake] screenshot saved /screenshots/<name>.png (in N ms)` comes for a shaken one too, and the page adds the picture |
| `*` | the mods: `[mods] pet=0 ezgotchi=1 replay=0 canpet=1 points=2410 most=99999`, after doing what follows it (`*21`: Ezgotchi on, [MODS.md](MODS.md)) |
