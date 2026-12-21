#pragma once
// Display driver for the Seeed reTerminal E1002 (7.3" Spectra 6, GDEP073E01, controller revision 01 01 04)
// that redraws only the pixels that changed, without flashing the rest of the screen.
//
// EXPERIMENTAL. It uploads its own waveform table to the panel's controller. A wrong table can damage a panel.
// Background, measurements and the test that preceded this driver: the docs folder of this repository.
//
// Two kinds of refresh:
//   full  the panel's built-in waveform, every pixel driven (about 27 s, the whole screen flashes)
//   calm  a table built from the built-in one, uploaded as a register table. Pixels whose colour is unchanged
//         get the hold code 4 (an empty slot: not driven); changed pixels get their colour code and run the
//         built-in pre-pulse and colour-forming rows without the shake stages (about 19 s)
//
// A calm refresh is used only if ALL of this holds; otherwise the refresh is a full one:
//   - calm refreshes are enabled and a table for the current temperature band has been registered (add_band)
//   - the driver knows what is on the glass (a refresh of its own has succeeded since boot)
//   - fewer than max_partials calm refreshes since the last full one, and no full refresh was requested
//   - at most max_changed_percent of the pixels change
//   - with full_refresh_on_band_change: the chip is in the same temperature band as at the previous calm
//     refresh (a new band then starts with a full one); without it, calm refreshes carry on across bands
//   - the chip's revision is 01 01 04 and the table it loaded at reset equals, byte for byte, the built-in table
//     the registered calm table was built from
//   - the uploaded table reads back identical, twice
// After a calm refresh its duration must match the table's; if not, a full refresh follows at once and calm
// refreshes stay off until reboot. A restart request (OTA, reboot) waits for a running refresh to finish.
//
// Rules kept from epaper-lut-research's docs/safety.md: only volatile registers are written; rails, VCOM and
// frame rate are the built-in table's own values; the temperature is read before the upload, never after;
// power off with its data byte after every refresh; a waveform is only cut by a reset after a BUSY timeout.
//
// The pins are driven by hand in a task of their own: the panel's data line is bidirectional (table read-back).
#include "esphome/components/display/display_buffer.h"
#include "esphome/core/component.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <atomic>

namespace esphome::e1002_calm {

struct Band {
  const char *name;
  const uint8_t *stock;   // 800 B: the built-in table of this temperature band, as read with 0xA1 after reset
  const uint8_t *calm;    // 800 B: the calm table built from it
  uint8_t pwr[6];         // PWR data for register-table mode: 3F 00 + the built-in table's weak-rail codes
  uint8_t vdcs;           // the built-in table's VCOM code
  uint8_t pll;            // the built-in table's rate code (fixed frame rate)
  uint32_t calm_ms;       // expected refresh time of the calm table
  uint32_t calm_fnv;      // FNV-1a of the calm table
  bool white_from_black;  // slot 7 of the calm table holds a waveform for pixels going from black to white
};

class E1002Calm : public display::DisplayBuffer {
 public:
  static const int WIDTH = 800, HEIGHT = 480;
  static const size_t FRAME_BYTES = (size_t) WIDTH * HEIGHT / 2;   // two pixels per byte
  static const int MAX_BANDS = 10;
  static const uint8_t HOLD = 4;

  void set_pins(int clk, int data, int cs, int dc, int rst, int busy) {
    this->clk_ = (gpio_num_t) clk; this->sda_ = (gpio_num_t) data; this->cs_ = (gpio_num_t) cs;
    this->dc_ = (gpio_num_t) dc; this->rst_ = (gpio_num_t) rst; this->busy_ = (gpio_num_t) busy;
  }
  void set_max_partials(int n) { this->max_partials_ = n; }
  void set_max_changed_percent(int p) { this->max_changed_percent_ = p; }
  void set_redrive_neighbours(bool b) { this->redrive_neighbours_ = b; }
  void set_full_on_band_change(bool b) { this->full_on_band_change_ = b; }
  void set_deep_sleep(bool on) { this->deep_sleep_ = on; }

  /// Register the tables of one temperature band. Call before setup(), i.e. from on_boot with priority 600.
  /// The pointers must stay valid (static tables).
  void add_band(const char *name, const uint8_t *stock, const uint8_t *calm, const uint8_t *pwr6, uint8_t vdcs,
                uint8_t pll, uint32_t calm_ms, uint32_t stock_fnv, uint32_t calm_fnv);
  /// Turn calm refreshes on or off (off = every refresh is a normal full one).
  void set_calm_enabled(bool on) { this->calm_enabled_.store(on); }
  bool get_calm_enabled() const { return this->calm_enabled_.load(); }
  /// Make the next refresh a normal full one.
  void request_full_refresh() { this->force_full_.store(true); }

