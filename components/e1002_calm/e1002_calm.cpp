#include "e1002_calm.h"

#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esp_rom_sys.h"
#include <cmath>
#include <cstring>

namespace esphome::e1002_calm {

static const char *const TAG = "e1002_calm";

// Stock colour codes of the panel: slot k of the waveform table drives pixel code k.
static const uint8_t CODE_K = 0, CODE_W = 1, CODE_Y = 2, CODE_R = 3, CODE_B = 5, CODE_G = 6;
static const uint32_t TOTAL_PIXELS = (uint32_t) E1002Calm::WIDTH * E1002Calm::HEIGHT;

static inline void sleep_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms) ? pdMS_TO_TICKS(ms) : 1); }
static inline uint32_t now_ms() { return (uint32_t) (xTaskGetTickCount() * portTICK_PERIOD_MS); }
static uint32_t fnv(const uint8_t *b, size_t n) {
  uint32_t h = 0x811C9DC5u;
  for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 0x01000193u;
  return h;
}

// ------------------------------------------------------------------ main-loop side

// True if slot k (88 bytes at 96 + 88 k) of an 800-byte table is empty. The last byte of slot 7 is a don't-care.
static bool slot_empty(const uint8_t *t, int k) {
  for (int i = 0; i < 87; i++) {
    if (t[96 + 88 * k + i] != 0xFF)
      return false;
  }
  return true;
}

void E1002Calm::add_band(const char *name, const uint8_t *stock, const uint8_t *calm, const uint8_t *pwr6,
                         uint8_t vdcs, uint8_t pll, uint32_t calm_ms, uint32_t stock_fnv, uint32_t calm_fnv) {
  if (this->n_bands_ >= MAX_BANDS || this->draw_ != nullptr) {   // only before setup(): the task reads bands_
    ESP_LOGE(TAG, "band '%s' not added (too many, or added after setup)", name);
    return;
  }
  // The calm table must carry the built-in table's header (same rails, VCOM and rate), or it is not its partner.
  if (memcmp(stock, calm, 7) != 0) {
    ESP_LOGE(TAG, "band '%s': calm table header differs from the built-in table's; not added", name);
    return;
  }
  if (fnv(stock, 800) != stock_fnv || fnv(calm, 800) != calm_fnv) {
    ESP_LOGE(TAG, "band '%s': table checksum wrong; not added", name);
    return;
  }
  // Unchanged pixels get code 4, which must be an empty slot in the calm table, and the built-in table must have
  // slots 4 and 7 empty (this driver was only tested on that table generation). Slot 7 of the calm table is
  // either empty (the border then sits on it) or a waveform for pixels going from black to white
  // (build_calm.py --white-from-black); the border then sits on slot 4.
  if (!slot_empty(calm, HOLD) || !slot_empty(stock, HOLD) || !slot_empty(stock, 7)) {
    ESP_LOGE(TAG, "band '%s': slot 4 or 7 is not empty; not added", name);
    return;
  }
  if (calm_ms < 5000 || calm_ms > 50000) {   // the coldest table seen runs 43.7 s
    ESP_LOGE(TAG, "band '%s': implausible refresh time; not added", name);
    return;
  }
  Band &b = this->bands_[this->n_bands_];
  b.name = name; b.stock = stock; b.calm = calm; b.vdcs = vdcs; b.pll = pll; b.calm_ms = calm_ms;
  b.white_from_black = !slot_empty(calm, 7);
  b.calm_fnv = calm_fnv;
  memcpy(b.pwr, pwr6, 6);
  this->n_bands_++;
}

void E1002Calm::setup() {
  this->start_job_(JOB_PARK);   // known chip state before anything else, also if the allocation below fails
  RAMAllocator<uint8_t> allocator;
  this->draw_ = allocator.allocate(FRAME_BYTES);
  this->tx_ = allocator.allocate(FRAME_BYTES);
  this->shown_ = allocator.allocate(FRAME_BYTES);
  if (this->draw_ == nullptr || this->tx_ == nullptr || this->shown_ == nullptr) {
    ESP_LOGE(TAG, "could not allocate the frame buffers");
    this->mark_failed();
    return;
  }
  memset(this->draw_, CODE_W * 0x11, FRAME_BYTES);
}

