# Jonz PatchHost v0.3.0

A free Windows x64 VST3 instrument host that puts **two VST3 plugin slots** inside a single DAW instrument track — a **MIDI processor** (Slot 1) feeding an **instrument** (Slot 2) — with built-in **processed MIDI capture**, **preview**, **save and drag-to-DAW**, and **optional local AI control**.

PatchHost works **fully manually with no AI required**.

## Download

- **Windows x64 Installer:** [Jonz-PatchHost-0.3.0-Setup.exe](https://github.com/Jonjonz71/Jonz-PatchHost/releases/download/v0.3.0/Jonz-PatchHost-0.3.0-Setup.exe) (5,151,744 bytes)
- **SHA-256:** `3405780dfce31af1d00baaea742052fa724a0af587c473a4ec5a53aaaa9c2924`

> **Signing caveat:** `Jonz-PatchHost-0.3.0-Setup.exe` is **not digitally signed**. Windows SmartScreen may show *"Windows protected your PC"*. To proceed, click **More info** and then **Run anyway**, and approve the Administrator (UAC) prompt so the installer can copy `Jonz PatchHost.vst3` into `C:\Program Files\Common Files\VST3`.

## What it does

- **Two VST3 slots in one track:**
  - **Slot 1 (MIDI FX):** Load any installed VST3 plugin that outputs MIDI (such as a chord generator, arpeggiator, or MIDI sequencer). Slot 1's audio output is discarded and its processed MIDI is routed into Slot 2.
  - **Slot 2 (Instrument):** Load any installed VST3 synth or sampler.
  - Includes **Bypass MIDI FX** to compare processed vs. dry notes, **All Notes Off** panic button, and incoming/outgoing MIDI activity indicators.
- **Processed MIDI Capture:**
  - **Record / Stop:** Captures the processed MIDI passing between Slot 1 and Slot 2 (preserving timing, velocities, note releases, sustain/CC, pitch bend, and tempo) using a lock-free audio-thread FIFO.
  - **Preview:** Auditions the captured take through Slot 2 without feeding back into Slot 1.
  - **Clear:** Clears the current take.
  - **Save MIDI & Drag into your DAW:** Export a standard 960 PPQ `.mid` file or drag the captured MIDI directly onto a track or Sound in your DAW.
- **Optional local AI control (off by default):**
  - Turn on the **AI** toggle inside an open PatchHost editor to expose an opt-in local session (no network listener) that compatible local MCP tools (`patch_tools.py`) can use to inspect status, browse/load installed VST3 plugins, adjust exposed parameters, browse host-visible presets, or trigger capture/preview.
  - Works 100% manually without AI.

## Example workflow (Maschine 3)

1. Load **Jonz > Jonz PatchHost** as an instrument on an empty Sound in Maschine 3.
2. Load **Surge XT** in Slot 2 and **Chordjam** in Slot 1.
3. Play notes in keyboard mode, hit **Record** in PatchHost's MIDI Capture bar, and **Stop** when done.
4. Click **Preview** to check the take, then **drag the captured MIDI** (or save and import the `.mid` file) onto a separate Surge XT Sound in Maschine 3.

*Note:* Maschine 3 already includes built-in MIDI routing between Sounds. Jonz PatchHost offers a simpler self-contained workflow inside a single Sound — and is also useful in compatible VST3 hosts with limited internal MIDI routing.

## Installation & Setup

1. Close Maschine and any other open DAWs or audio hosts.
2. Download and run **Jonz-PatchHost-0.3.0-Setup.exe** (click **More info -> Run anyway** if SmartScreen prompts, and approve UAC).
3. The installer verifies the payload hashes, backs up any previous supported version of `Jonz PatchHost.vst3` under `C:\Program Files\Common Files\Jonz PatchHost Backups\`, and installs `Jonz PatchHost.vst3` into `C:\Program Files\Common Files\VST3\Jonz PatchHost.vst3`.
4. Open your DAW and rescan VST3 plug-ins. Load **Jonz > Jonz PatchHost** on an instrument track.

### Uninstall

Close all audio hosts and delete `C:\Program Files\Common Files\VST3\Jonz PatchHost.vst3`.

## Compatibility & Caveats

- **OS & Architecture:** Windows 10/11 64-bit (x64) only.
- **Format:** VST3 instrument (`Jonz PatchHost.vst3`, VST 3.8.0 SDK via JUCE 9.0.4).
- **Third-party plug-ins:** Not included. Hosted VST3 plug-ins run in-process inside your DAW and can crash the host if a loaded plug-in misbehaves — test with trusted plug-ins in a scratch project first.
- **Slot 1 MIDI output:** Only VST3 plug-ins that report MIDI output are accepted in Slot 1. Check your MIDI FX plug-in's own MIDI output settings if Slot 2 is silent.
- **Independent project:** Native Instruments does not sponsor or endorse Jonz PatchHost. Maschine and third-party VST3 plug-ins are separate products.

## Building from Source

Requirements: Windows x64, Visual Studio 2022 (x64 C++ toolset), CMake 3.22+, and a local checkout of [JUCE 9](https://github.com/juce-framework/JUCE).

```powershell
cmake -B build-030 -G "Visual Studio 17 2022" -A x64 -DJUCE_DIR="$env:USERPROFILE/Dev/JUCE"
cmake --build build-030 --config Release --target Patch_VST3
```

To package `Jonz-PatchHost-0.3.0-Setup.exe` from `build-030`, run `Upgrade-0.3.0\package.ps1` (uses .NET Framework 4.x `csc.exe`).

## License

Jonz PatchHost is free software licensed under the **GNU General Public License v3.0 (GPL-3.0)** — see [LICENSE](LICENSE) and [THIRD_PARTY.md](THIRD_PARTY.md) for JUCE and VST3 SDK notices.
