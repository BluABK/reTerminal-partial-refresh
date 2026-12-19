#pragma once
// Waveform test firmware for the reTerminal E1002 (GDEP073E01, controller rev 01 01 04). See docs/recreate.md.
//
// Drives the panel by hand on its SPI pins (no ESPHome display component in this firmware).
// Four actions, each started from a button and run in its own task:
//   dry_run()  RST, checks, init, register-table mode, table upload, read-back. NO power-on, NO refresh.
//   prime()    STOCK waveform from the chip's own memory. Hold code 4 everywhere except three test boxes:
//              left = the target pattern (reference), middle and right = the prior pattern.
//   replica()  The STOCK table, byte for byte, uploaded as a register table. All three boxes are driven (left and
//              right to what they already show, middle from the prior to the target pattern), because the stock
//              table's VCOM swing wipes pixels on the hold code. Tests the register-table path (select bit, PWR,
//              VDCS, PLL) with a known waveform: time and colours must match the stock refresh.
//   calm()     The CUSTOM table. Right box: the patches whose colour changes are driven to the target pattern.
//   variant()  A table sent over the API (action run_variant) with a code for every patch of the middle and right
//              boxes: for trying waveforms without building firmware. See tools/variant_lab.py and docs/testing.md.
//
// Safety rules implemented (from epaper-lut-research docs/safety.md, plus our own):
//   - only volatile registers are written; no command outside the ones in this file is ever sent
//   - nothing is refreshed unless the chip's revision is the one we read (01 01 04) AND the table the chip loaded
//     at reset equals, byte for byte, one of the stored stock sets (one per temperature range, each with the
//     calm table built from it); that pair is then the only one used
//   - the temperature is read before the upload, never between upload and refresh
//   - an uploaded table is read back and must match before any power-on
//   - rails (PWR), VCOM (VDCS) and frame rate (PLL) are the stock set's own values
//   - power off with its data byte (02 00) after every refresh; a waveform is never cut by a reset unless BUSY
//     stays low past the timeout
//   - at most MAX_CUSTOM register-table refreshes per boot (200: a variant session is many short runs)
//   - a table that arrives over the API has not been checked by this firmware for charge balance: the PC tool
//     does that before sending; here only the header, the length and the read-back are checked
//   - a variant run can be told to use another stored range's rails, VCOM and rate (argument band), for tuning
//     a neighbouring range while the chip is a degree or two outside it; the chip is still identified first
//   - park() at boot: wait for a running refresh, power off, reset, deep sleep
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#include "epd_calm_tables.h"
#include <atomic>
#include <cstring>
#include <string>
#include <initializer_list>

namespace epdcalm {
static const char *const TAG = "epdcalm";
static const gpio_num_t CLK = GPIO_NUM_7, SDA = GPIO_NUM_9, CS = GPIO_NUM_10, DC = GPIO_NUM_11, RST = GPIO_NUM_12,
                        BUSY = GPIO_NUM_13;
static const int W = 800, H = 480;
static const int MAX_CUSTOM = 200;                     // replica + calm refreshes per boot (four temperature ranges)
static const uint8_t HOLD = 4;                       // empty slot in the stock set and in the custom table
static const uint8_t COL[6] = {0, 1, 2, 3, 5, 6};    // K W Y R B G (stock colour codes)
// Test boxes: 6 x 6 patches of 36 px with an 8 px white margin.
static const int PATCH = 36, MARGIN = 8, BOX = 6 * PATCH + 2 * MARGIN;   // 232
static const int BOX_Y = 124, BOX_L_X = 20, BOX_M_X = 284, BOX_R_X = 548;
enum Action { DRY_RUN = 0, PRIME = 1, REPLICA = 2, CALM = 3, VARIANT = 4, PARK = 9 };

static std::atomic<bool> busy_flag{false};
static int custom_count = 0;
static bool pins_ready = false;
static bool rd_saw_busy = false;     // set if the chip went busy at any point during the last rd()
static const TestBand *B = nullptr;  // the stored pair whose stock set the chip has loaded (check_chip_and_band)

inline uint32_t fnv(const uint8_t *b, size_t n) {
  uint32_t h = 0x811C9DC5u;
  for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x01000193u;
  return h;
}
inline void sleep_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }
inline uint32_t now_ms() { return (uint32_t) (xTaskGetTickCount() * portTICK_PERIOD_MS); }
inline bool chip_busy() { return gpio_get_level(BUSY) == 0; }     // BUSY is low while the chip is busy

