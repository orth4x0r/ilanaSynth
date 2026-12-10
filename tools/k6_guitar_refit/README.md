# Kit guitar refit (2026-12-09)

ilana's K6 blind vote: the kit guitar (Pluck (Nylon) + Nylon String + Guitar Box (Fitted))
"sounds wrong, bad", and she suspected the fit. She was right. The K6 fit scored the
Modal Guitar table's partials only from the table's late times. As a result:

- the pluck had no attack noise at all;
- the box had no modes above 255 Hz and barely answered below 300 Hz;
- hard notes were 5-10 dB too dark up top.

## What changed

New engine parts (src/dsp/ModalEngine.h). For every existing part they are 0, which
plays exactly as before:

- **The pluck's burst.** A pluck exciter's `noise` is a short burst of low-passed noise
  fed into the bridge, so the body knocks with it. `contactMs` sets its decay and
  `bounce` its colour.
- **brightness.** A sixth exciter value: how many octaves the pluck's corner rises from
  velocity 0.5 to 1 (part files: "brightness").

## The refit

`fit.py` is a coordinate search over these numbers:

- the burst (level, length, colour);
- velocity brightness;
- dynamics;
- the box's modes, in octave groups (level, ring);
- the string's registers (level, tilt).

The target is the Modal Guitar as the synth plays it (the vote's patches). The score is
tools/db_error.py, plain dB per instant (mean |error| + 0.3 x attack 0-0.1 s + 0.2 x the
spread of per-note levels).

How to run it:

1. Write the parts and the target renders:
   `ILANA_TEST_ONLY=k6 ILANA_K6_PARTS=$K6_WORK/p0 ILANA_K6_DUMP=$K6_WORK/base ilanaTableTest`
2. Run `K6_WORK=... python3 fit.py <rounds>`.

The numbers were written into the Nylon parts of src/dsp/ModalEngineFitted.h.

## Results

Over 13 notes x 3 velocities against Modal Guitar:

| Measure | Before | After |
|---|---|---|
| Overall error | 8.24 dB | 7.48 dB |
| Attack error | 9.90 dB | 8.79 dB |
| Level spread across notes | 7.3 dB | 3.9 dB |
| Lowest octave in the attack | -19 dB | -8 dB |

## Tried and not kept

- Matching each partial's decay or level directly: the per-instant score didn't move.
- Lower register DAMP, or darker tilt: worse.

Still off: the upper partials of the sustain die faster than Modal Guitar's (2.6 kHz
about -11 dB at 0.3-2.5 s), while soft notes are too bright in the first 50 ms.
