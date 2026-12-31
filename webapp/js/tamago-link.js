// Links the board's Tama-Go with a pretend Tama-Go in the page. The pretend one is the board's own emulator core built for WebAssembly
// (web/wasm/tamago.c), started from a copy of the game file and the board's save, so it is a twin of the Tamagotchi on the board. The two
// exchange the game's infrared packets (32 bytes each, see docs/notes/tamago.md "Connection"): the board prints "[tglink] tx <hex>", the
// page answers with "Z<hex>", and "[tglink] polling 1" says the board is on its connection screen ("polling 0": it has left it, the exchange is over).
import { everyBeat } from "./link-clock.js";
import { wasmModule } from "./wasm-modules.js";

const CLOCK_KHZ = 8000;                 // the toy's CPU runs at 8 MHz
const KEY_A = 1, KEY_B = 2, KEY_C = 4;
const PALETTE = [[206, 218, 176], [148, 164, 128], [84, 100, 82], [26, 32, 28]];
const CONNECT = { tamago: { icon: 7, menus: 11 }, friends: { icon: 4, menus: 8 } };   // the heart sending waves, and the number of the screen it opens
// Where the game is, in its RAM: the screen, the step within it, and the arrows of the first and the second connection menu.
const SCREEN = 0x22, STEP = 0x24, FIRST_ARROW = 0x1A4, SECOND_ARROW = 0x1B0, ROOM = 2, CLOCK = 3;
// The characters of the Tama-Go by their species byte ($0310). Until 28 November this list was the figures' ids (3 Mametchi ... 14 Makiko), but the
// species byte numbers the game's own characters, so every picture had the wrong name. Each number was drawn by the game on the PC and matched to the
// Tamagotchi Wiki's Tama-Go sprites (TamaTown Tama-Go/Character list): babies, children, teens, then the adult boys, the adult girls and the seniors,
// boys before girls in every stage. 37 on are Nazotchi and characters the game has but never raises: left out.
export const CHARACTERS = [
  [1, "Kinotchi"], [2, "Nokotchi"],                                                         // baby
  [3, "Ahirukutchi"], [4, "Mattaritchi"], [5, "Belltchi"], [6, "Hoshitchi"],                // child
  [7, "Kilalatchi"], [8, "Korokotchi"], [9, "Monpatchi"], [10, "Shelltchi"], [11, "Mikazukitchi"], [12, "Chuchutchi"],   // teen
  [13, "Mametchi"], [14, "Kuromametchi"], [15, "Kikitchi"], [16, "Kuchipatchi"], [17, "Shimashimatchi"], [18, "Wooltchi"],
  [19, "Tarakotchi"], [20, "Nonopotchi"], [21, "Gozarutchi"], [22, "Necktietchi"], [23, "Oyajitchi"],                  // adult boys
  [24, "Lovelitchi"], [25, "Violetchi"], [26, "Chamametchi"], [27, "Memetchi"], [28, "Makiko"], [29, "Ringotchi"],
  [30, "Uwasatchi"], [31, "Kunoitchi"], [32, "Marotchi"], [33, "Pipotchi"], [34, "Grippatchi"],                      // adult girls
  [35, "Ojitchi"], [36, "Otokitchi"],                                                       // senior
];
// The picker's groups, as positions in its list (position 0 is "the same as my board's", then the characters above in order).
export const CHARACTER_GROUPS = [["Your device's", 0, 1], ["Baby", 1, 3], ["Child", 3, 7], ["Teen", 7, 13], ["Adult", 13, 35], ["Senior", 35, 37]];
const SPECIES_ADDRESS = 0x310, LINK_COUNT = 0x32B, MOST_LINKS = 5;
const PRESS_MS = 400, DRAW_MS = 66;

function wasiImports(getMemory) {
  const view = () => new DataView(getMemory().buffer);
  return {
    wasi_snapshot_preview1: {
      fd_close: () => 0,
      fd_seek: () => 70,
      fd_write: (fd, iovs, count, written) => {
        let total = 0;
        for (let i = 0; i < count; i++) total += view().getUint32(iovs + i * 8 + 4, true);
        view().setUint32(written, total, true);
        return 0;
      },
      environ_sizes_get: (a, b) => { view().setUint32(a, 0, true); view().setUint32(b, 0, true); return 0; },
      environ_get: () => 0,
      clock_time_get: (id, precision, out) => { view().setBigUint64(out, BigInt(Math.round((id === 0 ? Date.now() : performance.now()) * 1e6)), true); return 0; },
      proc_exit: () => { throw new Error("the other Tama-Go exited"); },
    },
  };
}