inline void setup_pins() {
  if (pins_ready) return;
  for (auto p : {CLK, SDA, CS, DC, RST, BUSY}) gpio_reset_pin(p);       // inputs with pull-up: RST and CS stay high
  gpio_set_level(CS, 1); gpio_set_level(CLK, 0); gpio_set_level(DC, 1); gpio_set_level(RST, 1);
  for (auto p : {CLK, SDA, CS, DC, RST}) gpio_set_direction(p, GPIO_MODE_OUTPUT);
  gpio_set_level(CS, 1); gpio_set_level(CLK, 0); gpio_set_level(DC, 1); gpio_set_level(RST, 1);
  gpio_set_direction(BUSY, GPIO_MODE_INPUT);
  gpio_set_pull_mode(BUSY, GPIO_PULLUP_ONLY);
  pins_ready = true;
}

// Waits until the chip is not busy. Returns false on timeout.
inline bool wait_idle(uint32_t timeout_ms, const char *what) {
  uint32_t t0 = now_ms();
  while (chip_busy()) {
    if (now_ms() - t0 > timeout_ms) {
      ESP_LOGE(TAG, "BUSY timeout after %u ms in %s", (unsigned) timeout_ms, what);
      return false;
    }
    sleep_ms(5);
  }
  return true;
}
// Waits up to assert_ms for the chip to become busy. Returns whether it did.
inline bool wait_busy_start(uint32_t assert_ms) {
  uint32_t t0 = now_ms();
  while (!chip_busy()) {
    if (now_ms() - t0 > assert_ms) return false;
    esp_rom_delay_us(200);
  }
  return true;
}
// For commands that make the chip busy for a while: wait for busy to start (if it does), then for idle.
inline bool wait_cycle(uint32_t assert_ms, uint32_t timeout_ms, const char *what) {
  uint32_t t0 = now_ms();
  bool started = wait_busy_start(assert_ms);
  bool ok = wait_idle(timeout_ms, what);
  ESP_LOGI(TAG, "%s: %s, idle after %u ms", what, started ? "busy seen" : "busy not seen", (unsigned) (now_ms() - t0));
  return ok;
}

// Commands, parameters and tables go out slowly (about 250 kHz); only the image data uses the fast routine.
inline void wbyte(uint8_t v) {
  for (int i = 7; i >= 0; i--) {
    gpio_set_level(SDA, (v >> i) & 1); esp_rom_delay_us(2);
    gpio_set_level(CLK, 1); esp_rom_delay_us(2);
    gpio_set_level(CLK, 0);
  }
}
inline void wbyte_fast(uint8_t v) {
  for (int i = 7; i >= 0; i--) {
    gpio_set_level(SDA, (v >> i) & 1);
    gpio_set_level(CLK, 1);
    gpio_set_level(CLK, 0);
  }
}
inline void cmd(uint8_t c, const uint8_t *d, size_t n) {
  gpio_set_direction(SDA, GPIO_MODE_OUTPUT);
  gpio_set_level(CS, 0); gpio_set_level(DC, 0); wbyte(c);
  gpio_set_level(DC, 1);
  for (size_t i = 0; i < n; i++) wbyte(d[i]);
  gpio_set_level(CS, 1); esp_rom_delay_us(2);
}
inline void cmd(uint8_t c, std::initializer_list<uint8_t> d = {}) { cmd(c, d.begin(), d.size()); }

// Read n bytes after command c on the bidirectional data line (slow clock, as in the read-only probe).
// Only used with 0x70 (revision), 0x71 (flags), 0x40 (temperature) and 0xA1 (table read-back).
inline void rd(uint8_t c, uint8_t *out, size_t n) {
  gpio_set_direction(SDA, GPIO_MODE_OUTPUT);
  gpio_set_level(CS, 0); gpio_set_level(DC, 0); wbyte(c);
  gpio_set_level(DC, 1);
  gpio_set_direction(SDA, GPIO_MODE_INPUT);
  gpio_set_pull_mode(SDA, GPIO_PULLUP_ONLY);
  esp_rom_delay_us(5);
  rd_saw_busy = false;
  for (size_t k = 0; k < n; k++) {
    uint8_t a = 0;
    for (int i = 0; i < 8; i++) {
      gpio_set_level(CLK, 1); esp_rom_delay_us(5);
      a = (a << 1) | gpio_get_level(SDA);
      gpio_set_level(CLK, 0); esp_rom_delay_us(5);
    }
    out[k] = a;
    if (chip_busy()) rd_saw_busy = true;
  }
  gpio_set_level(CS, 1);
  gpio_set_pull_mode(SDA, GPIO_FLOATING);
  gpio_set_direction(SDA, GPIO_MODE_OUTPUT); esp_rom_delay_us(5);
}

