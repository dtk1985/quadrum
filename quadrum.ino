/*
  quadrum -- quadrum.ino

  A four voice drum synth for the HAGIWO 4ch sampler hardware (CATs Eurosynth
  PCB). No samples: every voice is synthesised, so the flash holds code instead
  of waveforms.

  Controls, in SET mode. In PLAY the screen is off, the buttons do nothing at
  all and whatever is held is forgotten, so the panel cannot be knocked.
    BUT UP / DOWN   on the algorithm field: a short press takes the next or
                    previous algorithm, and holding 0.7 s steps through the kits,
                    loading each one so it can be auditioned
                    on a value field (tune, decay, tone, level): a short press
                    steps the value, and holding scans through it, starting after
                    0.5 s and then one step every 0.1 s
    BUT SELECT      short press: next field (algorithm, tune, decay, tone, level,
                    then the next voice). Held 1 s: save into the current kit
    MODE switch     SET: screen on and editable. PLAY: screen off, charge pump
                    included, which is what keeps this panel's OLED out of the
                    DAC -- with it lit there is a continuous hum

  The screen shows one row per voice with its level bar, then the four parameters
  of the selected voice. Everything is drawn above row 55, because the panel
  cutout covers the bottom of the screen.
*/
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <FlashAsEEPROM_SAMD.h>
#include "Periphery.h"
#include "Voices.h"

Adafruit_SSD1306 display(I2C_OLED_SCREEN_WIDTH, I2C_OLED_SCREEN_HEIGHT, &Wire, -1);

void voices_defaults();     // used by kit_load() before it is defined

// ---------------------------------------------------------------- settings ---
#define SETTINGS_MAGIC 0xA7
#define NUM_KITS       8
#define KIT_VOICE_BYTES 9
#define MAGIC_ADDR     0
#define LASTKIT_ADDR   1
#define KIT_ADDR(k)    (2 + (k) * NUM_VOICES * KIT_VOICE_BYTES)
#define LAST_KIT_MAX   (2 + NUM_KITS * NUM_VOICES * KIT_VOICE_BYTES)

// The toggle switch reads as a level: one position is SET (screen on, editable),
// the other is PLAY (screen dark, so the OLED's charge pump and its I2C traffic
// stay away from the DAC). Flip this if the two come out swapped.
#define SW_SET_LEVEL   LOW
#define KIT_HOLD_MS    700      // on the algorithm field: held this long changes kit
#define SCAN_DELAY_MS  500      // on a value field: held this long starts scanning
#define SCAN_STEP_MS   100      // and then one step this often

void kit_save(uint8_t k){
  uint8_t buf[KIT_VOICE_BYTES];
  for (uint8_t i = 0; i < NUM_VOICES; i++){
    int n = 0;
    Voice &v = voice[i];
    buf[n++] = v.alg;
    buf[n++] = (uint8_t)(v.p_tune  >> 8);  buf[n++] = (uint8_t)(v.p_tune  & 0xFF);
    buf[n++] = (uint8_t)(v.p_decay >> 8);  buf[n++] = (uint8_t)(v.p_decay & 0xFF);
    buf[n++] = (uint8_t)(v.p_tone  >> 8);  buf[n++] = (uint8_t)(v.p_tone  & 0xFF);
    buf[n++] = (uint8_t)(v.p_level >> 8);  buf[n++] = (uint8_t)(v.p_level & 0xFF);
    for (int j = 0; j < KIT_VOICE_BYTES; j++)
      EEPROM.write(KIT_ADDR(k) + i * KIT_VOICE_BYTES + j, buf[j]);
  }
  EEPROM.write(MAGIC_ADDR, SETTINGS_MAGIC);
  EEPROM.commit();
}

