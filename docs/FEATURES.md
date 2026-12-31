# Features

## Mods

Optional extras, off until the player switches one on (*Settings -> Mods*, or the web page's Mods tab). *Tap to pet*: tap the screen and the Tamagotchi comes up
to the glass to be stroked (Plus Color, Hexagontchi, Tama-Go, Friends, Meets / On / Some). *Ezgotchi*: 9,999 Gotchi Points at a time, in every game that has
Gotchi Points. How they work, where each game keeps its points and how to add another mod: [`MODS.md`](MODS.md).

## Tama-Go and its figures

The TamaTown Tama-Go (`tamago.bin`, 640 KB, a 6502-class chip) runs on its own core. Put the ROM on the card like any other; figures go in a
`/figures` folder as `.bin` files. *Menu (hold C) -> Load figure* lists them, *No figure* takes the figure off the stage, and the figure stays on
the stage across restarts. The game decides what a figure does (a Tamagotchi has to exist first: after the egg hatches and the gender
banner is accepted). The game's state is saved next to the ROM as `<rom>.sav`. Details: `docs/notes/tamago.md`.

The **Tamagotchi Friends** (European, 768 KB) runs on the same core and is found by its size and vectors; it has no figures, so the Load figure row
is not shown for it. Details: `docs/notes/friends.md`.

## Bezel, brightness, screen mode

Per game (settings are keyed by the ROM's path): 15 bezel themes drawn procedurally in the 48 px frame (dimmed to 60/80/100%), panel brightness 1-5, and the
screen mode — "Timer" lets the handheld's own screen sleep (then the whole panel goes dark and the battery meter hides) and wakes it for an attention call by
pressing C for you; "Always on" keeps it lit.

*Settings -> Battery icon* is one setting for every game: *Always on*, *Auto hide* (shown for two seconds each time the screen comes on, while charging, and below 20%) or *Off* (nothing until
5%, then a blinking red icon until a charger is plugged in). With *Stretch to fit* on, the icon
lies over the game's picture. Until one is chosen, it is *Auto hide*. The menu's first page
shows the battery whenever the game's screen does not.

## Switching games

*Menu -> Game selection* lists every ROM on the card, in every app. Several files of one game share a row that opens a list of its own, where two that would read the
same show their file names too, on a second line if there is no room for both. Choosing one saves the running game (snapshot + changed pages), restarts, restores the other game's
snapshot and presses the handheld's reset button, so the firmware shows its own Load / Reset menu. Choosing the running game again reloads it from reset.

## Power

* Menu -> Power off: saves, then the power chip cuts power; B wakes it and the game resumes.
* Idle saving: the CPU drops to 80 MHz at low load; on battery with the handheld's screen off the chip light-sleeps in 50 ms slices (about 2% battery per hour
  measured; 90% of the time asleep; most of what is left is the microSD card, which is always powered: `tools/pix/README.md`, "Where the
  power goes while the board sleeps"). Never while a link is active.

## Board-to-board link

Two boards exchange the games' infrared traffic (time-stamped pulse records) over ESP-NOW. Each board's emulated clock is held within a few tens of
milliseconds of the other's ("elastic clock"), and the radio is only on from the first IR activity until 45 s after the last exchange. See
`src/app/link.h` for the protocol.

A Tamagotchi P's can play with two friends: three boards on the Link screen find each other and every frame goes to both others
(`src/app/link_peers.h`). Each friend has to be a pet of its own; copies of one saved game share an ID and the host cannot tell them apart.
Three friends (four boards) are built the same way and run on the PC, but have not been tried on boards.

## First-run setup, screen direction and touch

**Touch is switched off for now** (`TOUCH_FEATURE = false` in `src/app/app.h`): no taps in the menus and no calibration step, and the chip sleeps until a game uses it (*Tap to pet*, the 4U's touch spots, the Angelgotchi's knock). The description below is what comes back when the flag is set to true. The Smart app still uses the screen as its input.

On a board with no stored touch calibration (and no "setup done" flag) the app starts a setup wizard before it loads any ROM
(`src/app/setup_wizard.cpp`), on the menus' sheet, each step saying it can be changed later in Settings: 1. *Screen direction* — "Is this the
right way up?"; A or C turns the picture 180 degrees (CO5300 MADCTL 0x60 or 0xA0, stored as NVS `rotflip`; A and C swap places with it),
B accepts. 2. *Menu colour* — the eight colours of Settings -> Menu colour as swatches in two rows of four; A the next one, B keeps it (NVS `mcol`).
3. *Touch calibration* — four crosses, a least-squares fit stored as `touchaff`, then a "draw to check" screen. Cancelling with C keeps the
old values; either way the wizard is marked done. Settings has a row for each step (*Screen direction*, *Touch calibration* under it).
Menus work by touch as well as keys; both apps read the stored direction and calibration.

After the setup comes a seven-page tour (`src/app/tutorial.cpp`), shown once per `TUTORIAL_VERSION` (`tama.ino`, NVS `tutver`): a board
updated from a build with an older version sees it once more (version 2, 2 December: every board, as the pages changed). *Settings ->
Tutorial* shows it again. Pages: welcome, the menu and its keys on one page (A down, B select; holding C fills the C key for the 1.5 s it takes), menu colour (not
when the setup has just asked), games and DLC on the SD card, *Shake to screenshot* (boards with the motion sensor only), saving and power,
all set. B next, C back, C held skips it.

The Shake page calibrates the shake screenshot: three hard shakes, a dot filling for each once the board has been held still for 0.35 s after it; the limit becomes 70 % of their middle strength,
held between 2.0 and 4.5 g, kept in NVS `shakepeak` (tenths of a g). Without it the limit is 2.5 g. Leaving the page before three keeps the
old limit (`shake.cpp` shakeCalibrate*).

On every list of rows in every app the word over B is "select", whatever the row does. In every menu of every app, holding C for "back" shows "hold: back" in a box on the key hints' own line (level with "down" and "select") that fills from the left over the 0.6 s hold and empties
slowly after an early let-go; it shows only after C has been down 150 ms, so a tap for "up" never shows it (TamaBoard `board_menu.cpp`
keeps the level, `board_menu_look.h` draws it, each app's `ui.cpp` `menuHoldRedraw` redraws that corner).
