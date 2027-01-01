// What a download is, told from the file itself, for Load DLC (dlc.js) and for Upload ROM (files.js), which sends such files there.
// A TamaSma Card is its whole flash chip (tools/smart_cards.py): one of these sizes, with this text at byte 16. Its name is the file's, tidied.
const SMART_MAGIC = "BANDAINTPD_0_0_0TAMASUMA_TIM0000";
const SMART_SIZES = new Set([0x20000, 0x40000, 0x80000, 0x100000, 0x200000, 0x400000]);
export async function isSmartCard(file) {
  if (!SMART_SIZES.has(file.size)) return false;
  const head = new Uint8Array(await file.slice(0x10, 0x10 + SMART_MAGIC.length).arrayBuffer());
  return String.fromCharCode(...head) === SMART_MAGIC;
}

function checksumOk(b, length) {
  if (length < 3) return false;
  let sum = 0;
  for (let i = 0; i < length - 2; i++) sum += b[i];
  return (sum & 0xffff) === ((b[length - 2] << 8) | b[length - 1]);
}
function find(data, needle, from = 0) {
  outer: for (let i = from; i <= data.length - needle.length; i++) {
    for (let k = 0; k < needle.length; k++) if (data[i + k] !== needle[k]) continue outer;
    return i;
  }
  return -1;
}
const TAMAGO = [0x54, 0x41, 0x4d, 0x41, 0x47, 0x4f];
// Whether a file is a record from its first byte on, as the .bin and .txt ones are.
export const isRecord = (data) => find(data.subarray(0, 6), TAMAGO) === 0;
// The record inside a download, or null.
export function declaredLength(r) {
  const n = r.length >= 0x4c ? ((r[0x48] << 24) | (r[0x49] << 16) | (r[0x4a] << 8) | r[0x4b]) >>> 0 : 0;
  return n >= 0x60 && n <= r.length ? n : 0;
}
// A P's stamp card, by its three stamps: most cards that go round were put into English without a new sum (firmware dlc.cpp stampCardOk).
function stampCardOk(r) {
  if (r[0x4e] !== 0x81 || r[0x50] !== 0x52 || r[0x51] !== 0x03) return false;
  for (let i = 0, from = 0x60; i < 3; i++) {
    const at = find(r, TAMAGO, from);
    const stamp = at < 0 ? null : r.subarray(at), n = stamp ? declaredLength(stamp) : 0;
    if (!n || !checksumOk(stamp, n)) return false;
    from = at + n;
  }
  return true;
}
export function extract(data) {
  let blob;
  if (isRecord(data)) blob = data;
  else {
    const eoi = find(data, [0xff, 0xd9]);
    const at = find(data, TAMAGO, eoi >= 0 ? eoi + 2 : 0);
    if (at < 0) return null;
    blob = data.subarray(at);
  }
  const declared = declaredLength(blob);
  if (declared && (checksumOk(blob, declared) || stampCardOk(blob.subarray(0, declared)))) return blob.subarray(0, declared);
  for (let slack = 0; slack <= 16; slack++) {
    const c = blob.length - slack;
    if (c >= 0x60 && c >= declared && checksumOk(blob, c)) return blob.subarray(0, c);
  }
  return null;
}

// A Deco Pierce read out whole (.bin): the pierce's chip, 256 KB, nothing until 0x1000, a header there and from 0x2000 its downloads
// one after another. It goes to the card as it is: the device plugs it in and the P's links it itself, from PIERCE in its connection
// menu, which brings the whole pierce (firmware dlc.h; 9 December). The device's own test: a download's record just past 0x2000.
export async function isPierceChip(file) {
  if (file.size < 0x3000 || file.size > 0x100000) return false;
  return find(new Uint8Array(await file.slice(0x1000, 0x4000).arrayBuffer()), TAMAGO) >= 0;
}

// A Tama-Go figure begins as the device's own test wants it (firmware tamago.cpp looksLikeFigure). Two games begin so too: the Tama-Go's
// and the Friends', known by their sizes.
const TAMAGO_GAME_SIZES = new Set([0xa0000, 0xc0000]);
async function isFigure(file) {
  if (file.size < 0x40 || TAMAGO_GAME_SIZES.has(file.size)) return false;
  const head = new Uint8Array(await file.slice(0, 3).arrayBuffer());
  return head[1] === 0xaa && head[2] === 0x55;
}

// What a file is that belongs under Load DLC, in words; null for anything else, a game above all.
const RECORD_MAX = 0x100000;   // (a download is far smaller; a game is not searched through)
export async function dlcKind(file) {
  if (/\.(jpe?g|png)$/i.test(file.name)) return file.size <= RECORD_MAX && extract(new Uint8Array(await file.arrayBuffer())) ? "DLC" : null;
  if (/\.txt$/i.test(file.name)) {   // the Meets and On's
    const data = file.size <= RECORD_MAX ? new Uint8Array(await file.arrayBuffer()) : new Uint8Array();
    return isRecord(data) && extract(data) ? "DLC" : null;
  }
  if (!/\.bin$/i.test(file.name)) return null;
  if (await isSmartCard(file)) return "a TamaSma Card";
  if (await isFigure(file)) return "a Tama-Go figure";
  const head = new Uint8Array(await file.slice(0, TAMAGO.length).arrayBuffer());
  if (find(head, TAMAGO) === 0 && file.size <= RECORD_MAX && extract(new Uint8Array(await file.arrayBuffer()))) return "DLC";
  return await isPierceChip(file) ? "a Deco Pierce" : null;
}