inline bool hw_reset() {
  gpio_set_level(RST, 0); sleep_ms(20);
  gpio_set_level(RST, 1); sleep_ms(50);
  return wait_idle(2000, "reset");
}
inline void deep_sleep() { cmd(0x07, {0xA5}); }

// Power off, then reset state (built-in table, OTP mode), then deep sleep. Safe at any time.
// If the chip is still busy (for example the ESP32 restarted during a refresh), it is left to finish first:
// a reset in the middle of a waveform would leave the driven pixels with an unbalanced charge.
inline void park(const char *why) {
  setup_pins();
  ESP_LOGI(TAG, "park (%s)", why);
  if (chip_busy()) {
    ESP_LOGW(TAG, "chip busy at park: waiting for it to finish before the reset");
    wait_idle(120000, "busy at park");
  }
  cmd(0x02, {0x00});                       // power off (ignored if the chip is in deep sleep)
  wait_cycle(100, 5000, "power off at park");
  hw_reset();
  deep_sleep();
}

// The init sequence ESPHome's Seeed-reTerminal-E1002 driver sends (identical to GxEPD2 except PLL 03).
inline void stock_init() {
  cmd(0xAA, {0x49, 0x55, 0x20, 0x08, 0x09, 0x18});
  cmd(0x01, {0x3F});
  cmd(0x00, {0x5F, 0x69});
  cmd(0x03, {0x00, 0x54, 0x00, 0x44});
  cmd(0x05, {0x40, 0x1F, 0x1F, 0x2C});
  cmd(0x06, {0x6F, 0x1F, 0x17, 0x49});
  cmd(0x08, {0x6F, 0x1F, 0x1F, 0x22});
  cmd(0x30, {0x03});
  cmd(0x50, {0x3F});
  cmd(0x60, {0x02, 0x00});
  cmd(0x61, {0x03, 0x20, 0x01, 0xE0});
  cmd(0x84, {0x01});
  cmd(0xE3, {0x2F});
}

static uint8_t rbuf[801];

// Reads the live table (one dummy byte, then 800) and counts the bytes among the first n that differ from ref.
// The chip must not go busy on this read: if it does, something other than a read happened.
inline int table_diff(const uint8_t *ref, int n, int *first, bool *went_busy) {
  rd(0xA1, rbuf, 801);
  esp_rom_delay_us(500);
  *went_busy = rd_saw_busy || chip_busy();
  if (*went_busy) ESP_LOGE(TAG, "chip busy during or after the 0xA1 read: unexpected");
  int diff = 0;
  *first = -1;
  for (int i = 0; i < n; i++) if (rbuf[i + 1] != ref[i]) { diff++; if (*first < 0) *first = i; }
  return diff;
}

