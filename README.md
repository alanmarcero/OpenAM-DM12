# OpenAM-DM12

Clean-room 36-voice JUCE 8 analog-modeled polyphonic synthesizer plugin (VST3, AU on macOS, LV2 on Linux, and Standalone) modeled on the Behringer DeepMind 12 architecture. It comes pre-loaded with 128 original clean-room patches stored in native DeepMind 12 `.syx` format and loads official Behringer DeepMind 12 `.syx` banks and `.zip` archives directly with bit-exact parameter and SysEx compatibility.

Unofficial project: not made, endorsed, or supported by Behringer or Music Tribe.

![OpenAM-DM12 front panel](docs/screenshots/preview.png)

[Install plugins with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest) | [All plugins at alanmarcero.com/plugins](https://alanmarcero.com/plugins)

## Features

- **36-voice pre-allocated voice pool** (3x the hardware's 12 voices) supporting `POLY-36`, `UNISON 2/3/4/6/12` with full polyphony across all 36 voices (e.g. 18-note Unison-2, 12-note Unison-3, 6-note Unison-6, 3-note Unison-12), `MONO`, `MONO 2/3/4/6`, `POLY-6`, `POLY-8`, `Lowest / Highest / Last` voice priority, stereo `Pan Spread`, and per-voice `Voice Drift` / `Param Drift`.
- **Dual band-limited DCOs + Pink/White Noise:**
  - **OSC 1:** PolyBLEP Sawtooth and variable-width Pulse (independently toggleable and mixable simultaneously), 16'/8'/4' range, PWM modulation (`Manual`, `LFO 1/2`, `VCA/VCF/MOD Env`), Pitch Mod (routing to `OSC1+2` or `OSC1 Only`), Aftertouch/Mod Wheel pitch mod, and optional Key-Down phase reset.
  - **OSC 2:** PolyBLEP symmetric split-pulse **Tone-Modulated Square** (up to 60% half-cycle pulse interrupt), 16'/8'/4' range, `-12..+12` semitone pitch offset, independent level, and **Hard Sync** to OSC 1 with subsample PolyBLEP discontinuity correction.
- **Analog-modeled VCF, HPF, and Bass Boost:** Zero-delay-feedback (TPT) switchable `24 dB/oct` 4-pole ladder and `12 dB/oct` 2-pole SVF low-pass filter with nonlinear feedback saturation, musical self-oscillation, positive/negative (`INVERT`) envelope polarity, velocity sensitivity, LFO/AT/MW/Pitch-Bend modulation, calibrated 1:1 keyboard tracking, global `6 dB/oct` HPF, and warm `BASS BOOST` low-shelf.
- **3 Variable-Curve ADSR Envelopes (`VCA`, `VCF`, `MOD`):** Continuous `Attack`, `Decay`, `Sustain`, and `Release` curve shaping (concave exponential through linear to convex reverse-exponential) edited directly from the front-panel ADSR faders via the cyan `CURVES` toggle, plus `Key / LFO 1 / LFO 2 / Loop / Ctrl Seq` trigger sources and `Mono / Re-Trig / Legato / One-Shot` modes.
- **2 LFOs + 8-Slot Modulation Matrix:** All 7 LFO shapes (`Sine`, `Triangle`, `Square`, `Ramp Up`, `Ramp Down`, `S&H`, `S&G`) with clickable dual 7-LED waveform selector, `Delay/Fade-In`, `Slew Rate`, `Key Sync`, `Arp/Host Sync`, and `Poly / Mono / 254-step Phase Spread`. The 8-slot Mod Matrix evaluates all 24 sources (`0..24`) and synth destinations (`1..77`, `130..132`) including meta-modulation (`Mod 1..8 Depth`).
- **Arpeggiator, 32-Step Control Sequencer & Chord / Poly-Chord Memory:** 11-mode Arpeggiator (`20..275 BPM` or DAW host tempo sync, 1–6 octaves, Gate, Swing, Hold, Key Sync, Tap Tempo, 32 built-in patterns), interactive 32-step bipolar Control Sequencer with skip steps and slew smoothing, plus learnable `CHORD` and per-key `POLY CHORD` memory.
- **Dry Analog Path (FX Intentionally Skipped):** The 4 hardware TC Electronic / Klark Teknik FX slots are not modeled in DSP so the plugin focuses purely on the dry 36-voice analog synthesizer path. Raw FX bytes `165..222` are preserved losslessly inside every patch for bit-exact `.syx` round-tripping, FX modulation destinations (`78..129`) are ignored cleanly without error, and pressing `FX` shows `FX BYPASSED (DRY SYNTH)`.
- **Hardware-accurate 49-key Keyboard UI (`1600 x 620`, aspect-locked `65%–150%`):** Sculpted mahogany wood end cheeks, brushed anodized charcoal-black chassis, all 26 hardware faders, 33 backlit amber/cyan/white silicone switches, monochrome cool-white graphic LCD, rotary encoder + D-pad, translucent backlit Pitch/Mod wheels, 49-key playable keyboard (`C2–C6`) with click-velocity & vertical-drag aftertouch, and 2-octave QWERTY playing (`Z–M`, `Q–U`, `Esc` panic).

## Screenshots

Interactive 8-slot Modulation Matrix in the center graphic LCD:

![OpenAM-DM12 Modulation Matrix](docs/screenshots/mod-matrix.png)

Interactive 32-step bipolar Control Sequencer with skip steps and `CURVES` envelope editing active:

![OpenAM-DM12 Control Sequencer](docs/screenshots/arp-seq.png)

Categorized Preset & `.syx` Bank Browser overlay with drag-and-drop bank loading and `.syx` import/export:

![OpenAM-DM12 Preset Browser](docs/screenshots/preset-browser.png)

## Presets, SysEx, and MIDI

- Ships with 128 clean-room original patches compiled into the binary (`presets/OpenAM_DM12_Factory.syx` — Pads, Poly/Brass, Basses, Leads, Arps, Sequences, Stabs, Ambient, Modular, Perc, and SFX).
- Full bit-exact Behringer DeepMind 12 `.syx` support for both **Protocol v6** (`289`-byte Single Program Dump / `287`-byte Edit Buffer Dump) and **Protocol v7** (`291`-byte Single Program Dump / `289`-byte Edit Buffer Dump, 128-patch `37,248`-byte banks).
- Load any DeepMind 12 `.syx` bank (Factory Banks A–H, official Behringer `Synth Wizards.syx` / `Retro Electro.syx`, single program dumps, or `.zip` archives) by:
  - Dragging and dropping `.syx` or `.zip` files directly onto the plugin window,
  - Clicking the patch name on the LCD to open the Preset Browser and clicking `IMPORT .SYX / .ZIP`,
  - Placing `.syx` or `.zip` banks in `~/Documents/OpenAM-DM12/Banks` (auto-discovered on launch), or
  - Sending live MIDI SysEx program / edit-buffer dumps directly to the plugin.
- Export single patches (`.syx`) or full banks (`.syx`) via `WRITE` or the Preset Browser, and control parameters via 14-bit MIDI NRPN (`CC 99/98/6/38`) and standard MIDI CCs.

## Measured, documented, and estimated

Because OpenAM-DM12 is a clean-room implementation without proprietary firmware extraction, the table below records what comes from verified documentation and binary `.syx` measurements versus clean-room engineering estimates:

| Subsystem | Status | Source / notes |
|---|---|---|
| 7-to-8-bit SysEx packing, Protocol v6/v7 headers, 242-byte map | Documented and measured | Behringer DeepMind 12 Manual Ch. 17 & 19; verified with 0 byte mismatches across 256 official Behringer `.syx` patches (`Synth Wizards.syx` + `Retro Electro.syx`) and 128 bundled factory patches (384 total). |
| Firmware runtime Mod Matrix source (`0..24`) & destination (`0..132`) enums | Measured | Verified against all active modulation slots across 256 official Behringer v7 patches. |
| Signed `int8_t` Pitch Bend Up/Down (`-24..+24`), OSC 2 Pitch (`-12..+12` st), OSC 2 split-pulse Tone Mod (up to 60% half-cycle) | Documented and measured | Behringer DeepMind 12 Manual §8.3.6–§8.3.7 and verified against official v7 `.syx` dumps. |
| 14-bit NRPN map, 14 Portamento modes, 11 Arp modes, 32-step Ctrl Seq skip-step (`0`) | Documented | Behringer DeepMind 12 Manual Ch. 17; verified in `dm12_engine_tests`. |
| 36-voice pool & Unison 2/3/4/6/12 polyphony expansion | Clean-room extension | Expanded from 12 hardware voices to 36 pre-allocated voices with zero audio-thread allocation. |
| ZDF/TPT 4-pole (`24 dB`) / 2-pole (`12 dB`) VCF saturation & self-oscillation | Estimated | Clean-room nonlinear TPT ladder and SVF calibrated for musical self-oscillation and 1:1 keyboard tracking. |
| Variable-curve ADSR time table (`1.2 ms–18 s`) & rational curve warp | Estimated | Smooth monotonic concave-to-convex curve shaping modeled from manual envelope diagrams. |
| Voice/Param drift waveforms & Bass Boost low-shelf (`+6 dB @ 110 Hz`) | Estimated | Calibrated by ear and automated spectral assertions in `dm12_engine_tests`. |
| 4 TC Electronic / Klark Teknik FX engines | Intentionally skipped | Dry analog synth path only; FX bytes `165..222` preserved losslessly for `.syx` round-trip. |

## Building from source

Requires CMake 3.22+ and a C11/C++17 compiler (macOS 11.0+, Windows, or Linux). Formats default to VST3 and Standalone, plus AU on macOS and LV2 on Linux. JUCE 8.0.9 is fetched from GitHub unless `-DOPENAMDM12_JUCE_DIR=/path/to/JUCE` is set.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release -DOPENAMDM12_JUCE_DIR=/path/to/JUCE
cmake --build build --config Release
```

Outputs are written under `build/OpenAMDM12_artefacts/Release/` (`VST3/OpenAM-DM12.vst3`, `AU/OpenAM-DM12.component` on macOS, `LV2/OpenAM-DM12.lv2` on Linux, and `Standalone/OpenAM-DM12`). Pass `-DOPENAMDM12_SNAPSHOT=ON` to also build the deterministic UI verifier `OpenAMDM12Shot`. On Windows, `build.ps1` builds `OpenAM-DM12.vst3` and `OpenAM-DM12.exe`.

Standalone pure-C++17 unit tests (no JUCE required):

```bash
cmake -S tests -B build-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-tests
./build-tests/dm12_sysex_tests presets/OpenAM_DM12_Factory.syx
./build-tests/dm12_engine_tests presets/OpenAM_DM12_Factory.syx
```

## License

Licensed under the [Mozilla Public License 2.0 (MPL-2.0)](LICENSE). Bundled UI fonts (`Michroma`, `Archivo`, `Jost`, `JetBrains Mono`) are licensed under the SIL Open Font License 1.1 (see `fonts/`).

Behringer, DeepMind 12, TC Electronic, and Klark Teknik are trademarks of Music Tribe Global Brands Ltd. and are used solely for factual reference.
