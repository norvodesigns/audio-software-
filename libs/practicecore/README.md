# practicecore

The engine behind Fermata's **Practice** view: import sheet music, follow a practice recording
through it (with stops, restarts, repeats and warm-ups), measure every note's intonation in
context, and turn the results into a few concrete findings ("F sharps run sharp on page 3",
"Notes after upward shifts land flat", "Double-stop thirds are too wide").

Plain C++17, no JUCE, no third-party code. Links `pitchcore::pitchcore` for pitch analysis, the
shared intonation rule (`classifyIntonation`) and the context target model (`TargetModel.h`).

## Quick start

```cpp
#include "practicecore/MusicXml.h"
#include "practicecore/Practice.h"
#include "practicecore/Report.h"

auto imported = practicecore::importMusicXmlFile("partita.mxl");   // .musicxml, .xml or .mxl
practicecore::PracticeOptions opt;                                   // A = 441, adaptive targets
auto report = practicecore::analysePractice(channels, numChannels, numSamples, 48000.0,
                                            imported.score, opt, nullptr, progress);
std::string json = practicecore::toJson(report, imported.score);    // for the UI and history
practicecore::reportFromJson(json, reopened);                        // after reopening a project
auto arrows = practicecore::pitchSuggestions(report);               // for the Pitch page
```

Command line (built when practicecore is the top-level project, or with
`-DPRACTICECORE_BUILD_TOOLS=ON`):

```
practicecore-cli score partita.mxl [--notes]
practicecore-cli analyse take.wav partita.mxl [--ref 441] [--fixed] [--json report.json]
                 [--suggestions arrows.json] [--coach-request body.json] [--set option=value]
```

## How it works

| Stage | What it does |
|---|---|
| Score import | Own XML and ZIP/DEFLATE readers. Parts, voices, chords, ties, grace notes, transposition, printed strings and fingerings, slurs, repeats, voltas, segno/coda/D.C./D.S./Fine, tempo marks, page and system breaks. |
| Features | 10 ms frames: harmonic pitch salience (85 ms window), spectral flux, pitch-change novelty, bow-change dips, level gate, pitchcore's f0 track. |
| Alignment | Offline Viterbi over the part's events. Stay/advance/skip, structural jumps (repeats, endings, D.C./D.S.), practice restarts (cheap after a pause), a free-playing filler state, and a duration model that carries the local tempo along the path, so any practice tempo works but notes can't be stretched arbitrarily. Chords of 3+ notes are scored by their best single note, because violinists break them. |
| Measurement | Note boundaries refined on the pitch track; single notes measured with `pitchcore::measurePitch`; double stops and chords measured per voice from their own partials (shared partials skipped). Wrong notes only when the written note's partials are missing, the notes around are solidly aligned and the heard pitch is not a subharmonic/partial slip or a neighbouring note. |
| Targets | Key per key-signature region (mode from the notes), then `pitchcore::contextTargets` (A = 441 start, scale degree, melodic Pythagorean/expressive intervals, just double stops, open strings) and `relativeDeviation` (judged against the player's own drifting reference). Broken chords are tuned melodically below their top two notes. |
| Fingering | Dynamic programming over string and hand position, using printed strings/fingers. Gives string, finger, shifts and string crossings for the trend findings. |
| Findings | Significance-tested groups: pitch class (overall and per page/passage), string, finger, position, after shifts, string crossings, open strings, melodic interval sizes, double-stop interval sizes (naming equal/Pythagorean habits), long-note drift, pitch-level drift, worst passages, progress across passes, wrong notes, overall A. Findings that fit a legitimate expressive intonation are kept apart as "possibly intentional". |

## Validation

Synthetic violin renders (tests, run by ctest): planted intonation errors are measured with a
median error under 2 cents; restarts, taken and skipped repeats, warm-ups, double stops and wrong
notes are all covered.

Real recordings: the [Bach Violin Dataset](https://zenodo.org/records/6050245) (professional
recordings of BWV 1001-1006 with reference MusicXML scores and note alignments), 17 movements by
three violinists including the 14-minute Chaconne, using the dataset's full scores with repeat
signs:

| | |
|---|---|
| Notes within 250 ms of the reference alignment | 88-100% per movement (median onset difference 17-56 ms) |
| Repeat structure | passes match the repeats each player took |
| False wrong notes | 0 on 16 movements, 1 on the Chaconne |
| Key-aware targets vs equal temperament | median deviation 0.7-1.4 c lower on all 7 movements compared |

`tools/eval_bach_dataset.py` reproduces the alignment numbers.

## Optional AI coaching

`buildCoachingRequest` turns a report into a prompt grounded in the measured findings;
`anthropicMessagesBody` builds the Messages API body (model `claude-opus-5-5`, adaptive thinking,
explicit effort, server-side refusal fallback). The app sends it with the user's own API key and
the headers `anthropic-version: 2026-10-21` and `anthropic-beta: server-side-fallback-2026-07-01`.
No key is stored in the project or repository. `coachingText` gives a plain summary without any
network access.

## Not yet included

- PDF sheet music: planned through Audiveris (AGPL, run as an external command-line tool, never
  linked) producing MusicXML.
- Rendering the score with note boxes for the UI (planned: Verovio, LGPL).
