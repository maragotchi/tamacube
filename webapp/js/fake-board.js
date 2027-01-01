import { compareVersions, BORDERS_MOST, BORDERS_EARLIER } from "./board.js";
import { modSha, readMod } from "./mod-file.js";
import { pathFits, PATH_BYTES, PATH_BYTES_EARLIER } from "./rom-names.js";

// A board that is a list in memory, for trying the page without hardware: open the page with ?fake. Same methods as Board (board.js).
const TITLES = { "plus_color": ["Plus Color", "plus-color"], "ps_en": ["P's", "ps"], "idl": ["iD L E", "idl"], "meets": ["Meets", "meets"], "tamago": ["Tama-Go", "tamago"], "p1_japan": ["Classic", "e0c6"], "friends": ["Friends", "friends"] };

// A border file (borders.js): "TBDR", 480, 48, then the frame's four strips in RGB565, here stripes in two colours with a dot pattern.
function fakeBorder(n) {
  const SIZE = 480, FRAME = 48, hue = (n * 47) % 360;
  const rgb = (h, l) => { const f = (k) => { const a = 0.6 * Math.min(l, 1 - l), m = (k + h / 30) % 12; return l - a * Math.max(-1, Math.min(m - 3, 9 - m, 1)); }; return [f(0), f(8), f(4)].map((v) => Math.round(v * 255)); };
  const a = rgb(hue, 0.6), b = rgb((hue + 40) % 360, 0.35);
  const strips = [[0, 0, SIZE, FRAME], [0, SIZE - FRAME, SIZE, FRAME], [0, FRAME, FRAME, SIZE - 2 * FRAME], [SIZE - FRAME, FRAME, FRAME, SIZE - 2 * FRAME]];
  const out = new Uint8Array(8 + 2 * (2 * SIZE * FRAME + 2 * FRAME * (SIZE - 2 * FRAME)));
  out.set([0x54, 0x42, 0x44, 0x52, SIZE & 255, SIZE >> 8, FRAME, 0]);
  let o = 8;
  for (const [x0, y0, w, h] of strips) {
    for (let y = y0; y < y0 + h; y++) {
      for (let x = x0; x < x0 + w; x++) {
        const c = ((x + y) >> 4) % 2 ? a : b;
        const v = ((c[0] & 0xf8) << 8) | ((c[1] & 0xfc) << 3) | (c[2] >> 3);
        out[o++] = v & 255; out[o++] = v >> 8;
      }
    }
  }
  return out;
}

// A screenshot (screenshots.js): the game's name and the number on two colours, 384 x 384.
function fakeShot(game, n) {
  const canvas = document.createElement("canvas"), g = canvas.getContext("2d");
  canvas.width = canvas.height = 384;
  for (let y = 0; y < 8; y++) {
    for (let x = 0; x < 8; x++) {
      g.fillStyle = `hsl(${(n * 70 + game.length * 40) % 360} 60% ${(x + y) % 2 ? 62 : 55}%)`;
      g.fillRect(x * 48, y * 48, 48, 48);
    }
  }
  g.fillStyle = "#fff";
  g.font = "bold 40px system-ui, sans-serif";
  g.textAlign = "center";
  g.fillText(game, 192, 170);
  g.fillText(String(n), 192, 250);
  return Uint8Array.from(atob(canvas.toDataURL("image/png").split(",")[1]), (c) => c.charCodeAt(0));
}

