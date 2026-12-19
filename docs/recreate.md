# Doing it on your own unit

Read [safety.md](safety.md) first. Every step below either only reads from the chip or has a check that tells
you whether to go on. Do them in order and stop when a check fails.

## What you need

- A reTerminal E1002 already running ESPHome (so that over-the-air updates work), on USB power.
- A PC with ESPHome (2025.11 or newer) and Python 3.10 or newer.
- A clone of [epaper-lut-research](https://github.com/jonasniesner/epaper-lut-research). The tools here import
  its `tools/epdlut` package. They were written against commit `af89926`.
- A phone to film the screen.
- A `secrets.yaml` with `wifi_ssid`, `wifi_password`, `api_key`, `ota_password`, `ap_password`.

In the commands below, `LUT` stands for the path of the research project's `tools` folder.

The `.bin` files and the generated headers hold the panel vendor's data. `.gitignore` keeps them out of this
repository; keep them out of yours.

## Step 1: read the chip (read-only)

Flash `firmware/probe/probe.yaml` (with `epd_probe.h` next to it) and capture the log while you press the
"Probe display chip" button:

```
esphome run firmware/probe/probe.yaml
esphome logs firmware/probe/probe.yaml > probe.log
```

The probe resets the chip, reads the revision, the flags and the table, sends the normal init sequence, reads
again, reads the temperature, and puts the chip to sleep. It never powers the panel.

Check in the log:

- `A-REV70-sda-pu 0000 010104..`: revision `01 01 04`. **If yours differs, everything from here on is
  untested for your chip.** You can still read and decode the table, but treat the rest as research.
- The `A-A1-sda` dump (after reset) and the `B-A1-sda` dump (after init) should be equal in their first 801
  bytes.

Extract the table:

```
python tools/table_from_log.py probe.log stock.bin
```

Look at it with the research project's codec:

```
python -c "import sys; sys.path.insert(0, r'LUT'); from epdlut import s6; print(s6.describe(open('stock.bin','rb').read(), 'stock'))"
```

Note the chip temperature from the `B-TSC40` line (first byte is whole degrees in hex). The table you read
belongs to that temperature band only.

## Step 2: build the custom table

```
python -I tools/build_calm.py LUT stock.bin calm.bin
```

The builder first checks that your table has the layout it knows (see
[how-it-works.md](how-it-works.md)): equal slot lengths, slots 4 and 7 empty, row 0 a single pulse, rows 1 and
2 charge-neutral and the same in every slot. **If it stops with an assertion, your table is different and this
recipe does not apply as it is.** Do not edit the checks away; work out the structure first.

Options that make the changed pixels flicker less (`--white-from-black=0 --white-reset=47 --blue-kick=1/3
--red-no-pause --green-open=2`) exist for the 25.5 °C band of the test unit. They change the vendor's waveforms,
each checks the row layout it was worked out for, and each was chosen by filming variants on one panel: read
"Quieter waveforms" in [testing.md](testing.md) and test on yours before relying on them. Start without them.

It then prints the frame count, the refresh time, the register values to use, and the lint result. The lint at
nominal voltages must pass. The two "measured rails" variants are printed for information: they fail for the
test unit's built-in table too, so they say nothing about the custom one.

## Step 3: the test firmware, dry run

```
python -I tools/gen_test_tables.py LUT firmware/waveform-test/epd_calm_tables.h T26C=stock.bin,calm.bin
esphome run firmware/waveform-test/waveform-test.yaml
```

The test firmware has no display component; the dashboard stays as it was until step 4 replaces it. After a
start it waits about two minutes (the chip is asleep and looks busy) before its buttons do anything.

Watch the log (`esphome logs ...`) and press **WF 1 dry run**. It uploads the custom table and reads it back.
The panel is not powered. You want to see:

- `revision 01 01 04`
- `chip temperature ... built-in table = stored stock set`
- `calm table: table uploaded and read back identical twice`
- `after reset: built-in table restored (0 bytes differ)`
- `dry run result: OK`

If the log says the built-in table differs from the stored one, the chip is in another temperature band than
when you ran the probe. Run the probe again at the current temperature, or wait.

## Step 4: prime

Start filming. Press **WF 2 prime stock**. This is a normal refresh with the panel's own waveform. It draws
three boxes of 6 x 6 colour patches and sends the "hold" code for the rest of the screen.

- Log: `prime result: OK, refresh ... ms`. Compare the time with the model time the builder printed for the
  built-in table.
- Screen: the left box has vertical colour stripes (the target), the middle and right boxes horizontal ones.
- The rest of the screen will most likely be wiped (see "Holding a pixel" in how-it-works). That is expected.

## Step 5: replica

Film again. Press **WF 3 replica**. This uploads the **built-in** table as a register table and refreshes with
it: all three boxes are driven, the middle one changes to vertical stripes.

- The refresh time must equal step 4's within a few milliseconds.
- The middle box must now look like the left box, and the colours of all three boxes must look as they did
  after step 4.

This step tests the register-table path (select bit, voltages, VCOM, frame rate) with a waveform you know.
**If the time or the colours are off, stop here.** The values taken from the table header are then not right
for your chip, and the custom table must not be run.

## Step 6: one custom refresh

Film again. Press **WF 4 calm update**. Only the 30 patches of the right box that change colour are driven,
with the custom table.

- Log: `calm result: OK`, and a refresh time equal to the builder's figure for the custom table (19.45 s on
  the test unit). If it equals the built-in table's time, the chip ignored the upload.
