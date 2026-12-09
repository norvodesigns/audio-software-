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
  left for upper partials), per band, against its running median (never below the quietest the
  band gets in the take) and against the bow noise the playing itself makes, both relative to the
  music's total level and to its clear partials in that band. Segments that rise above that are named from the spectrum they add and
  how long they stay loud (rumble, page turn, cough, breath, creak; a broadband burst that is
  over within a window is a click). Frames that hear a detected click don't count towards a
  longer noise. Clicks come from the prediction error of a short AR model; a fast train of
  clicks, or a click that crackles on for 40 ms or more, is a creak.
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
alarms on clean playing (including fast legato with hard accents), heal and room-tone behaviour,
noise reduction, bit-exactness of chunked renders.

`repaircore-eval <recording.wav> [--seeds N] [--out dir]` (built when repaircore is the top-level
project) plants synthetic noises into a real recording at levels relative to the playing, and
reports detection, heal and damage, plus noise reduction. Each seed plants 14 noises (2 page
turns, 6 clicks, 2 creaks, 2 breaths, a cough, a rumble) in a random order, never closer than
0.8 s, so each one can be scored and named on its own. On three Bach recordings from the Bach
Violin Dataset (Garner Allemanda and Double, Telmanyi Adagio; continuous playing, 5 seeds each,
noises under the playing):

| | found | named right | other detections |
|---|---|---|---|
| Garner Allemanda | 70 % | 94 % of found | 0 |
| Garner Double | 60 % | 90 % | 0 |
| Telmanyi Adagio | 73 % | 90 % | 0 |

"Other detections" leaves out what the recording already shows before any noise is planted, so
false alarms are measured on the clean recordings themselves: on all of Garner's Partita No. 1
(eight movements, 21 min) and Telmanyi's Sonata No. 1 (18 min), studio recordings with no
audible noises, the analysis reports 0.9 "noises" a minute (it was 6.1, then 2.4). Nearly all
were the playing itself:

- at note changes, a hard attack's scratch or a window holding two notes: frames near a change
  of the main note are judged against the residual that note changes usually bring in that
  recording (its 90th percentile, against the 75th where notes hold), unless the rise lifts most
  bands 9 dB or more above their background at once, as a cough does;
- in bright, fast passages high on the E string, more bow noise in the upper bands than the
  music's total level suggests: each band is also judged against the clear partials in it (at
  least the lower quartile of how the residual relates to them);
- the crunch of a loud chord starting: a short burst across which the playing swells 12 dB or
  more to loud notes, with notes on both sides, is not reported;
- accents and string crossings taken for coughs: a cough must lift most bands at once for 50 ms
  or more;
- short rustles of highs taken for page turns (a page turn now lasts 0.35 s or more), short or
  faint low rasps taken for creaks (0.25 s and 6 dB over the threshold or more; creaks made of
  separate knocks come from click trains), and faint rumbles;
- fade-ins and fade-outs to digital silence, where the faintest hiss stood out (the background
  is never taken below the quietest 5 % of the take outside digital silence).

Of what is left, about a third are tiny ticks the click detector finds in the playing (real, but
barely over its threshold). Planted noises named right are unchanged (178 of 280 over the four
test recordings: coughs 18 of 20, page turns 36 of 40, rumble 20 of 20); the few no longer
found (5 of 197) were clicks, a creak and a breath that had been named "cough".

Page turns, coughs and rumble are found every time or nearly, and named right 14 of 15 times or
better (coughs and rumble used to come out as "other": under the music a cough barely lifts the
total level, so it is now judged by what it adds, and rumble by how much more it rises in the
lowest band than anywhere else). Clicks are found 57-93 % (fewest under the Double's dense double
stops); a click the waveform model misses still shows as a short broadband burst and is named a
click, not a page turn. Creaks are found about 60 % of the time and named right about half of
those; breaths under playing mostly not at all (they are 22-28 dB under the notes there, at or
below the bow's own noise).

Heal and click repair (noise left vs the recording without it, between the partials / under
them, summed over every planted noise of the 5 seeds, found or not; then every repair of the 5
seeds applied to the clean recording, relative to the music there):

| | page turn | cough | rumble | clicks | repairs on clean |
|---|---|---|---|---|---|
| Garner Allemanda | -5.5 / -0.6 dB | -5.3 / -3.4 | -14.4 / -15.4 | -5.0 / -1.4 | -40.6 dB |
| Garner Double | -5.1 / -0.1 | -5.7 / -3.4 | -15.1 / -16.0 | -2.5 / -0.3 | -38.0 dB |
| Telmanyi Adagio | -3.2 / -0.1 | -6.0 / -2.5 | -14.8 / -13.9 | -5.4 / +1.7 | -34.6 dB |

Naming matters for the heal because it sets the box: on the Double and the Adagio rumble went
from -10 and -4 dB to about -15 dB once it was named rumble. Repairs never colour the clean recording by more than -34 dB
relative to the music. Clicks of the Telmanyi recording sit under loud low notes, where
interpolation and noise are about even.
