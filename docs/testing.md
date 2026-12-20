# Testing

What was checked on the test unit, how, and what was not. All of it is one unit at one temperature (chip at
25.5 to 26.5 °C), over two days in December 2026.

## Method

**Logs.** Every refresh logs its kind, the number of changed pixels, and the time the chip held its busy line.
The refresh time is the one hard number available without instruments: it shows which table the chip ran.

**Phone video.** For the first tests: frames were extracted and patch colours measured relative to the white
bezel. Good to about ±15 % because of hand-held framing and uneven light.

**Fixed webcam.** For the later tests: a USB webcam on a stand, a spotlight on the display, 25 frames averaged
per shot. Every measurement is a comparison between two shots of the same picture: one drawn by a normal full
redraw (the reference), one reached by calm redraws. Values are brightness in percent of the white bezel in
the same shot, which removes exposure drift. Two shots of an unchanged picture differ by 0.06 on that scale,
where white is 66 and black is 18. Patches under the spotlight's reflections are left out.

`tools/patch_compare.py` does the patch comparison. Its pixel positions belong to that one camera position;
measure your own.

**Test pages.** The device config had two kinds, selected by a number entity:

- **Colour patches.** Six pages. A 6 x 5 grid of patches steps through the six colours with strides 1 to 5 per
  row, so going through the pages in order changes all 30 patches every time and covers every one of the 30
  colour-to-colour changes. A sixth row with one patch per colour and the black header bar never change.
  Each calm redraw of such a page drives 226,800 pixels, 59 % of the screen.
- **The normal page with made-up values**, so that every number changes and digits switch between black, red
  and blue.

## Results

### The first custom refresh (test firmware)

See [measurements.md](measurements.md): hold works, all 30 colour changes land, 19.4 s.

### Real page, clock digits

The first calm redraws on a real dashboard changed 43 to 855 pixels (the minute digit, sometimes a value).
On phone video only those digits change, once, near the end of the 19 s. Nothing else moves. A person watching
the screen did not notice the change happening.

### Thirty large calm redraws in a row

Five laps through the six patch pages, 30 calm redraws of 226,800 pixels each, with no full redraw in between,
then one closing full redraw. All 30 took 19.405 to 19.411 s.

Difference from the full-redraw reference, in the units described above (level after a full redraw in
brackets):

| After | → black (18.0) | → white (65.9) | → yellow (63.1) | → red (27.5) | → blue (18.5) | → green (21.9) | Header bar (16.9) |
|---|---|---|---|---|---|---|---|
| 6 calm redraws | +0.01 | −0.70 | −0.29 | −1.72 | −0.09 | −0.95 | +0.02 |
| 12 | +0.03 | −0.44 | +0.19 | −1.41 | +0.04 | −0.75 | +0.02 |
| 18 | −0.01 | −0.20 | +0.43 | −1.25 | +0.12 | −0.55 | +0.02 |
| 24 | +0.01 | −0.14 | +0.46 | −1.19 | +0.11 | −0.57 | +0.04 |
| 30 | −0.00 | −0.15 | +0.42 | −1.21 | +0.06 | −0.59 | −0.00 |

Reading it:

- **The held black header bar did not grey.** After 30 calm redraws it is where it was after a full redraw,
  within the noise (the six reference shots themselves spread by 0.08).
- **The held colour row did not drift** beyond the spread of the reference shots (±0.4).
- **Black, white, yellow and blue come out as after a full redraw**, within about 1 %.
- **Red comes out about 4 to 6 % darker, green about 3 to 4 % darker** than after a full redraw. The offset is
  there from the first lap and does not grow; if anything it shrinks. By eye the colours look the same.
- **Nothing accumulates** over 30 redraws in any column.
- The spread between individual patches of one target colour is about ±1, and does not depend visibly on the
  colour the patch had before.

### The normal page with made-up values

Four calm redraws alternating between two versions of the page (about 28,000 pixels each), compared with the
same two versions drawn by full redraws. The score is the mean difference of the high-pass-filtered shots, so
it responds to edges and leftovers of old digits:

