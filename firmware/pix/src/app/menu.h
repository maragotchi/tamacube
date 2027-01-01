// The menu (hold C for 1.5 s): TamaBoard's board_app_menu.h, the same pages as the Tamagotchi app's. The Pix's own settings on it are the Pix
// version (which of the card's two Pix games runs: game.h) and the camera picture (camera.h).
#pragma once
#include <Arduino.h>

void consoleInMenu();  // pix.ino's: a command has come over the serial port while the menu is open

void menuBegin();      // applies the saved brightness
bool menuQuickTaps();   // Speed: Fast menus, not Toy
void menuRun();        // the toy stands still until it is closed
int menuBrightness();  // the panel's brightness as chosen in the menu, 1..5

// The list of games is read from the card ahead of time, once, when the app has nothing else to read: menuPrepare() starts that, and the
// chip must not nap while menuPreparing(). menuCardChanged(): a file was written, the list is read again when it is next wanted.
void menuPrepare();
bool menuPreparing();
void menuCardChanged();
void menuAwaitGames();  // the list is not being read any more: somebody else may look through the card
bool menuSaveToy();  // before an update, asked for by the web page; false: not all of it could be saved
void menuForgetUpdateSave();  // no update came and the game has gone on: its saved moment is out of date. Called all the time

// Lists over the toy that look and work as the menu's (download.cpp). Between menuListsOpen(), which may fail for want of memory, and
// menuListsClose() the toy stands still. menuList: the row that was chosen, or -1 (C held).
bool menuListsOpen();
int menuList(const char *title, int count, int selected, void (*text)(int row, char *name, size_t nameSize, char *state, size_t stateSize));
void menuListsClose();