void kit_load(uint8_t k){
  // a kit that was never saved reads back as 0xFF: hand out the starting kit
  // instead of four empty voices
  if (EEPROM.read(KIT_ADDR(k)) >= ALG_COUNT){
    voices_defaults();
    for (uint8_t i = 0; i < NUM_VOICES; i++) voice_update(i);
    return;
  }
  for (uint8_t i = 0; i < NUM_VOICES; i++){
    int a = KIT_ADDR(k) + i * KIT_VOICE_BYTES;
    Voice &v = voice[i];
    v.alg     = EEPROM.read(a + 0);
    v.p_tune  = ((uint16_t)EEPROM.read(a + 1) << 8) | EEPROM.read(a + 2);
    v.p_decay = ((uint16_t)EEPROM.read(a + 3) << 8) | EEPROM.read(a + 4);
    v.p_tone  = ((uint16_t)EEPROM.read(a + 5) << 8) | EEPROM.read(a + 6);
    v.p_level = ((uint16_t)EEPROM.read(a + 7) << 8) | EEPROM.read(a + 8);
    if (v.alg     >= ALG_COUNT) v.alg     = ALG_BD;
    if (v.p_tune  >  1023)     v.p_tune  = 1023;
    if (v.p_decay >  1023)     v.p_decay = 1023;
    if (v.p_tone  >  1023)     v.p_tone  = 1023;
    if (v.p_level >  1023)     v.p_level = 1023;
  }
  for (uint8_t i = 0; i < NUM_VOICES; i++) voice_update(i);
}

// A sensible starting point for every algorithm. Switching a voice to a new
// algorithm loads these, because a kick's tuning and decay mean nothing to a
// hi-hat: the fields are tune, decay, tone, level.
static const uint16_t ALG_DEFAULTS[ALG_COUNT][4] = {
  /* BD   */ { 480, 560, 700, 900 },
  /* SUB  */ { 300, 800, 500, 850 },
  /* SD   */ { 420, 676, 640, 800 },
  /* TOM  */ { 380, 600, 400, 800 },
  /* CLAP */ { 500, 776, 700, 750 },
  /* HAT  */ { 400, 656, 600, 700 },
  /* FM   */ { 450, 400, 600, 700 },
  /* RIM  */ { 500, 300, 600, 750 },
};

// ------------------------------------------------------------------- inputs --
#define NBTN 3
static const uint8_t BTN_PIN[NBTN] = { PIN_BUT_UP, PIN_BUT_DOWN, PIN_BUT_SELECT };
bool     btn_raw[NBTN], btn_stable[NBTN], btn_edge[NBTN], btn_release[NBTN], btn_long[NBTN];
uint32_t btn_change[NBTN], btn_down_at[NBTN];
uint32_t ui_repeat_at[NBTN];        // value scan timing, per direction button

void buttons_setup(){
  for (uint8_t i = 0; i < NBTN; i++){
    pinMode(BTN_PIN[i], INPUT_PULLUP);
    btn_raw[i] = btn_stable[i] = true;      // released = HIGH
    btn_change[i] = btn_down_at[i] = 0;
    btn_edge[i] = btn_release[i] = btn_long[i] = false;
  }
}

// Called while the screen is off and on entering SET: whatever is held must not
// turn into an edit later, that is exactly the accidental change to avoid.
void buttons_forget(uint32_t now){
  for (uint8_t i = 0; i < NBTN; i++){
    btn_long[i] = true;                 // a held button counts as already handled
    btn_edge[i] = btn_release[i] = false;
    ui_repeat_at[i] = now + SCAN_DELAY_MS;
  }
}

void buttons_poll(uint32_t now){
  for (uint8_t i = 0; i < NBTN; i++){
    bool raw = (digitalRead(BTN_PIN[i]) == LOW);
    btn_edge[i] = false;
    btn_release[i] = false;
    if (raw != btn_raw[i]){ btn_raw[i] = raw; btn_change[i] = now; }
    if ((now - btn_change[i]) > 5 && btn_stable[i] != raw){
      btn_stable[i] = raw;
      if (raw){ btn_edge[i] = true; btn_down_at[i] = now; btn_long[i] = false; }
      else      btn_release[i] = true;
    }
  }
}

