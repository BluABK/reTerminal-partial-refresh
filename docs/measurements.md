# Measurements on the test unit

One reTerminal E1002, on USB power, December 2026, in a room at 23.5 to 24.5 °C. All timings are
the time the chip holds its busy line low after the refresh command, measured by the ESP32 with 1 ms
resolution, unless stated otherwise.

## The chip

| What | Register | Value |
|---|---|---|
| Revision | 0x70 | `01 01 04` (a published dump of another unit shows `01 01 03`) |
| Flags | 0x71 | `02` when idle |
| Temperature | 0x40 | `19 80` = 25.5 °C. First byte whole degrees (signed), top bit of the second byte half a degree. Reads 25.5 to 26.5 °C in a 24 °C room. |
| Active table | 0xA1 | One dummy byte, then the 800-byte table. 736 more bytes follow that are not understood. |

- The 0xA1 read returns the same bytes right after reset and after the init sequence.
- The temperature read makes the chip busy for about 5 ms.
- The busy line stays low while the chip is in deep sleep.
- Setting the frame-rate register (PLL, 0x30) to `08` instead of `03` did not change the refresh time of the
  built-in waveform (27.24 s against 27.23 s end to end): the built-in table carries its own rate code.

## The built-in table (the one loaded at 25.5 °C)

- Header decodes to weak-rail codes 27, 35, 32, 40, VCOM code 30, rate code 3.
- 1319 frames. The research project's timing model (20.18 ms per frame plus 39 ms) gives 26.66 s.
- Slots 0, 1, 2, 3, 5, 6 in use; slots 4 and 7 empty.
- The LUTC swings VCOM during row 1 (8 repeats of 10 + 10 frames).
- Net charge per colour slot, in units of one frame at full negative drive, at nominal voltages:
  black −0.38, white +0.767, yellow +0.80, red −0.44, blue +0.541, green −0.20.

The custom table built from it has 962 frames (19.45 s by the model) and the same net charge per slot.

## Refresh times

| Refresh | Model | Measured |
|---|---|---|
| Built-in waveform, from the chip's own memory | 26.66 s | 26.595 s |
| Built-in table uploaded as a register table (PWR `3F 00 1B 23 20 28`, VDCS `1E`, PLL `03`) | 26.66 s | 26.596 s |
| Custom table | 19.45 s | 19.400 to 19.411 s over more than 50 refreshes |
| ESPHome's own driver, whole update | n/a | 27.2 s |
| Partial window (command 0x83), whole update | n/a | 27.11 s |

Power-on takes 175 ms and power-off 145 ms in every case.

The custom table's refresh time does not depend on how many pixels change: 43 pixels and 226,800 pixels both
take 19.40 s.

## What the register-table path proved

- An uploaded table reads back identical through 0xA1, twice in a row, and the chip does not go busy during
  those reads.
- A reset restores the built-in table (0 bytes differ).
- The built-in table uploaded as a register table gives the same refresh time and, on video, the same colours
  as the built-in waveform run from the chip's own memory. So the select bit works, and the voltage and VCOM
  values taken from the table header are right as far as a camera can tell. They were not measured with
  instruments.
- The custom table's refresh time (19.4 s, not 26.6 s) shows the chip really runs the uploaded table.

## Hold

- Built-in waveform, pixels on code 4: wiped. On video the whole area outside the driven boxes turned
  yellowish, then dark, and stayed dark.
- Custom table, pixels on code 4: no change at all. On video, colour patches and a dark background held next
  to driven patches stayed steady to within 1 level of 255 over the whole refresh.

## Colours with the custom table

A 6 x 6 patch test: every one of the 30 colour-to-colour changes landed on the target colour, as close to
reference patches drawn by the built-in waveform as those were to each other, and with no visible dependence
on the previous colour. This is a camera-level check, good to roughly ±15 %. No colorimeter was used.

What a changed pixel does during a calm redraw: it goes dark or light once (the balancing pulse), passes
through intermediate colours, and settles. There is no rapid flashing.

## The partial-window command (0x83)

Tested with a patched copy of ESPHome's driver: only the window's content is replaced, and pixels outside it
keep their content, but the update takes 27.11 s (the same as a full one), the whole screen pulses for 1 to 2
seconds at the start, and the background tint drifts a little with each update. Not used here.
