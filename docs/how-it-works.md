# How it works

## The hardware

- Seeed reTerminal E1002: ESP32-S3 with PSRAM, 7.3" E Ink Spectra 6 panel (Good Display GDEP073E01),
  800 x 480 pixels, six colours: black, white, yellow, red, blue, green.
- The panel's controller is often called ED2208. It is of the UC8159 / SPD1656 family. The test unit reports
  revision `01 01 04` in register 0x70.
- Wiring on the reTerminal: clock GPIO7, data GPIO9, chip select GPIO10, data/command GPIO11, reset GPIO12,
  busy GPIO13 (low while the chip is busy, and also low while it is in deep sleep).
- The data line is bidirectional. The chip answers register reads on the same pin the host writes on. ESPHome's
  SPI bus cannot do that, so the code here drives the pins by hand.

## Why a normal redraw flashes

An e-paper pixel is a small cell of coloured particles. To set a colour the controller applies a sequence of
voltages over many frames. That sequence is the **waveform**. The controller keeps one waveform per colour in
a table and plays, for every pixel, the waveform of the colour that pixel should get.

The built-in waveform of this panel does three things for every pixel, whether its colour changes or not:

1. a short balancing pulse;
2. two "shake" stages that drive the pixel back and forth between extremes many times, to erase whatever was
   there before;
3. the colour-forming part, which ends on the wanted colour.

The shaking is the flashing you see. On the test unit the first shake stage also swings the panel's common
voltage (VCOM), which makes the whole screen blink as one, including the border.

Each pixel is sent as a 4-bit code. The stock colour codes are 0 black, 1 white, 2 yellow, 3 red, 5 blue,
6 green.

## The waveform table

