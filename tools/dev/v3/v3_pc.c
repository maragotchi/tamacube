/* v3_pc.c: runs src/tamago/v3_core.c on the PC. v3_pc ROM seconds [keys "t:bit,..."] [state-in] [state-out]
 * Writes frames.bin (32x30 dots + 10 icons, every 0.25 s) and prints tones. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../../firmware/tama/src/tamago/v3_core.h"
static uint8_t rom[V3_ROM_SIZE];
static V3 t;
static void tone(V3 *v, int ch, uint32_t hz, uint8_t vol) { if (getenv("TONES")) printf("[tone] %.3f ch%d %u Hz vol %u\n", v->cycles / 4e6, ch, hz, vol); }
int main(int argc, char **argv)
{
    FILE *f = fopen(argv[1], "rb"); if (!f) return 1; fread(rom, 1, sizeof rom, f); fclose(f);
    double secs = atof(argv[2]); const char *kp = argc > 3 ? argv[3] : "";
    v3_init(&t, rom); t.on_tone = tone;
    if (argc > 4 && strcmp(argv[4], "-")) { FILE *s = fopen(argv[4], "rb"); static uint8_t b[8192]; size_t n = fread(b, 1, sizeof b, s); fclose(s); printf("load %d\n", v3_state_load(&t, b, (uint32_t)n)); t.rom = rom; t.on_tone = tone; }
    FILE *ff = fopen("frames.bin", "wb");
    double kt = -1, kup = -1; int kb = 0; uint64_t start = t.cycles;
    for (uint64_t n = 0; (t.cycles - start) < secs * 4e6; n++) {
        double now = (t.cycles - start) / 4e6;
        if (kt < 0 && *kp) { kt = atof(kp); const char *c = strchr(kp, ':'); kb = c ? atoi(c + 1) : 0; kp = strchr(kp, ','); kp = kp ? kp + 1 : ""; }
        if (kt >= 0 && now >= kt) { v3_set_keys(&t, (uint8_t)(1 << kb)); kup = now + (getenv("KEYHOLD") ? atof(getenv("KEYHOLD")) : 0.25); kt = -1; }
        if (kup >= 0 && now >= kup) { v3_set_keys(&t, 0); kup = -1; }
        static double nextFrame = 0.25;
        v3_run(&t, getenv("JITTER") ? 400 + (uint32_t)(rand() % 20000) : 40000);   /* 10 ms passes; JITTER: uneven 0.1-5 ms ones, as the board's */
        if ((t.cycles - start) / 4e6 >= nextFrame) { nextFrame += 0.25; uint8_t px[V3_LCD_W * V3_LCD_H + V3_ICONS]; v3_render(&t, px); v3_icons(&t, px + V3_LCD_W * V3_LCD_H); fwrite(px, 1, sizeof px, ff); }
        if (t.crashed) { printf("crash op %02X at %04X\n", t.crash_op, t.crash_pc); break; }
    }
    fclose(ff);
    printf("done %.1f s, %llu instr, sleeping %d\n", (t.cycles - start) / 4e6, (unsigned long long)t.instr, v3_sleeping(&t));
    if (argc > 5) { static uint8_t b[8192]; v3_state_save(&t, b); FILE *s = fopen(argv[5], "wb"); fwrite(b, 1, v3_state_size(), s); fclose(s); printf("state %u bytes\n", v3_state_size()); }
    return 0;
}