const toHex = (bytes) => Array.from(bytes, (b) => b.toString(16).padStart(2, "0")).join("");

export class TamagoPartner {
  static async create(wasmUrl = "wasm/tamago.wasm") {
    let memory;
    const instance = await WebAssembly.instantiate(await wasmModule(wasmUrl), wasiImports(() => memory));
    memory = instance.exports.memory;
    instance.exports._initialize();
    return new TamagoPartner(instance.exports);
  }

  constructor(exports) {
    this.x = exports;
    this.canvas = null;
    this.started = false;
    this.endClock = null;
    this.onPacket = () => {};
  }

  // rom: the game file (the Tama-Go's 640 KB or the Friends' 768 KB); save: the board's <game>.sav or null; species: a character number from CHARACTERS
  // (null: the save's own; the Tama-Go only); friends: true for the Friends. Returns true when the save was taken.
  start(rom, save, species = null, friends = false) {
    this.stop();
    this.friends = !!friends;
    const x = this.x;
    const romPtr = x.t_rom(), statePtr = x.t_state();      // (these may grow the module's memory: views are made after them)
    new Uint8Array(x.memory.buffer, romPtr, rom.length).set(rom);
    if (save) new Uint8Array(x.memory.buffer, statePtr, Math.min(save.length, x.t_state_size())).set(save.subarray(0, x.t_state_size()));
    const took = x.t_start(rom.length, save ? save.length : 0, this.friends ? 1 : 0);
    this.started = true;
    if (took === 1 && species && !this.friends) { x.t_poke(SPECIES_ADDRESS, species); this.run(2500); }   // it draws its new character within a moment
    return took === 1;
  }

  run(ms) {                                  // emulated milliseconds, in pieces
    for (let left = ms; left > 0; left -= 50) this.x.t_run(Math.min(left, 50) * CLOCK_KHZ);
  }

  // Runs in real time from now on. onPacket gets what its game sends, as hex.
  go(onPacket = () => {}) {
    this.stop();
    this.onPacket = onPacket;
    this.lastTickAt = performance.now();
    this.lastDraw = 0;
    this.endClock = everyBeat(() => this.tick());
  }

  stop() {
    if (this.endClock) this.endClock();
    this.endClock = null;
    this.keysUntil = 0;
  }

  // Presses a key while it runs in real time.
  press(key) {
    this.keys(key);
    this.keysUntil = performance.now() + PRESS_MS;
  }

  tick() {
    if (!this.endClock) return;
    const now = performance.now();
    if (this.keysUntil && now >= this.keysUntil) { this.keys(0); this.keysUntil = 0; }
    this.run(Math.min(now - this.lastTickAt, 100));
    this.lastTickAt = now;
    let packet;
    while ((packet = this.take())) this.onPacket(packet);
    if (now - this.lastDraw > DRAW_MS) { this.lastDraw = now; this.draw(); }
  }

  keys(mask) { this.x.t_keys(mask); }
  crashed() { return this.x.t_crashed(); }
  iconLevels() { return Array.from(new Uint8Array(this.x.memory.buffer, this.x.t_icons(), 10)); }
  polling() { return this.x.t_link_polling() === 1; }
  species() { const ram = new Uint8Array(this.x.memory.buffer, this.x.t_ram(), 0x400); return ram[SPECIES_ADDRESS]; }
  mode() { const p = this.x.t_ram(); const ram = new Uint8Array(this.x.memory.buffer, p, 0x30); return [ram[0x22], ram[0x24]]; }

  // what the game sent since the last call, as hex (a Tama-Go packet: 64 digits; the Friends: the bytes sent, up to 32), or null
  take() {
    if (this.friends) {
      const n = this.x.t_link_take_bytes();
      return n ? toHex(new Uint8Array(this.x.memory.buffer, this.x.t_link_packet(), n)) : null;
    }
    const p = this.x.t_link_take();
    return p ? toHex(new Uint8Array(this.x.memory.buffer, p, 32)) : null;
  }