| Pair | Whole page | Large digits, left | Large digits, right | Room values |
|---|---|---|---|---|
| Same picture, shot twice (noise floor) | 0.61 | 0.66 | 0.56 | 0.61 |
| After calm redraws vs full-redraw reference | 0.65 to 0.70 | 0.80 to 0.88 | 0.67 to 0.74 | 0.70 to 0.75 |
| Two different versions of the page | 3.97 | 15.6 | 21.2 | 2.32 |

So what is left of the previous digits after a calm redraw is about 1 % of the difference between two
different pages, close to the noise floor. The large left digits are red in one version, which fits the
slightly darker red above.

### 125 small calm redraws in a row

A two-hour run with one calm redraw a minute on the normal page (the time in the header changes each minute,
plus whatever values moved), with no full redraw in between. This is the everyday case rather than the
worst case: the redraws seen ranged from about 80 to about 1,600 changed pixels.

- **125 calm redraws, none failed.** The driver never fell back to a full redraw and never blocked calm
  redraws. The last one took 19.4 s, the same as the first.
- **The held black header bar, by webcam**, as brightness relative to the white bezel in the same shot, at
  20 and at 125 redraws since the last full one:

  | Part of the bar | After 20 | After 125 |
  |---|---|---|
  | Right | 0.182 | 0.180 |
  | Left | 0.187 | 0.201 |

- The right part did not change. The left part reads about 7 % brighter. In the picture it is a soft-edged
  lighter patch that looks like a reflection of the room, but the camera was out of focus for this run and the
  light was not controlled, so **a slight local greying is not ruled out**. Treat this as "no failure and no
  obvious greying over 125", not as a measurement of the same quality as the 30-redraw test above.

### Five temperature bands

Everything above was done in one temperature band (chip at 25.5 °C and up). On 2026-12-19 the room cooled by
one degree and showed why that is not enough, and four more bands were then captured, built and tested.

**What went wrong first.** With the room at 23.8 °C the chip sat on the edge of its band (chip 25.0/25.5 °C).
A full redraw warms the chip by about 2 °C, so the next redraws were calm; it then cooled to 25.0 °C, loaded the
next band's table, for which there was no calm table, and did a full redraw, which warmed it again. With a
redraw every minute and `max_partials: unlimited` that gave about one full redraw every other minute for seven
hours (about 390). Two things came out of it: tables for the neighbouring bands, and calm redraws that carry
on across a band change (`full_refresh_on_band_change`, [driver.md](driver.md)). A page that redraws every
minute should also stop doing so when redraws come out full; the dashboard example does.

**The bands on this unit** (chip temperature; it reads about 1.5 °C above the room):

