#pragma once
#include <stdint.h>

// The pages of a file on the microSD card, read straight from where they lie.
//
// To reach a place in a file the file system follows the file's chain of clusters from its start and reads the card's table on the way (its
// quick way is switched off in the Arduino core): 10 to 40 ms for a page of 4 KB that then takes 3 to read, with the game standing still.
// And it never reads past the end of a cluster in one go. One of our cards (24 December 2026, once a Raspberry Pi's) has clusters of one
// sector: over 100 ms to a page at the end of a 16 MB game, and a command to the card for every 512 bytes. So the chain is followed once,
// when the file is opened, and a page is read from its sectors after that. Writing goes through the file system as before: that changes
// what the sectors hold, never where they are, as long as the file does not grow and is not replaced.
//
// Not locked in here: begin(), end() and read() are for whoever holds the app's own lock on the card.
class CardPages {
public:
  CardPages() = default;
  CardPages(const CardPages &) = delete;
  CardPages &operator=(const CardPages &) = delete;
  ~CardPages();
  // `path` as SD.open takes it. The first page begins `firstByte` into the file. Returns how many of the pages lie in one piece and are
  // read with read(); 0 when nothing is known (no memory, another file system). Again after every restart of the card.
  // `clustersBelow`: only on a card whose clusters are smaller than this. Whoever reads a file from its start to its end is as quick through
  // the file system on any other.
  int begin(const char *path, uint32_t firstByte, uint32_t pageBytes, uint32_t pages, uint32_t clustersBelow = UINT32_MAX);
  void end();  // the card is let go of, or the file is about to change its place: every page goes through the file

  bool has(uint32_t page) const {
    return firstSector && page < pageCount && firstSector[page];
  }
  // `count` pages one after the other. False: they do not lie in one piece, or the card did not answer: read them through the file.
  bool read(uint32_t page, void *out, uint32_t count = 1) const;

  int pagesFound() const {
    return found;
  }
  uint32_t clusterBytes() const {
    return clusterSize;
  }

private:
  uint32_t *firstSector = nullptr;  // by page; 0: not in one piece (PSRAM)
  uint32_t pageCount = 0, pageSectors = 0, clusterSize = 0;
  int found = 0;
  uint8_t drive = 0;
};
