"""Which device is plugged in, found from its parts while the chip is in its loader (the same check as webapp/js/find-device.js).

Both devices have the same chip, but their small chips sit on different pins: the sound chip (ES8311) of the 1.54 answers on GPIO 42 / 41,
the power chip (AXP2101) of the 2.16 on GPIO 15 / 14. The pins are worked by hand through the loader's register access: an I2C address is
called and the answer bit read. Nothing but the address is sent, nothing is written to a part or to the flash, and the pins are put back.
"""
GPIO, IO_MUX, OUT_SEL = 0x60004000, 0x60009004, 0x60004554
AS_GPIO_WITH_PULL_UP = (1 << 12) | (1 << 9) | (1 << 8)  # (the function "GPIO", input on, weak pull-up)
PLAIN_OUTPUT = 256

PARTS = {"lcd154": (42, 41, 0x18), "amoled216": (15, 14, 0x34)}  # device -> (SDA, SCL, the part's I2C address)


class Pin:
    """One pin as an open drain: let go (the pull-up makes it high) or pulled low."""

    def __init__(self, loader, number):
        high = number >= 32
        self.loader, self.bit, self.before = loader, 1 << (number % 32), None
        self.clear, self.drive, self.release, self.driven, self.level = (
            GPIO + at for at in ((0x18, 0x30, 0x34, 0x2C, 0x40) if high else (0x0C, 0x24, 0x28, 0x20, 0x3C)))
        self.mux, self.select = IO_MUX + 4 * number, OUT_SEL + 4 * number

    def take(self):
        read, write = self.loader.read_reg, self.loader.write_reg
        self.before = (read(self.mux), read(self.select), read(self.driven) & self.bit)
        write(self.release, self.bit)
        write(self.clear, self.bit)
        write(self.select, PLAIN_OUTPUT)
        write(self.mux, AS_GPIO_WITH_PULL_UP)

    def give_back(self):
        if self.before is None:
            return
        mux, select, driven = self.before
        self.loader.write_reg(self.release, self.bit)
        self.loader.write_reg(self.select, select)
        self.loader.write_reg(self.mux, mux)
        if driven:
            self.loader.write_reg(self.drive, self.bit)

    def set(self, on):
        self.loader.write_reg(self.release if on else self.drive, self.bit)

    def get(self):
        return bool(self.loader.read_reg(self.level) & self.bit)


def answers(loader, sda_pin, scl_pin, address):
    sda, scl = Pin(loader, sda_pin), Pin(loader, scl_pin)
    try:
        sda.take()
        scl.take()
        for _ in range(9):  # a part stopped in the middle of an answer
            if sda.get():
                break
            scl.set(False)
            scl.set(True)
        if not sda.get() or not scl.get():
            return False  # not a free bus
        sda.set(False)  # start
        scl.set(False)
        for i in range(7, -1, -1):
            sda.set((address << 1) >> i & 1)
            scl.set(True)
            scl.set(False)
        sda.set(True)
        scl.set(True)
        answered = not sda.get()
        scl.set(False)
        sda.set(False)
        scl.set(True)
        sda.set(True)  # stop
        return answered and sda.get()  # (a line that is simply held low is no answer)
    finally:
        scl.give_back()
        sda.give_back()


def which_device(loader):
    """A key of PARTS, or None when it cannot be told: no part answered, or both did."""
    found = [device for device, part in PARTS.items() if answers(loader, *part)]
    return found[0] if len(found) == 1 else None


def find_device(port):
    """The same for the device on a serial port. It is restarted afterwards."""
    import esptool
    loader = esptool.detect_chip(port, 115200, "default-reset")
    try:
        return which_device(loader)
    finally:
        try:
            loader.hard_reset()
        finally:
            loader._port.close()