export class FakeBoard {
  constructor() {
    this.version = "0.9.0";
    this.longestPath = new URLSearchParams(location.search).has("shortnames") ? PATH_BYTES_EARLIER : PATH_BYTES;   // ?fake&shortnames: a device from before 0.9.12
    this.built = "Dec  5 2026 12:00:00";
    this.builtFor = new URLSearchParams(location.search).get("device") === "lcd154" ? "LCD-1.54" : null;   // ?fake&device=lcd154: a 1.54; else one that does not say
    this.silentCard = new URLSearchParams(location.search).has("silentcard");   // ?fake&silentcard: no game, and the card never answers
    this.unreadableCard = new URLSearchParams(location.search).has("unreadable");   // ?fake&unreadable: no game, and a card the device cannot read
    this.app = new URLSearchParams(location.search).get("app");   // ?fake&app=pix (or smart): that app is running, not the Tamagotchi one
    this.noMods = new URLSearchParams(location.search).has("nomods");   // ?fake&nomods: a firmware from before the mods
    this.modsNow = { pet: false, ezgotchi: false, replay: false };
    this.modsOn = new Set();   // the added mods that are switched on, by their file's checksum
    this.modsUsed = new Set();
    this.waitingForRom = this.silentCard || this.unreadableCard;
    const want = new URLSearchParams(location.search).get("fake");   // ?fake=tamago: that game is the one playing
    this.playing = want ? `/${want}.bin` : { smart: "/smart.bin", pix: "/pix_party.bin" }[this.app] || "/plus_color.bin";
    this.files = new Map();
    const add = (path, size) => this.files.set(path, size);
    for (const [name, size] of [["plus_color", 4194304], ["ps_en", 8388608], ["idl", 8388608], ["meets", 8388608], ["tamago", 655360], ["p1_japan", 12288], ["friends", 786432]]) add(`/${name}.bin`, size);
    for (const name of ["tamago", "p1_japan", "friends"]) { add(`/${name}.sav`, 7160); add(`/${name}.sav2`, 7160); }
    for (const name of ["plus_color", "ps_en", "idl", "meets", "tamago"]) add(`/${name}.prv`, 32776);
    add("/smart.bin", 16777216); add("/smart.sav", 524288); add("/pix_party.bin", 16777216); add("/pix.sav", 65536); add("/pix_v3.bin", 16777216);   // the other apps' games
    add("/backups/idl/20261125.bin", 8388608);
    add("/dlc/Games/readme.txt", 200);
    add("/overlays/README", 287088);
    add("/overlays/act-led.dtbo", 589);
    add("/kernel.img", 6291456);
    add("/roms/Meets/ON Magic.bin", 8388608);
    add("/roms/not_a_game.bin", 4096);
    add("/roms/iD L/idl.bin.sav", 8388608);   // a tamaemu save: a game's flash under another name, a game to the board (board_games.h)
    this.finds = new URLSearchParams(location.search).has("folders");   // ?fake&folders: a 0.9.13 device, its Smart and Pix Party in folders
    if (this.finds) {
      this.version = "0.9.13";
      for (const [from, to] of [["/smart.bin", "/roms/Smart/My Smart.bin"], ["/pix_party.bin", "/roms/Pix/party.bin"]]) { add(to, this.files.get(from)); this.files.delete(from); }
    }
    this.borderLimit = compareVersions(this.version, "0.9.13") < 0 ? BORDERS_EARLIER : BORDERS_MOST;
    this.data = new Map();   // file contents where the page reads them back (the borders)
    const borderCount = Number(new URLSearchParams(location.search).get("borders") ?? 5);   // ?fake&borders=9: that many borders
    const names = ["Egg Yellow", "Egg Pink", "Blue Meets", "cherry blossoms", "Melon Soda", "rainbow", "Wonder Garden", "Red Hexa", "4U Classic", "Cow", "TMGCC White", "Some Purple"];
    for (let i = 0; i < borderCount; i++) {
      const path = `/borders/${i < names.length ? names[i] : `Border ${i + 1}`}.bdr`;
      this.data.set(path, fakeBorder(i));
      add(path, this.data.get(path).length);
    }
    const shotCount = Number(new URLSearchParams(location.search).get("shots") ?? 5);   // ?fake&shots=40: that many of the first game, fewer of the others
    for (const [game, count] of [["plus_color", shotCount], ["ONMagic", Math.ceil(shotCount / 2)], ["tamago", Math.min(1, shotCount)]]) {
      for (let n = 1; n <= count; n++) {
        const path = `/screenshots/${game}_${String(n).padStart(4, "0")}.png`;
        this.data.set(path, fakeShot(game, n));
        add(path, this.data.get(path).length);
      }
    }
    if (shotCount) { this.data.set("/screenshots/friends_0001.png", new Uint8Array(9)); add("/screenshots/friends_0001.png", 9); }   // not a picture
    if (new URLSearchParams(location.search).has("crash")) {   // ?fake&crash: it has crashed twice
      const one = (when, mods) => `Tamacube crash\nWhen: ${when}\nError: LoadProhibited\nReset: 4, core 1, after 421 s\nVersion: 0.9.11, build 0123456789abcdef\nApp: Tamagotchi\nDevice: 2.16\nGame: P's, ps.bin\nMods: ${mods}\nCalls: 42008d3e 42066bbf 42009883\n\n`;
      const log = new TextEncoder().encode(one("2026-12-29 12:41", "Modded title 1 (97680687)") + one("2026-12-28 09:10", "none"));
      this.data.set("/crashlog.txt", log);
      this.files.set("/crashlog.txt", log.length);
    }
    this.kinds = new Map();   // what each game file is (the real board reads it from the file's content, not its name)
    for (const path of this.files.keys()) {
      const name = path.split("/").pop().replace(/\.bin(\.sav)?$/i, "");
      if (/\.bin(\.sav)?$/i.test(path)) this.kinds.set(path, TITLES[name] || (path.startsWith("/roms/Meets/") ? ["ON Magic", "meets"] : null));
    }
    this.folders = new Set(["/backups", "/borders", "/screenshots", "/backups/idl", "/dlc", "/dlc/Games", "/overlays", "/roms", "/roms/iD L", "/roms/iD", "/roms/4U", "/roms/Plus Color", "/roms/P's", "/roms/Meets", "/roms/ON", "/roms/SOME", "/roms/Classic", "/roms/Tama-Go", "/roms/Friends"]);
  }

