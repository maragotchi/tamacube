// Which device is plugged in, found from its parts while the chip is in its loader. Both devices have the same chip, but their small chips sit
// on different pins: the sound chip (ES8311) of the 1.54 answers on GPIO 42 / 41, the power chip (AXP2101) of the 2.16 on GPIO 15 / 14.
// The loader can read and write the chip's registers, so the pins are worked by hand here: an I2C address is called and the answer bit
// read. Nothing but the address is sent, no part is written to, and the pins are put back afterwards.
const GPIO = 0x60004000, IO_MUX = 0x60009004, OUT_SEL = GPIO + 0x554;
const AS_GPIO_WITH_PULL_UP = (1 << 12) | (1 << 9) | (1 << 8);   // (the function "GPIO", input on, weak pull-up)
const PLAIN_OUTPUT = 256;

const PARTS = {
  lcd154: { sda: 42, scl: 41, address: 0x18 },
  amoled216: { sda: 15, scl: 14, address: 0x34 },
};

// One pin as an open drain: let go (the pull-up makes it high) or pulled low.
function pinOf(loader, number) {
  const high = number >= 32, bit = (1 << (number % 32)) >>> 0;
  const reg = { clear: GPIO + (high ? 0x18 : 0x0c), drive: GPIO + (high ? 0x30 : 0x24), release: GPIO + (high ? 0x34 : 0x28),
    driven: GPIO + (high ? 0x2c : 0x20), level: GPIO + (high ? 0x40 : 0x3c), mux: IO_MUX + 4 * number, select: OUT_SEL + 4 * number };
  let before = null;
  return {
    async take() {
      before = { mux: await loader.readReg(reg.mux), select: await loader.readReg(reg.select), driven: ((await loader.readReg(reg.driven)) & bit) !== 0 };
      await loader.writeReg(reg.release, bit);
      await loader.writeReg(reg.clear, bit);
      await loader.writeReg(reg.select, PLAIN_OUTPUT);
      await loader.writeReg(reg.mux, AS_GPIO_WITH_PULL_UP);
    },
    async giveBack() {
      if (!before) return;
      await loader.writeReg(reg.release, bit);
      await loader.writeReg(reg.select, before.select >>> 0);
      await loader.writeReg(reg.mux, before.mux >>> 0);
      if (before.driven) await loader.writeReg(reg.drive, bit);
    },
    set: (on) => loader.writeReg(on ? reg.release : reg.drive, bit),
    get: async () => ((await loader.readReg(reg.level)) & bit) !== 0,
  };
}

async function answers(loader, { sda: sdaPin, scl: sclPin, address }) {
  const sda = pinOf(loader, sdaPin), scl = pinOf(loader, sclPin);
  try {
    await sda.take();
    await scl.take();
    for (let i = 0; i < 9 && !(await sda.get()); i++) { await scl.set(false); await scl.set(true); }   // a part stopped in the middle of an answer
    if (!(await sda.get()) || !(await scl.get())) return false;   // not a free bus
    await sda.set(false);   // start
    await scl.set(false);
    for (let i = 7; i >= 0; i--) {
      await sda.set((((address << 1) >> i) & 1) === 1);
      await scl.set(true);
      await scl.set(false);
    }
    await sda.set(true);
    await scl.set(true);
    const answered = !(await sda.get());
    await scl.set(false);
    await sda.set(false);
    await scl.set(true);
    await sda.set(true);   // stop
    return answered && await sda.get();   // (a line that is simply held low is no answer)
  } finally {
    await scl.giveBack();
    await sda.giveBack();
  }
}

// A key of DEVICES (devices.js), or null when it cannot be told: no part answered, or both did.
export async function findDevice(loader) {
  const found = [];
  for (const [device, part] of Object.entries(PARTS)) if (await answers(loader, part)) found.push(device);
  return found.length === 1 ? found[0] : null;
}
