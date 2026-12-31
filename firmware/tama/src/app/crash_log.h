// What is known about a crash, kept through the restart after it and written to /crashlog.txt on the card, the newest first. People can send
// that file (the web app's #crash-log page). Every crash of this app is noted, with mods or without.
#pragma once

// First thing at a start: takes what the crash before it left, and has the next one noted.
void crashLogBegin();
// With the card there: writes the crash down. `mods`: the ones that were in the game, or "".
void crashLogSave(const char *mods);
bool crashLogSaved();           // this start has written one
const char *crashLogError();    // a word or two for the screen: "abort", "LoadProhibited"; nullptr: this start is not after a crash
