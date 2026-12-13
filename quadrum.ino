/*
  quadrum -- quadrum.ino

  A four voice drum synth for the HAGIWO 4ch sampler hardware (CATs Eurosynth
  PCB). No samples: every voice is synthesised, so the flash holds code instead
  of waveforms and every parameter is editable while the drums play.

  Controls
    BUT UP / DOWN   edit the current field, or pick a kit in KIT mode
    BUT SELECT      next field (algorithm, tune, decay, tone, level, next voice),
                    or LOAD the selected kit in KIT mode
    SELECT held     saves the current four voices into the selected kit
    MODE switch     EDIT mode / KIT mode

  The screen shows one row per voice with its level bar, then the four
  parameters of the selected voice on the bottom two lines.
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

// The toggle switch reads as a level: which position is KIT mode depends on how
// the switch is mounted, so flip this if the two modes come out swapped.
#define SW_KIT_LEVEL   LOW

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

// ------------------------------------------------------------------- inputs --
#define NBTN 3
static const uint8_t BTN_PIN[NBTN] = { PIN_BUT_UP, PIN_BUT_DOWN, PIN_BUT_SELECT };
bool     btn_raw[NBTN], btn_stable[NBTN], btn_edge[NBTN];
uint32_t btn_change[NBTN], btn_down_at[NBTN];

void buttons_setup(){
  for (uint8_t i = 0; i < NBTN; i++){
    pinMode(BTN_PIN[i], INPUT_PULLUP);
    btn_raw[i] = btn_stable[i] = true;      // released = HIGH
    btn_change[i] = btn_down_at[i] = 0;
    btn_edge[i] = false;
  }
}

void buttons_poll(uint32_t now){
  for (uint8_t i = 0; i < NBTN; i++){
    bool raw = (digitalRead(BTN_PIN[i]) == LOW);
    btn_edge[i] = false;
    if (raw != btn_raw[i]){ btn_raw[i] = raw; btn_change[i] = now; }
    if ((now - btn_change[i]) > 5 && btn_stable[i] != raw){
      btn_stable[i] = raw;
      if (raw){ btn_edge[i] = true; btn_down_at[i] = now; }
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
bool    ui_kit_mode = false, ui_dirty = true;
uint32_t ui_repeat_at = 0;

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
    v.alg = (uint8_t)a;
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
  if (ms >= 1000) snprintf(out, n, "%.2fs", (double)ms / 1000.0);
  else            snprintf(out, n, "%ums", (unsigned)ms);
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
  bool sel = (!ui_kit_mode && i == ui_voice);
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
  bool act = (!ui_kit_mode && field == ui_field);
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
  display.print(ui_kit_mode ? "KIT SELECT" : "EDIT");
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

// --------------------------------------------------------------------- setup --
void voices_defaults(){
  // a starting kit: kick, snare, closed hat, clap
  voice[0].alg = ALG_BD;   voice[0].p_tune = 480; voice[0].p_decay = 560; voice[0].p_tone = 700; voice[0].p_level = 900;
  voice[1].alg = ALG_SD;   voice[1].p_tune = 420; voice[1].p_decay = 420; voice[1].p_tone = 640; voice[1].p_level = 800;
  voice[2].alg = ALG_HAT;  voice[2].p_tune = 400; voice[2].p_decay = 400; voice[2].p_tone = 600; voice[2].p_level = 700;
  voice[3].alg = ALG_CLAP; voice[3].p_tune = 500; voice[3].p_decay = 520; voice[3].p_tone = 700; voice[3].p_level = 750;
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

void setup(){
  buttons_setup();
  pinMode(PIN_SW_MODE, INPUT_PULLUP);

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
  display.clearDisplay();
  display.display();

  settings_load();

  audio_setup();          // from here on the timer interrupt owns the DAC
}

// ---------------------------------------------------------------------- loop --
void loop(){
  uint32_t now = millis();
  buttons_poll(now);

  bool kit_mode = (digitalRead(PIN_SW_MODE) == SW_KIT_LEVEL);
  if (kit_mode != ui_kit_mode){ ui_kit_mode = kit_mode; ui_dirty = true; }

  // SELECT held for a second saves the current voices into the current kit
  if (btn_held_ms(2, now) > 1000 && btn_stable[2]){
    static uint32_t saved_at = 0;
    if (now - saved_at > 1200){
      kit_save(ui_kit);
      EEPROM.write(LASTKIT_ADDR, ui_kit);
      EEPROM.commit();
      saved_at = now;
      ui_dirty = true;
    }
  }

  if (ui_kit_mode){
    if (btn_edge[0]){ ui_kit = (uint8_t)((ui_kit == 0) ? NUM_KITS - 1 : ui_kit - 1); ui_dirty = true; }
    if (btn_edge[1]){ ui_kit = (uint8_t)((ui_kit + 1) % NUM_KITS); ui_dirty = true; }
    if (btn_edge[2]){ kit_load(ui_kit); EEPROM.write(LASTKIT_ADDR, ui_kit); EEPROM.commit(); ui_dirty = true; }
  } else {
    bool step = false;
    int16_t delta = 0;
    if (btn_edge[0]){ delta =  16; step = true; ui_repeat_at = now + 450; }
    if (btn_edge[1]){ delta = -16; step = true; ui_repeat_at = now + 450; }
    if (!step && (btn_stable[0] || btn_stable[1]) && now > ui_repeat_at){
      delta = btn_stable[0] ? 4 : -4;
      step = true;
      ui_repeat_at = now + 70;                 // held: fine steps
    }
    if (step) ui_step(delta);
    if (btn_edge[2]) ui_next_field();
  }

  if (ui_dirty){ draw_ui(); ui_dirty = false; }
}
