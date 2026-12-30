# OpenAM-DM12 changes

## 1.2.1
- Added interactive MIDI Learn and MIDI Unlearn directly to every parameter context menu (including multi-parameter and all-parameter menus) with an on-editor learning banner, Escape/click cancel, learned confirmation readout, and live hover-bar status.
- Guarded MIDI Learn against channel mode messages (CC 120/121/123) so DAW transport stop never hijacks armed learn while keeping Panic, Reset All Controllers, and All Notes Off working, and prevented learned or mapped CCs (including CC 0/32/64/1/7) from double-triggering built-in handlers.

## 1.2.0
- Vectorized the 4-pole implicit OTA ZDF filter, resonance predictor, saturation stages, and Analog Unison Body resonator 4 voices wide in SSE2 (`__m128`) using cleared-fraction Newton-Raphson updates and refined reciprocals (`0` serial divisions per sample), cutting polyphonic real-time CPU load by ~4.5x.
- Precomputed oscillator phase reciprocals and 2-edge split-pulse BLEP interval lookups, pre-compiled active mod-matrix slots, replaced control-rate `std::pow`/`std::exp2` calls with algebraic powers and degree-5 minimax `fastExp2f`, and enabled `ClangCL` (`-O3`) on Windows builds.

## 1.1.9
- Display the plugin version (`v1.1.9`) in the bottom-right corner of the hover info bar, clear of hover text and the window resize grip.
- Exclude Python helper processes (`python`, `python3*`, `pythonw`) from last-session state persistence.

## 1.1.8
- Added front-panel and macro-strip hover tooltips, truncated existing temporary files before WAV/MIDI drag exports and standalone WAV recording, and synced Extended Settings on reopen.
- Direct value entry round-trips all 193 parameters, mapping bare unitless BPM, swing percentage, unison detune cents, and sequence lengths to their musical values.
- Fixed real-OS left-button release handling, off-keybed glissando Note-Off, macro drag gesture teardown, and MIDI CC override reset when the host parameter is at default.

## 1.1.7
- Init Poly uses the hardware Default Program parameter defaults from Appendix 4 of the manual, including OSC 1 Saw and Pulse on, OSC 2 Tone Mod at 125, VCF Envelope Velocity at 105, envelope times and curves at 0/128/255/128, and Voice Drift at 32. Saved sessions and preset banks load unchanged.

## 1.1.6
- Right-click and Alt-click on a toolbar button or the master volume do nothing. Before, they ran the button, moved the volume to the pointer or reset it to 0 dB.

## 1.1.5
- Envelopes finish the longest DECAY settings, and the exponential portamento modes reach their note at PORTA TIME 255. At DECAY 255 with curve 0 the decay stopped short of its end, so One-Shot notes never ended, Loop envelopes never restarted and the sustain slope never ran. The glide stopped 3.7 cents short at 48 kHz and 15.5 cents short at 192 kHz.
- The plugin reports a 132 s tail, which covers a One-Shot note at the longest attack, decay and release (it reported 48 s), so offline bounces keep the whole note.

## 1.1.4
- Turning MPE off, or flipping the sustain pedal polarity, while notes are held no longer leaves them sounding.
- In Lookahead limiter mode, Aux 1 and Aux 2 are delayed with Main, so split outputs stay in time.
- The noise source is pink with a 30 Hz low-frequency roll-off, as the manual describes.
- The SoftClip limiter passes audio below 0.70 of its ceiling unchanged.
- The LIM button stays lit only while the limiter is on.
- Scala files whose description line is empty load.
- Standalone crash recovery checks the settings file the app writes.
- OSC PITCH MOD reaches 36 semitones on the manual's two-segment curve (it stopped at 12 semitones on a straight line).
- PORTA TIME 255 glides for 10 s, as the manual gives (it stopped at 4.5 s).
- PORTA-OSC-BAL makes one oscillator jump at once and leaves the other's glide time as set.
- The Fixed +/-2, 5, 12 and 24 portamento modes slide on an exponential curve.
- OSC 1 PWM reaches 99% duty (it stopped at 95%).
- The lit LFO shape LED glows with its LFO.
- The mod matrix depth bar stays left of the depth number.
- A second Drag WAV or Drag MIDI of the same program replaces the earlier file instead of adding to it.
- The plugin reports the oversampler delay to the nearest sample (3 at 2x, 5 at 4x).
- The plugin reports a 48 s tail, which covers the longest release, so offline bounces keep the whole release.
- The Copy A/B button is wide enough for its "A>B" label in the Windows font.
- Bank files and imports read pitch-bend bytes 208 to 255 as the hardware does (semitones + 232), and read SEQ LENGTH as the hardware's steps minus 2. Bank files saved by earlier releases now play one more sequencer step, and their negative bends (bytes 232 to 255) now read as +0 to +23 semitones. Sessions and saved plugin state play as before. A 1-step sequence exports as 2 steps, the hardware minimum.
