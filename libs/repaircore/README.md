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
  clicks, or a click that crackles on for 40 ms or more, is a creak. Breaths hidden under the
  playing are found on a finer spectrum (see "Hidden breaths" below).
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
0.8 s, so each one can be scored and named on its own. `--louder dB` plants every noise that
much louder, to see how detection depends on level.

The recordings come from the Bach Violin Dataset (Zenodo 6050245; all MP3 or Opus) and are kept
in three separate groups, so that the detector is never judged on what it was tuned on:

- **tuning**: John Garner, Partita No. 1 (all movements), and Emil Telmanyi, Sonata No. 1
  (14 excerpts of 32 s with 5 seeds each; 39 min of whole movements for false alarms);
- **checking while developing**: Oliver Colbentson (Partita No. 3), Kinga Augustyn (Sonata No. 3,
  Fuga) and Telmanyi (Sonata No. 2) (12 excerpts; 44 min);
- **final test, run once at the end**: Karen Gomyo (Partita No. 3), Ray Chen (Partita No. 2,
  Chaconne), Ko Donghwi (Sonata No. 1), MinJi Kim and Silei Li (Sonata No. 2) (15 excerpts;
  82 min), none of them used for any decision.

Planted noises found (and named right) on the final test, before and after the hidden-breath
detector and the false-alarm rules below; false alarms are counted on the whole clean recordings
(the eval's "other detections" leaves out what the recording already shows, so it can't count
them):

| final test (5 players) | before | after |
|---|---|---|
| clicks | 88 % (84 %) | 88 % (87 %) |
| page turns | 98 % (91 %) | 99 % (91 %) |
| coughs | 88 % (84 %) | 88 % (84 %) |
| rumble | 69 % (53 %) | 64 % (64 %) |
| breaths under the playing | 8 % (2 %) | 22 % (20 %) |
| creaks | 93 % (80 %) | 97 % (91 %) |
| all | 77 % (71 %) | 80 % (77 %) |
| false alarms on clean playing | 3.0 a minute | 1.8 a minute |

On the tuning set false alarms stayed at 0.9 a minute (fewer breaths, coughs and "other", more
tiny clicks) and on the checking set they went from 1.6 to 0.6 a minute. Most of what is left on
the final test are clicks (83 of 146; on a spectrogram about half of Karen Gomyo's are sharp
full-band ticks that are really in the recording) and flags named cough (36, 28 of them in the
two live concert recordings, Karen Gomyo's and Ray Chen's; Ray Chen's are loud chord attacks).

What still falls short, and why:

- **Breaths under loud playing** (planted 22-28 dB under the notes) are found about a fifth of
  the time. At that level a breath lifts the noise between the partials by only 3-7 dB, about as
  much as the bow's own noise varies from note to note. The same breaths 5 dB louder are found
  about two thirds of the time, 10 dB louder about 90 % (tuning and checking sets). The eval
  plants every noise under the playing; breaths in a pause are found in the synthetic tests.
- **Rumble** in the two live concert recordings (Ray Chen 0 of 15, Karen Gomyo 6 of 15; the other
  three players 45 of 45): they already carry low rumble of their own, 15-29 dB under the music
  (studio takes: 45-53 dB under), so a rumble planted 12-18 dB under the music adds only a few dB
  to it.
- **Clicks** (planted 0-8 dB over the local peak) are missed most in dense double stops and fast
  passages, where the playing's own transients are as sharp.

False alarms on clean playing, and what each rule does about them:

- at note changes, a hard attack's scratch or a window holding two notes: frames near a change
  of the main note are judged against the residual that note changes usually bring in that
  recording (its 90th percentile, against the 75th where notes hold), unless the rise lifts most
  bands 9 dB or more above their background at once, as a cough does;
- in bright, fast passages high on the E string, more bow noise in the upper bands than the
  music's total level suggests: each band is also judged against the clear partials in it (at
  least the lower quartile of how the residual relates to them);
- the crunch of a loud chord starting: a short burst across which the playing swells 12 dB or
  more to loud notes, with notes on both sides, is not reported;
- accents, string crossings and chord attacks taken for coughs: a cough must lift most bands at
  once for 50 ms or more and reach the air band (6-15 kHz) within 16 dB of its loudest band;
- the bow's noise under the notes taken for a breath: a breath under notes must also show the
  gaps between the partials filling (below);
- short rustles of highs taken for page turns (a page turn lasts 0.35 s or more and reaches the
  air band), short or faint low rasps taken for creaks (0.25 s and 6 dB over the threshold or
  more, and not during the loudest playing; creaks made of separate knocks come from click
  trains), and faint rumbles;
- unnamed bursts ("other") under notes need 14 dB over the threshold, and one within 0.3 s of a
  named noise is part of it;
- fade-ins and fade-outs to digital silence, where the faintest hiss stood out (the background
  is never taken below the quietest 5 % of the take outside digital silence).

**Hidden breaths.** A breath under the playing barely changes the 2048-point residual, but with a
twice-as-long FFT the gaps between the partials (700 Hz-5.6 kHz) visibly fill. Per frame, the
20th percentile of bin power in three octave bands above 700 Hz (which lands between the
partials) is compared with its running median over about 4 s. Their average rise, held for
0.15 s and 1 dB over the detection threshold, is a breath, unless the 150-600 Hz band gains at
least half as much power per Hz (that is the bow digging in). It is added only where nothing
else was found.

Heal and click repair (noise left vs the recording without it, between the partials / under
them, summed over every planted noise of the 5 seeds, found or not; then every repair of the 5
seeds applied to the clean recording, relative to the music there):

| | page turn | cough | rumble | clicks | repairs on clean |
|---|---|---|---|---|---|
| Garner Allemanda | -5.4 / -0.6 dB | -4.3 / -3.5 | -14.4 / -15.4 | -5.5 / -1.6 | -41.4 dB |
| Garner Double | -5.5 / -0.1 | -4.1 / -2.7 | -15.1 / -16.0 | -3.3 / +0.5 | -38.0 dB |
| Telmanyi Adagio | -3.2 / -0.1 | -6.2 / -2.5 | -14.8 / -13.9 | -6.9 / +2.3 | -32.3 dB |

Naming matters for the heal because it sets the box: on the Double and the Adagio rumble went
from -10 and -4 dB to about -15 dB once it was named rumble. Repairs never colour the clean recording by more than -32 dB
relative to the music. Clicks of the Telmanyi recording sit under loud low notes, where
interpolation and noise are about even.
