/*
  quadrum -- Periphery.h

  Pin map and hardware setup for the HAGIWO 4ch sampler PCB as laid out by
  CATs Eurosynth (Modules/HAGIWO/4Ch Sample Player), which is the board David
  built. The wiring is HAGIWO's original:

    D0   audio out, the SAMD21's 10 bit DAC (3.3 Vpp, the panel op-amp takes it
         to 5 Vpp around 0 V -- so a centred 10 bit value is silence)
    D1   trigger 1   (INPUT_PULLDOWN, see the input chain below)
    D2   trigger 2
    D3   trigger 3
    D6   trigger 4
    D7   button up   (INPUT_PULLUP, pressed = LOW)
    D8   button down
    D9   button select
    D10  mode toggle switch (INPUT_PULLUP, reads as a level)
    D4/D5 I2C to the 128x64 SSD1306 at 0x3C

  Read from the CATs Eurosynth KiCad files (Electronics/Main), the input chain is
  a 33k series resistor from the jack tip to the MCU pin, with a BAV99 clamp to
  3V3/GND and a per channel diode. Those pins are all ADC inputs (D1/D2/D3/D6 are
  PA04/PA10/PA11/PB08), so a jack can read a control voltage and not just a gate.
  Two consequences: anything above 3V3 at the pin is clamped flat, and the board
  carries no pull-down of its own, so with INPUT_PULLDOWN the chip's internal one
  (20-60k, wide tolerance) both loads the incoming CV and sets the pin when
  nothing is plugged. A CV read wants runtime calibration, not a fixed scale.

  Serial is the USB CDC port and it works on this board (the upload's 1200 bps
  touch depends on it); the SERCOM UART pins are simply unused.

  Audio is a TC4 timer interrupt at AUDIO_RATE. The original firmware played
  samples from a busy-wait loop, which blocked the UI completely -- that is why
  HAGIWO has a toggle switch to stop playback before editing. Here the audio runs
  in the timer ISR and the main loop is free, so the parameters can be edited
  while the drums keep playing -- but the screen is lit only in SET, because this
  panel's SSD1306 charge pump bleeds a continuous hum into the DAC path.
*/
#pragma once

#include <Arduino.h>

#define I2C_OLED_ADDRESS        0x3C
#define I2C_OLED_SCREEN_WIDTH   128
#define I2C_OLED_SCREEN_HEIGHT  64

// verified on the board: the button that increases is on D8, the one that
// decreases is on D7 -- the opposite of the silkscreen order
#define PIN_BUT_UP              8
#define PIN_BUT_DOWN            7
#define PIN_BUT_SELECT          9
#define PIN_SW_MODE             10
#define PIN_DAC                 0

#define PIN_TRIG_0              1
#define PIN_TRIG_1              2
#define PIN_TRIG_2              3
#define PIN_TRIG_3              6

// 24000 Hz: a 48 MHz M0+ has 2000 cycles per sample, which is plenty for four
// voices of integer DSP, and 24 kHz keeps the DAC's images well above the
// audible band without needing a steep output filter.
#define AUDIO_RATE              24000
#define DAC_CENTER              512

// ------------------------------------------------------------------ audio ---
extern "C" void TC4_Handler(void);

static inline void audio_setup(){
  // DAC on GCLK0, enabled, sitting at mid scale
  GCLK->CLKCTRL.reg = (uint16_t)(GCLK_CLKCTRL_ID_DAC | GCLK_CLKCTRL_GEN_GCLK0 | GCLK_CLKCTRL_CLKEN);
  while (GCLK->STATUS.bit.SYNCBUSY);
  DAC->CTRLA.reg |= DAC_CTRLA_ENABLE;
  while (DAC->STATUS.bit.SYNCBUSY);
  DAC->DATA.reg = DAC_CENTER;

  // TC4 in 16 bit match-frequency mode at AUDIO_RATE
  GCLK->CLKCTRL.reg = (uint16_t)(GCLK_CLKCTRL_ID_TC4_TC5 | GCLK_CLKCTRL_GEN_GCLK0 | GCLK_CLKCTRL_CLKEN);
  while (GCLK->STATUS.bit.SYNCBUSY);

  TC4->COUNT16.CTRLA.reg = TC_CTRLA_MODE_COUNT16 | TC_CTRLA_WAVEGEN_MFRQ | TC_CTRLA_PRESCALER_DIV1;
  TC4->COUNT16.CC[0].reg = (uint16_t)(F_CPU / AUDIO_RATE - 1);
  while (TC4->COUNT16.STATUS.bit.SYNCBUSY);

  TC4->COUNT16.INTENSET.reg = TC_INTENSET_MC0;
  // Priority 1: higher than nothing, but BELOW the USB interrupt (the core puts
  // USB at 0). A 24 kHz audio ISR at 0 would delay the USB stack, and the
  // upload's 1200 bps touch reset needs that stack to stay responsive.
  NVIC_SetPriority(TC4_IRQn, 1);
  NVIC_EnableIRQ(TC4_IRQn);
  TC4->COUNT16.CTRLA.reg |= TC_CTRLA_ENABLE;
  while (TC4->COUNT16.STATUS.bit.SYNCBUSY);
}
