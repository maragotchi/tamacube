// P's, iD L (also 15th and Princess Spacey), iD (also Melody), 4U, m!x and Meets / On / Some downloads on the card: a download is a small JPEG with a "TAMAGO" record after the image. Installing one copies that record into
// the first empty slot of the game's store for its type, in the ROM image, and the game's normal saving writes it back to the file.
// The store map and the routing are from tamaemu's tools/dlc.c (maragotchi, GPL-3.0). iD L Happy Mail is switched
// off there, so it is refused. tamaemu has iD L letters off too; one was installed and
// seen in the game's Mailbox on 2026-11-01.
//
// On the card: /dlc (P's), /dlc_idl (iD L), /dlc_id (iD), /dlc_mix (m!x), /dlc_meets (Meets, On and Some) or /dlc_4u (4U and 4U+: the record alone, as .bin, so no picture; the Meets / On's are
// records alone too, as .txt), holding <category>/<item>.jpg, a VDP pierce as VDP Pierces/<pack>/<parts>.jpg, and names.txt
// ("<crc32>\t<name>" per record) to name what is already installed. tools/dlc_card.py writes all of it. A P's Deco Pierce is a
// .bin in /dlc/Deco Pierces: not installed here but plugged in (below).
#pragma once
#include <Arduino.h>

enum DlcStore { DLC_MEALS, DLC_SNACKS, DLC_CLOTHING, DLC_ACCESSORIES, DLC_ITEMS, DLC_WALLPAPERS, DLC_GAMES, DLC_DESTINATIONS, DLC_RECIPES, DLC_DAILY_ITEMS, DLC_LETTERS, DLC_BACKDROPS, DLC_DECORATIONS, DLC_COUPONS, DLC_BINGO, DLC_GASHAPON, DLC_CHARACTERS, DLC_STAMPS, DLC_FRIDGE, DLC_STORE_COUNT };
constexpr int DLC_MAX_PARTS = 4;  // a VDP pierce: one destination and its recipes

bool dlcAvailable();  // a ROM with downloads running from the card, and its folder on the card
const char *dlcStoreName(int store);
int dlcStoreSlots(int store);
int dlcStoreUsed(int store);
bool dlcSlotUsed(int store, int slot);

// Installs all these files or none of them. False with the reason in `message`; true when they are in, or were already.
bool dlcInstallFiles(const char *const *paths, int count, char *message, size_t messageSize);
bool dlcFilesInstalled(const char *const *paths, int count);  // every one of these is already in its store
// The store the download in these bytes of a file goes into, -1: none of this game's, or no download. `later`: two of the menu's lists fill that
// store, and it belongs in the later one (a P's destination that is no VDP pierce, a P's recipe, an iD L seed, a snack for the fridge).
int dlcStoreOf(const uint8_t *file, size_t size, bool *later);
bool dlcRemoveSlot(int store, int slot);                      // erases one slot

// A Deco Pierce (P's): a .bin is a pierce's whole chip, in /dlc/Deco Pierces. Plugging one in holds its contents in memory for the
// game to read the way it reads a real pierce; the game then links it itself, from PIERCE in its connection menu, and keeps its own
// copy from there on. One at a time, until it is taken out or the device restarts. The file on the card is never written to.
bool dlcPiercePlugIn(const char *path, char *message, size_t messageSize);  // false with the reason in `message`
void dlcPierceTakeOut();
bool dlcPierceIsPluggedIn(const char *path);  // this file; NULL: any
bool dlcPierceIsLinked();                     // the game has a pierce linked, a real or a virtual one
void dlcPierceUnlink();                       // the game lets go of it, with its own message; then it takes another

// The name of what is in a slot, from /dlc/names.txt. False when it did not come from the card: `out` then has the record's own name.
bool dlcSlotName(int store, int slot, char *out, size_t size);
void dlcForgetNames();  // frees what dlcSlotName loaded

// Serial test commands.
void dlcInstallFile(const char *path);  // prints the outcome
void dlcPrintStores();                  // every store: how full it is and what is in each slot
