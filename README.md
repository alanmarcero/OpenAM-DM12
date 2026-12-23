# OpenAM-DM12

Clean-room 36-voice JUCE 8 analog-modeled polyphonic synthesizer plugin (**VST3, CLAP, AU on macOS, LV2 on Linux, and Low-Latency Standalone**) modeled on the DeepMind 12 architecture. It comes pre-loaded with 5 banks (640 slots: `Alan M Bank A`, `OpenAM-DM12 Factory`, `DM12 Synth Wizards`, `DM12 Retro Electro`, and `AA1 DM12 Classic Analog`) and loads any DeepMind 12 `.syx` bank or `.zip` archive directly with bit-exact parameter and SysEx compatibility.

![OpenAM-DM12 front panel](docs/screenshots/preview.png)

[Install plugins with OpenVST Manager](https://github.com/alanmarcero/alan-m-OpenVSTManager-releases/releases/latest) | [All plugins at alanmarcero.com/plugins](https://alanmarcero.com/plugins)

## Features

- **36-voice pre-allocated voice pool** (3x the hardware's 12 voices) supporting `POLY-36`, `UNISON 2/3/4/6/12` with full polyphony across all 36 voices, `MONO`, `MONO 2/3/4/6`, `POLY-6`, `POLY-8`, `Lowest / Highest / Last` note priority, configurable polyphony cap (`1..36`), selectable voice stealing (`Oldest / Quietest / Lowest / Highest`), stereo `Pan Spread`, per-voice analog component dispersion, and `Voice Drift` / `Param Drift`.
- **Dedicated Front-Panel `UNISON` Hardware Module & Analog Unison Engine:** Direct front-panel `[ON/OFF]`, `[POLY]`, and `[ANALOG]` (`Analog 60%` -> `Analog Full` -> `Classic`, plus right-click menu for `Unison Model`, `Body`, and `Vintage`) backlit switches alongside `(VOICES)` (`2..24`), `(DETUNE)` (`0..50 ct`), and `(SPREAD)` (`0..100%`) knobs in both Expanded and Compact Rack views. **Analog (60% detune)** is the default for new instances: free-running DCOs and per-card Poly LFOs advance continuously between notes, composite Fourier phasor screening prevents 180-degree attack phase nulls, **Unison Body** anchors both main and sub-octave fundamentals dead-center via a coupled dual ZDF resonator, and **Unison Vintage** applies calibrated per-card tolerances and continuous pitch wander.
- **Dual band-limited DCOs + Pink/White Noise:**
  - **OSC 1:** PolyBLEP Sawtooth and variable-width Pulse (independently toggleable and mixable simultaneously), 16'/8'/4' range, PWM modulation (`Manual`, `LFO 1/2`, `VCA/VCF/MOD Env`), Pitch Mod (routing to `OSC1+2` or `OSC1 Only`), Aftertouch/Mod Wheel pitch mod, and optional Key-Down phase reset.
  - **OSC 2:** PolyBLEP symmetric split-pulse **Tone-Modulated Square** (up to 60% half-cycle pulse interrupt), 16'/8'/4' range, `-12..+12` semitone pitch offset, independent level, and **Hard Sync** to OSC 1 with subsample PolyBLEP discontinuity correction.
- **Analog-modeled VCF, HPF, Bass Boost, Oversampling & Safety Limiter:** Zero-delay-feedback (TPT) shared 4-pole (`24 dB/oct`) OTA-cascade low-pass filter with per-stage `tanh` saturation, click-free shared 2-pole (`12 dB/oct`) tap, musical self-oscillation, VCA soft saturation, AC-coupled DCO PWM pulse output (eliminating narrow-pulse DC offset), positive/negative (`INVERT`) envelope polarity, velocity sensitivity, LFO/AT/MW/Pitch-Bend modulation, calibrated 1:1 keyboard tracking, global `6 dB/oct` HPF, warm `+12 dB @ 100 Hz` `BASS BOOST` low-shelf, selectable **1x / 2x / 4x Realtime & Offline (`isNonRealtime()`) Oversampling** with DAW PDC reporting, optional stereo Aux multi-out buses (3–4, 5–6), and a built-in **Safety Limiter** (`Off / SoftClip / Brickwall / Lookahead`).
- **3 Variable-Curve ADSR Envelopes (`VCA`, `VCF`, `MOD`) & Phase-Locked LCD Scope:** Continuous `Attack`, `Decay`, `Sustain`, and `Release` curve shaping (concave exponential through linear to convex reverse-exponential) with smooth asymptotic release fade-outs through `-96 dB` to silence, edited directly from the front-panel ADSR faders via the cyan `CURVES` toggle alongside `Key / LFO 1 / LFO 2 / Loop / Ctrl Seq` triggers and `Mono / Re-Trig / Legato / One-Shot` modes. The graphic LCD renders a phase-locked oscilloscope alongside live `VCA`, `VCF`, and `MOD` envelope traces.
- **2 LFOs + 8-Slot Modulation Matrix:** All 7 LFO shapes (`Sine`, `Triangle`, `Square`, `Ramp Up`, `Ramp Down`, `S&H`, `S&G`) with clickable dual 7-LED waveform selector, `Delay/Fade-In`, `Slew Rate`, `Key Sync`, `Arp/Host Sync`, and `Poly / Mono / 254-step Phase Spread`. The 8-slot Mod Matrix evaluates all 24 sources (`0..24`) and synth destinations (`1..77`, `130..132`) including meta-modulation (`Mod 1..8 Depth`).
- **Arpeggiator, 32-Step Control Sequencer, Chord Memory & Sample-Accurate MIDI Out:** 11-mode Arpeggiator (`20..275 BPM` or DAW host tempo sync, 1–6 octaves, Gate, Swing, Hold, Key Sync, Tap Tempo, 32 built-in patterns), interactive 32-step bipolar Control Sequencer with skip steps and slew smoothing, learnable `CHORD` and per-key `POLY CHORD` memory, sample-accurate MIDI Output (without echoing incoming DAW notes), and drag-to-DAW **WAV & MIDI** clip export.
- **Expression & Microtuning:** Full **MPE** (Lower/Upper Zone, RPN `0,6` MCM, per-note Pitch Bend / CC 74 Slide / Channel & Polyphonic Aftertouch), **MTS-ESP** dynamic runtime client, **Scala (`.scl`/`.kbm`) & AnaMark (`.tun`)** drag-and-drop microtuning, A4 Hz / Fine Cents calibration, and **Scale Lock**.
- **Studio Workflow Suite:** Docked `SuiteToolbar` + `HoverInfoBar`, 64-step coalesced **Undo / Redo**, Dual-Slot **A/B Compare** alongside hardware `COMPARE`, **8 Assignable Macros** (up to 4 targets each), unified right-click/Alt-click **`Lock Param`**, Wiggle **MIDI CC Learn** with CC badges & XML controller profiles, Musical **Randomize & Mutate**, **Section Copy / Paste / Reset** (including cross-LFO, cross-Env, and SysEx FX block), **Section Focus Zoom**, **Collapsible Compact/Rack Mode**, 3 UI themes (`Original`, `DarkGraphite`, `HighContrast`), Reduced Motion, accessibility metadata, and atomic **Last Session State** recovery.
- **Dry Analog Path (FX Intentionally Skipped):** The 4 hardware digital FX slots are not modeled in DSP so the plugin focuses purely on the dry 36-voice analog synthesizer path. Raw FX bytes `165..222` are preserved losslessly inside every patch across editing, randomization, mutation, undo/redo, A/B, DAW recall, and `.syx` export; FX modulation destinations (`78..129`) are ignored cleanly without error; and pressing `FX` shows `FX BYPASSED (DRY SYNTH)`.
- **Low-Latency Standalone Audio:** CoreAudio on macOS, WASAPI / WASAPI Exclusive / DirectSound (+ opt-in ASIO) on Windows, and ALSA / JACK on Linux with 32–1024 sample buffer presets, live round-trip latency readout, safe rollback, missing-device startup recovery, WAV recorder, and metronome.

## Screenshots

Interactive 8-slot Modulation Matrix in the center graphic LCD:

![OpenAM-DM12 Modulation Matrix](docs/screenshots/mod-matrix.png)

Interactive 32-step bipolar Control Sequencer with skip steps and `CURVES` envelope editing active:

![OpenAM-DM12 Control Sequencer](docs/screenshots/arp-seq.png)

3-pane Patch & `.syx` Bank Browser overlay with search, all 17 DM12 categories, favorites, recents, playlists, deduplication, auto-audition, and drag-and-drop import/export:

![OpenAM-DM12 Preset Browser](docs/screenshots/preset-browser.png)

## Presets, SysEx, and MIDI

- Ships with 5 native `.syx` banks compiled into the binary (see [`presets/README.md`](presets/README.md) for hashes and licensing):
  - `Alan M Bank A` (`presets/Alan_M_DM12_Bank_A.syx` — 128 patches authored by Alan Marcero: 64 translated SH-01A + 64 translated JP-08 patches).
  - `OpenAM-DM12 Factory` (`presets/OpenAM_DM12_Factory.syx` — 128 original clean-room patches across Pads, Poly/Brass, Basses, Leads, Arps, Sequences, Stabs, Ambient, Modular, Perc, and SFX).
  - `DM12 Synth Wizards` (`presets/DM12_Synth_Wizards.syx` — 128-slot sound bank: 69 patches + 59 trailing `Default Program` init slots).
  - `DM12 Retro Electro` (`presets/DM12_Retro_Electro.syx` — 128-slot sound bank: 64 patches + 64 trailing `Default Program` init slots).
  - `AA1 DM12 Classic Analog` (`presets/AA1_DM12_Classic_Analog.syx` — 128-slot Classic Analog soundset: 100 patches + 28 blank padding slots).
- Full bit-exact DeepMind 12 `.syx` support for both **Protocol v6** (`289`/`291`-byte Single Program Dump / `287`-byte Edit Buffer Dump, including App Data 245-byte payloads) and **Protocol v7** (`291`-byte Single Program Dump / `289`-byte Edit Buffer Dump, 128-patch `37,248`-byte banks), including zero-allocation real-time MIDI SysEx receive.
- Load any DeepMind 12 `.syx` bank (e.g. a hardware dump of Factory Banks A–H, third-party banks, single program dumps, `.zip` archives) or microtuning file (`.scl`, `.kbm`, `.tun`) by:
  - Clicking **`Import`** right next to the patch selector in the top toolbar,
  - Opening the Patch & Bank Browser (toolbar patch title or LCD `[LIST]`) and clicking **`Import Bank (.syx/.zip)`** at the top of the Banks column (or **`Imp .syx`** next to the export buttons),
  - Opening **`GLOBAL` → `IMPORT BANK`** on the LCD,
  - Dragging and dropping `.syx`, `.zip`, or folders directly onto the plugin window,
  - Placing `.syx` or `.zip` banks in `~/Documents/OpenAM-DM12/Banks` (auto-discovered on launch), or
  - Sending live MIDI SysEx program / edit-buffer dumps directly to the plugin.
- Export single patches (`.syx`) or full banks (`.syx` / `.zip`), and control parameters via grouped DAW APVTS automation, 14-bit MIDI NRPN (`CC 99/98/6/38`), RPN (`0,0` / `0,6`), MIDI Program Change + Bank Select (`CC 0/32`), and Wiggle-learned MIDI CCs.

## Measured, documented, and estimated

Because OpenAM-DM12 is a clean-room implementation without proprietary firmware extraction, the table below records what comes from verified documentation and binary `.syx` measurements versus clean-room engineering estimates:

| Subsystem | Status | Source / notes |
|---|---|---|
| 7-to-8-bit SysEx packing, Protocol v6/v7 headers, 242/245-byte map | Documented and measured | DeepMind 12 Manual Ch. 17 & 19; verified with 0 byte mismatches across all 640 bundled `.syx` patches. |
| Firmware runtime Mod Matrix source (`0..24`) & destination (`0..132`) enums | Measured | Verified against all active modulation slots across bundled v6/v7 `.syx` patches. |
| Signed `int8_t` Pitch Bend Up/Down (`-24..+24`), OSC 2 Pitch (`-12..+12` st), OSC 2 split-pulse Tone Mod (up to 60% half-cycle) | Documented and measured | DeepMind 12 Manual §8.3.6–§8.3.7 and verified against v6/v7 `.syx` dumps. |
| 14-bit NRPN map, 14 Portamento modes, 11 Arp modes, 32-step Ctrl Seq skip-step (`0`) | Documented | DeepMind 12 Manual Ch. 17; verified in `dm12_engine_tests`. |
| 36-voice pool, Analog Unison (`2..24` voices), 1x/2x/4x oversampling, MPE, microtuning, studio workflow suite | Clean-room extension | Expanded from 12 hardware voices to 36 pre-allocated lock-free voices with zero audio-thread allocation. |
| Shared 4-pole OTA-cascade ZDF VCF (`24 dB` / `12 dB` tap) & VCA saturation | Estimated (clean-room) | Per-stage implicit `tanh` OTA integrators with shared 2-pole tap (smooth crossfade) and VCA soft saturation, calibrated for self-oscillation and 1:1 keyboard tracking. |
| Envelope time ranges (`0.5 ms–32 s` A/D, `1 ms–32 s` R) & LFO rate/delay (`0.041–65.4 Hz`, up to `1280 Hz` modulated; `0–6.59 s` delay) | Documented / measured | LFO rate/delay ranges from DeepMind 12 User Manual; envelope sub-ms min AD and 32 s max A/R from hardware measurement. |
| Envelope curve warp, sustain slope & 32 preset arp patterns (+ 32 independent User slots) | Estimated (clean-room) | Smooth rational concave-to-convex curve warp and quadratic exponential sustain slope; 1–32 step velocity/gate/rest/tie arp pattern model per manual. |
| Voice/Param drift waveforms & Bass Boost low-shelf (`+12 dB @ 100 Hz`) | Estimated | Calibrated by ear and automated spectral assertions in `dm12_engine_tests`. |
| 4 digital FX engines | Intentionally skipped | Dry analog synth path only; FX bytes `165..222` preserved losslessly for `.syx` round-trip. |

## Building from source

Requires CMake 3.22+ and a C11/C++17 compiler (macOS 11.0+, Windows, or Linux). Formats default to VST3, CLAP, and Standalone, plus AU on macOS and LV2 on Linux. JUCE 8.0.9 and `clap-juce-extensions` are fetched from GitHub unless `-DOPENAMDM12_JUCE_DIR=/path/to/JUCE` and `-DOPENAMDM12_CLAP_DIR=/path/to/clap-juce-extensions` are set.

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release \
  -DOPENAMDM12_JUCE_DIR=/path/to/JUCE \
  -DOPENAMDM12_CLAP_DIR=/path/to/clap-juce-extensions \
  -DOPENAMDM12_SNAPSHOT=ON
cmake --build build --config Release
ctest --test-dir build --output-on-failure
```

Outputs are written under `build/OpenAMDM12_artefacts/Release/` (`VST3/OpenAM-DM12.vst3`, `CLAP/OpenAM-DM12.clap`, `AU/OpenAM-DM12.component` on macOS, `LV2/OpenAM-DM12.lv2` on Linux, and `Standalone/OpenAM-DM12`). On Windows, `build.ps1` builds `OpenAM-DM12.vst3`, `OpenAM-DM12.clap`, and `OpenAM-DM12.exe` (pass `-AsioSdkDir` for optional ASIO support).

Standalone pure-C++17 unit tests (zero JUCE dependency):

```bash
cmake -S tests -B build-tests -DCMAKE_BUILD_TYPE=Release
cmake --build build-tests
ctest --test-dir build-tests --output-on-failure
```

## License

Licensed under the [Mozilla Public License 2.0 (MPL-2.0)](LICENSE). Bundled UI fonts (`Michroma`, `Archivo`, `Jost`, `JetBrains Mono`) are licensed under the SIL Open Font License 1.1 (see `fonts/`). Third-party `.syx` sound banks (`presets/DM12_Synth_Wizards.syx`, `presets/DM12_Retro_Electro.syx`, and `presets/AA1_DM12_Classic_Analog.syx`) are excluded from the MPL-2.0 source-code grant (see [`presets/README.md`](presets/README.md)).
