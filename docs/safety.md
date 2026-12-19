# Safety

Driving an e-paper panel with a waveform its maker did not make is a way to damage it. The usual causes are a
net DC voltage on a pixel over time, a waveform cut off in the middle, drive voltages left on, and voltages
or a frame rate outside what the panel was built for. Damage shows as ghost images that do not go away,
discoloured areas, or pixels that stop responding.

Nothing here has been run for long. The longest experience is one unit over a few days.

## Rules the code follows

They come from the research project's `docs/safety.md`, plus a few of our own.

1. **Only volatile registers are written.** Nothing is ever written to the chip's permanent memory. The only
   commands sent are the ones in the source; a reset undoes all of them.
2. **No invented drive.** The custom table contains only levels, durations and repeat counts that are in the
   built-in table. Voltages, VCOM and frame rate are the built-in table's own values.
3. **Same charge.** The custom table's net charge per colour equals the built-in table's. The builder asserts
   it.
4. **Right chip, right temperature band.** Before a custom refresh the chip's revision must be `01 01 04`, and
   the table it loaded at reset must equal, byte for byte, the built-in table the custom one was built from.
   A different temperature band means a different built-in table, and then no custom refresh happens.
5. **Temperature is read before the upload, never between upload and refresh.** On some chips a temperature
   read reloads the table. The code re-reads the table after the temperature read to be sure.
6. **Verify the upload.** The table is read back twice and must match before the panel is powered.
7. **Always power off.** Power-off is sent with its data byte (`02 00`) after every refresh, before anything
   else, also on failure paths.
8. **Never cut a waveform.** The code waits for the busy line. A reset during a refresh happens only if the
   busy line is still low after a timeout far longer than any refresh (60 s for a custom one, 120 s for a
   built-in one).
9. **Do not trust "not busy".** After the refresh command the code waits to see the chip become busy before
   it waits for it to become idle. A refresh that seems to take under a second is treated as a fault.
10. **Known state at boot.** At start-up the driver waits out a possibly running refresh, powers off, and
    resets, before it does anything else. A restart request (firmware update, reboot) waits for a running
    refresh to finish.
11. **Check afterwards.** A custom refresh must take as long as its table says, within 3 %. If it does not,
    the chip ran something else: the driver does a normal full redraw at once and stops using custom
    refreshes until the next restart.
12. **Checksums.** The tables carry checksums that are verified when they are registered and again before
    each upload, because the read-back in rule 6 only compares the table with itself.

## What the driver falls back on

Whenever something is not as expected, the driver does a normal full redraw with the panel's own waveform, the
same thing ESPHome's own driver does. That is the safe state: the worst outcome of a failed check is the
flashing redraw you would have had anyway.

## What is not known

- **Long-term wear.** Nobody has studied what thousands of refreshes without the shake stages do to this
  panel. The shake stages exist for a reason: they reset the particles. The driver can do a normal full redraw
  every N custom ones (`max_partials`), and one is always available on request.
- **Held dark areas.** The research project measured, on its unit, that a chip reset around each update
  slightly lightens dark ink that is being held. This driver resets around every update, because the reset is
  what lets it check the temperature band. See [testing.md](testing.md) for what was measured here.
- **Other temperature bands.** Five bands were built and tested on the test unit (chip at 9.5 to 27 °C); the
  warmest had the long runs, the others one test each ([testing.md](testing.md)). The built-in tables differ
  between bands in structure, not only in timing, so a table for another band must go through the same test
  steps before it is used. In the colder bands the custom refresh leaves a hairline between redrawn and
  untouched pixels of the same colour.
- **The real voltages.** PWR and VDCS values are taken from the table header, following the pattern of the
  research project's unit, and confirmed only by "the built-in table gives the same picture and timing through
  this path". They were not measured.
- **Other chip revisions.** Untested. The driver refuses them.
- **Fine detail.** Small text next to held pixels was checked by eye and by phone video, not by instrument.

## If something looks wrong

- Turn calm redraws off (the `set_calm_enabled(false)` call, the "Calm refresh" switch in the example) and do
  a full redraw. Faint ghosts and slight colour errors normally clear with one or two normal full redraws.
- Do not unplug the device during a refresh.
- If a mark survives several normal full redraws spread over a day, stop using the custom table.