| Band | Built-in redraw | Calm redraw | Calm table keeps row 2 | Tested at |
|---|---|---|---|---|
| 25.5 °C and up | 26.6 s | 19.5 s | no (neutral) | 25.5 to 27 °C |
| 20.5 to 25.0 °C | 27.9 s | 24.3 s | yes (carries charge) | 22.0 to 23.5 °C |
| 15.5 to 20.0 °C | 29.0 s | 23.9 s | yes (by choice, see below) | 16 to 19 °C |
| 10.5 to 15.0 °C | 41.3 s | 37.2 s | yes (carries charge) | 13.0 to 13.5 °C |
| 10.0 °C and below | 41.5 s (48.2 s at the table's own rate) | 43.4 s | yes (carries charge) | 9.5 to 10.0 °C |

Each band went through the test firmware's steps (dry run, built-in redraw, replica, calm) with the device
cooled on a balcony at 7 °C and photographed afterwards. Times are measured; all are within 0.6 % of the
model, always on the short side.

- **Replica equals the built-in redraw** in time in every band where both run at the same frame rate (for
  example 41.262 s against 41.267 s at 13 °C), so the voltages and VCOM taken from each table's header are
  the ones the chip uses itself.
- **Below 10.5 °C the built-in table asks for slower frames** (rate code 2). ESPHome's init fixes PLL at 03, so
  its normal full redraw runs 14 % short there, and the patches it draws are visibly paler than the replica's,
  which uses the table's own rate. The calm table uses the table's rate too.
- **One band needed a second attempt.** At 15.5 to 20.0 °C row 2 of the built-in table is charge-neutral, and
  the first calm table dropped it, as in the warm band. The calm test then showed patches of one colour in
  different shades, depending on the colour they had before (clearest in yellow and green). Keeping row 2
  (`build_calm.py --keep-row2`) made the stripes even. Keeping the shake as well (`--keep-rows12`, as long as
  a full redraw) looked the same as keeping row 2 only.
- **Hairlines in the cold bands.** In the calm box a thin line shows between a patch that was redrawn and a
  neighbouring patch of the same colour that was left alone, and at 13 °C the untouched blue patch is a shade
  darker than the redrawn blue around it. So in the cold the calm waveform does not land exactly on the shade
  of the built-in one. A full redraw clears it. This was seen by eye and on phone photos at 10, 13 and 19 °C.
- **The 20.5 to 25.0 °C band was photographed by webcam only**, out of focus: three matching boxes with even
  stripes, but hairlines of that size would not show. This is the band a room at 19 to 23.5 °C uses.
- **In use:** with all five tables the dashboard does calm redraws at a chip temperature of 22.5 to 25.0 °C,
  where it did full ones before.

### Why some calm redraws look busier than others, and a waveform for black to white

An hour of webcam video (10 frames a second) of the dashboard, 61 calm redraws, all in the warmest band:

- **Pixels that turn black change once**, smoothly. A redraw that only adds black (the clock going from 7 to
  8) is barely visible.
- **Pixels that turn white flicker**: they jump to light grey, pulse about ten times over twelve seconds, rest
  at a mid grey for three seconds and then settle. That is the vendor's white waveform (row 3: 40 short white
  pulses, each followed by a black kick; row 4: five longer ones; a pause; a final push). A redraw that erases
  a lot of black (0 to 1) shows it on five times as many pixels. Colours pulse in the same way.

The white waveform is long because it has to bring white up from any colour. Tested with the colour-patch
boxes: a white waveform without row 3, and with the pre-pulse shortened from 141 to 60 frames so the charge
still balances, gives the same white from black and from blue as the full one, and a clearly yellowish white
from red.

So the short waveform is used for one transition only. `build_calm.py --white-from-black=0` puts it in slot 7,
which the built-in table leaves empty, and leaves slot 1 (white) as it is. The driver gives code 7 to pixels
going from black to white and code 1 to every other pixel that turns white, and moves the border from slot 7
to slot 4 (CDI `9F`). Results on the test unit, warmest band:

- colour-patch test: the white stripe is even from all five starting colours;
- on the dashboard, the clock's pixels going from black to white now make three brightness changes (up, a
  dip during the pause, up) where they made ten or more;
- the redraw time is unchanged (19.4 s): the short waveform waits at the start, so those pixels stay black for
  the first eleven seconds and turn white in the last eight.

Not done: the same for the four colder bands (their tables have a different row layout).

### Quieter waveforms for white, blue, red and green (warmest band)

After the black-to-white result, every colour's waveform was taken apart the same way, in the 25.5 °C band
only. The method is in "Trying variants" below: up to seven versions of one colour's waveform in one refresh,
each from all six starting colours, filmed at 30 frames a second, with the vendor's version in the columns
between them as the reference.

What the vendor's waveforms do to a pixel that changes, and what was found:

