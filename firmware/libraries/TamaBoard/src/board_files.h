// The microSD card over the serial port, for the web app: in the Smart's and the Pix's apps, whose consoles are their own. What is asked and
// answered is the Tamagotchi app's (docs/SERIAL.md), so the page reads every app alike, and to the owner it is one device whatever is played (the
// owner, 30 December: "one cohesive app experience"). Only the line after v names the app.
//
// Each of these is over when it returns, and the game stands still meanwhile. For whoever holds the app's own lock on the card.
#pragma once
#include <Arduino.h>
#include <Preferences.h>

struct BoardFilesHost {
  const char *playing;      // the game being played, as the page names it; "" while none is
  const char *path;         // its file: not written over, moved or deleted
  Preferences &prefs;       // the apps' shared settings ("tama")
};

void boardFilesVersion(const char *app);  // v, to "smart" or "pix"

// One of the page's commands on the card, and what follows its letter on the line:
//   J                 the games: which is played, what each ROM is, the files
//   l                 every file and folder, with the sizes
//   f/path            a file: 4 KB for every n that comes in
//   F/path,bytes      a file onto the card, its folders made: a . back for every 4 KB. F/folder/,0: only the folder
//   E/path            deletes a file or an empty folder
//   m/from,/to        renames or moves one
// False: not one of these. `*changed`: files were written, moved or deleted (the app's own game list is to be read again).
bool boardFilesCommand(char command, const String &rest, const BoardFilesHost &host, bool *changed);
