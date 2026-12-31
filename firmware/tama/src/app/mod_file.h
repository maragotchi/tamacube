// A mod file (/mods/*.tmod on the card): small changes to a game, made in memory when the game starts, never in the game's file.
// docs/MODS.md has the format. This part knows the file and the loaded game, nothing of the board: the PC tests compile it as it is
// (tools/dev/mods/mod_file_test.py). card_mods.cpp does the rest: the card, the switches, the menu.
//
// A file holds no byte of the game it changes: where the game's own bytes matter, it has their CRC-32.
#pragma once
#include <stdint.h>
#include <string.h>

constexpr uint32_t MOD_HEADER_BYTES = 160, MOD_VARIANT_BYTES = 24, MOD_ENTRY_BYTES = 12;
constexpr uint32_t MOD_HEAD_MAX = 16 * 1024;     // header and tables
constexpr uint32_t MOD_BUDGET = 256 * 1024;      // for all mods of a running game together: their data and the 64 KB pieces they fill
constexpr int MOD_VARIANTS_MAX = 8;              // versions of a game (Japanese, English ...) one file can serve
constexpr uint32_t MOD_PIECE = 65536;            // the game is held in pieces of this size (ROM_GRAN_SIZE)
constexpr int MOD_PIECES = 128;

struct ModHeader {
  char name[28], author[28], about[48], version[12];
  uint32_t headBytes, bodyBytes, dataCrc;
  int variants;
};

enum ModFit : uint8_t {
  MOD_FITS,
  MOD_OTHER_GAME,   // made for another game, or another version of this one
  MOD_CLASHES,      // the right game, but the bytes it would change are not the ones it knows (a patched game), or another mod changes them
  MOD_SAVE_AREA,    // it would change where the game saves
  MOD_NO_ROOM,
  MOD_BROKEN,       // not a mod file, or a damaged one
  MOD_NO_COPY,      // the copy of the game before its first mod did not work out
};

// The loaded game, as romcard.cpp leaves it.
struct ModGame {
  uint8_t **pieces;           // MOD_PIECES of them
  const char *device;         // core/device.c, "meets" for the Meets, On and Some
  uint32_t bytes;             // of the whole game
  const uint8_t *blank;       // the piece all erased ones share
  const uint8_t *roLo, *roHi; // pieces in here lie in the chip's own flash: copied before a change
  bool (*pagedPiece)(int piece);  // held page by page (the save area of a Meets): not to be changed
  // The 4 KB page at `offset` as the game's file has it, where a mod in use has changed it in memory; else nullptr. A mod is always held
  // against the original: another one may have changed the very code that says which game this is.
  const uint8_t *(*original)(uint32_t offset);
};

inline uint32_t modU32(const uint8_t *p) {
  return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}
inline uint32_t modU16(const uint8_t *p) {
  return p[0] | p[1] << 8;
}

