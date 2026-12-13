/*
  quadrum -- Voices.h

  The four voice engine: eight drum algorithms, a per-voice parameter set, and
  the per sample render that the audio timer interrupt calls.

  Everything here runs in the audio interrupt, so it is integer only and avoids
  division. The expensive parts (frequency to phase increment, which needs a
  64 bit divide) happen once per parameter change in voice_update(), never per
  sample.

  Algorithms, all classic analogue drum topologies rather than samples:
    BD    sine with a pitch sweep and a fast amp decay         (808 bass drum)
    SUB   long pure low sine, no sweep                         (dub kick)
    SD    two detuned tones plus high passed noise             (808 snare)
    TOM   sine with a small pitch bend                          (tom)
    CLAP  noise in three bursts with a decaying tail            (handclap)
    HAT   six square oscillators, the 808 metal tone            (closed/open hat)
    FM    two operator FM percussion                             (metallic perc)
    RIM   short high tone with a noise tick                      (rimshot)
*/
#pragma once

#include "Periphery.h"

#define NUM_VOICES   4
#define ENV_MAX      1023
// The envelope keeps ENV_FRAC fractional bits. Without them the decay step
// (env >> shift) rounds to zero as soon as the envelope is smaller than 2^shift,
// which turned every long decay into the same ~43 ms linear ramp: the pot did
// nothing above shift 10. With the extra precision a shift step really does
// double the decay.
#define ENV_FRAC     6
#define ENV_MAX_F    ((uint32_t)ENV_MAX << ENV_FRAC)
#define SINE_BITS    9
#define SINE_SIZE    (1 << SINE_BITS)

enum {
  ALG_BD = 0, ALG_SUB, ALG_SD, ALG_TOM, ALG_CLAP, ALG_HAT, ALG_FM, ALG_RIM, ALG_COUNT
};
static const char ALG_NAME[ALG_COUNT][5] = {
  "BD", "SUB", "SD", "TOM", "CLAP", "HAT", "FM", "RIM"
};

struct Voice {
  // ---- edited parameters (0..1023, what the UI changes) ----
  uint8_t  alg;
  uint16_t p_tune, p_decay, p_tone, p_level;
  // ---- derived, refreshed by voice_update() ----
  uint32_t inc[6];        // base phase increments (HAT uses all six)
  uint32_t inc_start;     // swept start increment (BD, TOM)
  uint8_t  env_shift;     // amplitude envelope decay shift
  uint8_t  env2_shift;    // secondary envelope (snare snap, clap burst)
  uint8_t  sweep_shift;   // pitch envelope shift
  uint8_t  sweep_hi;      // pitch envelope reaches this (1 = no sweep)
  uint8_t  mix;           // tone/noise balance, 0 = body, 255 = noise
  uint8_t  filt_shift;    // one pole high pass / low pass amount
  int32_t  fm_depth;      // FM index in increment units
  uint16_t level;         // output level 0..1023
  uint32_t base_hz;       // base pitch, for the note name on screen
  uint16_t decay_ms;      // envelope length, for the display
  // ---- runtime ----
  volatile uint8_t trigger;
  uint32_t ph[6];
  uint32_t inc_cur;
  uint32_t env, env2;
  uint32_t noise;
  int32_t  hp, lp;
  uint8_t  burst;
  uint16_t burst_cnt;
};

Voice voice[NUM_VOICES];
int16_t sine_tab[SINE_SIZE + 1];      // one extra entry so interpolation can read past the end

// ------------------------------------------------------------------ tables ---
static inline void engine_setup(){
  for (uint16_t i = 0; i <= SINE_SIZE; i++){
    float s = sinf(2.0f * (float)M_PI * (float)i / (float)SINE_SIZE);
    sine_tab[i] = (int16_t)(s * 1023.0f);
  }
}

// ------------------------------------------------------------------ helpers --
// phase: 32 bits per sine cycle, top SINE_BITS bits index the table
static inline int32_t sine_lookup(uint32_t ph){
  uint32_t idx  = ph >> (32 - SINE_BITS);
  uint32_t frac = (ph >> (32 - SINE_BITS - 8)) & 0xFF;
  int32_t a = sine_tab[idx];
  int32_t b = sine_tab[idx + 1];
  return a + (((b - a) * (int32_t)frac) >> 8);
}