  // Diagnostics (written by the refresh task, read from the main loop).
  const char *last_kind() const { return this->last_kind_; }           // "full", "calm", "unchanged", "failed", "-"
  uint32_t last_ms() const { return this->last_ms_; }
  uint32_t last_changed_pixels() const { return this->last_changed_; }
  int calm_since_full() const { return this->calm_since_full_; }
  float chip_temperature() const { return this->chip_temp_; }
  bool calm_blocked() const { return this->calm_blocked_; }
  int band_count() const { return this->n_bands_; }

  void setup() override;
  void update() override;
  void loop() override;
  void on_shutdown() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::PROCESSOR; }
  display::DisplayType get_display_type() override { return display::DisplayType::DISPLAY_TYPE_COLOR; }
  void fill(Color color) override;

 protected:
  void draw_absolute_pixel_internal(int x, int y, Color color) override;
  int get_width_internal() override { return WIDTH; }
  int get_height_internal() override { return HEIGHT; }

  static uint8_t color_to_code_(Color color);
  enum Job { JOB_PARK = 0, JOB_REFRESH = 1 };
  void start_job_(Job job);
  static void task_trampoline_(void *arg);
  void run_job_(Job job);

  // --- everything below runs in the refresh task
  bool chip_busy_() const { return gpio_get_level(this->busy_) == 0; }   // BUSY is low while the chip is busy
  void setup_pins_();
  bool wait_idle_(uint32_t timeout_ms, const char *what);
  bool wait_busy_start_(uint32_t assert_ms);
  bool wait_cycle_(uint32_t assert_ms, uint32_t timeout_ms, const char *what);
  void wbyte_(uint8_t v);
  void wbyte_fast_(uint8_t v);
  void cmd_(uint8_t c, const uint8_t *d, size_t n);
  void cmd_(uint8_t c, std::initializer_list<uint8_t> d = {}) { this->cmd_(c, d.begin(), d.size()); }
  void rd_(uint8_t c, uint8_t *out, size_t n);
  bool hw_reset_();
  void park_(const char *why);
  void finish_();
  void stock_init_();
  int table_diff_(const uint8_t *ref, int n, int *first, bool *went_busy);
  const Band *identify_band_();
  bool upload_table_(const Band *band);
  void send_frame_(bool partial);
  int refresh_and_power_off_(uint32_t timeout_ms);
  uint32_t count_changed_() const;
  bool do_full_();
  bool do_calm_(const Band *band);
  void do_refresh_();
  void log_table_(const uint8_t *t);

  gpio_num_t clk_{GPIO_NUM_7}, sda_{GPIO_NUM_9}, cs_{GPIO_NUM_10}, dc_{GPIO_NUM_11}, rst_{GPIO_NUM_12},
      busy_{GPIO_NUM_13};
  int max_partials_{8};
  int max_changed_percent_{40};
  bool redrive_neighbours_{false};   // calm refresh: also drive unchanged pixels that touch a changed one
  bool full_on_band_change_{false};
  bool wfk_{false};              // task: this frame uses slot 7 for black -> white
  bool deep_sleep_{false};

  Band bands_[MAX_BANDS];
  int n_bands_{0};

  uint8_t *draw_{nullptr};    // what the lambda draws into (main loop)
  uint8_t *tx_{nullptr};      // snapshot being refreshed (task)
  uint8_t *shown_{nullptr};   // what is on the glass (task)
  uint8_t rbuf_[801];

  std::atomic<bool> job_running_{false};
  std::atomic<bool> calm_enabled_{true};
  std::atomic<bool> force_full_{false};
  bool pending_{false};          // main loop: an update arrived while a job was running
  bool rd_saw_busy_{false};
  bool shown_valid_{false};      // task: shown_ matches the glass
  bool calm_blocked_{false};     // task: a calm refresh misbehaved; full refreshes only until reboot
  bool expect_asleep_{false};    // task: a BUSY timeout is expected (deep sleep) and logged as a warning
  bool parked_{false};           // task: the boot park has run
  const Band *last_band_{nullptr};   // task: band of the current stretch of calm refreshes
  int calm_since_full_{0};
  uint32_t dumped_fnv_{0};

  const char *last_kind_{"-"};
  uint32_t last_ms_{0};
  uint32_t last_changed_{0};
  float chip_temp_{NAN};
};

}  // namespace esphome::e1002_calm
