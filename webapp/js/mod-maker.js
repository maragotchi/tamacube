// Makes a mod file (.tmod) from a game and a changed copy of it: the same bytes as tools/mod_tool.py make. No page in here (make-mod.js is it).
// Another game, a new limit or a new place for saves: change both, and mod_file.h.
import { crc32 } from "./checksums.js";

const PIECE = 65536, PAGE = 4096, BUDGET = 256 * 1024, HEAD_MAX = 16 * 1024, HEADER = 160, SMALL_COST = 32 * 1024;
export const MOD_VERSIONS_MAX = 8;
// reset vector: [device, title, where the vector is, where the game's flash begins]
export const MOD_GAMES = new Map([
  [0x024FDFE6, ["ps", "P's", 0x400000, 0x2000000]], [0x024CA8FE, ["idl", "iD L", 0x400000, 0x2000000]],
  [0x024CAA72, ["idl", "iD L E", 0x400000, 0x2000000]], [0x024CA942, ["idl", "iD", 0x400000, 0x2000000]],
  [0x024BD18A, ["idl-15", "iD L 15th", 0x400000, 0x2000000]], [0x024C14F6, ["idl-spacey", "Spacey", 0x400000, 0x2000000]],
  [0x024F6256, ["4u", "4U+", 0x400000, 0x2000000]], [0x024C680A, ["4u-plain", "4U", 0x400000, 0x2000000]],
  [0x00C907FA, ["id", "iD", 0, 0xC00000]], [0x00C939EA, ["id-melody", "iD Melody", 0, 0xC00000]],
  [0x00C2F0EC, ["plus-color", "Plus Color", 0, 0xC00000]], [0x00C4215E, ["plus-color-hexa", "Hexagontchi", 0, 0xC00000]],
  [0x02119334, ["mix", "m!x 20th", 0, 0x2000000]], [0x0211C794, ["mix", "m!x Dream V1", 0, 0x2000000]],
  [0x0211DC7C, ["mix", "m!x Dream V2", 0, 0x2000000]],
  [0x02131190, ["mix", "m!x Gift", 0, 0x2000000]], [0x02112D94, ["mix", "m!x Melody", 0, 0x2000000]],
  [0x0211D2D8, ["mix", "m!x Sanrio", 0, 0x2000000]], [0x02112D78, ["mix", "m!x Spacy", 0, 0x2000000]],
]);
const MEETS_WORD = 0x49495053;
const EARLY = [0, 0x20000];
const SAVES = {
  ps: EARLY, "4u": EARLY, "4u-plain": EARLY, idl: EARLY, "idl-15": EARLY, "idl-spacey": EARLY,
  id: [0x3D0000, 0x400000], "id-melody": [0x3D0000, 0x400000], "plus-color": [0x3F0000, 0x400000], "plus-color-hexa": [0x3F0000, 0x400000],
  mix: [0x7F0000, 0x800000], meets: [0x570000, 0x800000],
};
const FOUR_MB = new Set(["id", "id-melody", "plus-color", "plus-color-hexa"]);

const blank = (data, at, size) => {
  for (let i = at; i < at + size; i++) if (data[i] !== 0xFF) return false;
  return true;
};

// {data, device, title, code}: which game a file is; throws when mods cannot be made for it.
export function readGame(data, name) {
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  for (const at of [0x400000, 0]) {
    if (at + 4 > data.length) continue;
    const word = view.getUint32(at, true);
    if (word === MEETS_WORD && at === 0) return { data, device: "meets", title: "Meets, On or Some", code: 0 };
    const game = MOD_GAMES.get(word);
    if (game && game[2] === at) return { data: FOUR_MB.has(game[0]) ? data.subarray(0, 0x400000) : data, device: game[0], title: game[1], code: word - game[3] };
  }
  throw new Error(`${name} is not a game you can make mods for.`);
}

// [[offset, length]] of the bytes that differ, each inside one 64 KB piece.
function differences(old, now, [lo, hi]) {
  const runs = [];
  let last = null;
  for (let i = 0; i < old.length; i++) {
    if (old[i] === now[i]) continue;
    if (i >= lo && i < hi) throw new Error("The saves in these two files are different. Start again from one file, and don't play it before you make the mod.");
    if (last && i - last[1] <= 4 && Math.floor(i / PIECE) === Math.floor(last[0] / PIECE)) last[1] = i + 1;
    else runs.push(last = [i, i + 1]);
  }
  return runs.map(([a, b]) => [a, b - a]);
}