static inline uint32_t hz_to_inc(uint32_t hz){
  return (uint32_t)(((uint64_t)hz << 32) / AUDIO_RATE);
}

static inline uint32_t noise_next(uint32_t *st){
  uint32_t n = *st;
  n = (n >> 1) ^ (uint32_t)(-(int32_t)(n & 1u) & 0xB400u);
  *st = n;
  return n;
}

static inline int32_t noise_sig(uint32_t *st){       // about +/-1024
  return (int32_t)((int16_t)noise_next(st)) >> 5;
}

static inline int32_t square_sig(uint32_t ph){       // +/-1023
  return (ph & 0x80000000u) ? 1023 : -1023;
}

static inline uint32_t env_decay(uint32_t e, uint8_t shift){
  if (!e) return 0;
  uint32_t d = (e >> shift) + 1;
  return (e > d) ? (e - d) : 0;
}

static inline uint32_t map_hz(uint16_t p, uint32_t lo, uint32_t hi){
  return lo + (((uint32_t)p * (hi - lo)) >> 10);
}

static inline uint8_t map_shift(uint16_t p, uint8_t lo, uint8_t hi){
  return (uint8_t)(lo + (((uint32_t)p * (hi - lo)) >> 10));
}

// How long an envelope of this shift lasts, near enough: the exponential runs
// from 1023 to zero in about seven time constants and the +1 term adds one more
// linear ramp of 2^shift samples, so about 8 * 2^shift samples.
static inline uint16_t env_ms(uint8_t shift){
  // the envelope falls from ENV_MAX to zero in about ln(1023 << ENV_FRAC) time
  // constants, near enough 11
  return (uint16_t)(((uint32_t)(1UL << shift) * 11UL * 1000UL) / AUDIO_RATE);
}

