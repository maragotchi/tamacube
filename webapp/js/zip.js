// A ZIP file with these files in it, stored as they are (a PNG picture does not get smaller). files: [{name, data}], data a Uint8Array.
import { crc32 } from "./checksums.js";

const UTF8_NAMES = 0x0800;

// Little-endian numbers one after the other: [[value, bytes], ...]
function numbers(list) {
  const out = new Uint8Array(list.reduce((sum, [, bytes]) => sum + bytes, 0));
  let at = 0;
  for (const [value, bytes] of list) for (let i = 0; i < bytes; i++) out[at++] = Math.floor(value / 2 ** (8 * i)) & 255;
  return out;
}

export function zip(files, when = new Date()) {
  const time = (when.getHours() << 11) | (when.getMinutes() << 5) | (when.getSeconds() >> 1);
  const date = ((when.getFullYear() - 1980) << 9) | ((when.getMonth() + 1) << 5) | when.getDate();
  const parts = [], directory = [];
  let at = 0;
  for (const { name, data } of files) {
    const letters = new TextEncoder().encode(name);
    const about = numbers([[20, 2], [UTF8_NAMES, 2], [0, 2], [time, 2], [date, 2], [crc32(data), 4], [data.length, 4], [data.length, 4], [letters.length, 2], [0, 2]]);
    directory.push(numbers([[0x02014b50, 4], [20, 2]]), about, numbers([[0, 2], [0, 2], [0, 2], [0, 4], [at, 4]]), letters);
    const file = [numbers([[0x04034b50, 4]]), about, letters, data];
    parts.push(...file);
    at += file.reduce((sum, part) => sum + part.length, 0);
  }
  const length = directory.reduce((sum, part) => sum + part.length, 0);
  const end = numbers([[0x06054b50, 4], [0, 2], [0, 2], [files.length, 2], [files.length, 2], [length, 4], [at, 4], [0, 2]]);
  return new Blob([...parts, ...directory, end], { type: "application/zip" });
}
