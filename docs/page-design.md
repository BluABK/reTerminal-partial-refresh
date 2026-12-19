# Designing a page for changed-pixels-only redraws

The driver makes a redraw quiet: only the pixels that differ are driven, the rest of the screen stays still.
That changes what a good page looks like. This document describes the full dashboard example in
[examples/dashboard/](../examples/dashboard/) and what was learnt building it.

![The dashboard page with made-up values](img/dashboard-preview.png)

The picture is a PC rendering of the page with made-up values, in pure colours. The panel's own colours are
duller: its green is a dark green and its yellow is pale.

## What is on the page

| Area | Content |
|---|---|
| Top left | Clock, redrawn every minute, and the date |
| Left, middle | The display's own temperature and humidity, large; the indoor average, small |
| Left, lower | Six rooms as icon, temperature, humidity; mould risk for two rooms; soil moisture for up to six plants |
| Top right | Outside temperature and humidity from an own sensor; weather icon, "feels like", wind with gusts and direction, pressure; a weather warning when there is one; chance of ice on the car at the next departure |
| Right, middle | Rain in the next 90 minutes (MET Norway's radar nowcast) |
| Right, lower | The next 24 hours: rain per hour with its possible maximum, and the temperature |
| Bottom right | Air quality and UV index |

The weather comes from MET Norway (the source of Yr) through Home Assistant; see
[The data](#the-data-short-text-values-from-home-assistant).

## A clock, and what it costs

A clock means a redraw every minute, about 1,440 a day. Each one takes about 19 seconds of drive time and
changes a few thousand pixels at most. In the tests ([testing.md](testing.md)) 125 redraws in a row at this
rate gave no failure and no obvious greying, but that is two hours, not months. If you want fewer redraws,
turn the example's "Redraw every minute" switch off: the page then redraws only when a value changed.

Do not draw before there is something to draw. After a restart the example waits until Home Assistant has
sent values, because the first redraw is a full, flashing one and should not be wasted on a page of dashes.

## Keep unchanged things exactly where they were

Every pixel that moves is redrawn, so the page must not shift when a value changes.

- **Give clock digits fixed cells.** Most fonts are not monospaced: "1" is narrower than "0". A centred
  "12:59" becoming "13:00" moves every digit sideways, and the whole clock is redrawn and visibly jumps. The
  example draws each digit centred in its own cell and the colon at a fixed place. A minute change then
  touches one digit: about 3,000 pixels instead of all four digits.
- **Anchor numbers on the side that does not change.** Right-align values whose length changes at the left
  (a minus sign, a third digit).
- **Place companions from the real text width.** An icon or arrow that sits beside a right-aligned text should
  be positioned with `get_text_bounds`, not at a fixed offset, or it collides when the text grows
  ("5 (9) m/s" to "12 (24) m/s").
- **Decide what gives way when two things do not fit.** The example drops to a smaller font for a room's
  humidity when its temperature is long ("-12.3°") and leaves out a warning's name when there is no room.
  Test the extremes: a two-digit negative temperature, 100 %, the longest word.

## Colour on this panel

- **Text in colour needs weight.** In thin 20-pixel text a stroke is one or two pixels wide, and the eye sees
  grey instead of the colour. Everything on the example page is bold for that reason. Bold below about
  15 pixels starts to fill in; look at it on the panel.
- **Green is dark.** By webcam it was only a little brighter than black. It reads as dark green text, not as
  a signal colour. Blue is dark too. Red is the one colour that stands out in text.
- **Yellow is for areas, not text.** It is pale on white. The example uses it for a filled square and a
  filled triangle with a black outline.
- **Decide the colour from the number as shown.** Round first, then compare, or "24.0°" will sometimes be
  one colour and sometimes another.
- After a changed-pixels-only redraw red and green come out a few percent darker than after a full one
  ([testing.md](testing.md)). It does not show by eye, but do not rely on fine shades.

## Icons

ESPHome can fetch Google's Material Symbols like any Google font
(`file: "gfonts://Material+Symbols+Outlined"`), and an icon replaces a word in a fraction of the space. In
the example that made room for two columns of rooms in larger type.

- Take the codepoints from the font's own `.codepoints` list in the `google/material-design-icons`
  repository. They differ from the older "Material Icons" font, and a wrong codepoint is a compile error at
  best and a wrong picture at worst.
- List only the glyphs you use; the font is large.
- An icon must not be mistaken for a value's meaning. A thermometer beside "2°" read as "the temperature",
  not as "feels like", so the example spells that one out.

## The data: short text values from Home Assistant

The page needs lists (19 rain rates, 24 hourly values). A Home Assistant state holds at most 255 characters,
and ESPHome's `homeassistant` text sensor delivers it as one string. The example therefore has Home Assistant
prepare short comma-separated values ("0,0.1,0.3,..."), and the page splits them.

[examples/dashboard/homeassistant/](../examples/dashboard/homeassistant/) has the Home Assistant side:

- `packages/yr.yaml`: calls MET Norway's nowcast, forecast, warnings and air quality services and builds the
  entities, both rich ones for dashboards and automations and the short ones for the display. **Set the
  User-Agent lines before use**: MET requires a name and a contact, and its
  [terms](https://api.met.no/doc/TermsOfService) apply. The nowcast and air quality only cover Norway and
  nearby.
- `packages/car_ice.yaml` and `custom_templates/car_ice.jinja`: an estimate of ice on a car parked under open
  sky, from rules of thumb. It has not been checked against a real car.

Everything on the page handles a missing value: a number shows "--", a graph says "no data".

## Try a page on the PC first

Every flash restarts the device, and the first redraw after a restart is a full, flashing one. ESPHome's
`host` platform can compile the same fonts and drawing code as a PC program, so a page can be looked at
before it goes near the panel. The picture above was made that way, with a small stand-in display component
that writes the page to a picture file and applies the driver's rule for mapping colours to the six inks.
`host` builds on Linux and macOS (on Windows: in WSL). That tooling is not in this repository yet.

What a PC rendering cannot show is how the panel behaves: its real colours, and how a redraw looks.