  give(hex) {
    const p = this.x.t_link_packet();
    const bytes = new Uint8Array(this.x.memory.buffer, p, 32);
    const n = Math.min(32, hex.length >> 1);
    for (let i = 0; i < n; i++) bytes[i] = parseInt(hex.substr(i * 2, 2), 16);
    if (this.friends) this.x.t_link_give_bytes(n); else this.x.t_link_give();
  }

  // The toy's screen: the 48 x 31 picture in the middle of a 128 x 128 square. The ten menu icons around it are not drawn: nobody steers this toy by
  // them (toStandBy asks the game which icon is lit).
  draw() {
    if (!this.canvas) return;
    const x = this.x;
    const px = new Uint8Array(x.memory.buffer, x.t_picture(), 48 * 31);
    const g = this.canvas.getContext("2d");
    const image = g.createImageData(128, 128);
    const put = (X, Y, c) => { const o = (Y * 128 + X) * 4; image.data[o] = c[0]; image.data[o + 1] = c[1]; image.data[o + 2] = c[2]; image.data[o + 3] = 255; };
    for (let Y = 0; Y < 128; Y++) for (let X = 0; X < 128; X++) put(X, Y, PALETTE[0]);
    const height = Math.floor(31 * 128 / 48), top = Math.floor((128 - height) / 2);
    for (let Y = 0; Y < height; Y++) {
      for (let X = 0; X < 128; X++) put(X, top + Y, PALETTE[px[Math.floor(Y * 31 / height) * 48 + Math.floor(X * 48 / 128)] & 3]);
    }
    g.putImageData(image, 0, 0);
  }

  // Presses a key for `hold` emulated ms then lets `after` ms go by (the pretend toy runs faster than real time while it is being steered)
  tap(key, hold = 400, after = 900) {
    this.keys(key); this.run(hold); this.keys(0); this.run(after);
  }

  // Presses a key until `there()` is true. (A toy in the middle of a movement misses a press now and then.)
  tapUntil(there, key, after = 1500, most = 4) {
    for (let i = 0; i < most && !there(); i++) this.tap(key, 400, after);
  }

  // The Friends counts its links and keeps its menu shut after the fifth. The count goes back to zero when it wakes up after a night.
  usedUp() { return this.friends && new Uint8Array(this.x.memory.buffer, this.x.t_ram(), 0x400)[LINK_COUNT] >= MOST_LINKS; }

  // From wherever the toy is to the screen where it waits for the other one, and true when it is waiting (polling).
  // Tama-Go: Connection > TAMA-GO > GAME or VISIT (option "game" / "visit") > STAND BY.
  // Friends: the exchange icon, then VISIT BUMP > VISIT or HOST (option "visit": the board visits, so this one hosts; "host": the board hosts, so this one visits),
  // or BFF BUMP (option "bff": the board takes the left half of the heart, this one the right half; "bffleft", the other way round, is for a test that plays the board) > CONNECT.
  toStandBy(option) {
    const ram = (address) => new Uint8Array(this.x.memory.buffer, this.x.t_ram(), 0x400)[address];
    const { icon, menus } = CONNECT[this.friends ? "friends" : "tamago"], inMenus = () => ram(SCREEN) === menus;
    this.run(3000);
    // The save can be from the middle of a menu, a game or a link: often the board is on its connection screen already.
    // C goes back a step at a time, to the room with no icon lit, but from the clock only B does; a game comes to its end by itself.
    const home = () => ram(SCREEN) === ROOM && this.iconLevels().slice(0, 9).every((v) => v === 0);   // (the tenth is the Tamagotchi's call)
    for (let i = 0; i < 40 && !home(); i++) this.tap(ram(SCREEN) === CLOCK ? KEY_B : KEY_C, 400, 1500);
    this.tapUntil(() => this.iconLevels()[icon] > 0, KEY_A, 900, 24);
    this.tapUntil(() => inMenus(), KEY_B);
    if (!inMenus()) return false;                                                   // (asleep or ill it does not want to; see also usedUp)
    const first = this.friends ? (option.startsWith("bff") ? 1 : 2) : 0;            // TAMA-GO; the Friends: BFF BUMP or VISIT BUMP
    this.tapUntil(() => ram(FIRST_ARROW) === first, KEY_A, 900);
    this.tapUntil(() => inMenus() && ram(STEP) > 0, KEY_B);
    const second = option === "visit" || option === "bff" ? 1 : 0;                  // GAME / VISIT; the Friends: VISIT / HOST or the halves of the heart
    this.tapUntil(() => ram(SECOND_ARROW) === second, KEY_A, 900);
    this.tapUntil(() => this.polling(), KEY_B, 2000);                               // STAND BY; the Friends: CONNECT
    this.run(1000);
    while (this.take());   // (a save from a link screen: what it still sent from there is not for the board)
    return this.polling();
  }
}