// One version of the game: what its two files differ in, with the checksums that tell the device it is this game.
export function modVersion(original, changed) {
  const { data: old, device, title, code } = original, now = changed.data;
  if (device !== changed.device || code !== changed.code || old.length !== now.length) throw new Error("These two files are not the same game.");
  const saves = SAVES[device], changes = differences(old, now, saves);
  if (!changes.length) throw new Error("These two files are the same.");
  const pieces = new Set(changes.map(([a]) => Math.floor(a / PIECE)));
  if (device === "meets") {
    for (const piece of pieces) {   // from 3 MB up the device keeps a piece that is not full as single pages: no mod goes there
      if (piece < 0x30) continue;
      let empty = 0;
      for (let at = piece * PIECE; at < (piece + 1) * PIECE; at += PAGE) empty += blank(old, at, PAGE);
      if (empty && empty < PIECE / PAGE) throw new Error(`A mod can't change this part of a Meets, On or Some (${(piece * PIECE).toString(16)} to ${((piece + 1) * PIECE - 1).toString(16)}).`);
    }
  }
  const checks = [[code - code % PAGE, PAGE]];   // the start-up code, and the surroundings of the first changes
  for (const [offset] of changes) {
    if (checks.length >= 8) break;
    const at = offset - offset % 256;
    if (at + 256 > old.length || (at < saves[1] && at + 256 > saves[0]) || checks.some(([a, n]) => a === at && n === 256)) continue;
    let clear = 0;
    for (let i = at; i < at + 256; i++) clear += old[i] === 0xFF;
    if (clear < 200) checks.push([at, 256]);
  }
  const all = [...checks, ...changes], entries = new Uint8Array(all.length * 12), view = new DataView(entries.buffer);
  all.forEach(([a, n], i) => [a, n, crc32(old.subarray(a, a + n))].forEach((v, k) => view.setUint32(i * 12 + k * 4, v, true)));
  const bytes = changes.reduce((sum, [, n]) => sum + n, 0), data = new Uint8Array(bytes);
  let at = 0;
  for (const [a, n] of changes) { data.set(now.subarray(a, a + n), at); at += n; }
  return { device, title, checks: checks.length, changes: changes.length, bytes, entries, data, fills: [...pieces].filter((p) => blank(old, p * PIECE, PIECE)).length };
}

function putText(into, at, size, text, what) {
  if (!/^[ -{}~]*$/.test(text)) throw new Error(`${what} can't have accents, emoji or |.`);
  if (text.length >= size) throw new Error(`${what} can be ${size - 1} characters at most.`);
  for (let i = 0; i < text.length; i++) into[at + i] = text.charCodeAt(i);
}

// {file, big}: the mod file's bytes; big: more than the largest games have room for.
export function makeMod(versions, { name, author, about = "", version = "1.0" }) {
  const headBytes = HEADER + versions.reduce((sum, v) => sum + 24 + v.entries.length, 0), dataBytes = versions.reduce((sum, v) => sum + v.data.length, 0);
  if (headBytes > HEAD_MAX) throw new Error(`There are too many separate changes (${versions.reduce((sum, v) => sum + v.changes, 0)}). About 1300 fit.`);
  const fills = Math.max(...versions.map((v) => v.fills)), cost = fills * PIECE + headBytes + dataBytes;
  const over = Math.max(dataBytes - BUDGET, cost - BUDGET - HEAD_MAX);   // (each empty part of the game it fills costs 64 KB)
  if (over > 0) throw new Error(`This mod exceeds allowed memory by ${Math.ceil(over / 1024)} KB and will crash games. Please reduce its size.`);
  const file = new Uint8Array(headBytes + dataBytes), view = new DataView(file.buffer);
  putText(file, 0, 5, "TMOD", "");
  file[4] = 1;
  file[5] = versions.length;
  putText(file, 20, 28, name, "Name");
  putText(file, 48, 28, author, "Made by");
  putText(file, 76, 48, about, "Brief Description");
  putText(file, 124, 12, version, "Version");
  let at = HEADER, dataAt = headBytes;
  for (const v of versions) {
    putText(file, at, 16, v.device, "");
    view.setUint16(at + 16, v.checks, true);
    view.setUint16(at + 18, v.changes, true);
    view.setUint32(at + 20, dataAt, true);
    file.set(v.entries, at + 24);
    file.set(v.data, dataAt);
    at += 24 + v.entries.length;
    dataAt += v.data.length;
  }
  view.setUint32(8, headBytes, true);
  view.setUint32(12, file.length, true);
  view.setUint32(16, crc32(file.subarray(headBytes)), true);
  return { file, big: cost > SMALL_COST };
}