uint16_t btn_held_ms(uint8_t i, uint32_t now){
  return btn_stable[i] ? (uint16_t)(now - btn_down_at[i]) : 0;
}

// ---------------------------------------------------------------- trigger in --
extern "C" void TC4_Handler(void){
  TC4->COUNT16.INTFLAG.reg = TC_INTFLAG_MC0;
  render_audio();
}

static void trig_isr_0(){ voice[0].trigger = 1; }
static void trig_isr_1(){ voice[1].trigger = 1; }
static void trig_isr_2(){ voice[2].trigger = 1; }
static void trig_isr_3(){ voice[3].trigger = 1; }

// --------------------------------------------------------------- the editor --
#define FIELD_ALG   0
#define FIELD_TUNE  1
#define FIELD_DECAY 2
#define FIELD_TONE  3
#define FIELD_LEVEL 4
#define NFIELDS     5

uint8_t ui_voice = 0, ui_field = FIELD_ALG, ui_kit = 0;
bool    ui_set_mode = false, ui_dirty = true;

static const char FIELD_NAME[NFIELDS][4] = { "ALG", "TUN", "DEC", "TON", "LEV" };

void ui_show_field(){
  ui_dirty = true;
  voice_update(ui_voice);
}

void ui_step(int16_t delta){
  Voice &v = voice[ui_voice];
  if (ui_field == FIELD_ALG){
    int16_t a = (int16_t)v.alg + delta;
    while (a < 0) a += ALG_COUNT;
    while (a >= ALG_COUNT) a -= ALG_COUNT;
    v.alg     = (uint8_t)a;
    v.p_tune  = ALG_DEFAULTS[v.alg][0];
    v.p_decay = ALG_DEFAULTS[v.alg][1];
    v.p_tone  = ALG_DEFAULTS[v.alg][2];
    v.p_level = ALG_DEFAULTS[v.alg][3];
  } else {
    uint16_t *p = (ui_field == FIELD_TUNE)  ? &v.p_tune :
                  (ui_field == FIELD_DECAY) ? &v.p_decay :
                  (ui_field == FIELD_TONE)  ? &v.p_tone  : &v.p_level;
    int16_t val = (int16_t)*p + delta;
    if (val < 0) val = 0;
    if (val > 1023) val = 1023;
    *p = (uint16_t)val;
  }
  ui_show_field();
}

// One press, one step. A single step of 16 never changed the algorithm at all:
// 16 is a multiple of the eight algorithms, so the field sat still. The sizes
// are chosen so a step is audible and the whole range is a sane number of
// presses: tune about a semitone, decay and tone an eighth of the range,
// level about 2 dB.
int16_t ui_step_size(uint8_t field){
  switch (field){
    case FIELD_ALG:   return 1;
    case FIELD_TUNE:  return 60;
    case FIELD_DECAY: return 128;
    case FIELD_TONE:  return 128;
    default:          return 32;
  }
}

void ui_next_field(){
  if (++ui_field >= NFIELDS){ ui_field = FIELD_ALG; ui_voice = (uint8_t)((ui_voice + 1) % NUM_VOICES); }
  ui_dirty = true;
}

// ------------------------------------------------------------------ display --
// The front panel cutout covers the bottom of the OLED, so everything is drawn
// above row 55: header, four voice rows, then two parameter rows.
#define ROW_Y(i)   (7 + (i) * 8)         // 7, 15, 23, 31
#define PARAM_Y1   39
#define PARAM_Y2   47
#define FIELD_W    60

