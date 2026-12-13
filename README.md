# QUADRUM

A four voice drum synth for the HAGIWO 4ch sampler hardware (Seeeduino XIAO
SAMD21) as laid out by CATs Eurosynth. **No samples**: all four voices are
synthesised, so nothing has to be converted and every parameter is editable
while the drums play.

## Why not the stock firmware

The stock firmware plays sample one-shots from a busy-wait loop. That freezes the
panel while audio runs (which is why the module has a toggle switch), and adding
a sound means converting a wav to 8-bit RAW, dumping it into a C array and
recompiling. Here the audio lives in a timer interrupt, the UI stays live, and
the sounds are circuits rather than files: the 808's character comes from its
topologies, not from its samples.

## Hardware

* HAGIWO's 4ch sampler, PCB by CATs Eurosynth
  (`github.com/mzuelch/cats-eurosynth`, `Modules/HAGIWO/4Ch Sample Player`)
* Seeeduino XIAO SAMD21: 48 MHz Cortex-M0+, 256 KB flash, 32 KB RAM, 10 bit DAC
* 128x64 SSD1306 OLED on I2C at 0x3C, 3 buttons, 1 toggle switch, 4 trigger inputs
* audio: the DAC pin into the panel op-amp (5 Vpp around 0 V, DC coupled)

## Pin map

Taken from the board's own `Periphery.h`, so it matches the hardware:

| pin | function |
| --- | --- |
| D0 | audio out, DAC |
| D1, D2, D3, D6 | trigger 1 to 4, INPUT_PULLDOWN, rising edge |
| D7, D8, D9 | button up, down, select, INPUT_PULLUP |
| D10 | mode toggle switch |
| D4, D5 | I2C to the OLED |

D6 and D7 are the SAMD21's UART pins, used here as trigger 4 and the up button,
so this board has no serial port: the firmware cannot log over USB.

## Voices

| algorithm | what it is |
| --- | --- |
| BD | 808 bass drum: sine with a pitch sweep and a fast decay |
| SUB | long pure low sine, no sweep -- the dub kick |
| SD | two detuned tones plus high-passed noise |
| TOM | sine with a small pitch bend |
| CLAP | noise in three bursts, then a decaying tail |
| HAT | the 808's six square oscillators: short decay is closed, long is open |
| FM | two operator FM percussion |
| RIM | short high tone with a noise tick |

Every voice has four parameters:

| parameter | meaning |
| --- | --- |
| tune | pitch, with a range that suits the algorithm (40-110 Hz for BD, 600-1800 Hz for RIM, and so on) |
| decay | envelope length, from a 1 ms tick to a few seconds |
| tone | the algorithm's character control: pitch sweep depth, tone/noise balance, filter amount, FM index |
| level | output level |

Eight kits are saved in the emulated EEPROM, each holding all four voices.

## Controls

| control | what it does |
| --- | --- |
| UP / DOWN | edit the current field (16 per press, 4 while held) |
| SELECT | next field: ALG, TUN, DEC, TON, LEV, then the next voice |
| SELECT held 1 s | save the current four voices into the selected kit |
| MODE switch | EDIT, or KIT SELECT: UP/DOWN picks one of the 8 kits, SELECT loads it |

The display shows one row per voice with its level bar, then the four parameters
of the selected voice with the active field inverted. It is redrawn only when
something changes: the SSD1306's charge pump bleeds into the DAC path on this
panel, so there is no continuous display refresh.

## Build and flash

```
arduino-cli config add board_manager.additional_urls https://files.seeedstudio.com/arduino/package_seeeduino_boards_index.json
arduino-cli core install Seeeduino:samd
arduino-cli lib install "Adafruit SSD1306" "Adafruit GFX Library" FlashStorage_SAMD

./flash.sh              # autodetects the port
./flash.sh /dev/ttyACM0
```

or by hand:

```
arduino-cli compile --fqbn Seeeduino:samd:seeed_XIAO_m0 quadrum
arduino-cli upload  -p /dev/ttyACM0 --fqbn Seeeduino:samd:seeed_XIAO_m0 quadrum
```

If the upload cannot find the board, double-tap the XIAO's reset button to drop
it into the bootloader. Size: 63 208 bytes, 24 % of the flash.

## Notes

* No samples anywhere: a kit is four voices of five bytes in the emulated EEPROM.
* The audio runs at 24 kHz from the TC4 timer, writing the DAC register directly,
  so the main loop is free for the display and the buttons.
* The triggers are digital only (this panel has no CV inputs), so there is no
  velocity or accent; reading the gate length would be the way to add one.

## Credits

Hardware: HAGIWO (original design) and CATs Eurosynth / mzuelch (this PCB and the
sample firmware this replaces). MIT licensed, see LICENSE.