// Restart requested (OTA, reboot timeout, button): let a running refresh finish and power off first. Without
// this the chip would finish the waveform on its own but stay powered until the park at the next boot.
void E1002Calm::on_shutdown() {
  if (!this->job_running_.load())
    return;
  ESP_LOGW(TAG, "restart requested during a refresh: waiting for it to finish");
  const uint32_t t0 = millis();
  while (this->job_running_.load() && millis() - t0 < 300000) {
    App.feed_wdt();
    delay(20);
  }
}

void E1002Calm::dump_config() {
  LOG_DISPLAY("", "reTerminal E1002 (calm refresh)", this);
  ESP_LOGCONFIG(TAG,
                "  Pins: CLK %d, DATA %d, CS %d, DC %d, RST %d, BUSY %d\n"
                "  Calm refreshes: %s, at most %d between full ones (2147483647 = no limit), up to %d %% changed pixels\n"
                "  Temperature bands with a calm table: %d\n"
                "  Deep sleep after refresh: %s",
                (int) this->clk_, (int) this->sda_, (int) this->cs_, (int) this->dc_, (int) this->rst_,
                (int) this->busy_, this->calm_enabled_.load() ? "on" : "off", this->max_partials_,
                this->max_changed_percent_, this->n_bands_, YESNO(this->deep_sleep_));
  for (int i = 0; i < this->n_bands_; i++)
    ESP_LOGCONFIG(TAG, "    %s (calm refresh %u ms)", this->bands_[i].name, (unsigned) this->bands_[i].calm_ms);
  LOG_UPDATE_INTERVAL(this);
}

uint8_t E1002Calm::color_to_code_(Color c) {
  const uint8_t mx = std::max({c.r, c.g, c.b}), mn = std::min({c.r, c.g, c.b});
  if (mx - mn < 50)   // a grey: black or white by brightness
    return ((int) c.r * 299 + (int) c.g * 587 + (int) c.b * 114) / 1000 > 127 ? CODE_W : CODE_K;
  const bool r = c.r > 128, g = c.g > 128, b = c.b > 128;
  if (r && g && !b) return CODE_Y;
  if (r && !g) return CODE_R;          // red, and magenta
  if (!r && g && !b) return CODE_G;
  if (!r && b) return CODE_B;          // blue, and cyan
  if (r && g && b) return CODE_W;
  return CODE_K;
}

void HOT E1002Calm::draw_absolute_pixel_internal(int x, int y, Color color) {
  if (x < 0 || y < 0 || x >= WIDTH || y >= HEIGHT || this->draw_ == nullptr)
    return;
  const uint8_t code = color_to_code_(color);
  uint8_t &byte = this->draw_[((size_t) y * WIDTH + x) / 2];
  if (x & 1) {
    byte = (byte & 0xF0) | code;          // odd pixel: low nibble
  } else {
    byte = (byte & 0x0F) | (code << 4);   // even pixel: high nibble
  }
}

void E1002Calm::fill(Color color) {
  if (this->draw_ == nullptr)
    return;
  if (this->get_clipping().is_set()) {
    display::Display::fill(color);
    return;
  }
  memset(this->draw_, color_to_code_(color) * 0x11, FRAME_BYTES);
}

void E1002Calm::update() {
  if (this->is_failed() || this->draw_ == nullptr)
    return;
  this->do_update_();   // runs the lambda, which draws into draw_
  if (this->job_running_.load()) {
    this->pending_ = true;   // loop() starts it when the running job is done
    return;
  }
  this->start_job_(JOB_REFRESH);
}

void E1002Calm::loop() {
  if (this->pending_ && !this->job_running_.load()) {
    this->pending_ = false;
    this->start_job_(JOB_REFRESH);
  }
}

