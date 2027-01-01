# Hardware

Tamacube runs on the Waveshare ESP32-S3-Touch-AMOLED-2.16 and the ESP32-S3-Touch-LCD-1.54. This page is about the 2.16 first; what is
different on the 1.54 is under [ESP32-S3-Touch-LCD-1.54](#esp32-s3-touch-lcd-154). The USB and Audio parts and the flash map are for both.

## ESP32-S3-Touch-AMOLED-2.16

ESP32-S3R8 (dual core 240 MHz, 8 MB octal PSRAM), 16 MB flash, a 480x480 CO5300 AMOLED over quad SPI, CST9220 capacitive touch,
AXP2101 power chip with a battery connector, ES8311 audio codec + speaker amplifier, ES7210 microphone ADC, microSD slot, USB-C
(the ESP32-S3's built-in USB Serial/JTAG).

Board build settings (arduino-cli FQBN): `esp32:esp32:esp32s3:FlashSize=16M,PSRAM=opi,PartitionScheme=custom,CDCOnBoot=cdc,USBMode=hwcdc`.

### Pins (`firmware/libraries/TamaBoard/src/board_pins.h`)

| Function | Pins |
|---|---|
| Display QSPI | SDIO0..3 = 4, 5, 6, 7; SCLK 38; CS 12; RESET 39 |
| I2C (touch, power chip, codecs) | SDA 15, SCL 14 |
| Touch | INT 11, RST 40 |
| Audio I2S | BCLK 9, LRCK 45, DOUT 8 (to the ES8311), DIN 10, MCLK 42; speaker amplifier enable `PA` = 46 (high = on) |
| microSD (SPI, on HSPI) | MOSI 1, SCK 2, MISO 3, CS 41 |
| Keys | A = BOOT = GPIO 0, C = GPIO 18, B = the PWR key through the AXP2101 |

**Gotcha:** the display's quad-SPI bus is SPI2 (= FSPI). The SD card must use `SPIClass(HSPI)`: ending a card session on FSPI kills the screen.
**Gotcha:** the CO5300 ignores drawing windows with odd coordinates or sizes; everything drawn to the panel uses even values.

### Keys

By default the panel is rotated 180 degrees (MADCTL 0x60; the first-run setup can choose 0xA0 instead), so the order on the glass is mirrored compared with the silkscreen. The app swaps A and C so
that A is the owner's left key and C the right one.

### AXP2101 registers used

| Register | Use |
|---|---|
| 0x00 | bit 3 battery present, bit 5 VBUS (USB power) good |
| 0x01 | bits 7:5 charge state (1 = charging) |
| 0x10 | bit 0 = soft power-off (the PWR key switches the board on again) |
| 0x30 | bit 0 = battery voltage ADC |
| 0x34 / 0x35 | battery voltage (high 5 bits / low 8 bits, mV) |
| 0x42 / 0x49 | power key press / release interrupt enable / flags (bit 1 pressed, bit 0 released) |
| 0xA4 | fuel gauge percent |

## ESP32-S3-Touch-LCD-1.54

The same ESP32-S3R8 and 16 MB flash, a 240x240 ST7789 LCD with a backlight, CST816 capacitive touch, QMI8658 motion sensor, ES8311 audio
codec + speaker amplifier, ES7210 microphone ADC, microSD slot, USB-C. It has no power chip: the battery voltage is read on an ADC pin and a
GPIO keeps the power on. The board build settings are the same, with `-DTAMA_BOARD_LCD154` added (`python tools/build.py --board lcd154`).
It runs the same four apps.

| Function | Pins |
|---|---|
| Display SPI | MOSI 39, SCLK 38, CS 21, DC 45, RESET 40, backlight 46 (PWM) |
| I2C (touch, codecs, motion sensor) | SDA 42, SCL 41 |
| Touch | INT 48, RST 47 |
| Audio I2S | BCLK 9, LRCK 10, DOUT 12 (to the ES8311), DIN 11, MCLK 8; speaker amplifier enable `PA` = 7 (high = on) |
| microSD (SPI, on HSPI) | MOSI 15, SCK 16, MISO 17, CS 14 |
| Battery and power | battery voltage 1 (a third of it), stay on 2 (high = on), charger status 3 (low = charging) |
| Keys | A = PLUS = GPIO 4, B = PWR = GPIO 5, C = BOOT = GPIO 0 |

The app draws 480x480 as on the 2.16 and halves the picture for the LCD.

## Audio

The game's piezo is emulated as a square wave (frequency and pulse width from the game's timer registers), high-passed at 1.5 kHz to imitate a piezo
disc, and played at 48 kHz stereo through the ES8311 (volume 60). The amplifier is switched off during light sleep (otherwise a ~33 Hz hum).
The ES7210 microphone ADC is powered down at boot by every app. Only the Smart switches it on, while its pet's SPEAK listens (`smart/src/app/sound.cpp`):
the game is given how loud it is, nothing is kept.

## USB

The USB port is a USB Serial/JTAG device. Opening it from a PC can reset the board; tools wait for the boot messages. A board that has been
light-sleeping on USB can wedge the port: hold BOOT (A on the 2.16, C on the 1.54) while plugging it in to recover. The installer flashes through the same port (esptool resets
into the bootloader automatically).

## Flash map

See `ARCHITECTURE.md` for the partition table. The installer writes: bootloader at 0x0, the partition table at 0x8000, the Tamagotchi app at 0x10000, the Meets / On app at 0x610000
(and, on the 2.16, the Smart app at 0x310000 with `--smart`, the Pix app at 0xB10000 with `--pix`), and erases `otadata` so the Tamagotchi app boots first.
It looks at the device's parts to tell the two apart (`tools/find_device.py`) and takes the files from `prebuilt/` for the 2.16, from
`prebuilt/lcd154/` for the 1.54. It stops before writing when it cannot tell or when there are no files for that device.
It never touches `nvs` or `state`, and refuses a `partitions.bin` that would move `nvs`, `otadata` or `state`, or an app image bigger than its slot.
Do **not** flash with `arduino-cli upload`: it writes `boot_app0.bin` at 0xE000, over `phy_init`, and does not reset the app selector.