static void fmt_note(char *out, size_t n, uint32_t hz){
  static const char *NM[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
  if (hz < 16){ snprintf(out, n, "---"); return; }
  int32_t semi = (int32_t)(12.0f * log2f((float)hz / 16.3516f) + 0.5f);
  int32_t oct  = semi / 12;
  if (oct < 0) oct = 0;
  snprintf(out, n, "%s%ld", NM[semi % 12], (long)oct);
}

static void fmt_decay(char *out, size_t n, uint16_t ms){
  if (ms >= 1000)   snprintf(out, n, "%.2fs", (double)ms / 1000.0);
  else if (ms >= 10) snprintf(out, n, "%ums", (unsigned)ms);
  else               snprintf(out, n, "%.1fms", (double)ms);
}

static void fmt_level(char *out, size_t n, uint16_t p){
  if (p < 4){ snprintf(out, n, "OFF"); return; }
  snprintf(out, n, "%.1fdB", 20.0f * log10f((float)p / 1023.0f));
}

// the tone control means something different in every algorithm, so name it
static void fmt_tone(char *out, size_t n, Voice &v){
  switch (v.alg){
    case ALG_BD:
    case ALG_TOM: {
      uint32_t r = v.inc[0] ? (uint32_t)(((uint64_t)v.inc_start * 100u) / v.inc[0]) : 100u;
      snprintf(out, n, "%u.%ux", (unsigned)(r / 100), (unsigned)((r % 100) / 10));
      break;
    }
    case ALG_SD:
    case ALG_CLAP:
    case ALG_RIM:
      snprintf(out, n, "nz%u%%", (unsigned)((v.mix * 100u) / 255u));
      break;
    case ALG_FM: {
      uint32_t i = v.inc[0] ? (uint32_t)(((uint64_t)v.fm_depth * 10u) / v.inc[0]) : 0u;
      snprintf(out, n, "fm%u.%u", (unsigned)(i / 10), (unsigned)(i % 10));
      break;
    }
    default:
      snprintf(out, n, "mt%u%%", (unsigned)((v.p_tone * 100u) / 1023u));
      break;
  }
}

void draw_row(uint8_t i){
  uint8_t y = ROW_Y(i);
  Voice &v = voice[i];
  bool sel = (i == ui_voice);
  if (sel) display.fillRect(0, y, 128, 8, SSD1306_WHITE);
  display.setTextColor(sel ? SSD1306_BLACK : SSD1306_WHITE, sel ? SSD1306_WHITE : SSD1306_BLACK);
  display.setCursor(0, y);
  char line[22];
  snprintf(line, sizeof(line), "%u %-4s", (unsigned)(i + 1), ALG_NAME[v.alg]);
  display.print(line);
  uint8_t bar = (uint8_t)((uint32_t)v.p_level * 11 / 1024);
  display.setCursor(46, y);
  for (uint8_t b = 0; b < 11; b++) display.print(b < bar ? '#' : '.');
  if (sel && ui_field == FIELD_ALG){
    display.fillRect(10, y, 30, 8, SSD1306_WHITE);
    display.setTextColor(SSD1306_BLACK, SSD1306_WHITE);
    display.setCursor(10, y);
    snprintf(line, sizeof(line), "%-4s", ALG_NAME[v.alg]);
    display.print(line);
  }
}

void draw_field(uint8_t field, uint8_t x, uint8_t y, const char *value){
  bool act = (field == ui_field);
  if (act) display.fillRect(x, y, FIELD_W, 8, SSD1306_WHITE);
  display.setTextColor(act ? SSD1306_BLACK : SSD1306_WHITE, act ? SSD1306_WHITE : SSD1306_BLACK);
  display.setCursor(x, y);
  display.print(value);
}

void draw_ui(){
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE, SSD1306_BLACK);

  display.setCursor(0, 0);
  display.print("SET");
  display.setCursor(92, 0);
  char head[14];
  snprintf(head, sizeof(head), "KIT %u", (unsigned)(ui_kit + 1));
  display.print(head);

  for (uint8_t i = 0; i < NUM_VOICES; i++) draw_row(i);

  Voice &v = voice[ui_voice];
  char val[16], line[16];
  fmt_note(val, sizeof(val), v.base_hz);
  snprintf(line, sizeof(line), "TUN %s", val);
  draw_field(FIELD_TUNE, 0, PARAM_Y1, line);

  fmt_decay(val, sizeof(val), v.decay_ms);
  snprintf(line, sizeof(line), "DEC %s", val);
  draw_field(FIELD_DECAY, 64, PARAM_Y1, line);

  fmt_tone(val, sizeof(val), v);
  snprintf(line, sizeof(line), "TON %s", val);
  draw_field(FIELD_TONE, 0, PARAM_Y2, line);

  fmt_level(val, sizeof(val), v.p_level);
  snprintf(line, sizeof(line), "LEV %s", val);
  draw_field(FIELD_LEVEL, 64, PARAM_Y2, line);

  display.display();
}