struct JobArg {
  E1002Calm *self;
  int job;
};

void E1002Calm::start_job_(Job job) {
  bool expected = false;
  if (!this->job_running_.compare_exchange_strong(expected, true)) {
    this->pending_ = this->pending_ || job == JOB_REFRESH;
    return;
  }
  if (job == JOB_REFRESH)
    memcpy(this->tx_, this->draw_, FRAME_BYTES);   // the task works on this snapshot
  auto *arg = new JobArg{this, (int) job};
  if (xTaskCreate(task_trampoline_, "e1002_calm", 8192, arg, 5, nullptr) != pdPASS) {
    delete arg;
    this->job_running_.store(false);
    ESP_LOGE(TAG, "could not start the refresh task");
  }
}

void E1002Calm::task_trampoline_(void *p) {
  auto *arg = static_cast<JobArg *>(p);
  E1002Calm *self = arg->self;
  Job job = (Job) arg->job;
  delete arg;
  self->run_job_(job);
  self->job_running_.store(false);
  vTaskDelete(nullptr);
}

// ------------------------------------------------------------------ task side: pins and bytes

void E1002Calm::setup_pins_() {
  static bool ready = false;
  if (ready)
    return;
  for (auto p : {this->clk_, this->sda_, this->cs_, this->dc_, this->rst_, this->busy_})
    gpio_reset_pin(p);   // inputs with pull-up: RST and CS stay high
  gpio_set_level(this->cs_, 1); gpio_set_level(this->clk_, 0); gpio_set_level(this->dc_, 1);
  gpio_set_level(this->rst_, 1);
  for (auto p : {this->clk_, this->sda_, this->cs_, this->dc_, this->rst_})
    gpio_set_direction(p, GPIO_MODE_OUTPUT);
  gpio_set_level(this->cs_, 1); gpio_set_level(this->clk_, 0); gpio_set_level(this->dc_, 1);
  gpio_set_level(this->rst_, 1);
  gpio_set_direction(this->busy_, GPIO_MODE_INPUT);
  gpio_set_pull_mode(this->busy_, GPIO_PULLUP_ONLY);
  ready = true;
}

bool E1002Calm::wait_idle_(uint32_t timeout_ms, const char *what) {
  uint32_t t0 = now_ms();
  while (this->chip_busy_()) {
    if (now_ms() - t0 > timeout_ms) {
      if (this->expect_asleep_) {
        ESP_LOGW(TAG, "BUSY still low after %u ms in %s (expected if the chip is in deep sleep)", (unsigned) timeout_ms, what);
      } else {
        ESP_LOGE(TAG, "BUSY timeout after %u ms in %s", (unsigned) timeout_ms, what);
      }
      return false;
    }
    sleep_ms(5);
  }
  return true;
}

bool E1002Calm::wait_busy_start_(uint32_t assert_ms) {
  uint32_t t0 = now_ms();
  while (!this->chip_busy_()) {
    if (now_ms() - t0 > assert_ms)
      return false;
    esp_rom_delay_us(200);
  }
  return true;
}

// For commands that make the chip busy for a while: wait for busy to start (if it does), then for idle.
bool E1002Calm::wait_cycle_(uint32_t assert_ms, uint32_t timeout_ms, const char *what) {
  uint32_t t0 = now_ms();
  bool started = this->wait_busy_start_(assert_ms);
  bool ok = this->wait_idle_(timeout_ms, what);
  ESP_LOGD(TAG, "%s: %s, idle after %u ms", what, started ? "busy seen" : "busy not seen",
           (unsigned) (now_ms() - t0));
  return ok;
}

// Commands, parameters and tables go out slowly (about 250 kHz); only the image data uses the fast routine.
void E1002Calm::wbyte_(uint8_t v) {
  for (int i = 7; i >= 0; i--) {
    gpio_set_level(this->sda_, (v >> i) & 1); esp_rom_delay_us(2);
    gpio_set_level(this->clk_, 1); esp_rom_delay_us(2);
    gpio_set_level(this->clk_, 0);
  }
}