// After reset: revision and band check. True only if this is the chip and the stock set everything was built for.
inline bool check_chip_and_band(float *temp_out) {
  B = nullptr;
  for (int i = 0; i < N_BANDS; i++)
    if (fnv(BANDS[i].stock, 800) != BANDS[i].stock_fnv || fnv(BANDS[i].calm, 800) != BANDS[i].calm_fnv) {
      ESP_LOGE(TAG, "embedded tables corrupt"); return false;
    }
  uint8_t rev[4];
  rd(0x70, rev, 4);
  ESP_LOGI(TAG, "revision %02X %02X %02X", rev[0], rev[1], rev[2]);
  if (rev[0] != 0x01 || rev[1] != 0x01 || rev[2] != 0x04) { ESP_LOGE(TAG, "unexpected revision"); return false; }
  int first; bool wb;
  table_diff(BANDS[0].stock, 800, &first, &wb);     // reads the built-in table into rbuf
  if (wb) return false;
  const TestBand *found = nullptr;
  for (int i = 0; i < N_BANDS; i++) if (memcmp(rbuf + 1, BANDS[i].stock, 800) == 0) found = &BANDS[i];
  if (found == nullptr) {
    ESP_LOGE(TAG, "built-in table (fnv %08X) equals none of the %d stored stock sets: other temperature range or read error",
             (unsigned) fnv(rbuf + 1, 800), N_BANDS);
    return false;
  }
  uint8_t t[2];
  rd(0x40, t, 2);
  if (!wait_cycle(20, 2000, "temperature read")) return false;
  float temp = (float) (int8_t) t[0] + ((t[1] & 0x80) ? 0.5f : 0.0f);
  ESP_LOGI(TAG, "chip temperature %.1f C (raw %02X %02X); built-in table = stored stock set '%s'", temp, t[0], t[1], found->name);
  // Sanity bound only (the panel's working range); what decides is the table match above.
  if (temp < 0.0f || temp > 50.0f) { ESP_LOGE(TAG, "temperature outside 0..50 C"); return false; }
  // The temperature read may reload the table on some chips: confirm it is still the same set.
  if (table_diff(found->stock, 800, &first, &wb) || wb) { ESP_LOGE(TAG, "table changed after the temperature read"); return false; }
  B = found;
  if (temp_out) *temp_out = temp;
  return true;
}

// Register-table mode and table upload, then read-back (twice: the read itself must not change the table).
// No power-on here. Byte 799 is a don't-care for the chip and is not compared.
inline bool upload_table(const uint8_t *table, const char *name, uint8_t cdi) {
  cmd(0x01, B->pwr, 6);          // PWR: strong rails as stock, weak rails = the stock set's codes
  cmd(0x82, {B->vdcs});          // VDCS: the stock set's VCOM code
  cmd(0x00, {0x5F, 0xE9});           // PSR: stock value + bit 7 of byte 2 = use the register table
  cmd(0x30, {B->pll});               // PLL: fixed, the stock set's rate code
  cmd(0x50, {cdi});                  // CDI: 3F = border on slot 1 as stock; FF = border not driven (as Good Display's partial example)
  cmd(0x20, table, 800);
  for (int pass = 1; pass <= 2; pass++) {
    int first; bool wb;
    int diff = table_diff(table, 799, &first, &wb);
    if (wb) return false;
    if (diff) {
      int same_as_stock = 0;
      for (int i = 0; i < 799; i++) if (rbuf[i + 1] == B->stock[i]) same_as_stock++;
      ESP_LOGE(TAG, "%s: read-back %d differs from the uploaded table in %d bytes (first at %d); %d of 799 bytes equal the stock set",
               name, pass, diff, first, same_as_stock);
      return false;
    }
  }
  ESP_LOGI(TAG, "%s: table uploaded and read back identical twice (byte 799 read %02X, sent %02X)", name, rbuf[800], table[799]);
  return true;
}

// Pixel codes. target: patch (row r, column c) -> colour of column c. prior: colour of row r.
inline int box_patch(int x, int y, int bx, int *r, int *c) {     // 0 outside, 1 margin, 2 patch
  int dx = x - bx, dy = y - BOX_Y;
  if (dx < 0 || dy < 0 || dx >= BOX || dy >= BOX) return 0;
  dx -= MARGIN; dy -= MARGIN;
  if (dx < 0 || dy < 0 || dx >= 6 * PATCH || dy >= 6 * PATCH) return 1;
  *r = dy / PATCH; *c = dx / PATCH;
  return 2;
}
inline uint8_t px_prime(int x, int y) {
  int r = 0, c = 0, k;
  if ((k = box_patch(x, y, BOX_L_X, &r, &c))) return k == 1 ? 1 : COL[c];   // left: target, white margin
  if ((k = box_patch(x, y, BOX_M_X, &r, &c))) return k == 1 ? 1 : COL[r];   // middle: prior, white margin
  if ((k = box_patch(x, y, BOX_R_X, &r, &c))) return k == 1 ? 1 : COL[r];   // right: prior, white margin
  return HOLD;
}
// Slot 7 of the calm table, if it is not empty, is a waveform for pixels that go from black to white only
// (build_calm.py --white-from-black). An empty slot is 87 bytes of FF at 96 + 88 * slot.
inline bool has_slot7(const uint8_t *t) {
  for (int i = 0; i < 87; i++) if (t[96 + 88 * 7 + i] != 0xFF) return true;
  return false;
}
inline uint8_t px_changed(int x, int y, int bx) {
  int r = 0, c = 0;
  if (box_patch(x, y, bx, &r, &c) == 2 && r != c) {                         // only patches whose colour changes
    if (B != nullptr && COL[r] == 0 && COL[c] == 1 && has_slot7(B->calm)) return 7;   // black -> white
    return COL[c];
  }
  return HOLD;
}
// Replica runs the stock table, whose VCOM swing wipes every pixel on the hold code (seen in the prime step,
// 2026-12-18). So all three boxes are driven: left = target again, middle = prior -> target, right = prior again.
inline uint8_t px_replica(int x, int y) {
  int r = 0, c = 0, k;
  if ((k = box_patch(x, y, BOX_L_X, &r, &c))) return k == 1 ? 1 : COL[c];
  if ((k = box_patch(x, y, BOX_M_X, &r, &c))) return k == 1 ? 1 : COL[c];
  if ((k = box_patch(x, y, BOX_R_X, &r, &c))) return k == 1 ? 1 : COL[r];
  return HOLD;
}
inline uint8_t px_calm(int x, int y) { return px_changed(x, y, BOX_R_X); }

