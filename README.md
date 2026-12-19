# reTerminal E1002: redraw only what changed

The Seeed reTerminal E1002 has a 7.3" six-colour e-paper panel (E Ink Spectra 6). Out of the box every redraw
takes about 27 seconds and flashes the whole screen through all its colours, even if one digit changed.

This repository holds an ESPHome display driver that redraws **only the pixels that changed**, with nothing else
on the screen moving, plus the test firmware, tools and notes needed to understand it and to do the same on
your own unit.

| | Normal redraw | This driver ("calm" redraw) |
|---|---|---|
| Time | 26.6 s | 19.4 s |
| Pixels that did not change | flash through all colours | are not driven at all |
| Pixels that changed | shake, flash, then form the colour | go dark or light once, then form the colour |

It does this by loading its own waveform table into the panel's controller. The table is built from the
panel's own built-in table: the colour-forming part is kept as it is, and the two "shake" stages and the
whole-screen voltage swing are dropped.

## Read this first

- **This can damage a panel.** A wrong waveform table, a wrong pixel code or a refresh cut short can leave
  permanent marks. Nobody, including the panel's maker, supports what is done here. Long-term effects are
  unstudied. You use it at your own risk. [docs/safety.md](docs/safety.md) lists what the code does to stay
  safe and what remains unknown.
- **It is tested on one unit**: controller revision `01 01 04`, in five temperature bands (chip at 9.5 to
  27 °C; the chip keeps one built-in table per 5 °C band, and each needs its own custom table). Other
  revisions and other temperatures need their own tables and their own tests. The driver refuses to use a table on a chip or a
  temperature band it was not built for, and falls back to normal redraws.
- **The waveform tables are not in this repository.** They are the panel vendor's data. You read the built-in
  table out of your own panel and build the custom one from it with the tools here.
  [docs/recreate.md](docs/recreate.md) walks through it.
- It is not faster in a way that matters (19 s against 27 s). The gain is that the screen stays still.

## What is here

| Path | What |
|---|---|
| [components/e1002_calm/](components/e1002_calm/) | The ESPHome display driver (external component) |
| [examples/reterminal-example.yaml](examples/reterminal-example.yaml) | A small config that uses it |
| [examples/dashboard/](examples/dashboard/) | A full dashboard page (clock, rooms, weather from MET Norway / Yr, graphs) with its Home Assistant side |
| [firmware/probe/](firmware/probe/) | Read-only firmware that reads the chip's revision, temperature and built-in table |
| [firmware/waveform-test/](firmware/waveform-test/) | Test firmware: four steps from "upload and read back" to one custom refresh, and runs of tables sent over the API |
| [tools/](tools/) | Table extraction, the custom-table builder, header generators, camera comparison, the variant lab (try and film waveform variants) |
| [docs/](docs/) | How it works, measurements, safety, step-by-step guide, driver reference, test results, page design |

## Documentation

1. [docs/how-it-works.md](docs/how-it-works.md): the panel, its waveform table, and what the custom table changes.
2. [docs/measurements.md](docs/measurements.md): everything measured on the test unit, with the numbers.
3. [docs/safety.md](docs/safety.md): the rules the code follows, its checks, and the open risks.
4. [docs/recreate.md](docs/recreate.md): doing it on your own unit, step by step.
5. [docs/driver.md](docs/driver.md): configuring and using the driver.
6. [docs/testing.md](docs/testing.md): how the results were checked, and how to check yours.
7. [docs/page-design.md](docs/page-design.md): what a page should look like when only changed pixels are redrawn, with a full dashboard example.

## Short version of how to use it

1. Flash `firmware/probe`, press its button, save the log, and run `tools/table_from_log.py` to get your
   panel's built-in table.
2. Build the custom table with `tools/build_calm.py`. It refuses tables whose structure it does not know.
3. Flash `firmware/waveform-test` and go through its four steps, looking at the screen after each.
4. Generate `e1002_tables.h` with `tools/gen_driver_tables.py`, and use the driver in your own config.

Do not skip step 3. It is the only thing that tells you the table works on your panel before the driver starts
using it unattended.

## Credits

- [epaper-lut-research](https://github.com/jonasniesner/epaper-lut-research) by Jonas Niesner: the decoding of
  the Spectra 6 waveform table format, the safety rules, and the Python codec and lint that the tools here
  call. Without it none of this would exist. Used at commit `af89926`; not copied into this repository.
- [GxEPD2](https://github.com/ZinggJM/GxEPD2) by Jean-Marc Zingg, and the ESPHome `epaper_spi` component: the
  init sequence and the partial-window command for this panel.
- codeart1st's notes on the ED2208 / GDEP073E01 command set.

## Licence

[MIT](LICENSE). The panel vendor's waveform tables are not part of this repository and are not covered by it.

## Status

Working on the test unit since December 2026, with tables for five temperature bands. In the warmest band the changed pixels also use quieter versions of the white, blue, red and green waveforms (measured, optional, one unit). See [docs/testing.md](docs/testing.md) for what has and has not
been verified.