  async listAll(onEntry = () => {}) {
    if (this.unreadableCard) throw Object.assign(new Error("The device cannot read its microSD card."), { cardUnreadable: true });
    if (this.silentCard) throw new Error("The device did not list its card. It may need an update: see step 1.");
    const entries = [...this.folders].map((path) => ({ type: "dir", path, size: 0 })).concat([...this.files].map(([path, size]) => ({ type: "file", path, size })));
    entries.forEach(onEntry);
    return entries;
  }

  async list() {
    if (this.unreadableCard) return { nowPlaying: "none", nowPlayingPath: "", files: [], answered: true, counted: 0 };   // (the real device counts 0 games)
    if (this.silentCard) return { nowPlaying: "none", nowPlayingPath: "", files: [], answered: true, counted: null };
    if (new URLSearchParams(location.search).has("nolist")) return { nowPlaying: null, nowPlayingPath: null, files: [], answered: false };   // ?fake&nolist: the game list never comes
    const files = [];
    for (const [path, size] of this.files) {
      const known = pathFits(path, this.longestPath) ? this.kinds.get(path) || null : null;   // (the real device skips a longer path: board_games.h)
      if (/\.bin(\.sav)?$/i.test(path)) files.push({ path, size, game: known ? known[0] : null, device: known ? known[1] : null, app: this.finds && this.appOf(path) });
    }
    return { nowPlaying: this.playing.split("/").pop().replace(/\.bin$/i, ""), nowPlayingPath: this.playing, files, answered: true };
  }

  appOf(path) {
    if (!path.startsWith("/roms/")) return null;
    return /smart/i.test(path) && !this.files.has("/smart.bin") ? "smart" : /party/i.test(path) && !this.files.has("/pix_party.bin") ? "pix-party" : null;
  }

  async mods(command = "") {
    await new Promise((r) => setTimeout(r, 60));
    if (this.noMods) return null;
    if (command[0] === "1") this.modsNow.pet = command[1] === "1";
    else if (command[0] === "2") this.modsNow.ezgotchi = command[1] === "1";
    else if (command[0] === "3") this.modsNow.replay = command[1] === "1";
    return { ...this.modsNow };
  }

