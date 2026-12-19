#pragma once
// Read-only probe of the reTerminal E1002 display controller. See docs/recreate.md, step 1.
// Bit-bangs the panel's SPI pins: reset, register reads, the stock init sequence (no PON, no refresh).
#include "driver/gpio.h"
#include "esp_rom_sys.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"
#include <vector>
#include <string>

namespace epdprobe {
static const char *const TAG = "epdprobe";
static const gpio_num_t CLK = GPIO_NUM_7, SDA = GPIO_NUM_9, MISO = GPIO_NUM_8, CS = GPIO_NUM_10, DC = GPIO_NUM_11,
                        RST = GPIO_NUM_12, BUSY = GPIO_NUM_13;

inline void dly() { esp_rom_delay_us(5); }

inline void setup_pins() {
  for (auto p : {CLK, SDA, MISO, CS, DC, RST, BUSY}) gpio_reset_pin(p);
  for (auto p : {CLK, SDA, CS, DC, RST}) gpio_set_direction(p, GPIO_MODE_OUTPUT);
  gpio_set_direction(MISO, GPIO_MODE_INPUT);
  gpio_set_pull_mode(MISO, GPIO_PULLUP_ONLY);
  gpio_set_direction(BUSY, GPIO_MODE_INPUT);
  gpio_set_pull_mode(BUSY, GPIO_PULLUP_ONLY);
  gpio_set_level(CS, 1); gpio_set_level(CLK, 0); gpio_set_level(DC, 1); gpio_set_level(RST, 1);
}

inline bool wait_idle(uint32_t ms) {  // BUSY is low while busy
  uint32_t t = esphome::millis();
  while (gpio_get_level(BUSY) == 0) {
    if (esphome::millis() - t > ms) return false;
    esphome::delay(1);
  }
  return true;
}

inline void wbyte(uint8_t v) {
  for (int i = 7; i >= 0; i--) {
    gpio_set_level(SDA, (v >> i) & 1); dly();
    gpio_set_level(CLK, 1); dly();
    gpio_set_level(CLK, 0);
  }
}

inline void cmd(uint8_t c, std::initializer_list<uint8_t> d = {}) {
  gpio_set_direction(SDA, GPIO_MODE_OUTPUT);
  gpio_set_level(CS, 0); gpio_set_level(DC, 0); wbyte(c);
  gpio_set_level(DC, 1);
  for (auto b : d) wbyte(b);
  gpio_set_level(CS, 1); dly();
}

// Reads n bytes after command c, sampling SDA (bidirectional) and MISO together.
inline void rd(uint8_t c, size_t n, bool pullup, std::vector<uint8_t> &sda, std::vector<uint8_t> &miso) {
  sda.clear(); miso.clear();
  gpio_set_direction(SDA, GPIO_MODE_OUTPUT);
  gpio_set_level(CS, 0); gpio_set_level(DC, 0); wbyte(c);
  gpio_set_level(DC, 1);
  gpio_set_direction(SDA, GPIO_MODE_INPUT);
  gpio_set_pull_mode(SDA, pullup ? GPIO_PULLUP_ONLY : GPIO_PULLDOWN_ONLY);
  dly();
  for (size_t k = 0; k < n; k++) {
    uint8_t a = 0, b = 0;
    for (int i = 0; i < 8; i++) {
      gpio_set_level(CLK, 1); dly();
      a = (a << 1) | gpio_get_level(SDA);
      b = (b << 1) | gpio_get_level(MISO);
      gpio_set_level(CLK, 0); dly();
    }
    sda.push_back(a); miso.push_back(b);
  }
  gpio_set_level(CS, 1);
  gpio_set_pull_mode(SDA, GPIO_FLOATING);
  gpio_set_direction(SDA, GPIO_MODE_OUTPUT); dly();
}

inline void dump(const char *label, const std::vector<uint8_t> &v, size_t per_line = 32) {
  for (size_t i = 0; i < v.size(); i += per_line) {
    std::string s;
    char b[4];
    for (size_t j = i; j < i + per_line && j < v.size(); j++) { snprintf(b, sizeof b, "%02X", v[j]); s += b; }
    ESP_LOGI(TAG, "%s %04u %s", label, (unsigned) i, s.c_str());
    esphome::delay(8);
  }
}

inline void small(uint8_t c, size_t n, const char *name) {
  std::vector<uint8_t> a, b, c2, d;
  rd(c, n, true, a, b);
  rd(c, n, false, c2, d);
  dump((std::string(name) + "-sda-pu").c_str(), a);
  dump((std::string(name) + "-sda-pd").c_str(), c2);
  dump((std::string(name) + "-miso").c_str(), b);
}

inline void run() {
  ESP_LOGI(TAG, "start");
  setup_pins();
  gpio_set_level(RST, 0); esphome::delay(20);
  gpio_set_level(RST, 1); esphome::delay(50);
  ESP_LOGI(TAG, "idle after reset: %d", (int) wait_idle(2000));

  ESP_LOGI(TAG, "--- phase A: right after reset, no init");
  small(0x70, 4, "A-REV70");
  small(0x71, 2, "A-FLG71");
  std::vector<uint8_t> a, b, c2, d;
  rd(0xA1, 1601, true, a, b);
  rd(0xA1, 1601, false, c2, d);
  ESP_LOGI(TAG, "A-A1 pullup vs pulldown equal: %d", (int) (a == c2));
  dump("A-A1-sda", a);
  if (b != std::vector<uint8_t>(b.size(), 0xFF)) dump("A-A1-miso", b);

  ESP_LOGI(TAG, "--- phase B: after the stock init sequence (no power on, no refresh)");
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
  ESP_LOGI(TAG, "idle after init: %d", (int) wait_idle(2000));
  small(0x70, 4, "B-REV70");
  rd(0xA1, 1601, true, a, b);
  rd(0xA1, 1601, false, c2, d);
  ESP_LOGI(TAG, "B-A1 pullup vs pulldown equal: %d", (int) (a == c2));
  dump("B-A1-sda", a);
  small(0x40, 3, "B-TSC40");   // temperature, read last (on another chip it reloads the table)
  cmd(0x07, {0xA5});           // deep sleep, as ESPHome leaves it
  ESP_LOGI(TAG, "done");
}
}  // namespace epdprobe