inline void send_frame(uint8_t (*px)(int, int)) {
  gpio_set_direction(SDA, GPIO_MODE_OUTPUT);
  uint32_t n_driven = 0;
  gpio_set_level(CS, 0); gpio_set_level(DC, 0); wbyte(0x10);
  gpio_set_level(DC, 1);
  for (int y = 0; y < H; y++) {
    for (int x = 0; x < W; x += 2) {
      uint8_t a = px(x, y), b = px(x + 1, y);
      n_driven += (a != HOLD) + (b != HOLD);
      wbyte_fast((uint8_t) ((a << 4) | b));
    }
    if ((y & 15) == 15) vTaskDelay(1);
  }
  gpio_set_level(CS, 1);
  ESP_LOGI(TAG, "frame sent, %u pixels driven, the rest on hold code %u", (unsigned) n_driven, HOLD);
}

// PON, DRF, wait, POF with its data byte. Returns the refresh time in ms, or -1 if anything was off.
// The waveform is only cut by a reset if BUSY is still low after timeout_ms.
inline int refresh_and_power_off(uint32_t timeout_ms) {
  cmd(0x04);
  if (!wait_cycle(200, 3000, "power on")) { cmd(0x02, {0x00}); sleep_ms(200); hw_reset(); return -1; }
  uint32_t t0 = now_ms();
  cmd(0x12, {0x00});
  bool started = wait_busy_start(1000);
  bool ok;
  if (started) {
    ok = wait_idle(timeout_ms, "refresh");
  } else {
    // Never seen busy: do not assume the refresh is over. Watch for a late start for as long as a refresh may take.
    ESP_LOGE(TAG, "refresh: BUSY did not go low within 1 s; watching for %u ms before power off", (unsigned) timeout_ms);
    uint32_t t1 = now_ms();
    while (now_ms() - t1 < timeout_ms && !chip_busy()) sleep_ms(5);
    ok = wait_idle(timeout_ms, "late refresh");
  }
  cmd(0x02, {0x00});                 // power off first: tracks that end on a drive level act until this
  int took = (int) (now_ms() - t0);
  ESP_LOGI(TAG, "refresh: %s, %d ms", started ? "busy seen" : "BUSY NEVER SEEN", took);
  if (!ok) ESP_LOGE(TAG, "refresh did not finish in time: powered off, will reset");
  bool off = wait_cycle(100, 5000, "power off");
  uint8_t flg[1];
  rd(0x71, flg, 1);
  ESP_LOGI(TAG, "flags after power off: %02X", flg[0]);
  if (!ok || !off) { hw_reset(); return -1; }
  if (!started || took < 1000) { ESP_LOGE(TAG, "refresh anomaly (not started or under 1 s)"); return -1; }
  return took;
}

