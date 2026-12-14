# QUADRUM

A four voice drum synth for the HAGIWO 4ch sampler hardware (Seeeduino XIAO
SAMD21) as laid out by CATs Eurosynth. **No samples**: all four voices are
synthesised, so nothing has to be converted and every parameter is editable
while the drums play.

## Why not the stock firmware

The stock firmware plays sample one-shots from a busy-wait loop. That freezes the
panel while audio runs (which is why the module has a toggle switch), and adding
a sound means converting a wav to 8-bit RAW, dumping it into a C array and
recompiling. Here the audio lives in a timer interrupt, so the main loop is free
and the parameters can be edited while the drums keep playing; the sounds are
circuits rather than files, because the 808's character comes from its topologies,
not from its samples. The screen itself is dark in PLAY: this panel's SSD1306
charge pump bleeds a continuous hum into the DAC path, and switching it off is
what removes it.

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

| parameter | meaning | shown as |
| --- | --- | --- |
| tune | pitch, with a range that suits the algorithm (40-110 Hz for BD, 600-1800 Hz for RIM, and so on) | the nearest note name, `E1`, `C#2` |
| decay | envelope length, from a sub-millisecond tick to a few seconds (BD is roughly 58 ms to 3.7 s, SUB 234 ms to 7.5 s) | `45ms`, `1.20s` |
| tone | the algorithm's character control | `2.4x` pitch sweep, `nz60%` noise share, `fm1.2` FM index, `mt60%` metal amount |
| level | output level | `-3.0dB`, `OFF` |

Switching a voice to another algorithm loads that algorithm's starting values
(a kick's tuning means nothing to a hi-hat). Eight kits are saved in the
emulated EEPROM, each holding all four voices. Kits that were never saved hand
out the starting kit, and on the first run all eight are seeded with it, so no
kit is empty.

## Controls

| control | what it does |
| --- | --- |
| UP / DOWN on the algorithm field | a short press takes the next or previous algorithm, loading that algorithm's starting values; holding 0.7 s steps to the next or previous kit and loads it, so kits can be auditioned against the triggers. On this board the incrementing button is on D8, the decrementing one on D7 |
| UP / DOWN on a value field | a short press steps the value (tune about a semitone, decay and tone an eighth of the range, level about 2 dB); holding scans through it, starting after 0.5 s and then one step every 0.1 s |
| SELECT | next field: ALG, TUN, DEC, TON, LEV, then the next voice |
| SELECT held 1 s | save the current four voices into the selected kit |
| MODE switch | SET: screen on and editable. PLAY: screen off, charge pump included, so the panel stays out of the DAC path -- and the buttons do nothing at all there, so nothing can be knocked by accident |

The display shows one row per voice with its level bar, then the four parameters
of the selected voice with the active field inverted. Everything is drawn above
row 55, because the panel cutout covers the bottom of the screen. In PLAY it is
switched off entirely, charge pump included, because that is what keeps this
panel's OLED out of the audio; it is only redrawn when something changes.

## Diagnostics

Hold SELECT while the board powers up (while the USB lead goes in) and it stops
being a drum synth and becomes a voltmeter: the four input jacks are printed over
the USB serial port at 115200, each twice -- with the chip's internal pull-down
enabled, and with no pull at all -- together with the state of the mode switch.
Reset the board to leave it. Useful for checking whether a jack can carry a
control voltage rather than a gate, since these inputs turn out to be ADC capable.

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

If an upload reports `No device found on ttyACM0`, check the board is actually
plugged in first, then simply run `arduino-cli upload` again, or double-tap the
XIAO's reset button to hold it in the bootloader. Size: 66 140 bytes, 25 %.

## Notes

* No samples anywhere: a kit is four voices of five bytes in the emulated EEPROM.
* The audio runs at 24 kHz from the TC4 timer, writing the DAC register directly,
  so the main loop is free for the display and the buttons. That interrupt sits at
  priority 1, below the USB interrupt the core installs at 0, so USB work is never
  held up by audio.
* The triggers are digital only (this panel has no CV inputs), so there is no
  velocity or accent; reading the gate length would be the way to add one.

## Credits

Hardware: HAGIWO (original design) and CATs Eurosynth / mzuelch (this PCB and the
sample firmware this replaces). MIT licensed, see LICENSE.