// ------------------------------------------------------------- derivation ---
// Called from the main loop whenever a parameter changes. No float, no division
// per sample, and the only 64 bit divide is inside hz_to_inc().
void voice_update(uint8_t i){
  Voice &v = voice[i];
  v.level = v.p_level;
  uint8_t t = (uint8_t)(v.p_tone >> 2);              // 0..255

  switch (v.alg){
    case ALG_BD: {
      uint32_t hz = map_hz(v.p_tune, 40, 110);
      v.base_hz = hz;
      v.inc[0] = hz_to_inc(hz);
      v.inc_start = (v.inc[0] * (16 + (v.p_tone >> 6))) >> 3;   // sweep 2x .. 3.9x
      v.sweep_shift = 9;
      v.env_shift = map_shift(v.p_decay, 7, 13);
      v.env2_shift = 13;
      v.decay_ms = env_ms(v.env_shift);
      break;
    }
    case ALG_SUB: {
      uint32_t hz = map_hz(v.p_tune, 25, 70);
      v.base_hz = hz;
      v.inc[0] = hz_to_inc(hz);
      v.inc_start = v.inc[0];
      v.env_shift = map_shift(v.p_decay, 9, 14);
      v.env2_shift = 14;
      v.decay_ms = env_ms(v.env_shift);
      break;
    }
    case ALG_SD: {
      uint32_t hz = map_hz(v.p_tune, 150, 350);
      v.base_hz = hz;
      v.inc[0] = hz_to_inc(hz);
      v.inc[1] = (v.inc[0] * 3) >> 1;                 // 3:2, a fifth up
      v.env_shift  = map_shift(v.p_decay, 4, 9);      // tonal body
      v.env2_shift = map_shift(v.p_decay, 5, 10);     // noise tail, a bit longer
      v.decay_ms = env_ms(v.env2_shift);              // the tail is what you hear
      v.mix = t;
      v.filt_shift = map_shift(v.p_tone, 2, 5);
      break;
    }
    case ALG_TOM: {
      uint32_t hz = map_hz(v.p_tune, 70, 250);
      v.base_hz = hz;
      v.inc[0] = hz_to_inc(hz);
      v.inc_start = (v.inc[0] * (8 + (v.p_tone >> 7))) >> 3;    // bend 1.0x .. 1.9x
      v.sweep_shift = 10;
      v.env_shift = map_shift(v.p_decay, 6, 12);
      v.env2_shift = 12;
      v.decay_ms = env_ms(v.env_shift);
      break;
    }
    case ALG_CLAP: {
      v.env_shift  = map_shift(v.p_decay, 7, 12);     // tail
      v.base_hz = map_hz(v.p_tune, 800, 2500);        // band pass centre
      v.decay_ms = env_ms(v.env_shift);
      v.env2_shift = 13;                              // burst gate
      v.filt_shift = map_shift(v.p_tune, 2, 5);       // band pass centre
      v.mix = t;
      break;
    }
    case ALG_HAT: {
      // the 808's six square oscillators, scaled by the tune pot
      static const uint16_t RATIO[6] = { 1000, 1447, 1617, 1926, 2503, 2664 };
      uint32_t base = map_hz(v.p_tune, 250, 600);
      v.base_hz = base;
      for (uint8_t k = 0; k < 6; k++)
        v.inc[k] = (uint32_t)(((((uint64_t)base * RATIO[k]) / 1000) << 32) / AUDIO_RATE);
      v.env_shift  = map_shift(v.p_decay, 1, 8);      // short = closed, long = open
      v.decay_ms = env_ms(v.env_shift);
      v.env2_shift = 8;
      v.filt_shift = map_shift(v.p_tone, 1, 4);       // metal high pass
      break;
    }
    case ALG_FM: {
      uint32_t hz = map_hz(v.p_tune, 150, 800);
      v.base_hz = hz;
      v.inc[0] = hz_to_inc(hz);
      v.inc[1] = (v.inc[0] * 141) / 100;
      v.fm_depth = (int32_t)(v.inc[0] >> 1) + (int32_t)(((uint64_t)v.inc[0] * v.p_tone) >> 11);
      v.env_shift  = map_shift(v.p_decay, 4, 10);
      v.env2_shift = map_shift(v.p_decay, 2, 8);      // index envelope, faster
      v.decay_ms = env_ms(v.env_shift);
      break;
    }
    case ALG_RIM: {
      uint32_t hz = map_hz(v.p_tune, 600, 1800);
      v.base_hz = hz;
      v.inc[0] = hz_to_inc(hz);
      v.env_shift  = map_shift(v.p_decay, 1, 5);
      v.env2_shift = 4;
      v.decay_ms = env_ms(v.env_shift);
      v.mix = t;
      break;
    }
  }
}

// ------------------------------------------------------------- note start ---
// Called from the audio interrupt when the trigger flag is set.
static inline void voice_note_on(Voice &v){
  v.env  = ENV_MAX_F;
  v.env2 = ENV_MAX_F;
  for (uint8_t k = 0; k < 6; k++) v.ph[k] = 0;
  v.inc_cur = v.inc_start;
  v.hp = 0;
  v.lp = 0;
  v.noise = 0x1234ABCDu;
  if (v.alg == ALG_CLAP){ v.burst = 3; v.burst_cnt = 0; }
  else v.burst = 0;
}

// -------------------------------------------------------------- rendering ---
#define CLAP_ON_MS   2
#define CLAP_GAP_MS  7
#define CLAP_ON      (AUDIO_RATE * CLAP_ON_MS / 1000)
#define CLAP_GAP     (AUDIO_RATE * CLAP_GAP_MS / 1000)