void HOT E1002Calm::wbyte_fast_(uint8_t v) {
  for (int i = 7; i >= 0; i--) {
    gpio_set_level(this->sda_, (v >> i) & 1);
    gpio_set_level(this->clk_, 1);
    gpio_set_level(this->clk_, 0);
  }
}

void E1002Calm::cmd_(uint8_t c, const uint8_t *d, size_t n) {
  gpio_set_direction(this->sda_, GPIO_MODE_OUTPUT);
  gpio_set_level(this->cs_, 0); gpio_set_level(this->dc_, 0);
  this->wbyte_(c);
  gpio_set_level(this->dc_, 1);
  for (size_t i = 0; i < n; i++)
    this->wbyte_(d[i]);
  gpio_set_level(this->cs_, 1);
  esp_rom_delay_us(2);
}

// Read n bytes after command c on the bidirectional data line (slow clock).
// Only used with 0x70 (revision), 0x71 (flags), 0x40 (temperature) and 0xA1 (table read-back).
void E1002Calm::rd_(uint8_t c, uint8_t *out, size_t n) {
  gpio_set_direction(this->sda_, GPIO_MODE_OUTPUT);
  gpio_set_level(this->cs_, 0); gpio_set_level(this->dc_, 0);
  this->wbyte_(c);
  gpio_set_level(this->dc_, 1);
  gpio_set_direction(this->sda_, GPIO_MODE_INPUT);
  gpio_set_pull_mode(this->sda_, GPIO_PULLUP_ONLY);
  esp_rom_delay_us(5);
  this->rd_saw_busy_ = false;
  for (size_t k = 0; k < n; k++) {
    uint8_t a = 0;
    for (int i = 0; i < 8; i++) {
      gpio_set_level(this->clk_, 1); esp_rom_delay_us(5);
      a = (a << 1) | gpio_get_level(this->sda_);
      gpio_set_level(this->clk_, 0); esp_rom_delay_us(5);
    }
    out[k] = a;
    if (this->chip_busy_())
      this->rd_saw_busy_ = true;
  }
  gpio_set_level(this->cs_, 1);
  gpio_set_pull_mode(this->sda_, GPIO_FLOATING);
  gpio_set_direction(this->sda_, GPIO_MODE_OUTPUT);
  esp_rom_delay_us(5);
}

bool E1002Calm::hw_reset_() {
  gpio_set_level(this->rst_, 0); sleep_ms(20);
  gpio_set_level(this->rst_, 1); sleep_ms(50);
  return this->wait_idle_(2000, "reset");
}

// Power off, then reset state (built-in table, OTP mode). Safe at any time. If the chip is still busy (for
// example the ESP32 restarted during a refresh), it is left to finish first: a reset in the middle of a waveform
// would leave the driven pixels with an unbalanced charge. (BUSY is also low while the chip is in deep sleep.)
void E1002Calm::park_(const char *why) {
  ESP_LOGD(TAG, "park (%s)", why);
  if (this->chip_busy_()) {
    ESP_LOGW(TAG, "chip busy at park (refresh running, or deep sleep): waiting up to 60 s");
    this->expect_asleep_ = this->deep_sleep_;
    this->wait_idle_(60000, "busy at park");
  }
  this->cmd_(0x02, {0x00});   // power off (ignored if the chip is in deep sleep)
  this->wait_cycle_(100, 5000, "power off at park");
  this->expect_asleep_ = false;
  this->finish_();
}

// After power off: back to reset state, and deep sleep if configured.
void E1002Calm::finish_() {
  sleep_ms(100);   // as in the test that was run on the panel: not straight from power off into reset
  this->hw_reset_();
  if (this->deep_sleep_)
    this->cmd_(0x07, {0xA5});
}