| To | Vendor's waveform | Finding | Option | Result |
|---|---|---|---|---|
| Black | one push | already quiet | none | 1 to 2 swings |
| White | 40 short white pulses, each with a one-frame black kick | The kicks are what clears yellow out of the white; weak kicks do not. From black no kicks are needed. So: bring any colour to black first (47 frames of S, 47 of K), then the short white. | `--white-from-black=0 --white-reset=47` | about 5 swings (was about 86), 10 s, the same white from every colour, very slightly warmer than the vendor's |
| Blue | 59 weak pulses, each with a two-frame black kick | No kicks: darker, greyer blue. Weak kicks: greyer. A one-frame kick in every third repeat: same blue. | `--blue-kick=1/3` | flicker travel down by about 70 % |
| Red | 32 repeats of a one-frame S kick, a pause, a weak pulse | Fewer or weaker kicks: duller red. The pause is where the kick shows; without it the kick is hidden. | `--red-no-pause` | 2 to 3 swings, 6 s shorter, same red |
| Green | 10 strong S/K pulse pairs, then a forming train | The opening pairs are most of the flicker and make the green less dependent on the colour before. Two of them are enough within what the webcam can tell. | `--green-open=2` | flicker travel down by about 40 % |
| Yellow | few pulses | not changed (the page hardly uses it) | none | about 6 swings |

"Swings" are brightness reversals of more than 10 levels as the camera sees them; "flicker travel" is the
brightness path beyond the net change. Both depend on the camera settings, so they are compared inside one
video only.

All four options together, on all 30 colour-to-colour changes in one refresh: every stripe even, end colours
as close to an untouched patch as with the vendor's waveforms (the differences are inside the camera's noise),
refresh time 21.6 s (the blue slot is now the longest). On the dashboard this is what runs since 2026-12-19.

Limits of this result:

- **One unit, one evening.** The three coldest bands still use the vendor's waveforms for changed pixels;
  their rows are laid out differently and each needs the same work at its own temperature.
- **Judged by a webcam** under room light. Blue and green are dark on this panel and the camera sees little
  colour in them; a deliberately crippled green did show up, a subtle shift might not. Look at your own panel.
- **These are changes to the vendor's waveforms**, not selections from them as the calm table itself is. Every
  slot is still charge-balanced (the builder refuses anything else), but nothing is known about the long term.
- Green still flickers (its forming train is 15 strong pulses); no shorter version held its colour.

### The same for 20.5 to 25.0 °C

This band's table is built differently (see the layout in [how-it-works.md](how-it-works.md)): every colour
first gets the same 21 strong pulse pairs (row 2, kept in the calm table because it carries charge), and the
colours' own trains differ from the warm band's. Worked out the same evening, **with the chip at 26.5 to 27 °C,
so 1.5 to 2 °C above the band**: the test firmware was told to use this band's rails, VCOM and rate (`band`
argument of `run_variant`). Read the results as "at the top of the band".

