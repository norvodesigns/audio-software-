# repaircore

Finds and repairs the noises of a classical recording session: page turns, bow clicks, chair
creaks, breaths, coughs and rumble. Standalone C++17, no JUCE, no dependencies. Fermata uses it
through `Source/Engine/RepairService` (Edit page).

## API

- `analyse(mono, n, sampleRate, settings, progress)` → `Analysis`: the room tone (the quietest
  level each frequency reaches) and the detected noises (`DetectedEvent`: kind, sample range,
  suggested frequency box, level above the surroundings, confidence).
- `estimateNoiseProfile(channels, ...)`: a noise profile from a selection (a pause with only the
  room in it), for noise reduction.
- `PreparedRender(analysis, RepairEdit)` → `render(...)`: applies the heals (`HealRegion`: a time ×
  frequency box, mode heal or reduce, strength, keep room tone) and broadband noise reduction.

Render guarantees (same as pitchcore): offline, length-preserving and sample-aligned with zero
latency; every channel gets the identical edit; any sub-range renders bit-identically to the same
samples of a full render (so long takes stream in chunks); outside `affectedRange()` the output is
the input exactly.

## How it works

- **Detection.** Short-time spectra (2048-point at 44.1/48 kHz). The non-tonal part of each frame
  is measured between the harmonics of the notes found (a harmonic sieve; vibrato widens the gaps
  left for upper partials), per band, against its running median and against the bow noise the
  playing itself makes. Segments that rise above that are named from the spectrum they add
  (rumble, page turn, cough, breath, creak). Clicks come from the prediction error of a short AR
  model; a fast train of clicks is a creak.
- **Clicks** (boxes of 20 ms or less, full band) are interpolated by least-squares AR from both
  sides (Burg model of order about three times the gap, up to 256). The detected box follows the
  ring a click sets off. A burst where the level jumps (a note starting after a rest) is not a
  click unless it stands far above the louder side.
- **Heal** (longer boxes) takes out what a noise adds to the *background between the partials*:
  per bin, a low percentile of the power over about 260 Hz (or a sixth of an octave), wide enough
  to reach between the partials of any note, so a note that starts in the box adds partials, not
  background. Its rise over the surroundings' background (before and after the box), beyond a
  3 dB margin, is the noise. Where that noise is 8-15 dB or more under the music around its
  frequency it is masked and left alone. The rest is subtracted from each bin's power, harder
  where the noise dominates, never below the surroundings' background with keep room tone. In a
  rest (no music around the box), every bin is compared with the surroundings, so a creak's
  resonances go too.
- **Noise reduction**: a smoothed Wiener-style gain against the learnt profile or the room tone.

## Tests and evaluation

`tests/` (Catch2) run on synthetic playing: detection and naming of planted noises with no false
alarms on clean playing, heal and room-tone behaviour, noise reduction, bit-exactness of chunked
renders.

`repaircore-eval <recording.wav> [--seeds N] [--out dir]` (built when repaircore is the top-level
project) plants synthetic noises into a real recording at levels relative to the playing, and
reports detection, heal and damage, plus noise reduction. On three Bach recordings from the Bach
Violin Dataset (Garner Allemanda and Double, Telmanyi Adagio; continuous playing, 5 seeds each,
noises placed anywhere under the playing):

| | found | named right | other detections |
|---|---|---|---|
| Garner Allemanda | 76 % | 55 % of found | 0 |
| Garner Double | 86 % | 58 % | 0 |
| Telmanyi Adagio | 76 % | 66 % | 0 |

Page turns, rumble and coughs are found every time or nearly; clicks 73-93 %; breaths under
playing mostly not (they are 20-28 dB under the notes there).

Heal and click repair (noise left vs the recording without it, between the partials / under
them; for page turn, cough and rumble the louder planted one of the first seed, for clicks all
clicks of 5 seeds; then every repair of the 5 seeds applied to the clean recording, relative to
the music there):

| | page turn | cough | rumble | clicks | repairs on clean |
|---|---|---|---|---|---|
| Garner Allemanda | -9.4 / -2.3 dB | -11.8 / -3.6 | -12.2 / -3.8 | -8.3 / -5.6 | -39.5 dB |
| Garner Double | -7.6 / -2.5 | -7.8 / -2.7 | -13.4 / -7.0 | -7.5 / -1.8 | -34.7 dB |
| Telmanyi Adagio | -7.4 / -0.1 | -8.2 / -2.9 | -10.3 / -3.7 | -2.0 / -0.4 | -33.4 dB |

A heal never colours the notes by more than about 1 dB under the partials (the worst case: a
page turn 30-45 dB under the playing, where nothing audible was there to remove). For reference,
an ideal heal that knows the noise exactly removes about 14 dB between and 6 dB under the
partials on these recordings. Clicks of the Telmanyi recording sit under loud low notes, where
interpolation and noise are about even.
