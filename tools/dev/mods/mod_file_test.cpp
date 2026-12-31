// PC test of app/mod_file.h, run by mod_file_test.py. t GAME CHANGED/- DEVICE MOD [MOD2], or t fuzz GAME DEVICE MOD ROUNDS
#include "../../../firmware/tama/src/app/mod_file.h"
#include <stdio.h>
#include <stdlib.h>
#include <string>
#include <vector>
typedef std::vector<uint8_t> V;
static V rd(const char *p) { FILE *f = fopen(p, "rb"); if (!f) { printf("no %s\n", p); exit(2); } V v; fseek(f, 0, 2); v.resize(ftell(f)); rewind(f); fread(v.data(), 1, v.size(), f); fclose(f); return v; }
static int takeLeft = 99, taken = 0;
static uint8_t *take(uint32_t n) { if (!takeLeft) return nullptr; takeLeft--; taken++; uint8_t *p = (uint8_t *)malloc(n + 16); memset(p + n, 0xA5, 16); return p; }
static void give(uint8_t *p) { taken--; takeLeft++; free(p); }
static uint8_t *P[128]; static V blank(65536, 0xFF), stored;
static void load(const V &g) { stored = g; stored.resize(8 << 20, 0xFF); for (int i = 0; i < 128; i++) { if (P[i] && P[i] != blank.data()) free(P[i]); bool e = !memcmp(&stored[i * 65536], blank.data(), 65536); if (e) P[i] = blank.data(); else { P[i] = (uint8_t *)malloc(65536 + 16); memcpy(P[i], &stored[i * 65536], 65536); memset(P[i] + 65536, 0xA5, 16); } } }
static bool guards() { for (int i = 0; i < 128; i++) if (P[i] != blank.data()) for (int k = 0; k < 16; k++) if (P[i][65536 + k] != 0xA5) return false; for (uint8_t b : blank) if (b != 0xFF) return false; return true; }
struct M { V f; ModHeader h; ModMatch m; const uint8_t *data; };
static std::vector<M *> on; static const uint8_t *orig(uint32_t o) { for (M *x : on) if (modTouchesPage(x->m, o)) return &stored[o]; return nullptr; }
static ModGame G(const char *d, uint32_t n) { return {P, d, n, blank.data(), nullptr, nullptr, nullptr, orig}; }
static int bad = 0;
static void ok(bool c, const char *w) { if (!c) bad++; printf("  %s %s\n", c ? "ok  " : "FAIL", w); }
int main(int c, char **v) {
  if (!strcmp(v[1], "fuzz")) {
    V g = rd(v[2]), f = rd(v[4]); load(g); int rounds = atoi(v[5]), parsed = 0, fit = 0; srand(7);
    ModGame game = G(v[3], (uint32_t)g.size());
    for (int r = 0; r < rounds; r++) {
      V t = f; int n = 1 + rand() % 4;
      for (int k = 0; k < n; k++) { uint32_t head = modU32(&f[8]); uint32_t at = rand() % 3 ? rand() % (head < 400 ? head : 400) : (rand() * 32768u + rand()) % t.size(); t[at] = rand() % 2 ? rand() : (rand() % 2 ? 0xFF : t[at] ^ (1 << rand() % 8)); }
      if (!(rand() % 10)) t.resize(rand() % t.size());
      uint32_t have = t.size() < MOD_HEAD_MAX ? t.size() : MOD_HEAD_MAX; uint8_t *h = (uint8_t *)malloc(have + 1); memcpy(h, t.data(), have);
      ModHeader H; if (modParse(h, have, t.size(), &H)) { parsed++; ModMatch m; if (modMatch(h, H, game, &m) == MOD_FITS) { fit++; if (m.dataAt < H.headBytes || m.dataAt + m.dataBytes > H.bodyBytes) bad++; takeLeft = 99; if (m.cost() <= MOD_BUDGET + 4 * 65536) modApply(game, m, &t[m.dataAt], take, give); load(g); } }
      if (!guards()) bad++; free(h);
    }
    printf("fuzz: %d rounds, %d still read as mods, %d still fit, %d faults\n", rounds, parsed, fit, bad); return bad != 0;
  }
  V g = rd(v[1]), want = strcmp(v[2], "-") ? rd(v[2]) : V(); load(g); ModGame game = G(v[3], (uint32_t)g.size());
  for (int a = 4; a < c; a++) {
    M *x = new M; x->f = rd(v[a]); uint32_t have = x->f.size() < MOD_HEAD_MAX ? x->f.size() : MOD_HEAD_MAX;
    if (!modParse(x->f.data(), have, x->f.size(), &x->h)) { printf("  %s: BROKEN\n", v[a]); return 3; }
    ok(modCrc(0, &x->f[x->h.headBytes], x->h.bodyBytes - x->h.headBytes) == x->h.dataCrc, "data checksum");
    ModFit fit = modMatch(x->f.data(), x->h, game, &x->m); for (M *y : on) if (fit == MOD_FITS && modOverlap(x->m, y->m)) fit = MOD_CLASHES; printf("  '%s' by %s: fit %d, %u bytes, %u new pieces\n", x->h.name, x->h.author, fit, x->m.dataBytes, x->m.newPieces);
    if (fit != MOD_FITS) continue;
    x->data = &x->f[x->m.dataAt];
    if (x->m.newPieces) { takeLeft = x->m.newPieces - 1; ok(!modApply(game, x->m, x->data, take, give) && !taken, "out of memory: nothing kept"); takeLeft = 99; }
    ok(modApply(game, x->m, x->data, take, give), "applied"); on.push_back(x);
  }
  if (on.empty()) return 4;
  if (want.size()) { want.resize(8 << 20, 0xFF); bool e = true; for (int i = 0; i < 128; i++) e = e && !memcmp(P[i], &want[i * 65536], 65536); ok(e, "the game in memory is the changed file, byte for byte"); }
  auto clean = [&](uint32_t off, uint8_t *pg) { memcpy(pg, P[off >> 16] + (off & 0xF000), 4096); for (M *x : on) if (modTouchesPage(x->m, off)) modCleanPage(x->m, x->data, off, &stored[off], pg); };
  uint8_t pg[4096]; bool same = true; int touched = 0;
  for (uint32_t off = 0; off < 8u << 20; off += 4096) { clean(off, pg); if (memcmp(pg, &stored[off], 4096)) same = false; for (M *x : on) touched += modTouchesPage(x->m, off); }
  printf("  pages with changes: %d\n", touched); ok(same && touched, "every page goes to the card as the card has it");
  // the game writes beside a change, erases, and writes over a change
  const uint8_t *e = on[0]->m.changes; uint32_t o = modU32(e), n = modU32(e + 4), page = o & ~0xFFFu, by = (o & 0xFFF) ? o - 1 : o + n; uint8_t *mem = P[o >> 16] - 0 ;
  mem[by & 0xFFFF] ^= 0x5A; clean(page, pg); bool r = true; for (int i = 0; i < 4096; i++) r = r && pg[i] == (page + i == by ? (uint8_t)(stored[by] ^ 0x5A) : stored[page + i]); ok(r, "a byte the game wrote beside a change is saved, the rest stays");
  uint8_t own = 0x33; if (own == mem[o & 0xFFFF]) own = 0x44; mem[o & 0xFFFF] = own; clean(page, pg); ok(pg[o & 0xFFF] == own, "a byte the game wrote over a change is saved");
  memset(mem + (page & 0xFFFF), 0xFF, 4096); clean(page, pg); r = true; { for (int i = 0; i < 4096; i++) if (pg[i] != 0xFF) { bool mine = false; uint32_t at = page + i; for (uint32_t k = 0; k < on[0]->m.count; k++) { uint32_t a = modU32(e + 12 * k), l = modU32(e + 12 * k + 4); if (at >= a && at < a + l) mine = true; } if (!mine) r = false; } } ok(r, "an erased page is saved erased (outside the changes)");
  ok(guards(), "nothing written outside the pieces");
  printf(bad ? "FAILED %d\n" : "ALL OK\n", bad); return bad != 0;
}