// ------------------------------------------------------------------- screen --
// PLAY means the panel is dark. Turning the display off also turns its charge
// pump off, which is what keeps the panel out of the DAC path.
void screen_off(){
  display.ssd1306_command(SSD1306_DISPLAYOFF);
  display.ssd1306_command(SSD1306_CHARGEPUMP);
  display.ssd1306_command(0x10);            // charge pump off
}

void screen_on(){
  display.ssd1306_command(SSD1306_CHARGEPUMP);
  display.ssd1306_command(0x14);            // charge pump on
  display.ssd1306_command(SSD1306_DISPLAYON);
  ui_dirty = true;
}

// --------------------------------------------------------------------- setup --
void voices_defaults(){
  // a starting kit: kick, snare, closed hat, clap
  static const uint8_t START[NUM_VOICES] = { ALG_BD, ALG_SD, ALG_HAT, ALG_CLAP };
  for (uint8_t i = 0; i < NUM_VOICES; i++){
    voice[i].alg     = START[i];
    voice[i].p_tune  = ALG_DEFAULTS[START[i]][0];
    voice[i].p_decay = ALG_DEFAULTS[START[i]][1];
    voice[i].p_tone  = ALG_DEFAULTS[START[i]][2];
    voice[i].p_level = ALG_DEFAULTS[START[i]][3];
  }
}

void settings_load(){
  voices_defaults();
  if (EEPROM.read(MAGIC_ADDR) != SETTINGS_MAGIC){
    // first run: seed every kit from the starting kit so none of them is empty
    for (uint8_t i = 0; i < NUM_VOICES; i++) voice_update(i);
    for (uint8_t k = 0; k < NUM_KITS; k++) kit_save(k);
    EEPROM.write(LASTKIT_ADDR, 0);
    EEPROM.commit();
    ui_kit = 0;
  } else {
    uint8_t last = EEPROM.read(LASTKIT_ADDR);
    ui_kit = (last < NUM_KITS) ? last : 0;
    kit_load(ui_kit);
  }
}

// Load a kit by hand from the panel: a long press on UP or DOWN steps through
// the kits and loads each one, so they can be auditioned against the triggers.
void kit_step(int8_t dir){
  int8_t k = (int8_t)ui_kit + dir;
  if (k < 0) k = NUM_KITS - 1;
  if (k >= NUM_KITS) k = 0;
  ui_kit = (uint8_t)k;
  kit_load(ui_kit);
  EEPROM.write(LASTKIT_ADDR, ui_kit);
  EEPROM.commit();
  ui_dirty = true;
}

// Hold SELECT while the board powers up (that is, while the USB lead goes in) to
// read the four input jacks as voltages instead of gates, over the USB serial
// port at 115200. Each pin is shown twice: with the internal pull-down enabled,
// which is the normal trigger setup and also loads an incoming control voltage,
// and with no pull at all, which is the honest reading of what the jack carries.
void diag_loop(){
  Serial.begin(115200);
  analogReadResolution(12);
  const uint8_t pin[4] = { PIN_TRIG_0, PIN_TRIG_1, PIN_TRIG_2, PIN_TRIG_3 };
  for (;;){
    for (uint8_t i = 0; i < 4; i++){
      pinMode(pin[i], INPUT_PULLDOWN);
      delay(2);
      const int gate = digitalRead(pin[i]);
      const int pulled = analogRead(pin[i]);
      pinMode(pin[i], INPUT);
      delay(2);
      const int floating = analogRead(pin[i]);
      pinMode(pin[i], INPUT_PULLDOWN);
      Serial.print("  in"); Serial.print(i + 1);
      Serial.print(" gate=");     Serial.print(gate);
      Serial.print(" pulled=");   Serial.print(pulled);
      Serial.print(" floating="); Serial.print(floating);
    }
    Serial.print("   mode=");
    Serial.println(digitalRead(PIN_SW_MODE) ? "hi" : "lo");
    delay(300);
  }
}