  // The added mods: as the real ones, but each fits when the running game is of its kind.
  async cardMods() {
    await new Promise((r) => setTimeout(r, 150));
    if (this.noMods || this.app) return null;
    const mods = [], device = (this.kinds.get(this.playing) || [])[1];
    for (const path of this.files.keys()) {
      if (!/^\/mods\/[^/]+\.tmod$/i.test(path)) continue;
      const data = this.data.get(path), sha = await modSha(data), mod = { name: path.slice(6), author: "", version: "", about: "", devices: [] };
      let fit = 5;
      try { Object.assign(mod, readMod(data)); fit = mod.devices.includes(device) ? 0 : 1; } catch { /* damaged */ }
      delete mod.devices;
      mods.push({ id: parseInt(sha.slice(0, 8), 16), on: this.modsOn.has(sha), used: this.modsUsed.has(sha), fit, crashed: false, clash: "", bytes: data.length, sha, file: path, ...mod });
    }
    return mods;
  }

  async switchCardMod(id, on) {
    const mod = (await this.cardMods()).find((m) => m.id === id);
    if (!mod) return "This mod is not on the card any more.";
    if (on) this.modsOn.add(mod.sha); else this.modsOn.delete(mod.sha);
    return true;
  }

  async restartForMods() {
    const wanted = new Set((await this.cardMods()).filter((m) => m.on && !m.fit).map((m) => m.sha)), changed = wanted.size !== this.modsUsed.size || [...wanted].some((s) => !this.modsUsed.has(s));
    this.modsUsed = wanted;
    return changed;
  }

  async upload(path, data, progress) {
    for (let i = 1; i <= 4; i++) { await new Promise((r) => setTimeout(r, 120)); if (progress) progress(i * data.length / 4, data.length); }
    this.files.set(path, data.length);
    this.data.set(path, data);
    if (/\.bin(\.sav)?$/i.test(path) && !["/smart.bin", "/pix_party.bin", "/pix_v3.bin"].includes(path) && !(this.finds && this.appOf(path))) this.kinds.set(path, ["Plus Color", "plus-color"]);   // pretend every uploaded ROM is recognised
  }

  async fileStart(path, bytes, progress) {
    await new Promise((r) => setTimeout(r, 120));
    if (progress) progress(1, 2);
    return (this.data.get(path) || new Uint8Array(Math.min(bytes, this.files.get(path) || 0))).slice(0, bytes);
  }

  async download(path, progress) {
    await new Promise((r) => setTimeout(r, 300));   // (a border takes about this long on a real board)
    const data = this.data.get(path) || new Uint8Array(10);
    if (progress) progress(data.length, data.length);
    return data;
  }

  async remove(path) {
    if (path === this.playing) throw new Error("The device said: that ROM is the one running");
    if (this.files.delete(path)) { this.data.delete(path); return; }
    if (this.folders.has(path)) {
      if ([...this.files.keys(), ...this.folders].some((p) => p !== path && p.startsWith(path + "/"))) throw new Error("The device said: FAILED to delete (is it empty?) folder " + path);
      this.folders.delete(path);
      return;
    }
    throw new Error("The device said: FAILED to delete " + path);
  }

  async move(from, to) {
    if (from === this.playing) throw new Error("The device said: that ROM is the one running");
    if (this.files.has(to) || this.folders.has(to)) throw new Error("The device said: already there: " + to);
    if (this.files.has(from)) {
      this.folders.add(to.slice(0, to.lastIndexOf("/")));
      this.files.set(to, this.files.get(from));
      this.files.delete(from);
      if (this.data.has(from)) { this.data.set(to, this.data.get(from)); this.data.delete(from); }
      if (this.kinds.has(from)) { this.kinds.set(to, this.kinds.get(from)); this.kinds.delete(from); }
      return;
    }
    throw new Error("The device said: not on the card: " + from);
  }

  async close() {}
}