- Screen, during: the left and middle boxes and the background must not move at all.
- Screen, after: the right box matches the other two. The six patches on its diagonal are unchanged.

The firmware allows four register-table refreshes per boot. Afterwards flash your normal firmware again; its
first redraw is a normal full one.

## Step 7: the driver

```
python -I tools/gen_driver_tables.py LUT e1002_tables.h T26C=stock.bin,calm.bin
```

`T26C` is a name of your choice for the temperature band. The generator checks the pair again (lint, empty
hold slots, and that `calm.bin` is exactly what `build_calm.py` makes from `stock.bin`) and writes the header
with checksums.

Put `e1002_tables.h` and `components/e1002_calm/` next to your device YAML and follow
[driver.md](driver.md). Start with a low `max_partials` and look at the screen for a day before raising it.

## More temperature bands

When the chip is in a band the driver has no table for, it does normal full redraws and writes that band's
built-in table to the log once, as warning lines starting with `TABLE`. Save the log and run:

```
python tools/table_from_log.py device.log stock_cold.bin TABLE
```

Then repeat steps 2 to 6 with that table, at that temperature, and list both bands when generating the header:

```
python -I tools/gen_driver_tables.py LUT e1002_tables.h T26C=stock.bin,calm.bin T20C=stock_cold.bin,calm_cold.bin
```

What we found doing this for four more bands on our unit (2026-12-19; results in [testing.md](testing.md)):

- **Bands are 5 °C wide** on this chip: 25.5 and up, 20.5 to 25.0, 15.5 to 20.0, 10.5 to 15.0, 10.0 and below
  (chip temperature, which reads about 1.5 °C above the room and rises about 2 °C after a full redraw).
  A room at 23 to 24 °C puts the chip on the 25.0/25.5 edge, so plan on needing both neighbours.
- **Getting the tables:** put the device somewhere cold (ours went on a balcony at 7 °C, on battery, still on
  Wi-Fi) and trigger a redraw every minute while it cools. The driver logs each new band's table once.
- **The test firmware can hold several pairs** (`gen_test_tables.py ... T26C=... T23C=... T18C=...`) and uses the
  one whose built-in table the chip has loaded, so one flash covers a device that is warming up. A band lasts
  only a few minutes while the device warms: start the tests as soon as the dry run names the band.
- **The tables differ in structure, not only in timing.** In two of our bands row 2 carries part of the charge
  balance and `build_calm.py` keeps it. In the 15.5 to 20.0 °C band row 2 is neutral and was dropped at first;
  the calm test then left patches of one colour in different shades, depending on the colour before. Building
  with `--keep-row2` fixed that (pass the same flag to `gen_driver_tables.py`: `T18C=stock.bin,calm.bin,--keep-row2`).
  `--keep-rows12` (the shake as well) gave no further visible gain.
- **Below 10.5 °C the built-in table asks for a slower frame rate** (rate code 2 instead of 3). ESPHome's init
  writes a fixed PLL of 03, so its normal full redraw runs about 14 % short there (41.5 s instead of 48.5 s) and
  looks paler. The replica and the calm table use the table's own rate.
- **Hairlines:** in the calm test a thin line shows between a patch that was redrawn and a neighbour of the same
  colour that was left alone. We saw it in the cold bands; a full redraw clears it.