inline void do_dry_run() {
  setup_pins();
  ESP_LOGI(TAG, "=== dry run: upload + read-back, no power-on, no refresh");
  float temp = 0;
  bool ok = false;
  if (hw_reset() && check_chip_and_band(&temp)) {
    stock_init();
    ok = upload_table(B->calm, "calm table", has_slot7(B->calm) ? 0x9F : 0xFF);
  } else {
    ESP_LOGE(TAG, "dry run: checks failed, nothing uploaded");
  }
  park("after dry run");
  // After the reset the chip must be back on its built-in table (wake it from deep sleep first).
  bool restored = false;
  if (B != nullptr && hw_reset()) {
    int first; bool wb;
    int diff = table_diff(B->stock, 800, &first, &wb);
    restored = !diff && !wb;
    ESP_LOGI(TAG, "after reset: built-in table %s (%d bytes differ)", restored ? "restored" : "NOT RESTORED", diff);
  }
  deep_sleep();
  ESP_LOGI(TAG, "dry run result: %s", ok && restored ? "OK" : "FAILED");
}

inline void do_prime() {
  setup_pins();
  ESP_LOGI(TAG, "=== prime: STOCK waveform, hold everywhere except the three test boxes");
  float temp = 0;
  if (!hw_reset() || !check_chip_and_band(&temp)) { ESP_LOGE(TAG, "checks failed: no refresh"); park("checks failed"); return; }
  stock_init();
  send_frame(px_prime);
  int took = refresh_and_power_off(120000);
  ESP_LOGI(TAG, "prime result: %s, refresh %d ms at %.1f C, range '%s' (model: %u ms)", took >= 0 ? "OK" : "FAILED", took, temp,
           B->name, (unsigned) B->prime_ms);
  park("after prime");
}

inline void do_custom(bool calm) {
  setup_pins();
  const char *name = calm ? "calm" : "replica";
  ESP_LOGI(TAG, "=== %s: register table %d of %d this boot, %s", name, custom_count + 1, MAX_CUSTOM,
           calm ? "only changed patches of the right box driven" : "all three boxes driven, middle to the target");
  if (custom_count >= MAX_CUSTOM) { ESP_LOGE(TAG, "limit of %d register-table refreshes per boot reached", MAX_CUSTOM); return; }
  float temp = 0;
  if (!hw_reset() || !check_chip_and_band(&temp)) { ESP_LOGE(TAG, "checks failed: no refresh"); park("checks failed"); return; }
  stock_init();
  // The replica keeps the stock border setting so that it equals the prime refresh in everything but the table's source.
  // Calm: the border must sit on an empty slot. FF = slot 7; 9F = slot 4 when slot 7 holds a waveform.
  if (!upload_table(calm ? B->calm : B->stock, name, calm ? (has_slot7(B->calm) ? 0x9F : 0xFF) : 0x3F)) { park("upload check failed"); return; }
  send_frame(calm ? px_calm : px_replica);
  custom_count++;
  int took = refresh_and_power_off(calm ? 60000 : 120000);
  ESP_LOGI(TAG, "%s result: %s, refresh %d ms at %.1f C, range '%s' (model: %u ms)", name, took >= 0 ? "OK" : "FAILED", took, temp,
           B->name, (unsigned) (calm ? B->calm_ms : B->replica_ms));
  park("after register-table refresh");   // back to reset state: OTP mode, built-in table, then deep sleep
}


