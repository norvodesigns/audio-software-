# Fermata UI

Native JUCE interface for Fermata. Design reference: the "Editor UI design: luxury classical
recording" canvas (Practice, Record, Comp, Edit, Pitch, Mix boards and the design system board).

## Layout

| Folder | What lives there |
| --- | --- |
| `Theme/` | Design tokens (`FermataTheme.h`: colours, spacing, radii, motion, typography), the app-wide `FermataLookAndFeel`, and the embedded fonts (Inter, Instrument Serif, both SIL OFL). |
| `Model/` | `UiModel.h`, the only seam between UI and engine (`ShellModel`, `WaveformSource`, meter readings), `CompModel.h` for the Comp workspace (takes, comp segments, edits, source to destination), `PitchModel.h` for the Pitch workspace (notes against their targets, pitch curves, corrections), `PracticeModel.h` for the Practice workspace (the score's bars and notes, how each was played, findings, listening back), `EditModel.h` for the Edit workspace (the comp as pieces with gains and fades, range edits, the edit history, the heard audio, and `RepairModel` for found noises and spectral repair), and `AudioMath.h`, pure helpers for meter ballistics, fader law, gain advice and readouts. |
| `Components/` | Reusable widgets: level meters, input card, transport bar, record button, segmented control, knob, fader, waveform view, spectrogram view (log frequency, computed on a worker thread), header bar, icons. |
| `Shell/` | The window: `MainShell` with the header, the commands and menus (`ShellCommands`), and one page per workspace (`PracticePage`, `RecordPage`, `CompPage`, `EditPage`, `PitchPage`, `MixPage`). `ScoreEngraving` lays a MusicXML part out as printed pages for the Practice view (a light engraver: bars, keys, times, heads, stems, beams, accidentals, ledger lines, dots, ties; the file's page and system breaks when it has them). |
| `Adapter/` | `WorkspaceShellModel`: `ShellModel`, `CompModel`, `EditModel`, `PitchModel` and `PracticeModel` over `fermata::Workspace` (`WorkspaceShellModelComp.cpp` holds the comp side, `WorkspaceShellModelEdit.cpp` the edit side (every edit applies to the comp lane of every track, one undo step each), `WorkspaceShellModelPitch.cpp` the pitch side on top of `PitchService` and pitchcore, `WorkspaceShellModelPractice.cpp` the practice side on top of `PracticeService` and practicecore). |
| `MainComponentFactory.h` | Entry point the app calls: `fermata::ui::createMainComponent (fermata::Workspace&)`. |

## Rules

- Every colour, size and font comes from `FermataTheme.h`. No literal colours in components.
- Components never include engine headers. They read a `ShellModel`; an adapter in `Adapter/`
  implements it on top of `fermata::Workspace` (Session, EditOps, AudioEngine, WaveformCache).
- Edits commit one engine operation on mouse-up; drags only preview locally. Continuous drags that
  must be heard while dragging (faders, crossfade length, sliding an edit) are bracketed with
  `beginGesture`/`endGesture` so they are one undo step.
- Every number that changes uses `Typography::numeric` (tabular figures).
- Icon-only buttons always have a tooltip and an accessible title.

## Building

`CMakeLists.txt` defines the static library `fermata_ui` (links `fermata_engine` only) once the
engine target and the Workspace adapter exist. To work on the UI on its own, build the gallery
in `tools/ui-gallery/`, which runs this exact shell on a synthetic session.