void setup(){
  buttons_setup();
  pinMode(PIN_SW_MODE, INPUT_PULLUP);
  if (digitalRead(PIN_BUT_SELECT) == LOW) diag_loop();   // diagnostics, see above

  pinMode(PIN_TRIG_0, INPUT_PULLDOWN);
  pinMode(PIN_TRIG_1, INPUT_PULLDOWN);
  pinMode(PIN_TRIG_2, INPUT_PULLDOWN);
  pinMode(PIN_TRIG_3, INPUT_PULLDOWN);
  attachInterrupt(PIN_TRIG_0, trig_isr_0, RISING);
  attachInterrupt(PIN_TRIG_1, trig_isr_1, RISING);
  attachInterrupt(PIN_TRIG_2, trig_isr_2, RISING);
  attachInterrupt(PIN_TRIG_3, trig_isr_3, RISING);

  engine_setup();

  Wire.begin();
  if (!display.begin(SSD1306_SWITCHCAPVCC, I2C_OLED_ADDRESS)){
    // no screen: the drums still play
  }

  settings_load();

  ui_set_mode = (digitalRead(PIN_SW_MODE) == SW_SET_LEVEL);
  if (ui_set_mode){ screen_on(); ui_dirty = true; }
  else              screen_off();

  audio_setup();          // from here on the timer interrupt owns the DAC
}

// ---------------------------------------------------------------------- loop --
void loop(){
  uint32_t now = millis();
  buttons_poll(now);

  bool set_mode = (digitalRead(PIN_SW_MODE) == SW_SET_LEVEL);
  if (set_mode != ui_set_mode){
    ui_set_mode = set_mode;
    if (set_mode) screen_on();
    else          screen_off();
  }

  if (!ui_set_mode){
    // PLAY: screen off, panel inert. Forget whatever is held so nothing can be
    // knocked by accident.
    buttons_forget(now);
    return;
  }

  const bool alg_field = (ui_field == FIELD_ALG);
  for (uint8_t i = 0; i < 2; i++){
    int8_t dir = (i == 0) ? 1 : -1;
    if (alg_field){
      // choosing a drum: a long hold changes kit, a short press takes the next
      // algorithm (and its starting values)
      if (btn_stable[i] && !btn_long[i] && btn_held_ms(i, now) > KIT_HOLD_MS){
        btn_long[i] = true;
        kit_step(dir);
      }
      if (btn_release[i] && !btn_long[i])
        ui_step((int16_t)(dir * ui_step_size(ui_field)));
    } else {
      // editing a value: a short press steps, holding scans without tapping
      if (btn_edge[i]){
        ui_step((int16_t)(dir * ui_step_size(ui_field)));
        ui_repeat_at[i] = now + SCAN_DELAY_MS;
        btn_long[i] = true;
      }
      if (btn_stable[i] && btn_long[i] && now >= ui_repeat_at[i]){
        ui_step((int16_t)(dir * ui_step_size(ui_field)));
        ui_repeat_at[i] = now + SCAN_STEP_MS;
      }
    }
  }

  // SELECT: a short press moves to the next field, a long press saves the
  // current four voices into the selected kit
  if (btn_stable[2] && !btn_long[2] && btn_held_ms(2, now) > 1000){
    btn_long[2] = true;
    kit_save(ui_kit);
    EEPROM.write(LASTKIT_ADDR, ui_kit);
    EEPROM.commit();
    ui_dirty = true;
  }
  if (btn_release[2] && !btn_long[2]) ui_next_field();

  if (ui_dirty){ draw_ui(); ui_dirty = false; }
}
