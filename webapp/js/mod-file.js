// A mod file (.tmod): the changes to a game that somebody made (docs/MODS.md has the format, firmware/tama/src/app/mod_file.h reads it on the
// device, tools/mod_tool.py makes it). The page looks through it before it is sent; the device looks again.
import { crc32 } from "./checksums.js";

export const MOD_MAX_BYTES = (256 + 16) * 1024, MODS_MAX = 8;
const TITLES = { ps: "P's", "4u-plain": "4U", "4u": "4U+", idl: "iD L", "idl-15": "iD L 15th", "idl-spacey": "Spacey", id: "iD", "id-melody": "iD Melody", "plus-color": "Plus Color", "plus-color-hexa": "Hexagontchi", mix: "m!x", meets: "Meets, On and Some" };

// "4U and 4U+", "P's, Meets, On and Some"
export function modGames(devices) {
  const order = Object.keys(TITLES), names = [...new Set(devices)].sort((a, b) => order.indexOf(a) - order.indexOf(b)).map((d) => TITLES[d] || d), last = names.pop();
  return names.length ? names.join(", ") + (last.includes(" and ") ? ", " : " and ") + last : last;
}

// {name, author, about, version, devices}; throws what is wrong, for the player.
export function readMod(data) {
  const view = new DataView(data.buffer, data.byteOffset, data.byteLength);
  if (data.length < 160 || String.fromCharCode(...data.subarray(0, 4)) !== "TMOD") throw new Error("This is not a Tamacube mod. A mod's file name ends in .tmod.");
  if (data[4] !== 1) throw new Error("This mod is made for a newer version of Tamacube.");
  if (data.length > MOD_MAX_BYTES) throw new Error("This mod is too big: at most 256 KB fit.");
  const damaged = new Error("This mod is damaged. Download it again.");
  const headBytes = view.getUint32(8, true), bodyBytes = view.getUint32(12, true);
  if (bodyBytes !== data.length || headBytes < 160 || headBytes >= bodyBytes || crc32(data.subarray(headBytes)) !== view.getUint32(16, true)) throw damaged;
  const text = (at, size) => {
    const bytes = data.subarray(at, at + size), end = bytes.indexOf(0);
    if (end < 0 || bytes.subarray(0, end).some((c) => c < 32 || c > 126 || c === 124)) throw damaged;
    return String.fromCharCode(...bytes.subarray(0, end));
  };
  const mod = { name: text(20, 28), author: text(48, 28), about: text(76, 48), version: text(124, 12), devices: [] };
  let at = 160;
  for (let v = 0; v < data[5]; v++) {
    if (at + 24 > headBytes) throw damaged;
    mod.devices.push(text(at, 16));
    at += 24 + 12 * (view.getUint16(at + 16, true) + view.getUint16(at + 18, true));
  }
  if (!mod.name || !mod.author || !mod.devices.length || at !== headBytes) throw damaged;
  return mod;
}

export async function modSha(data) {
  return [...new Uint8Array(await crypto.subtle.digest("SHA-256", data))].map((b) => b.toString(16).padStart(2, "0")).join("");
}

// Where it goes on the card: its own name, in letters every card can hold.
export const modPath = (name) => `/mods/${name.replace(/[^A-Za-z0-9 _-]+/g, "").trim() || "mod"}.tmod`;
