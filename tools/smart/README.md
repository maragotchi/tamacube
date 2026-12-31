# Tamagotchi Smart development tools

The Smart's emulator in `firmware/smart/src/core` interprets the firmware (a GeneralPlus u'nSP chip) and does its heaviest routines natively:
`smart_own.h` (drawing, moving pictures, colours, menus, text, arithmetic) and the hooks in `smart_lib.h`, hand-written from what the routines do and
named by their addresses in the English 1.4 firmware. The Japanese firmware (Mint and Niziu share one program) has the same routines, some of them moved
(`japanese_shift()`). `sm_boot()` checks the first words at those addresses: another version runs on the interpreter alone.
Compiled with `-DSMART_OWN_CHECK`, the PC core runs each of them against the game's own code and compares memory, results and time.
This is what `python tools/build.py smart` builds and what is published.

**Speed files, for your own use.** An older way, still there: an **ahead-of-time translation** of the firmware to C. `smart_tr_0.c`, `smart_tr_1.c` and
so on, `smart_tr_head.h` and `smart_tr_gen.h` are generated from the ROM by `tr_gen.py` using execution coverage recorded while the PC emulator played
the game. They come from Bandai's firmware and are never published; `python tools/build.py smart --speed-files` builds with them.

| What | Where |
|---|---|
| PC version of the emulator core (the same machine model as `firmware/smart/src/core`; a fix to one belongs in the other) | `pc_core/` — build the DLL with `python -m ziglang cc -O2 -shared -target x86_64-windows-gnu -o smart_win.dll smart_lib.c unsp_core.c`; how to drive it and fetch a board's save: `docs/HANDOVER-2026-11.md` |
| The board's own core on the PC, from Python: run it, press and touch, pictures, sound, saved states | `bench/lab.py` (its first lines say how; `bench/boardcore.c` is the library it builds) |
| Windows player (mouse quarters = touch, Space = button) | `play_smart.py` |
| TamaSma Cards onto the board's microSD card, for the Smart app's menu | `../smart_cards.py` (how the game reads a card: `docs/HANDOVER-2026-11.md`, "TamaSma Cards") |
| Coverage recorded from gameplay (instruction address -> count) | `coverage.npz` (`cov_union`, and the weights `cov_1..7`; from a build with `-DUNSP_COV`, `pc_core/covrun.py` records a playthrough, `pc_core/covmenu.py` a tour of the menus and `pc_core/covreal.py` a tour with a grown pet's flash image, through Tama Work and the jobs) |
| Self test of a translation: every translated call replayed through the interpreter | `pc_core/verify_replay.py`, on a build with `-DUNSP_TR -DUNSP_TRVERIFY` and the generated files |
| The translator | `tr_gen.py` — `pc_core/regen_tr.sh` shows the command line |
| Disassemblers | `unsp_dis.py`, `dis_addr.py`, `dis_ram.py` |

The scripts expect a folder `tama-smart/` next to where you run them, containing `rom/` (your own Smart dump), `core/` (a copy of `pc_core/`) and `tools/`; edit the paths at the top of a script if yours differ. The ROM, the coverage file and the generated translation are not in the public repository (they derive from Bandai's firmware; `.gitignore` keeps them out), and neither is `prebuilt/smart.bin`, which is built with them.
`pc_core/verify_replay.py` is the exception to the folder rule: it reads `roms/smart.bin` in this project.

`pc_core/` has not had everything the board's core got in December 2026 (the motion sensor, the fast menus, the button, the touch detection): to look into any of
those, use `bench/`, which builds the board's own files.

The translation must be made again whenever the list `hooked[]` in `firmware/smart/src/core/smart_lib.h` changes: `tr_gen.py` reads that list and leaves
those addresses to the interpreter, which is the only one that calls the hooks.

To regenerate and use the translation on the board: run `tr_gen.py` (it writes a `smart_tr_gen.inc`, a `smart_tr_head.h` and `smart_tr_*.c` files), copy them into
`firmware/smart/src/core` (the `.inc` becomes `smart_tr_gen.h`), then `python tools/build.py smart --speed-files`.
