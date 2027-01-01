// The Smart's 16 MB firmware image is a file on the microSD card (/smart.bin). The emulator reads it 4 KB at a time through a
// cache in PSRAM; the pages the game changes (its saves) are written back to the file when it has been quiet for a while.
//
// Without that file the image can come from the chip's own "smartrom" partition (install.py --flash-smart): every page compressed
// on its own, because 16 MB would not fit, and the changed pages kept uncompressed in a save area behind them. When the card
// gets a /smart.bin later, the game saved in flash is copied into it once at start-up, so the pet moves to the card with the ROM.
#pragma once
#include <Arduino.h>

enum class RomStatus { Ready, NoCard, FileMissing };

// Mounts the card and opens /smart.bin, else opens the ROM in flash. NoCard / FileMissing: neither is there.
RomStatus romCacheBegin();

const char *romCachePath();  // the ROM's file on the card: /smart.bin, or where it was found
// The ROM is the card's /smart.bin (not the copy in flash).
bool romCacheOnCard();

// The picture's task: it only takes the buffers of pages nobody is using (another one could go from under the game).
void romCacheSetRendererTask(TaskHandle_t task);

// Keeps some pages of a full cache free for the next ones. By the game's task, between two runs of the game; costs nothing most times.
void romCacheKeepSpare();

// Reads one page the game is likely to want soon. True: call again soon, there may be more. Called by the save task while nothing else is to do.
bool romCachePreloadStep();
bool romCachePreloading();  // a page is being read this very moment: the chip must not nap

// The checksum of the two pages the game keeps its save in, as they are on the card now. 0: they can't be read.
uint32_t romCacheSavesCrc();

// Writes one changed page back to the card or flash. True if there was one (call again for the next).
bool romCacheSaveStep();
void romCacheSaveAll();  // everything that is dirty (before switching off or switching apps)
bool romCacheDirty();    // any page waiting to be saved
void romCacheStress(int rounds, int perRound);  // diagnostics (serial 'Z'): re-saves cached pages unchanged and reads others, timed
void romCacheCompareReads(int count);           // diagnostics (serial 'B'): reads pages both ways, timed and compared; changes nothing
void romCacheRestartCard();  // diagnostics (serial 'C'): restarts the card as a failed read or save does, and reports it
bool romCacheFailed();   // the card stopped answering and did not come back: the game must stop, nothing more is saved

// A card with no file system the board can read (exFAT, as large cards come) gets FAT32: anything on it is erased. Leaves a good card
// as it is and mounted. Only for a card the game is not running from.
bool romCacheFormatCard();

// The card is shared by the emulation, the renderer and the save writer: file uploads hold this too.
void romCacheLock();
void romCacheUnlock();

struct RomCacheStats {
  int pages;
  uint32_t loads, evicts, loadMs;  // read while the game waited
  uint32_t loadedAhead;            // read in the background
  int spare;                       // pages in the cache that nobody has asked for yet, or not for a while
  uint32_t longestLoadUs;          // the longest the game waited for one page since the last call
  uint32_t noPageForPicture;       // pages the picture's task had to do without (drawn as erased ones): should stay 0
};
RomCacheStats romCacheStats();