// The init sequence ESPHome's Seeed-reTerminal-E1002 driver sends (identical to GxEPD2 except PLL 03).
void E1002Calm::stock_init_() {
  this->cmd_(0xAA, {0x49, 0x55, 0x20, 0x08, 0x09, 0x18});
  this->cmd_(0x01, {0x3F});
  this->cmd_(0x00, {0x5F, 0x69});
  this->cmd_(0x03, {0x00, 0x54, 0x00, 0x44});
  this->cmd_(0x05, {0x40, 0x1F, 0x1F, 0x2C});
  this->cmd_(0x06, {0x6F, 0x1F, 0x17, 0x49});
  this->cmd_(0x08, {0x6F, 0x1F, 0x1F, 0x22});
  this->cmd_(0x30, {0x03});
  this->cmd_(0x50, {0x3F});
  this->cmd_(0x60, {0x02, 0x00});
  this->cmd_(0x61, {0x03, 0x20, 0x01, 0xE0});
  this->cmd_(0x84, {0x01});
  this->cmd_(0xE3, {0x2F});
}

// ------------------------------------------------------------------ task side: checks

// Reads the live table (one dummy byte, then 800) into rbuf_ and counts the bytes among the first n that differ
// from ref. The chip must not go busy on this read: if it does, something other than a read happened.
int E1002Calm::table_diff_(const uint8_t *ref, int n, int *first, bool *went_busy) {
  this->rd_(0xA1, this->rbuf_, 801);
  esp_rom_delay_us(500);
  *went_busy = this->rd_saw_busy_ || this->chip_busy_();
  if (*went_busy)
    ESP_LOGE(TAG, "chip busy during or after the 0xA1 read: unexpected");
  int diff = 0;
  *first = -1;
  for (int i = 0; i < n; i++) {
    if (this->rbuf_[i + 1] != ref[i]) {
      diff++;
      if (*first < 0)
        *first = i;
    }
  }
  return diff;
}

void E1002Calm::log_table_(const uint8_t *t) {
  char line[32 * 2 + 1];
  for (int i = 0; i < 800; i += 32) {
    for (int j = 0; j < 32; j++)
      snprintf(line + 2 * j, 3, "%02X", t[i + j]);
    ESP_LOGW(TAG, "TABLE %03d %s", i, line);
    sleep_ms(40);
  }
}

// After a reset: which registered band is the chip in? nullptr if none, or if anything is off.
const Band *E1002Calm::identify_band_() {
  uint8_t rev[4];
  this->rd_(0x70, rev, 4);
  if (rev[0] != 0x01 || rev[1] != 0x01 || rev[2] != 0x04) {
    ESP_LOGE(TAG, "unexpected chip revision %02X %02X %02X", rev[0], rev[1], rev[2]);
    return nullptr;
  }
  int first;
  bool wb;
  this->table_diff_(this->bands_[0].stock, 800, &first, &wb);   // fills rbuf_
  if (wb)
    return nullptr;
  const Band *band = nullptr;
  for (int i = 0; i < this->n_bands_ && band == nullptr; i++) {
    if (memcmp(this->rbuf_ + 1, this->bands_[i].stock, 800) == 0)
      band = &this->bands_[i];
  }
  uint8_t t[2];
  this->rd_(0x40, t, 2);
  if (!this->wait_cycle_(20, 2000, "temperature read"))
    return nullptr;
  float temp = (float) (int8_t) t[0] + ((t[1] & 0x80) ? 0.5f : 0.0f);
  this->chip_temp_ = temp;
  if (band == nullptr) {
    uint32_t h = fnv(this->rbuf_ + 1, 800);
    ESP_LOGW(TAG, "no calm table for the built-in table the chip loaded at %.1f C (fnv %08X): full refresh", temp,
             (unsigned) h);
    if (h != this->dumped_fnv_) {   // once per table: lets a calm table be built for this band
      this->dumped_fnv_ = h;
      this->log_table_(this->rbuf_ + 1);
    }
    return nullptr;
  }
  // Sanity bound only (the panel's working range): what decides is that the chip's table matched a band.
  if (temp < 0.0f || temp > 50.0f) {
    ESP_LOGE(TAG, "chip temperature %.1f C outside 0..50 C", temp);
    return nullptr;
  }
  // The temperature read may reload the table on some chips: confirm it is still the same set.
  if (this->table_diff_(band->stock, 800, &first, &wb) != 0 || wb) {
    ESP_LOGE(TAG, "built-in table changed after the temperature read");
    return nullptr;
  }
  ESP_LOGD(TAG, "chip at %.1f C, band '%s'", temp, band->name);
  return band;
}

