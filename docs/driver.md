# The e1002_calm driver

An ESPHome display platform for the reTerminal E1002. It is a drop-in replacement for
`platform: epaper_spi` with `model: Seeed-reTerminal-E1002`: the same `lambda`, pages, rotation and so on.

It needs the `esp-idf` framework, PSRAM, and a generated `e1002_tables.h` (see [recreate.md](recreate.md)).
Without tables it still works, but every redraw is a normal full one.

## Setup

```yaml
esphome:
  includes:
    - e1002_tables.h
  on_boot:
    priority: 600
    then:
      - lambda: e1002_tables::register_bands(id(epaper));

external_components:
  - source: { type: local, path: components }
    components: [e1002_calm]

logger:
  task_log_buffer_size: 4096B

display:
  - platform: e1002_calm
    id: epaper
    update_interval: never
    lambda: |-
      it.fill(Color(255, 255, 255));
      ...
```

- The `on_boot` priority must be above 400, so the tables are registered before the display sets itself up.
- Remove the `spi:` block if nothing else uses it: the driver drives the pins itself.
- A complete example is in [examples/reterminal-example.yaml](../examples/reterminal-example.yaml).

## Options

| Option | Default | Meaning |
|---|---|---|
| `clk_pin`, `data_pin`, `cs_pin`, `dc_pin`, `reset_pin`, `busy_pin` | 7, 9, 10, 11, 12, 13 | GPIO numbers (plain numbers, not pin schemas). The defaults are the reTerminal E1002's wiring. |
| `max_partials` | 8 | Calm redraws allowed between two normal full ones. `0`: always full. `unlimited`: never a full one for this reason. |
| `max_changed_percent` | 40 | If more than this share of the pixels changes, do a normal full redraw. |
| `full_refresh_on_band_change` | false | `true`: the first redraw after the chip moved to another temperature band is a full one. `false`: calm redraws carry on across bands. With `true`, a room that sits on a band edge gets a full redraw at every crossing, and each full redraw warms the chip back over the edge. |
| `deep_sleep` | true | Put the chip to sleep after each redraw, as ESPHome's own driver does. |
| `update_interval` | never | As for any display. A redraw takes 20 to 30 s, so do not go below a minute. |

Plus everything a display takes: `lambda`, `pages`, `rotation`, `auto_clear_enabled`.

## Which kind of redraw happens

Each time the display is updated, the driver compares the new picture with what is on the glass.

- **Nothing changed:** no redraw. The chip is not touched.
- **Calm redraw** (changed pixels only, about 19 s, nothing else moves) if all of this holds:
  - calm redraws are enabled and at least one table pair is registered;
  - a redraw of the driver's own has succeeded since boot, so it knows what is on the glass;
  - fewer than `max_partials` calm redraws since the last full one;
  - no full redraw was requested;
  - not more than `max_changed_percent` of the pixels change;
  - the chip is revision `01 01 04`, and the table it loaded at reset matches one of the registered built-in
    tables byte for byte;
  - with `full_refresh_on_band_change: true`: the chip is in the same temperature band as at the previous calm redraw;
  - the uploaded table reads back identical, twice.
- **Normal full redraw** (the panel's own waveform, about 27 s, the whole screen flashes) otherwise. That
  includes the first redraw after every restart.

If a calm redraw fails a check after it ran (wrong duration), a normal full redraw follows at once, and calm
redraws stay off until the next restart ("calm blocked").

## Calls for lambdas and automations

| Call | Effect |
|---|---|
| `id(epaper).request_full_refresh();` | The next redraw is a normal full one. Follow it with `component.update`. |
| `id(epaper).set_calm_enabled(false);` | Every redraw is a normal full one, until set to `true`. |
| `id(epaper).last_kind()` | `"calm"`, `"full"`, `"unchanged"`, `"failed"`, or `"-"` before the first redraw. |
| `id(epaper).last_ms()` | Refresh time of the last redraw in milliseconds. |
| `id(epaper).last_changed_pixels()` | Pixels that differed at the last update. |
| `id(epaper).calm_since_full()` | Calm redraws since the last full one. |
| `id(epaper).chip_temperature()` | Chip temperature at the last calm attempt, in °C. |
| `id(epaper).calm_blocked()` | True after a calm redraw misbehaved. |
| `id(epaper).band_count()` | Number of registered table pairs. 0 means a table was rejected or none was given. |

## Things to know

- **Start-up takes about a minute.** The chip sleeps between redraws, and a sleeping chip looks the same on
  the busy line as one in the middle of a refresh. So at boot the driver waits 60 s before it touches the
  chip. The log shows two warnings about this; they are expected.
- **Restarts wait.** A firmware update or reboot request during a redraw is held until the redraw is done (up
  to five minutes in a fault case).
- **A redraw requested during a redraw** is done right after it, once, with the newest picture.
- **Use pure colours.** Each pixel is mapped to the nearest of black, white, yellow, red, blue, green by a
  simple threshold rule. Greys become black or white; cyan becomes blue; magenta becomes red. Use fonts with 1
  bit per pixel (ESPHome's default), or text gets hard edges anyway.
- **Design for few changed pixels.** A value that is redrawn at the same place with the same digits costs
  nothing. Avoid elements that move, and avoid a seconds display.
- **No table for the current temperature:** normal full redraws, and one dump of that band's built-in table
  in the log (warning lines starting with `TABLE`). See "More temperature bands" in
  [recreate.md](recreate.md).
- **Battery use** was not looked at. The unit was on USB power throughout. Each calm redraw keeps the ESP32
  awake for about 22 s.

## How the picture is stored

Three buffers of 192,000 bytes each in PSRAM, two pixels per byte (the even pixel in the high half): what the
lambda draws into, a snapshot handed to the refresh task, and what is on the glass. The refresh runs in a task
of its own, so the main loop is not blocked while the panel works.