// --- Variant runs: a table and two 6 x 6 code maps (middle box, right box; row = prior colour, column = target)
// sent over the API. The table is linted on the PC before it is sent, and read back here before power-on.
static uint8_t VT[800];
static uint8_t VMAP[2][36];
static uint8_t VCDI = 0x9F;
static uint32_t VTIMEOUT = 60000;
static char VBAND[16] = "";      // not empty: use this stored range's rails, VCOM and rate although the chip is in another range
inline uint8_t px_variant(int x, int y) {
  int r = 0, c = 0;
  if (box_patch(x, y, BOX_M_X, &r, &c) == 2) return VMAP[0][r * 6 + c];
  if (box_patch(x, y, BOX_R_X, &r, &c) == 2) return VMAP[1][r * 6 + c];
  return HOLD;
}
inline void do_variant() {
  setup_pins();
  ESP_LOGI(TAG, "=== variant: register table %d this boot, cdi %02X", custom_count + 1, VCDI);
  if (custom_count >= MAX_CUSTOM) { ESP_LOGE(TAG, "limit reached"); return; }
  float temp = 0;
  if (!hw_reset() || !check_chip_and_band(&temp)) { ESP_LOGE(TAG, "checks failed: no refresh"); park("checks failed"); return; }
  if (VBAND[0]) {
    // Tuning a neighbouring range's waveforms while the chip is a degree or two outside it. The chip's own range
    // was still identified above (revision and table check); only the register values and the table differ.
    const TestBand *f = nullptr;
    for (int i = 0; i < N_BANDS; i++) if (strcmp(BANDS[i].name, VBAND) == 0) f = &BANDS[i];
    if (f == nullptr) { ESP_LOGE(TAG, "no stored range '%s'", VBAND); park("unknown range"); return; }
    if (f != B) ESP_LOGW(TAG, "chip is in range '%s' at %.1f C; running with the values of range '%s' as asked", B->name, temp, f->name);
    B = f;
  }
  if (memcmp(VT, B->stock, 7) != 0) { ESP_LOGE(TAG, "variant table header is not this range's: no refresh"); park("wrong range"); return; }
  stock_init();
  if (!upload_table(VT, "variant", VCDI)) { park("upload check failed"); return; }
  send_frame(px_variant);
  custom_count++;
  int took = refresh_and_power_off(VTIMEOUT);
  ESP_LOGI(TAG, "variant result: %s, refresh %d ms at %.1f C, range '%s'", took >= 0 ? "OK" : "FAILED", took, temp, B->name);
  park("after register-table refresh");
}

inline void task_fn(void *arg) {
  int what = (int) (intptr_t) arg;
  if (what == DRY_RUN) do_dry_run();
  else if (what == PRIME) do_prime();
  else if (what == REPLICA) do_custom(false);
  else if (what == CALM) do_custom(true);
  else if (what == VARIANT) do_variant();
  else park("boot");
  busy_flag.store(false);
  vTaskDelete(nullptr);
}
inline void start(int what) {
  bool expected = false;
  if (!busy_flag.compare_exchange_strong(expected, true)) { ESP_LOGW(TAG, "busy, ignored"); return; }
  if (xTaskCreate(task_fn, "epdcalm", 8192, (void *) (intptr_t) what, 5, nullptr) != pdPASS) {
    busy_flag.store(false);
    ESP_LOGE(TAG, "could not start task");
  }
}

inline int hexv(char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : ch >= 'A' && ch <= 'F' ? ch - 'A' + 10 : -1; }
inline void start_variant(const std::string &hex, const std::string &m0, const std::string &m1, int cdi, int timeout_s, const std::string &band) {
  if (hex.size() != 1600 || m0.size() != 36 || m1.size() != 36 || (cdi != 0x9F && cdi != 0xFF) || timeout_s < 5 || timeout_s > 120) {
    ESP_LOGE(TAG, "variant: bad arguments (%u %u %u)", (unsigned) hex.size(), (unsigned) m0.size(), (unsigned) m1.size()); return;
  }
  bool expected = false;
  if (!busy_flag.compare_exchange_strong(expected, true)) { ESP_LOGW(TAG, "busy, ignored"); return; }
  bool ok = true;
  for (int i = 0; i < 800 && ok; i++) {
    int a = hexv(hex[2 * i]), b = hexv(hex[2 * i + 1]);
    if (a < 0 || b < 0) ok = false; else VT[i] = (uint8_t) (a * 16 + b);
  }
  for (int i = 0; i < 36 && ok; i++) {
    int a = hexv(m0[i]), b = hexv(m1[i]);
    if (a < 0 || a > 7 || b < 0 || b > 7) ok = false; else { VMAP[0][i] = (uint8_t) a; VMAP[1][i] = (uint8_t) b; }
  }
  VCDI = (uint8_t) cdi; VTIMEOUT = (uint32_t) timeout_s * 1000;
  if (band.size() >= sizeof(VBAND)) ok = false; else strcpy(VBAND, band.c_str());
  if (!ok) { busy_flag.store(false); ESP_LOGE(TAG, "variant: bad characters"); return; }
  ESP_LOGI(TAG, "variant received, table fnv %08X", (unsigned) fnv(VT, 800));
  if (xTaskCreate(task_fn, "epdcalm", 8192, (void *) (intptr_t) VARIANT, 5, nullptr) != pdPASS) {
    busy_flag.store(false);
    ESP_LOGE(TAG, "could not start task");
  }
}
}  // namespace epdcalm