static inline int32_t voice_render(Voice &v){
  int32_t out = 0;
  const uint16_t e1 = (uint16_t)(v.env  >> ENV_FRAC);      // 0..1023
  const uint16_t e2 = (uint16_t)(v.env2 >> ENV_FRAC);

  switch (v.alg){
    case ALG_BD:
    case ALG_SUB:
    case ALG_TOM: {
      if (v.alg != ALG_SUB && v.inc_cur > v.inc[0] + 64){
        uint32_t d = (v.inc_cur - v.inc[0]) >> v.sweep_shift;
        v.inc_cur -= (d ? d : 1);
      } else v.inc_cur = v.inc[0];
      v.ph[0] += v.inc_cur;
      out = (sine_lookup(v.ph[0]) * (int32_t)e1) >> 10;
      break;
    }
    case ALG_SD: {
      v.ph[0] += v.inc[0];
      v.ph[1] += v.inc[1];
      int32_t body = (sine_lookup(v.ph[0]) + sine_lookup(v.ph[1])) >> 1;
      int32_t nz = noise_sig(&v.noise);
      v.hp += (nz - v.hp) >> v.filt_shift;
      int32_t snap = nz - v.hp;
      int32_t m = (int32_t)v.mix;
      out = ((body * (255 - m)) >> 8) * (int32_t)e1 >> 10;
      out += ((snap * m) >> 8) * (int32_t)e2 >> 10;
      break;
    }
    case ALG_CLAP: {
      if (v.burst){
        if (++v.burst_cnt < CLAP_ON){
          v.env2 = ENV_MAX_F;
        } else if (v.burst_cnt < CLAP_ON + CLAP_GAP){
          v.env2 = 0;
        } else {
          v.burst_cnt = 0;
          v.burst--;
          v.env2 = ENV_MAX_F;
        }
      } else {
        v.env2 = 0;
      }
      int32_t nz = noise_sig(&v.noise);
      v.hp += (nz - v.hp) >> v.filt_shift;             // high pass
      int32_t bp = nz - v.hp;
      v.lp += (bp - v.lp) >> 2;                        // and a gentle low pass
      int32_t amp = v.env2 ? ENV_MAX : (int32_t)e1;   // burst, else the tail
      int32_t m = (int32_t)v.mix;
      int32_t clean = v.lp;
      int32_t bright = bp;
      out = (((clean * (255 - m)) >> 8) + ((bright * m) >> 8)) * amp >> 10;
      break;
    }
    case ALG_HAT: {
      int32_t metal = 0;
      for (uint8_t k = 0; k < 6; k++){
        v.ph[k] += v.inc[k];
        metal += square_sig(v.ph[k]);
      }
      metal >>= 2;                                     // six squares, +/-(1.5 x 1023)
      v.hp += (metal - v.hp) >> v.filt_shift;          // the metal difference tone
      int32_t hpf = metal - v.hp;
      out = (hpf * (int32_t)e1) >> 10;
      break;
    }
    case ALG_FM: {
      v.ph[1] += v.inc[1];
      int32_t mod = (int32_t)(((int64_t)sine_lookup(v.ph[1]) * v.fm_depth) >> 10);
      int32_t dev = (mod >> 10) * (int32_t)e2;
      v.ph[0] += (uint32_t)((int32_t)v.inc[0] + dev);
      out = (sine_lookup(v.ph[0]) * (int32_t)e1) >> 10;
      break;
    }
    case ALG_RIM: {
      v.ph[0] += v.inc[0];
      int32_t nz = noise_sig(&v.noise);
      int32_t m = (int32_t)v.mix;
      int32_t tone = (sine_lookup(v.ph[0]) * (int32_t)e1) >> 10;
      int32_t tick = ((nz * (int32_t)e2) >> 10);
      out = ((tone * (255 - m)) >> 8) + ((tick * m) >> 8);
      break;
    }
  }

  // envelopes always decay, even when the level is turned down
  v.env  = env_decay(v.env,  v.env_shift);
  v.env2 = env_decay(v.env2, v.env2_shift);

  return (out * (int32_t)v.level) >> 10;
}

// The audio interrupt. Triggers are latched by the pin change interrupts and
// consumed here, so a hit lands within one sample of the gate.
static inline void render_audio(){
  for (uint8_t i = 0; i < NUM_VOICES; i++)
    if (voice[i].trigger){ voice[i].trigger = 0; voice_note_on(voice[i]); }

  int32_t mix = 0;
  for (uint8_t i = 0; i < NUM_VOICES; i++) mix += voice_render(voice[i]);

  // soft ceiling: four voices at full level must not hard clip the DAC
  if      (mix >  480) mix =  480 + ((mix - 480) >> 2);
  else if (mix < -512) mix = -512 + ((mix + 512) >> 2);
  if      (mix >  511) mix =  511;
  else if (mix < -512) mix = -512;

  DAC->DATA.reg = (uint16_t)(DAC_CENTER + mix);
}