The controller's waveform table is 800 bytes. Its format was worked out by the
[epaper-lut-research](https://github.com/jonasniesner/epaper-lut-research) project; their `docs/format-s6.md`
is the reference. In short:

| Bytes | Content |
|---|---|
| 0 to 7 | Header. Among other things: four weak-rail voltage codes, the VCOM code, the frame-rate code. |
| 8 to 95 | "LUTC": 8 rows of 11 bytes. The timeline for the common electrode (VCOM) and the frame rate. |
| 96 to 799 | 8 slots of 88 bytes. Slot *k* is the waveform for pixel code *k*. |

Each slot holds up to 8 rows. A row is a few phases (a drive level and a number of frames) and repeat counts.
The values are stored in a scrambled bit order; the research project's codec handles that.

The chip has several such tables in its one-time-programmable memory, one per temperature band, and loads the
one for the current temperature at reset. On the test unit the bands are 5 °C wide (five were seen between
9.5 and 27 °C), and the tables differ in more than length: voltages, VCOM, the number of rows, whether row 2
is charge-neutral, and below 10.5 °C the frame rate. It can also take a table from the host:

- writing 800 bytes to register 0x20 uploads a table into volatile memory;
- bit 7 of the second byte of the panel setting register (PSR, 0x00: `5F 69` becomes `5F E9`) tells the chip
  to use that table and not its own;
- in that mode the host must also set the drive voltages (PWR, 0x01, six bytes), VCOM (VDCS, 0x82) and the
  frame rate (PLL, 0x30). The built-in table's header holds the values the vendor uses for them.

Nothing is written to permanent memory. A reset brings the chip back to its built-in table.

Register 0xA1 reads the active table back: one dummy byte, then the 800 bytes. Right after a reset that is the
built-in table for the current temperature, which is how the table is obtained in the first place. After an
upload it returns the uploaded table, which lets the code verify an upload before anything is driven.

## What the built-in table looks like on the test unit

- Slots 0, 1, 2, 3, 5 and 6 (the six colours) are 1319 frames long. At the stock frame rate that is 26.66 s.
- **Slots 4 and 7 are empty.** A pixel sent with code 4 or 7 has no waveform.
- Every colour slot has the same row layout:
  - row 0: one balancing pulse, then a pause;
  - row 1: the first shake, 8 times (10 frames one way, 10 frames the other). The LUTC swings VCOM in step
    with it;
  - row 2: the second shake, 10 times (7 + 2 frames) and 10 times (2 + 7 frames);
  - rows 3 and up: the colour-forming part, different for each colour.
- Rows 1 and 2 are identical in all six slots and each is charge-neutral on its own.

This differs from the unit the research project describes (949 frames, slots 4 and 7 are copies of white, no
VCOM swing). Their ready-made recipes refuse this table, so the builder here was written for this layout.

## The custom ("calm") table

`tools/build_calm.py` makes the custom table from the built-in one:

- For each colour slot it keeps row 0's balancing pulse and rows 3 and up, unchanged, and drops rows 1 and 2.
  That is the warmest band's table (25.5 °C and up), which the description above is of. In three of the four
  colder bands row 2 is not charge-neutral (it is part of the slot's balance), so it is kept; in the fourth it
  is neutral but had to be kept as well for even colours (`--keep-row2`). Row 1, the shake with the VCOM
  swing, is dropped in every band.
- Optionally (`--white-from-black=N`) slot 7 gets a shortened white waveform that the driver uses only for
  pixels going from black to white; see "Why some calm redraws look busier than others" in
  [testing.md](testing.md).
- Optionally (`--white-reset`, `--blue-kick`, `--red-no-pause`, `--green-open`) the white, blue, red and green
  slots get quieter versions of the vendor's waveforms, found by filming variants on the test unit; see
  "Quieter waveforms" in [testing.md](testing.md). These options and `--white-from-black` are the places
  where a waveform differs from the vendor's; without them every pulse is the vendor's own.
- It pads the front with idle frames so all slots end together.
- The LUTC becomes one idle timeline: no VCOM swing, and the stock frame-rate code.
- Slots 4 and 7 stay empty.
- The header is unchanged, so the voltages and the frame rate are the built-in table's own.

No drive level, duration or repeat count is invented. Because the dropped rows are charge-neutral, the net
charge each colour's waveform puts on a pixel is exactly the same as with the built-in table.

The result on the test unit is 962 frames, 19.45 s.

## Holding a pixel

With the custom table, a pixel sent with code 4 gets no drive at all and VCOM does not move, so the pixel
keeps what it shows. That is the "hold".

Hold does **not** work with the built-in table. Its VCOM swing acts on every pixel, and pixels on code 4 are
wiped by it (seen on the test unit: the whole background went yellowish, then dark). So a hold needs a table
without the VCOM swing, which is what the custom table is.

The panel also has a partial-window command (0x83). On the test unit it restricts which pixels are *updated*,
but the refresh still takes the full 27 s and the whole screen still pulses for a second or two at the start,
again because of the VCOM swing. It does not solve the problem.

## A calm redraw, step by step

1. Reset the chip. It loads the built-in table for the current temperature.
2. Read the revision (0x70) and the table (0xA1). Find the registered table pair whose built-in table matches
   byte for byte. No match: do a normal full redraw.
3. Read the temperature (0x40), then read the table again to make sure it did not change.
4. Send the normal init sequence.
5. Switch to register-table mode: PWR, VDCS, PSR with the select bit, PLL, border setting, then the 800-byte
   custom table to 0x20.
6. Read the table back twice. Any difference: stop, nothing was driven.
7. Send the picture: code 4 for every pixel whose colour is unchanged, the colour code for the others.
8. Power on (0x04), refresh (0x12), wait for the busy line, power off (0x02).
9. Check that the refresh took as long as the table says (within 3 %). If not, the chip did not run this
   table: do a normal full redraw at once and stop using calm redraws.
10. Reset, which returns the chip to its built-in table, and put it to sleep.

A normal full redraw is the same without steps 2, 3, 5, 6 and 9, and with every pixel's colour code.
