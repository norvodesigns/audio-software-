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
  sides.
- **Heal** (longer boxes) is a local spectral subtraction: the noise is estimated from how far the
  spectral floor rose over the box's surroundings (smoothed across frequency, so a note that starts
  doesn't count), expecting the floor to rise with louder notes. Partials of the notes being
  played are kept; away from the notes (above the violin's range, or in a rest) peaks that the
  surroundings didn't have are taken down to them. Keep room tone stops at the surroundings' own
  noise.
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
playing mostly not (they are 20-28 dB under the notes there). Healing under dense playing is
deliberately cautious: it removes 2-7 dB of a page turn between the partials and changes the clean
recording by about -20 to -25 dB relative to the music in the box. In rests and above the notes it
removes nearly everything (synthetic tests: 18-20 dB).
