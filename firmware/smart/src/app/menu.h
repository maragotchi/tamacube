// The menu (hold C for 1.5 s): TamaBoard's board_app_menu.h, the same pages as the Tamagotchi app's. The Smart's own settings on it are the
// TamaSma Card (puts a download card from the microSD card into the game's slot: cardslot.h) and Speed (Fast menus / Toy / Fast).
#pragma once

void menuBegin();  // applies the saved brightness and speed
void menuRun();    // the game stands still until it is closed

// The list of games is read from the card ahead of time, once, when the app has nothing else to read: menuPrepare() starts that, and the
// chip must not nap while menuPreparing(). menuCardChanged(): a file was written, the list is read again when it is next wanted.
void menuPrepare();
bool menuPreparing();
void menuCardChanged();
void menuAwaitGames();  // the list is not being read any more: somebody else may look through the card
bool menuSaveGame();  // before an update, asked for by the web page; false: not all of it could be saved
void menuForgetUpdateSave();  // no update came and the game has gone on: its saved moment is out of date. Called all the time

// Saves the game and boots the Tamagotchi app at its own game list (serial X; the menu shows the list itself). Returns only if that
// app is not installed.
void switchToTamagotchiApp(bool save = true);  // save false: from a stop screen, where no game is running and the card may not answer
