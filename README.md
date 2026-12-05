# Fermata (working name)

A native macOS and Windows recorder and editor for classical music, built to replace Adobe Audition
for violin and chamber recording through a Focusrite Scarlett (or any CoreAudio / ASIO / WASAPI interface).

Plan and roadmap: see the architecture document linked from the project thread, summarised in
[docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## What works today (Milestone 1, in progress)

- Multitrack recording with every take kept on take lanes, crash-safe WAV files, latency compensation
- Playback with gain, pan, mute, solo, software input monitoring
- Non-destructive editing: move, trim, split, delete, ripple delete, clip gain, fades, crossfades,
  comping from takes, source-destination 3- and 4-point edits, markers, full undo/redo
- Import of any common format with high-quality sample-rate conversion
- Export to WAV / AIFF / FLAC at 16, 24 or 32-bit float, any sample rate, TPDF dither, true-peak normalisation
- Meters: per-input peak/RMS/clip with the interface's channel names, per-track, master, and
  BS.1770-4 loudness (momentary, short-term, integrated, LRA, true peak) plus phase correlation

## Building

Requirements: CMake 3.22+, a C++20 compiler (Xcode 15+, Visual Studio 2022, GCC 11+ or Clang 14+).
Dependencies (JUCE 9.0.6, r8brain, Catch2) are fetched automatically.

```sh
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

On Windows, ASIO support needs the Steinberg ASIO SDK: download it and pass
`-DFERMATA_ASIO_SDK_DIR=C:/path/to/asiosdk`. Without it the app uses WASAPI.

Linux is supported for development and tests (needs ALSA, X11 and FreeType development packages).

## Layout

| Path | Contents | Owner |
| --- | --- | --- |
| `Source/Engine` | Session model, edit operations, audio engine, recording, mixing, metering, import/export | engine workstream |
| `Source/UI` | The application's interface (custom look and feel) | UI workstream |
| `Source/App` | Application entry point; a bare engine harness used until `Source/UI` exists | engine workstream |
| `libs/pitchcore` | Pitch detection and correction DSP (no JUCE dependency) | pitch workstream |
| `Tests` | Unit and integration tests (Catch2) | each workstream |

## Licensing note

JUCE is dual-licensed (AGPLv3 or a commercial JUCE licence). Personal use is fine either way;
distributing a closed-source build requires a commercial JUCE licence.