// Register-table mode and upload of the band's calm table, then read-back (twice: the read itself must not
// change the table). No power-on here. Byte 799 is a don't-care for the chip and is not compared.
bool E1002Calm::upload_table_(const Band *band) {
  this->cmd_(0x01, band->pwr, 6);       // PWR: strong rails as stock, weak rails = the built-in table's codes
  this->cmd_(0x82, {band->vdcs});       // VDCS: the built-in table's VCOM code
  this->cmd_(0x00, {0x5F, 0xE9});       // PSR: stock value + bit 7 of byte 2 = use the register table
  this->cmd_(0x30, {band->pll});        // PLL: fixed, the stock rate
  // CDI: the border on an empty slot, so it is not driven. FF = slot 7 (as Good Display's partial example);
  // 9F = slot 4 when slot 7 holds the black-to-white waveform.
  this->cmd_(0x50, {(uint8_t) (band->white_from_black ? 0x9F : 0xFF)});
  this->cmd_(0x20, band->calm, 800);
  for (int pass = 1; pass <= 2; pass++) {
    int first;
    bool wb;
    int diff = this->table_diff_(band->calm, 799, &first, &wb);
    if (wb)
      return false;
    if (diff != 0) {
      ESP_LOGE(TAG, "table read-back %d differs from the uploaded table in %d bytes (first at %d)", pass, diff,
               first);
      return false;
    }
  }
  return true;
}

// ------------------------------------------------------------------ task side: refresh

uint32_t E1002Calm::count_changed_() const {
  uint32_t n = 0;
  for (size_t i = 0; i < FRAME_BYTES; i++) {
    const uint8_t x = this->tx_[i] ^ this->shown_[i];
    if (x != 0)
      n += ((x & 0xF0) != 0) + ((x & 0x0F) != 0);
  }
  return n;
}

// partial: pixels whose code equals what is on the glass get the hold code.
void E1002Calm::send_frame_(bool partial) {
  gpio_set_direction(this->sda_, GPIO_MODE_OUTPUT);
  gpio_set_level(this->cs_, 0); gpio_set_level(this->dc_, 0);
  this->wbyte_(0x10);
  gpio_set_level(this->dc_, 1);
  size_t i = 0;
  auto changed_at = [this](int x, int y) -> bool {
    if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT) return false;
    const size_t j = (size_t) y * (WIDTH / 2) + (size_t) (x / 2);
    const uint8_t d = this->tx_[j] ^ this->shown_[j];
    return (d & ((x & 1) ? 0x0F : 0xF0)) != 0;
  };
  auto near_changed = [&changed_at](int x, int y) -> bool {
    for (int dy = -1; dy <= 1; dy++)
      for (int dx = -1; dx <= 1; dx++)
        if ((dx || dy) && changed_at(x + dx, y + dy)) return true;
    return false;
  };
  for (int y = 0; y < HEIGHT; y++) {
    for (int x = 0; x < WIDTH; x += 2, i++) {
      uint8_t t = this->tx_[i];
      if (partial) {
        const uint8_t s = this->shown_[i];
        uint8_t hi = ((t ^ s) & 0xF0) ? (t >> 4) : HOLD;
        uint8_t lo = ((t ^ s) & 0x0F) ? (t & 0x0F) : HOLD;
        if (this->redrive_neighbours_) {
          // An unchanged pixel that touches a changed one (also diagonally) is driven to its own colour again.
          // Without this a changed pixel next to a held one sees a weaker field along that side, and a thin
          // line of the old colour stays there: the outline of an erased digit.
          if (hi == HOLD && near_changed(x, y)) hi = t >> 4;
          if (lo == HOLD && near_changed(x + 1, y)) lo = t & 0x0F;
        }
        if (this->wfk_) {            // black (0) -> white (1): the short waveform in slot 7
          if (hi == 1 && (s >> 4) == 0) hi = 7;
          if (lo == 1 && (s & 0x0F) == 0) lo = 7;
        }
        t = (uint8_t) ((hi << 4) | lo);
      }
      this->wbyte_fast_(t);
    }
    if ((y & 15) == 15)
      vTaskDelay(1);
  }
  gpio_set_level(this->cs_, 1);
}