| To | Change | Result against this band's calm table |
|---|---|---|
| all but green | row 2 left out, pre-pulse re-balanced | same colours; green got uneven without it and keeps it |
| Black | the 15 weak-white/black pulse pairs before the black pushes left out | identical black, 1 to 2 swings (was about 48), flicker travel down about 90 % |
| White | first train 30 → 15 repeats | same white within what the webcam can tell, about 32 swings (was about 73), flicker travel down about 60 %. With none, and with a reset in front, white was clearly yellowish here: this band's last white rows have no kicks. See the note on 8 repeats below. |
| Blue | kicks one frame instead of two | flicker travel down 60 to 80 %; blue from black and from white comes out a little lighter |
| Red | only row 2 left out | flicker travel down about 55 %. Without the pauses (the warm band's trick) red drifted further from an untouched patch here, so they stay. |
| Yellow | only row 2 left out | down about 20 % |
| Green | nothing | a shorter row 2 saved little and cost evenness |

Built with `build_calm.py --recipe=FILE` (the tracks as text; the file holds vendor waveform rows and is not in
this repository). Refresh 24.0 s. In use on the dashboard since 2026-12-20.

**Inside the band the white needed more repeats.** The first version had 8 repeats of the white train, which
at 26.5 to 27 °C measured only slightly warmer than the vendor's white. After 18 hours of use with the chip down
to 22.5 to 23.5 °C, every place where something had been erased (around the clock digits, in the rain graphs)
was faintly yellow against the untouched white. Measured at 23.5 °C with the vendor's white beside each variant
(yellowness difference, mean over the six starting colours): 8 repeats +5, 12 repeats +1 to +2, 15 repeats
0 to +1, 20 repeats +1, 30 repeats 0. The table now has 15. So: a cut that is fine 2 °C above a band can be too
much inside it, and the test has to be repeated at the band's own temperature. The other colours looked right
on the dashboard at 23 °C; they have not been re-measured there, and nothing has been checked at the band's
cold end (20.5 °C).

### Trying variants

`firmware/waveform-test` takes a table over the API (action `run_variant`), with a code for every patch of the
middle and right test boxes, so a new waveform needs no firmware build. `tools/variant_lab.py` builds tables
from rows written as text, checks charge balance and lint, runs prime and the variant, and films it;
`tools/variant_measure.py` reads the patches out of the video. One round takes about 75 seconds. Notes:

- Put the vendor's waveform in every other column and compare each variant with its neighbours in the same
  row. Light and glare differ across the panel by more than most of the effects you are looking for.
- Run each comparison twice with the columns swapped. Some positions always read brighter.
- `variant_lab.FORCE_BAND = "NAME"` runs a stored band's values while the chip is in another band. Use it only
  a degree or two outside the band, and say so with the result.
- Fix the camera's focus, gain and gamma, and do not compare numbers across settings. A webcam that refocuses
  whenever a program opens it needs something holding it open and setting the focus.
- A one-frame pulse (20 ms) is shorter than a camera frame at 30 a second. Trust "flicker travel" over the
  swing count.

## What has not been tested

- **More than 125 calm redraws without a full one**, and more than 30 under controlled light. Neither run
  gives a sign of a limit, but that is where the data ends.
- **Days and weeks.** Long-term effects need time, not tests.
- **Long runs with the changed waveforms** (white reset, blue, red, green): they went into use on 2026-12-19.
- **Long runs in the colder bands.** The 30- and 125-redraw runs were in the warmest band only. The other
  four bands had the single-refresh tests above and, for 20.5 to 25.0 °C, an evening of normal use.
- **Above 27 °C and below 9.5 °C chip temperature.** There may be more bands there; none has been seen.
- **Fine detail by instrument.** The webcam was not sharp enough for small text. Fringes on small text were
  looked for by eye and on phone video only, and none were seen.
- **Colour accuracy in absolute terms.** A webcam is not a colorimeter. The numbers compare calm against full
  on the same camera; they say nothing about either being "right".
- **Battery operation.**

## Checking your own unit

1. Draw a page with a normal full redraw and take a reference shot.
2. Change the page, do calm redraws, come back to the first page by a calm redraw, and take another shot.
3. Compare. A fixed camera, steady light and the bezel as a brightness reference are what make it work; a
   hand-held phone is enough to find gross errors but not small ones.
4. Watch the darkest held area (a black bar is ideal) and the colour you use most.

## The colour-patch test page

Add a number entity and put this at the top of the display lambda (after the colour constants and
`it.fill(WHITE)`). Page 0 is your normal page; 1 to 6 are the patch pages.

```yaml
number:
  - platform: template
    name: Test page
    id: test_page
    optimistic: true
    min_value: 0
    max_value: 6
    step: 1
    initial_value: 0
```

```cpp
const int tp = (int) id(test_page).state;
if (tp >= 1 && tp <= 6) {
  const Color cols[6] = {BLACK, WHITE, YELLOW, RED, BLUE, GREEN};
  it.filled_rectangle(0, 0, 800, 44, BLACK);                 // a held black bar
  for (int r = 0; r < 6; r++)
    for (int c = 0; c < 6; c++)                              // row 5 never changes; rows 0-4 use strides 1-5
      it.filled_rectangle(10 + c * 132, 52 + r * 71, 120, 63, cols[r == 5 ? c : (c + tp * (r + 1)) % 6]);
  return;
}
```

Set the number, then trigger a redraw: a full one for the references, calm ones for the test.
