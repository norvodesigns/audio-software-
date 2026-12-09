# pitchcore

Pitch analysis, intonation assessment and natural-sounding pitch correction for solo violin
(viola, cello and voice presets too). Standalone C++17, no JUCE, no third-party dependencies.
Used by the Fermata engine (`Source/Engine/PitchService`) and the Practice view (`libs/practicecore`).

```cmake
add_subdirectory(libs/pitchcore)
target_link_libraries(myTarget PRIVATE pitchcore::pitchcore)
```

```cpp
#include <pitchcore/pitchcore.h>
using namespace pitchcore;

Analysis analysis = analyze(channels, numChannels, numSamples, sampleRate);   // AnalysisSettings::violin()
PitchEdit edit;                       // A = 441, adaptive targets on the player's reference
CorrectionCurve curve = buildCorrectionCurve(analysis, edit);
render(channels, numChannels, analysis, curve, 0, numSamples, dest);           // or PreparedRender for chunks
auto arrows = assessNotes(analysis, edit.settings.tuning, edit.settings.targets);  // out-of-tune suggestions
```

## What it does

| Stage | Header | Notes |
|---|---|---|
| Pitch tracking | `Analyzer.h` | Probabilistic YIN with an FFT difference function, sub-sample period refinement (windowed sinc), Viterbi HMM over 20-cent bins with fixed-lag decoding (bounded memory for hour-long takes), silence gate, harmonic refinement from upper partials (reduces the pull of the previous note's reverb), sub-octave check (a higher note ringing in the room can make the tracker lock an octave low), and a spectral check of every voiced frame (`Polyphony.cpp`): a second note's partials (double stop), a track at a third or fifth of the played pitch, or at the common subharmonic of two notes (fifths, fourths, thirds), and loud frames left unvoiced because two notes have no common period in range (open D + A). |
| Note segmentation | `Analyzer.h` | Works on a vibrato-free centre curve (cycle-synchronous averaging), so vibrato, slow drift and legato never split or merge notes. Bow-change re-articulations (level dip with a fast new attack; a dip that recurs with every vibrato cycle is the vibrato), repeated notes, glides, trills (steep alternation is told apart from vibrato, so each trill note is its own note). Per note: perceived centre, vibrato rate/depth, drift, confidence, `secondCents` for double stops, `correctable` (false for double stops and unreliable notes). A string left ringing under the next note, and the brief overlap of two notes in a legato change, are not reported as double stops. `splitNote` / `mergeWithNext` for the editor. |
| Targets | `NoteTargets.h`, `TargetModel.h` | Where each note *should* be. Adaptive (default): written note from the player's reference, key estimated from the notes with modulations (or set by the user), spelling from the key, then one least-squares solve over melodic (expressive) interval sizes, just intervals between simultaneous notes, open-string resonance and scale-degree tendencies (raised leading tones), starting from A = 441. With `followPlayer` (default) targets ride on the player's own slowly drifting reference, so notes are judged and corrected against each other rather than against a fixed A. Fixed: any `Tuning` (equal, Pythagorean, just, meantone, Werckmeister, Kirnberger, Vallotti, Young, Scala). |
| Intonation | `Intonation.h`, `NoteTargets.h` | One rule for the editor arrows and the Practice view: in tune <= 8 c, noticeable <= 20 c, clearly out above, uncertain for short or low-confidence notes (tolerance widens for short notes). Summaries by pitch class, register and time window with a `systematic` flag. |
| Correction | `Correction.h` | Per-frame curve: note centres move by `amount` toward the target, natural vibrato kept (`vibratoScale` 0..2), optional drift flattening, hold/ramp into rests, per-note overrides keyed by sample range (survive re-analysis). Between legato notes the correction changes only while the played pitch itself moves from one note to the next (finger change, slide, shift), so editing one note never moves the stable part of its neighbour, even in 65 ms trill notes; repeated notes cross-fade inside the bow change (20 ms). Double stops: each of the two notes takes its own target (`targetCents` for the main note, `secondTargetCents` for the other) and moves on its own; left alone by default, or tuned to pure intervals (fifth 702 c, fourth 498, sixths, thirds, octave) with `correctDoubleStops`. |
| Rendering | `Renderer.h` | Pitch-synchronous overlap-add driven by the analysis, formants (violin body resonances) preserved, optional formant shift, identical edit on every channel. Double stops moved note by note: both strings are fitted as harmonic partials locked to each string's own pitch track (vibrato included) over 48 ms windows, and only the moved string's partials are re-synthesised at the new pitch; partials the strings share (a fifth's 2nd and 3rd harmonics) are fitted as one and divided by each string's neighbouring partials; bow noise and the room stay as recorded, and nothing outside the double stop changes. |
| Storage | `Serialization.h` | Analysis as JSON or compact binary (24 bytes/frame; version 1 files still load); `PitchEdit` as JSON (session PITCH node). Locale independent. |

## Guarantees

- Rendering is offline, length-preserving and sample-aligned with zero latency; same channel count.
- Any sub-range renders bit-identically to the same samples of a full render. `changedRange`
  says what to re-render after an edit. `requiredSourceRange` + `renderFromWindow` / `PreparedRender`
  render from a window of the source (output range plus under 10 ms with the violin preset, about
  60 ms where a double stop is moved note by note), also
  bit-identical, so long takes can be streamed in chunks; `PreparedRender` computes the pitch marks
  once (about 45 ms per 20 minutes) and renders chunks in parallel.
- Where the correction is zero, output equals input exactly; after a corrected note, untouched audio
  (a double stop, say) may come out delayed by a fraction of a period until the next rest (measured
  residual after that delay: -63 dB).
- `analyze`, `buildCorrectionCurve` and `render` are pure and thread-safe; long calls take a
  progress callback that can cancel (throws `Cancelled`).
- Cost (one core, stereo 44.1 kHz): analysis about 35x real time (about 22x in a chord-heavy
  movement); correction curve 75 ms for a 19.4-minute take (5 ms when `DetectedTargets` are cached
  across per-note edits); render about 300x real time, about 10x for the stretches of double stops
  moved note by note.

## Validation

`tests/` (Catch2, 80 cases) use synthetic violin tones with exact ground truth: additive bowed-string
source, natural vibrato with jitter, body resonances, bow noise, hall reverb, stereo microphones and
noise. Highlights: sine pitch error below 0.3 c; reverberant stereo violin median error below 4 c
with no more than 1 % gross errors; corrected notes land within 2.5 c of target with vibrato kept;
body resonances stay within 2 dB at 1-6 kHz while pitch moves; bit-exact chunked rendering.
`test_quality.cpp`, `test_polyphony.cpp` and `test_double_stops.cpp` lock in the hard cases below.

### Hard cases (`pitchcore-bench`)

`pitchcore-bench` renders synthetic hard cases (room reverb) and re-analyses the result; `pitchcore-bench
take.wav` runs the same measures on a real recording. Current results:

| Case | Result |
|---|---|
| Heavy vibrato (30-45 c) moved by +30 to -200 c | shift error under 0.3 c, added wobble 1-3 c, vibrato depth x1.00, shape correlation 0.99; as close to the original as the same performance synthesised at the new pitch |
| One note of fast legato 16ths (110 ms) moved by 40 c | neighbours move 0.0 c, edited note 40.0 c, no clicks |
| One of five slurred notes with continuous 28 c vibrato moved by 50 c | neighbours 0.0 c, edited 49.9 c |
| Trill (65 ms notes): one note moved by 40 c | 14 of 14 notes found; neighbours 0.0 c, edited 39.9 c |
| Grace note (45 ms) into a long note; long note moved | grace note +0.1 c, long note 40.1 c |
| Repeated notes on bow changes (4 x 260 ms) | 4 notes found (was 1); second moved 40.2 c, neighbours 0.0 / -0.1 c |
| Slide (200 ms portamento) into a note moved by 40 c | arrival 39.2 c, departure note 0.0 c, slide follows |
| Double stop between single notes, default correction | detected with both pitches; left untouched (residual -64 dB) |
| Double stop (fifth, 30 c vibrato on each string): upper -20 c / lower +15 c / upper +12 c and lower -12 c | upper -19.0 c and lower -0.4 c / upper +0.4 c and lower +15.2 c / +11.5 c and -13.0 c (re-analysed); each string keeps its vibrato; nothing outside the double stop changes; no clicks (high-band bursts no larger than the same performance played at the new pitches) |

Real recordings: the Bach Violin Dataset (Dong et al. 2022, Zenodo 6050245; professional recordings
with scores and estimated score alignments; not committed) checked with `pitchcore-cli`:

| Recording | Notes | Pitch matches score | Octave errors | Key found | Median deviation from targets: adaptive / equal / Pythagorean |
|---|---|---|---|---|---|
| John Garner, BWV 1002 Double (Allemanda) | 760 | 90.4 % | 3.4 % | B minor | 6.3 / 7.4 / 8.1 c |
| John Garner, BWV 1002 Double (Presto) | 1336 | 81.1 % | 4.3 % | B minor | 7.9 / 10.5 / 15.8 c |
| John Garner, BWV 1002 Tempo di Borea Double | 714 | 86.5 % | 3.5 % | B minor | 6.4 / 7.2 / 8.7 c |
| Karen Gomyo, BWV 1006 Preludio | 1635 | 83.7 % | 3.7 % | E major | 4.9 / 6.1 / 8.5 c |

Since v0.1 (same scripts, per detected note of 100 ms or more; score alignments are estimated, so
"other" includes alignment error):

| Recording | Pitch matches score | Octave errors | Repeated notes found | Double stops found / single notes flagged |
|---|---|---|---|---|
| Garner, Allemanda Double | 90.1 -> 92.7 % | 4.4 -> 0.8 % | 1/3 -> 3/3 | - / 2.8 % |
| Garner, Corrente | 92.8 -> 93.1 % | 3.7 -> 1.3 % | 4/4 -> 4/4 | - / 2.5 % |
| Garner, Allemanda (chords) | 83.8 -> 87.2 % | 4.9 -> 2.3 % | 4/7 -> 4/7 | 47 % / 1.4 % |
| Garner, Tempo di Borea Double | 89.4 -> 91.0 % | 3.1 -> 1.5 % | 3/4 -> 3/4 | 2/11 / 2.1 % |
| Telmanyi, Preludio BWV 1006 | 77.2 -> 80.1 % | 4.7 -> 2.9 % | 35/61 -> 43/61 | 2/4 / 7.6 % |
| Telmanyi, Menuet II | 76.8 -> 83.0 % | 4.3 -> 2.1 % | 15/17 -> 15/17 | 41 % / 4.7 % |
| Telmanyi, Gigue | 90.7 -> 94.1 % | 1.7 -> 0.7 % | 9/12 -> 10/12 | - / 1.9 % |

Extra splits inside one written note are down to 4-16 per minute, from 7-24 (level dips that come
back with every vibrato cycle are no longer taken for bow changes).

Moving the double stops of the Garner Allemanda note by note (31 of them, 24 s; one string by
10 or 15 c, or both by 10 c in opposite directions) and re-analysing: the moved strings land within
0.4-2.2 c of their targets (median; 90th percentile 1-6 c), a string left alone stays within
0.2-0.9 c (median), and every sample outside the double stops is unchanged.

Most single notes flagged as double stops really have a second string sounding (bariolage on an
open string, notes left to ring in implied polyphony); they are left uncorrected by default.

"Pitch matches score" compares the median pitch in the middle of each aligned score note with the
written note, so errors of the estimated alignment count against it. The adaptive targets fit how
these players actually tune better than equal temperament in every case, and much better than
Pythagorean. Correcting the Preludio and the Sarabande Double at default settings brings the median
deviation of reliable notes from 4.6-6.2 c to 0.6 c (90th percentile from 17 c to under 2 c), with
the level unchanged (-0.01 dB) and note timing kept.

## Command-line tool

```
pitchcore-cli analyze take.wav [--json analysis.json] [--report notes.json]
pitchcore-cli correct take.wav out.wav [--amount 1] [--vibrato 1] [--drift 0] [--ref 441]
              [--temperament adaptive|equal|pythagorean|...] [--key "D major"] [--lock] [--piano]
```

Prints keys, per-note target, played pitch, relative and absolute deviation, the player's reference,
vibrato, confidence and an arrow, then trends by note name. Built when pitchcore is the top-level
project (`-DPITCHCORE_BUILD_TOOLS=ON` otherwise).

## Known limitations

- Double stops and chords: detected with both pitches in about 40-47 % of the score's double stops in
  Bach (more for sustained ones; quick arpeggiated chords mostly not). A fifth played 10 c or more
  too wide is often missed when one string is much louder than the other (its own partials then
  carry under 8 % of the sound); it is then corrected as a single note, which moves both strings.
  The Practice view assesses chords from the score.
- Moving one string of a double stop leaves the room's reverberation of the old pitch as recorded
  (it is not part of the fitted partials); with octaves and unisons, where every partial of the
  upper note is shared, the split between the strings is an estimate from the spectral envelope.
- When a new note starts under a still-ringing louder string, the tracker can stay on the ringing
  note and report the pair as one double-stop note (split it with `splitNote` to edit).
- In a very reverberant hall a note boundary can be reported up to ~50 ms late while the previous
  note still dominates the room.
- About 1-3 % of notes in reverberant recordings are still tracked an octave off when a ringing
  earlier note makes the waveform genuinely ambiguous (was 3-5 % in v0.1).
- Within a corrected legato phrase, grains may sit up to half a period from their original
  position (inaudible; there is no timing drift).