// CRC-32 as zlib has it. Four bits at a time: 64 bytes of table.
inline uint32_t modCrc(uint32_t crc, const uint8_t *p, uint32_t n) {
  static const uint32_t T[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
                                 0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
  crc = ~crc;
  while (n--) {
    crc ^= *p++;
    crc = crc >> 4 ^ T[crc & 15];
    crc = crc >> 4 ^ T[crc & 15];
  }
  return ~crc;
}

// Where the games keep their saves: a mod must not go there (seen in the pages the board wrote, in every log up to 29 December). Games also
// rewrite whole 64 KB blocks around a download; for those modCleanPage puts the game's own bytes back.
inline bool modInSaveArea(const char *device, uint32_t at, uint32_t n) {
  struct Area {
    const char *device;
    uint32_t from, to;
  };
  static const Area AREAS[] = {{"ps", 0, 0x20000},          {"4u", 0, 0x20000},           {"4u-plain", 0, 0x20000},
                               {"idl", 0, 0x20000},         {"idl-15", 0, 0x20000},       {"idl-spacey", 0, 0x20000},
                               {"id", 0x3D0000, 0x400000},  {"id-melody", 0x3D0000, 0x400000}, {"plus-color", 0x3F0000, 0x400000},
                               {"plus-color-hexa", 0x3F0000, 0x400000}, {"mix", 0x7F0000, 0x800000}, {"meets", 0x570000, 0x800000}};
  for (const Area &a : AREAS)
    if (!strcmp(a.device, device))
      return at < a.to && at + n > a.from;
  return true;  // a game nobody looked at: no changes at all
}
inline bool modGameSupported(const char *device) {
  return device && !modInSaveArea(device, 0x200000, 1);
}

// Text for the menu's font and for one line over the serial port: printable, and ended.
inline bool modText(const uint8_t *from, char *to, uint32_t bytes, bool needed) {
  memcpy(to, from, bytes);
  uint32_t n = 0;
  while (n < bytes && to[n]) {
    if (to[n] < 32 || to[n] > 126 || to[n] == '|')
      return false;
    n++;
  }
  return n < bytes && (n || !needed);
}

// Reads the header and checks every table in `head`, the file's first min(fileBytes, MOD_HEAD_MAX) bytes. After it, nothing in the tables
// needs another look: each entry lies in one piece, the changes are in order, and their data is exactly the rest of the body.
inline bool modParse(const uint8_t *head, uint32_t have, uint32_t fileBytes, ModHeader *h) {
  if (have < MOD_HEADER_BYTES || memcmp(head, "TMOD", 4) || head[4] != 1 || modU16(head + 6))
    return false;
  h->variants = head[5];
  h->headBytes = modU32(head + 8);
  h->bodyBytes = modU32(head + 12);
  h->dataCrc = modU32(head + 16);
  if (!modText(head + 20, h->name, sizeof h->name, true) || !modText(head + 48, h->author, sizeof h->author, true) ||
      !modText(head + 76, h->about, sizeof h->about, false) || !modText(head + 124, h->version, sizeof h->version, false))
    return false;
  if (h->variants < 1 || h->variants > MOD_VARIANTS_MAX || h->headBytes > have || h->headBytes < MOD_HEADER_BYTES || h->bodyBytes <= h->headBytes ||
      h->bodyBytes - h->headBytes > MOD_BUDGET || fileBytes != h->bodyBytes)
    return false;
  uint32_t at = MOD_HEADER_BYTES, data = h->headBytes;
  for (int v = 0; v < h->variants; v++) {
    if (at + MOD_VARIANT_BYTES > h->headBytes)
      return false;
    const uint8_t *p = head + at;
    char device[16];
    const uint32_t checks = modU16(p + 16), changes = modU16(p + 18);
    if (!modText(p, device, sizeof device, true) || !checks || checks > 8 || !changes || modU32(p + 20) != data)
      return false;
    at += MOD_VARIANT_BYTES;
    if ((checks + changes) * MOD_ENTRY_BYTES > h->headBytes - at)
      return false;
    uint32_t end = 0;
    for (uint32_t i = 0; i < checks + changes; i++, at += MOD_ENTRY_BYTES) {
      const uint32_t offset = modU32(head + at), n = modU32(head + at + 4);
      if (!n || n > MOD_PIECE || offset >= MOD_PIECE * MOD_PIECES || offset / MOD_PIECE != (offset + n - 1) / MOD_PIECE || (i < checks && n < 256))
        return false;
      if (i < checks)
        continue;
      if (offset < end || n > h->bodyBytes - data)
        return false;
      end = offset + n;
      data += n;
    }
  }
  return at == h->headBytes && data == h->bodyBytes;
}

// One version's tables, found by modMatch.
struct ModMatch {
  const uint8_t *changes;  // in `head`
  uint32_t count, dataAt, dataBytes;
  uint32_t newPieces;      // pieces that need memory of their own before they can be changed
  uint32_t cost() const { return dataBytes + newPieces * MOD_PIECE; }
};

inline bool modPieceShared(const ModGame &g, uint32_t piece) {
  const uint8_t *p = g.pieces[piece];
  return !p || p == g.blank || (g.roHi && p >= g.roLo && p < g.roHi);
}

inline bool modBytesAre(const ModGame &g, const uint8_t *entry) {
  const uint32_t offset = modU32(entry), n = modU32(entry + 4), piece = offset / MOD_PIECE;
  if (offset + n > g.bytes || !g.pieces[piece] || (g.pagedPiece && g.pagedPiece((int)piece)))
    return false;
  uint32_t crc = 0;
  for (uint32_t at = offset; at < offset + n;) {
    const uint32_t page = at & ~4095u, end = page + 4096 < offset + n ? page + 4096 : offset + n;
    const uint8_t *kept = g.original ? g.original(page) : nullptr;
    crc = modCrc(crc, kept ? kept + (at - page) : g.pieces[piece] + at % MOD_PIECE, end - at);
    at = end;
  }
  return crc == modU32(entry + 8);
}

// Which version in the file is the loaded game, and can its changes be made? Changes nothing.
inline ModFit modMatch(const uint8_t *head, const ModHeader &h, const ModGame &g, ModMatch *m) {
  uint32_t at = MOD_HEADER_BYTES;
  for (int v = 0; v < h.variants; v++) {
    const uint8_t *p = head + at;
    const uint32_t checks = modU16(p + 16), changes = modU16(p + 18);
    const uint8_t *entries = p + MOD_VARIANT_BYTES;
    at += MOD_VARIANT_BYTES + (checks + changes) * MOD_ENTRY_BYTES;
    if (strcmp((const char *)p, g.device))
      continue;
    bool same = true;
    for (uint32_t i = 0; i < checks && same; i++)
      same = modBytesAre(g, entries + i * MOD_ENTRY_BYTES);
    if (!same)
      continue;
    *m = {entries + checks * MOD_ENTRY_BYTES, changes, modU32(p + 20), 0, 0};
    uint32_t last = MOD_PIECES;
    for (uint32_t i = 0; i < changes; i++) {
      const uint8_t *e = m->changes + i * MOD_ENTRY_BYTES;
      const uint32_t offset = modU32(e), n = modU32(e + 4), piece = offset / MOD_PIECE;
      if (modInSaveArea(g.device, offset, n) || (g.pagedPiece && g.pagedPiece((int)piece)))
        return MOD_SAVE_AREA;
      if (!modBytesAre(g, e))
        return MOD_CLASHES;
      m->dataBytes += n;
      if (piece != last && modPieceShared(g, piece))
        m->newPieces++;
      last = piece;
    }
    return MOD_FITS;
  }
  return MOD_OTHER_GAME;
}

// Do two mods change the same byte? Both lists are in order.
inline bool modOverlap(const ModMatch &a, const ModMatch &b) {
  for (uint32_t i = 0, k = 0; i < a.count && k < b.count;) {
    const uint8_t *x = a.changes + i * MOD_ENTRY_BYTES, *y = b.changes + k * MOD_ENTRY_BYTES;
    if (modU32(x) + modU32(x + 4) <= modU32(y))
      i++;
    else if (modU32(y) + modU32(y + 4) <= modU32(x))
      k++;
    else
      return true;
  }
  return false;
}

// Makes the changes. `data`: the bytes of this version (m.dataBytes of them). All or nothing: the memory is taken first, and given back
// when there is not enough.
inline bool modApply(const ModGame &g, const ModMatch &m, const uint8_t *data, uint8_t *(*take)(uint32_t bytes), void (*give)(uint8_t *)) {
  uint8_t *fresh[MOD_BUDGET / MOD_PIECE];
  uint32_t have = 0;
  if (m.newPieces > sizeof fresh / sizeof fresh[0])
    return false;  // (more than all mods together may take)
  while (have < m.newPieces) {
    if (!(fresh[have] = take(MOD_PIECE))) {
      while (have)
        give(fresh[--have]);
      return false;
    }
    have++;
  }
  for (uint32_t i = 0; i < m.count; i++) {
    const uint8_t *e = m.changes + i * MOD_ENTRY_BYTES;
    const uint32_t offset = modU32(e), n = modU32(e + 4), piece = offset / MOD_PIECE;
    if (modPieceShared(g, piece)) {
      uint8_t *own = fresh[--have];
      if (g.pieces[piece])
        memcpy(own, g.pieces[piece], MOD_PIECE);
      else
        memset(own, 0xFF, MOD_PIECE);
      g.pieces[piece] = own;
    }
    memcpy(g.pieces[piece] + offset % MOD_PIECE, data, n);
    data += n;
  }
  return true;
}

// A page of the game on its way to the card. Where it still has a mod's byte, the byte the card holds stays; every other byte is the
// game's own. `page` (4 KB): the game's page, corrected in place; `stored`: the card's. `m.changes` and `data` as in modApply.
// True when the page has a change of this mod in it.
inline bool modTouchesPage(const ModMatch &m, uint32_t offset) {
  for (uint32_t i = 0; i < m.count; i++) {
    const uint8_t *e = m.changes + i * MOD_ENTRY_BYTES;
    if (modU32(e) < offset + 4096 && modU32(e) + modU32(e + 4) > offset)
      return true;
  }
  return false;
}
inline void modCleanPage(const ModMatch &m, const uint8_t *data, uint32_t offset, const uint8_t *stored, uint8_t *page) {
  for (uint32_t i = 0; i < m.count; i++) {
    const uint8_t *e = m.changes + i * MOD_ENTRY_BYTES;
    const uint32_t from = modU32(e), n = modU32(e + 4);
    const uint32_t a = from > offset ? from : offset, b = from + n < offset + 4096 ? from + n : offset + 4096;
    for (uint32_t at = a; at < b; at++)
      if (page[at - offset] == data[at - from])
        page[at - offset] = stored[at - offset];
    data += n;
  }
}