// PON, DRF, wait, POF with its data byte. Returns the refresh time in ms, or -1 if anything was off.
// The waveform is only cut by a reset if BUSY is still low after timeout_ms.
int E1002Calm::refresh_and_power_off_(uint32_t timeout_ms) {
  this->cmd_(0x04);
  if (!this->wait_cycle_(200, 3000, "power on")) {
    this->cmd_(0x02, {0x00});
    sleep_ms(200);
    this->hw_reset_();
    return -1;
  }
  uint32_t t0 = now_ms();
  this->cmd_(0x12, {0x00});
  bool started = this->wait_busy_start_(1000);
  bool ok;
  if (started) {
    ok = this->wait_idle_(timeout_ms, "refresh");
  } else {
    // Never seen busy: do not assume the refresh is over. Watch for a late start for as long as one may take.
    uint32_t t1 = now_ms();
    while (now_ms() - t1 < timeout_ms && !this->chip_busy_())
      sleep_ms(5);
    ok = this->wait_idle_(timeout_ms, "late refresh");
  }
  this->cmd_(0x02, {0x00});   // power off first: tracks that end on a drive level act until this
  int took = (int) (now_ms() - t0);
  if (!started)
    ESP_LOGE(TAG, "refresh: BUSY did not go low within 1 s");
  if (!ok)
    ESP_LOGE(TAG, "refresh did not finish in time: powered off, will reset");
  bool off = this->wait_cycle_(100, 5000, "power off");
  if (!ok || !off) {
    this->hw_reset_();
    return -1;
  }
  if (!started || took < 1000) {
    ESP_LOGE(TAG, "refresh anomaly (not started, or over in %d ms)", took);
    return -1;
  }
  return took;
}

// Normal full refresh with the built-in waveform: every pixel driven.
bool E1002Calm::do_full_() {
  if (!this->hw_reset_()) {
    this->park_("reset failed");
    return false;
  }
  this->stock_init_();
  this->send_frame_(false);
  int took = this->refresh_and_power_off_(120000);
  this->finish_();
  if (took < 0)
    return false;
  this->last_ms_ = (uint32_t) took;
  if (took < 15000) {   // the built-in waveform takes about 26.6 s at room temperature
    ESP_LOGE(TAG, "full refresh was over in %d ms: not trusted", took);
    return false;
  }
  memcpy(this->shown_, this->tx_, FRAME_BYTES);
  this->shown_valid_ = true;
  this->calm_since_full_ = 0;
  return true;
}

// Calm refresh with the band's table. Called right after hw_reset_() and identify_band_().
bool E1002Calm::do_calm_(const Band *band) {
  if (fnv(band->calm, 800) != band->calm_fnv) {   // the read-back below only compares the table with itself
    ESP_LOGE(TAG, "calm table checksum wrong: calm refreshes off until reboot");
    this->calm_blocked_ = true;
    this->park_("table corrupt");
    return false;
  }
  this->stock_init_();
  if (!this->upload_table_(band)) {
    this->park_("upload check failed");   // nothing was refreshed: the glass is unchanged
    return false;
  }
  this->wfk_ = band->white_from_black;
  this->send_frame_(true);
  this->wfk_ = false;
  int took = this->refresh_and_power_off_(60000);
  this->finish_();   // back to reset state: OTP mode, built-in table
  if (took < 0) {
    this->shown_valid_ = false;
    return false;
  }
  this->last_ms_ = (uint32_t) took;
  const uint32_t tol = band->calm_ms * 3 / 100;
  if ((uint32_t) took + tol < band->calm_ms || (uint32_t) took > band->calm_ms + tol) {
    // The chip did not run the table as built (ignored it, or another frame rate). Do not trust the result.
    ESP_LOGE(TAG, "calm refresh took %d ms, expected %u ms: calm refreshes off until reboot", took,
             (unsigned) band->calm_ms);
    this->calm_blocked_ = true;
    this->shown_valid_ = false;
    return false;
  }
  memcpy(this->shown_, this->tx_, FRAME_BYTES);
  this->calm_since_full_++;
  return true;
}

