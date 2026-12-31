// The web app's rule for ROM names that are too long for the device (webapp/js/rom-names.js).
// Run: node --test tools/dev/webapp/rom-names.test.mjs
import test from "node:test";
import assert from "node:assert/strict";
import { pathFits, nameRoom, PATH_BYTES, PATH_BYTES_EARLIER } from "../../../webapp/js/rom-names.js";

const PASTEL = "TMGC Meets Pastel (fw_tg18_jp_v055_2019-03-10)_english.bin";   // the name a tester's device did not list, 30 December 2026

test("the longest path fits, one byte more does not", () => {
  for (const most of [PATH_BYTES, PATH_BYTES_EARLIER]) {
    assert.equal(pathFits("/roms/" + "a".repeat(most - 10) + ".bin", most), true);
    assert.equal(pathFits("/roms/" + "a".repeat(most - 9) + ".bin", most), false);
  }
});

test("the English Meets Pastel's own name fits, but not on a device from before 0.9.12", () => {
  assert.equal(pathFits("/roms/Meets/" + PASTEL), true);
  assert.equal(pathFits("/roms/" + PASTEL, PATH_BYTES_EARLIER), false);
});

test("the device counts bytes: an accented or Japanese letter takes more than one", () => {
  assert.equal(pathFits("/roms/" + "\u305f".repeat(17) + ".bin", 63), true);    // 6 + 51 + 4 = 61
  assert.equal(pathFits("/roms/" + "\u305f".repeat(18) + ".bin", 63), false);   // 64
});

test("the room for a name is what the folder and the ending leave", () => {
  assert.equal(nameRoom("/roms", ".bin"), 117);
  assert.equal(nameRoom("/roms", ".bin", 63), 53);
  assert.equal(nameRoom("/roms/Plus Color", ".bin", 63), 42);
  assert.equal(nameRoom("/", ".bin.sav", 63), 54);
});