// The way to the connection screen on the device, in its menus' own words.
export function wayToTamagoLink(friends, option) {
  if (!friends) return `Connection, TAMA-GO, ${option === "visit" ? "VISIT" : "GAME"}`;
  if (option === "bff") return "the heart with waves, BFF BUMP, the left half of the heart";
  return `the heart with waves, VISIT BUMP, ${option === "visit" ? "VISIT" : "HOST"}`;
}

// The last answer of an exchange, in either direction. Tama-Go packets: C2 00 -> C2 01, then C2 1x -> C2 1x+1 (10 and 12: games, 14: a visit). The Friends' messages:
// F0 00 -> F0 01, then F0 04 -> F0 05 (a visit) or F0 06 -> F0 07 (BFF); these can be cut into several lines. A message is F0, its kind, a length, 01, its kind once
// more and then the sender's ID.
const LAST_ANSWER = { tamago: /(^| )c21[13579bdf]/, friends: /f005..0105|f007..0107/ };

// Links the board with `partner` until the exchange is over. `link` is the page's SerialLink (the caller holds it exclusively); makeReady() starts the partner from the
// save again and puts it on its connection screen, where it stands still until the board is on its own. After a link that failed it waits for the next try.
// callbacks: log(text, kind), onWaiting(failed before: true or false), onLinking(), stopped(). Returns true when they have linked, false when stopped.
export async function runTamagoLink({ link, partner, makeReady, log, onWaiting, onLinking, stopped }) {
  const what = partner.friends ? "Friends" : "Tama-Go";
  await link.write("Y1\n");
  const on = await link.waitForLine(/\[tglink\] (on|not for this game|off)/, 3000);
  if (!on || on[1] !== "on") throw new Error(`This device's firmware does not have the ${what} link (or it is not playing the ${what}). Update the firmware.`);
  const give = (packet) => {   // what the board sent goes to the other toy, when that is listening
    if (partner.polling()) partner.give(packet);
    log(`your device -> other toy ${packet.slice(0, 16)}${packet.length > 16 ? "..." : ""}${partner.polling() ? "" : " (not waiting: dropped)"}`, "dev");
  };
  try {
    for (let failed = false; !stopped(); failed = true) {
      makeReady();
      onWaiting(failed);
      let linking = false, over = false, sent = "", received = "";
      while (!over && !stopped()) {
        const line = await link.readLine(100);
        if (!line) continue;
        const packet = line.match(/\[tglink\] tx ([0-9a-f]+)/), polling = line.match(/\[tglink\] polling (\d)/);
        if (!packet && !polling) { log(line, "dev"); continue; }
        if (!linking && (packet || polling[1] === "1")) {   // the board has come to its connection screen: the other one goes on from here in real time
          linking = true;
          onLinking();
          partner.go((data) => {
            sent += data + " ";
            log(`other toy -> your device ${data.slice(0, 16)}${data.length > 16 ? "..." : ""}`, "dev");
            link.write("Z" + data + "\n").catch(() => {});
          });
          if (!partner.friends) partner.press(KEY_B);   // (one of two Tama-Go has to press B; the Friends start by themselves)
        }
        if (packet) { received += packet[1] + (partner.friends ? "" : " "); give(packet[1]); }
        if (polling && polling[1] === "0") over = linking;
      }
      const last = LAST_ANSWER[partner.friends ? "friends" : "tamago"];
      if (over && (last.test(received) || last.test(partner.friends ? sent.replace(/ /g, "") : sent))) return true;
      partner.stop();
    }
    return false;
  } finally {
    partner.onPacket = () => {};
    try { await link.write("Y0\n"); } catch (e) { /* the device is gone */ }
  }
}