void E1002Calm::do_refresh_() {
  static int calm_failures = 0;
  const bool forced = this->force_full_.exchange(false);
  const uint32_t changed = this->shown_valid_ ? this->count_changed_() : TOTAL_PIXELS;
  this->last_changed_ = changed;
  if (this->shown_valid_ && changed == 0 && !forced) {
    this->last_kind_ = "unchanged";
    ESP_LOGD(TAG, "picture unchanged: no refresh");
    return;
  }
  const bool want_calm = this->shown_valid_ && !forced && this->calm_enabled_.load() && !this->calm_blocked_ &&
                         this->n_bands_ > 0 && this->calm_since_full_ < this->max_partials_ &&
                         (uint64_t) changed * 100 <= (uint64_t) this->max_changed_percent_ * TOTAL_PIXELS;
  const uint32_t t0 = now_ms();
  if (want_calm) {
    const Band *band = this->hw_reset_() ? this->identify_band_() : nullptr;
    if (band != nullptr && this->last_band_ != nullptr && band != this->last_band_ && !this->full_on_band_change_) {
      ESP_LOGI(TAG, "temperature band '%s' entered (was '%s'): calm refreshes carry on", band->name, this->last_band_->name);
      this->last_band_ = band;
    } else if (band != nullptr && this->last_band_ != nullptr && band != this->last_band_) {
      // The chip changed temperature band since the last calm refresh: a full one first, so every calm
      // refresh of a stretch runs on the same table.
      ESP_LOGI(TAG, "temperature band '%s' entered: full refresh first", band->name);
      this->last_band_ = band;
      band = nullptr;
    } else if (band != nullptr) {
      this->last_band_ = band;
    }
    if (band != nullptr) {
      if (this->do_calm_(band)) {
        calm_failures = 0;
        this->last_kind_ = "calm";
        ESP_LOGI(TAG, "calm refresh: %u pixels changed, %u ms (%u ms in all), chip %.1f C, %d since the last full one",
                 (unsigned) changed, (unsigned) this->last_ms_, (unsigned) (now_ms() - t0), this->chip_temp_,
                 this->calm_since_full_);
        return;
      }
      if (++calm_failures >= 2 && !this->calm_blocked_) {
        ESP_LOGE(TAG, "calm refresh failed twice in a row: calm refreshes off until reboot");
        this->calm_blocked_ = true;
      }
      ESP_LOGW(TAG, "calm refresh failed: doing a full refresh now");
    }
  }
  if (this->do_full_()) {
    this->last_kind_ = "full";
    ESP_LOGI(TAG, "full refresh: %u ms (%u ms in all)%s", (unsigned) this->last_ms_, (unsigned) (now_ms() - t0),
             forced ? ", requested" : "");
  } else {
    this->shown_valid_ = false;
    if (forced)
      this->force_full_.store(true);
    this->last_kind_ = "failed";
    ESP_LOGE(TAG, "full refresh failed");
  }
}

void E1002Calm::run_job_(Job job) {
  this->setup_pins_();
  if (!this->parked_) {   // always first, also if the boot job could not be started
    this->park_("boot");
    this->parked_ = true;
  }
  if (job == JOB_REFRESH)
    this->do_refresh_();
}

}  // namespace esphome::e1002_calm
