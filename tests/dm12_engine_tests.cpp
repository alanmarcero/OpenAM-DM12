/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Engine.h"
#include "Dm12Program.h"
#include "Dm12Syx.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace dm12;

namespace {

int gFailures = 0;

void check(bool cond, const std::string &msg)
{
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++gFailures;
    }
}

struct RenderStats {
    float peak = 0.0f;
    double rmsL = 0.0;
    double rmsR = 0.0;
    double diffRms = 0.0;
    bool allFinite = true;
};

RenderStats renderSamples(Dm12Engine &eng, int totalSamples, std::vector<float> *captureL = nullptr)
{
    constexpr int kBlock = 128;
    std::vector<float> l(kBlock), r(kBlock);
    if (captureL) {
        captureL->clear();
        captureL->reserve(static_cast<size_t>(totalSamples));
    }

    RenderStats st;
    double sumL2 = 0.0, sumR2 = 0.0, sumD2 = 0.0;
    int done = 0;
    while (done < totalSamples) {
        const int n = std::min(kBlock, totalSamples - done);
        eng.render(l.data(), r.data(), n);
        for (int i = 0; i < n; ++i) {
            if (!std::isfinite(l[static_cast<size_t>(i)]) || !std::isfinite(r[static_cast<size_t>(i)])) {
                st.allFinite = false;
            }
            st.peak = std::max(st.peak, std::max(std::abs(l[static_cast<size_t>(i)]), std::abs(r[static_cast<size_t>(i)])));
            sumL2 += static_cast<double>(l[static_cast<size_t>(i)]) * l[static_cast<size_t>(i)];
            sumR2 += static_cast<double>(r[static_cast<size_t>(i)]) * r[static_cast<size_t>(i)];
            const double d = static_cast<double>(l[static_cast<size_t>(i)]) - r[static_cast<size_t>(i)];
            sumD2 += d * d;
            if (captureL) {
                captureL->push_back(l[static_cast<size_t>(i)]);
            }
        }
        done += n;
    }
    st.rmsL = std::sqrt(sumL2 / std::max(1, totalSamples));
    st.rmsR = std::sqrt(sumR2 / std::max(1, totalSamples));
    st.diffRms = std::sqrt(sumD2 / std::max(1, totalSamples));
    return st;
}

double highFreqEnergy(const std::vector<float> &sig)
{
    // First-difference energy (high-pass proxy)
    double sum = 0.0;
    for (size_t i = 1; i < sig.size(); ++i) {
        const double d = static_cast<double>(sig[i]) - sig[i - 1];
        sum += d * d;
    }
    return std::sqrt(sum / std::max<size_t>(1, sig.size()));
}

void test36VoicePolyphonyAndUnison()
{
    Dm12Engine eng;
    eng.prepare(48000.0, 256);
    auto p = Dm12Program::initProgram();
    p.set(P_POLY_MODE, POLY_36);
    p.set(P_ENV1_A, 0);
    p.set(P_ENV1_S, 240);
    eng.loadProgram(p);

    for (int n = 36; n < 72; ++n) {
        eng.noteOn(n, 0.85f);
    }
    const auto st = renderSamples(eng, 4800);
    check(eng.activeVoiceCount() == 36, "POLY_36 must sustain 36 simultaneous voices (got " + std::to_string(eng.activeVoiceCount()) + ")");
    check(st.allFinite, "36-voice render must produce strictly finite samples");
    check(st.peak <= 1.0f && st.rmsL > 0.05, "36-voice render must be audible and soft-limited <= 1.0");

    // Verify voice stealing above 36 stays bounded & finite
    eng.noteOn(72, 0.9f);
    const auto stSteal = renderSamples(eng, 1024);
    check(eng.activeVoiceCount() == 36 && stSteal.allFinite, "Voice steal at 37th note must keep 36 active finite voices");

    // Test Unison 2/3/4/6/12 counts & Pan Spread stereo width
    const std::pair<uint8_t, int> uniCases[] = {
        {POLY_UNI2, 2}, {POLY_UNI3, 3}, {POLY_UNI4, 4}, {POLY_UNI6, 6}, {POLY_UNI12, 12}
    };
    for (auto [mode, mult] : uniCases) {
        eng.reset();
        p.set(P_POLY_MODE, mode);
        p.set(P_UNISON_DETUNE, 120);
        p.set(P_VCA_PAN_SPREAD, 255); // full stereo spread
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        const auto stWide = renderSamples(eng, 4800);
        check(eng.activeVoiceCount() == mult,
              "Unison mode " + std::to_string(mode) + " must trigger " + std::to_string(mult) + " voices");
        check(stWide.allFinite && stWide.diffRms > 0.01,
              "Unison mode " + std::to_string(mode) + " with Pan Spread must produce true stereo width");
    }

    // Verify Unison-12 supports 3-note polyphony across 36 voices!
    eng.reset();
    p.set(P_POLY_MODE, POLY_UNI12);
    eng.loadProgram(p);
    eng.noteOn(48, 0.8f);
    eng.noteOn(55, 0.8f);
    eng.noteOn(64, 0.8f);
    const auto stUni12 = renderSamples(eng, 2400);
    check(eng.activeVoiceCount() == 36 && stUni12.allFinite, "Unison-12 x 3 notes must occupy all 36 voices");
}

void testOscillatorsSyncAndToneMod()
{
    Dm12Engine eng;
    eng.prepare(48000.0, 256);

    auto p = Dm12Program::initProgram();
    p.set(P_VCF_FREQ, 255);
    p.set(P_VCF_RES, 0);
    p.set(P_ENV1_A, 0);
    p.set(P_ENV1_S, 255);
    p.set(P_OSC2_LEVEL, 0);

    // OSC 1 Saw vs Pulse + PWM
    p.set(P_OSC1_SAW_EN, 1);
    p.set(P_OSC1_PULSE_EN, 0);
    eng.loadProgram(p);
    eng.noteOn(48, 1.0f);
    std::vector<float> sawBuf;
    const auto stSaw = renderSamples(eng, 4096, &sawBuf);
    check(stSaw.allFinite && stSaw.rmsL > 0.05, "OSC1 Saw must be audible");

    eng.reset();
    p.set(P_OSC1_SAW_EN, 0);
    p.set(P_OSC1_PULSE_EN, 1);
    p.set(P_OSC1_PWM_SRC, 0);
    p.set(P_OSC1_PWM_DEPTH, 220);
    eng.loadProgram(p);
    eng.noteOn(48, 1.0f);
    std::vector<float> pwmBuf;
    const auto stPwm = renderSamples(eng, 4096, &pwmBuf);
    check(stPwm.allFinite && stPwm.rmsL > 0.02, "OSC1 narrow PWM must be audible");

    // OSC 2 Tone Mod changes harmonic content vs pure square
    eng.reset();
    p.set(P_OSC1_PULSE_EN, 0);
    p.set(P_OSC2_LEVEL, 255);
    p.set(P_OSC2_TMOD_SRC, 0);
    p.set(P_OSC2_TMOD_DEPTH, 0);
    eng.loadProgram(p);
    eng.noteOn(48, 1.0f);
    std::vector<float> sqBuf;
    (void)renderSamples(eng, 4096, &sqBuf);

    eng.reset();
    p.set(P_OSC2_TMOD_DEPTH, 220);
    eng.loadProgram(p);
    eng.noteOn(48, 1.0f);
    std::vector<float> tmBuf;
    const auto stTm = renderSamples(eng, 4096, &tmBuf);
    check(stTm.allFinite && std::abs(highFreqEnergy(tmBuf) - highFreqEnergy(sqBuf)) > 0.005,
          "OSC2 Tone Mod split-pulse must measurably alter harmonic spectrum");

    // OSC 2 Hard Sync sweep
    eng.reset();
    p.set(P_OSC_SYNC_EN, 1);
    p.set(P_OSC2_PITCH, 215); // +8 st slave
    eng.loadProgram(p);
    eng.noteOn(48, 1.0f);
    const auto stSync = renderSamples(eng, 4096);
    check(stSync.allFinite && stSync.rmsL > 0.04, "OSC2 Hard Sync must render cleanly and audibly");
}

void testFiltersSelfOscHpfAndBassBoost()
{
    Dm12Engine eng;
    eng.prepare(48000.0, 256);

    // 1. 24 dB 4-pole vs 12 dB 2-pole attenuation at mid cutoff
    auto p = Dm12Program::initProgram();
    p.set(P_OSC1_SAW_EN, 1);
    p.set(P_OSC2_LEVEL, 0);
    p.set(P_VCF_FREQ, 96);
    p.set(P_VCF_RES, 10);
    p.set(P_VCF_ENV_DEPTH, 0);
    p.set(P_ENV1_A, 0);
    p.set(P_ENV1_S, 255);

    p.set(P_VCF_2POLE, 0);
    eng.loadProgram(p);
    eng.noteOn(48, 1.0f);
    std::vector<float> lp24;
    (void)renderSamples(eng, 4096, &lp24);

    eng.reset();
    p.set(P_VCF_2POLE, 1);
    eng.loadProgram(p);
    eng.noteOn(48, 1.0f);
    std::vector<float> lp12;
    (void)renderSamples(eng, 4096, &lp12);

    check(highFreqEnergy(lp12) > highFreqEnergy(lp24) * 1.15,
          "12 dB 2-pole VCF must pass more high-frequency energy than 24 dB 4-pole VCF");

    // 2. Musical self-oscillation with zero oscillators and max resonance
    eng.reset();
    p.set(P_OSC1_SAW_EN, 0);
    p.set(P_OSC1_PULSE_EN, 0);
    p.set(P_OSC2_LEVEL, 0);
    p.set(P_NOISE_LEVEL, 0);
    p.set(P_VCF_2POLE, 0);
    p.set(P_VCF_FREQ, 140);
    p.set(P_VCF_RES, 255);
    p.set(P_VCF_KYBD, 255);
    eng.loadProgram(p);
    eng.noteOn(60, 1.0f);
    const auto stSelfOsc = renderSamples(eng, 16000);
    check(stSelfOsc.allFinite && stSelfOsc.rmsL > 0.01,
          "4-pole VCF at max resonance must self-oscillate cleanly with zero oscillator input");

    // 3. HPF attenuation & Bass Boost gain on low bass note
    eng.reset();
    p = Dm12Program::initProgram();
    p.set(P_OSC1_SAW_EN, 1);
    p.set(P_OSC2_LEVEL, 0);
    p.set(P_VCF_FREQ, 80); // lowpass to focus on bass band
    p.set(P_VCF_ENV_DEPTH, 0);
    p.set(P_ENV1_A, 0);
    p.set(P_ENV1_S, 255);
    p.set(P_HPF_FREQ, 0);
    p.set(P_BASS_BOOST, 0);
    eng.loadProgram(p);
    eng.noteOn(36, 1.0f);
    const auto stBase = renderSamples(eng, 6000);

    eng.reset();
    p.set(P_BASS_BOOST, 1);
    eng.loadProgram(p);
    eng.noteOn(36, 1.0f);
    const auto stBoost = renderSamples(eng, 6000);
    check(stBoost.rmsL > stBase.rmsL * 1.25, "Bass Boost must significantly increase sub-bass energy");

    eng.reset();
    p.set(P_BASS_BOOST, 0);
    p.set(P_HPF_FREQ, 210);
    eng.loadProgram(p);
    eng.noteOn(36, 1.0f);
    const auto stHpf = renderSamples(eng, 6000);
    check(stHpf.rmsL < stBase.rmsL * 0.45, "HPF must attenuate low-frequency energy");
}

void testVariableCurveEnvelopesAndLfos()
{
    Dm12Engine eng;
    eng.prepare(48000.0, 256);

    auto p = Dm12Program::initProgram();
    p.set(P_OSC1_SAW_EN, 1);
    p.set(P_OSC2_LEVEL, 0);
    p.set(P_VCF_FREQ, 255);
    p.set(P_VCF_ENV_DEPTH, 0);
    p.set(P_ENV1_A, 175); // ~0.68 s attack
    p.set(P_ENV1_S, 255);

    // Concave attack (curve = 0) vs Convex attack (curve = 255)
    p.set(P_ENV1_A_CURVE, 0);
    eng.loadProgram(p);
    eng.noteOn(60, 1.0f);
    const auto stConcave = renderSamples(eng, 14000);

    eng.reset();
    p.set(P_ENV1_A_CURVE, 255);
    eng.loadProgram(p);
    eng.noteOn(60, 1.0f);
    const auto stConvex = renderSamples(eng, 14000);

    check(stConvex.rmsL > stConcave.rmsL * 1.35,
          "Convex Attack curve must rise measurably faster than Concave Attack curve");

    // Test all 7 LFO shapes + Delay/Fade + Slew
    for (int shape = 0; shape < NUM_LFO_SHAPES; ++shape) {
        eng.reset();
        p = Dm12Program::initProgram();
        p.set(P_LFO1_SHAPE, static_cast<uint8_t>(shape));
        p.set(P_LFO1_RATE, 150);
        p.set(P_LFO1_DELAY, 40);
        p.set(P_LFO1_SLEW, 40);
        p.set(P_VCF_FREQ, 128);
        p.set(P_VCF_LFO_DEPTH, 160);
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        const auto st = renderSamples(eng, 4800);
        check(st.allFinite && st.rmsL > 0.01, "LFO shape " + std::to_string(shape) + " must render cleanly");
    }
}

void testModMatrixMetaModSeqAndArp()
{
    Dm12Engine eng;
    eng.prepare(48000.0, 256);

    // 1. Meta-modulation: Mod 1 routes ModWheel -> VCF Freq (base depth 0),
    // Mod 2 routes NoteVel -> Mod1 Depth (+120). With ModWheel=1 and Vel=1, VCF opens!
    auto p = Dm12Program::initProgram();
    p.set(P_OSC1_SAW_EN, 1);
    p.set(P_OSC2_LEVEL, 0);
    p.set(P_VCF_FREQ, 40);
    p.set(P_VCF_ENV_DEPTH, 0);
    p.set(P_ENV1_A, 0);
    p.set(P_ENV1_S, 255);
    p.setModSlot(0, MSRC_MOD_WHEEL, MDST_VCF_FREQ, 0);
    p.setModSlot(1, MSRC_NOTE_VEL, MDST_MOD1_DEP, 120);
    // Also place FX destination in slot 2 to verify it is safely ignored
    p.setModSlot(2, MSRC_LFO1, 95, 100);
    eng.loadProgram(p);

    eng.setModWheel(0.0f);
    eng.noteOn(48, 1.0f);
    std::vector<float> bufClosed;
    (void)renderSamples(eng, 4096, &bufClosed);

    eng.setModWheel(1.0f);
    std::vector<float> bufOpen;
    const auto stMeta = renderSamples(eng, 4096, &bufOpen);
    check(stMeta.allFinite && highFreqEnergy(bufOpen) > highFreqEnergy(bufClosed) * 1.5,
          "Mod Matrix meta-modulation (Mod2 -> Mod1 Depth -> VCF Freq) must open filter");

    // 2. Control Sequencer with skip-step & all-zero safety
    eng.reset();
    p = Dm12Program::initProgram();
    p.set(P_SEQ_ENABLE, 1);
    p.set(P_SEQ_CLOCK, 16); // 1/32 fast
    p.set(P_SEQ_LENGTH, 3); // 4 steps
    p.set(P_ARP_RATE, 140);
    p.set(P_SEQ_STEP1 + 0, 240);
    p.set(P_SEQ_STEP1 + 1, 0);   // skip step!
    p.set(P_SEQ_STEP1 + 2, 20);
    p.set(P_SEQ_STEP1 + 3, 200);
    p.setModSlot(0, MSRC_CTRL_SEQ, MDST_VCF_FREQ, 96);
    eng.loadProgram(p);
    eng.noteOn(60, 0.9f);
    const auto stSeq = renderSamples(eng, 16000);
    check(stSeq.allFinite && stSeq.rmsL > 0.01, "Control Sequencer with skip steps must render cleanly");

    // All-zero skip steps must never infinite-loop
    for (int s = 0; s < 4; ++s) p.set(P_SEQ_STEP1 + s, 0);
    eng.loadProgram(p);
    const auto stZeroSeq = renderSamples(eng, 4000);
    check(stZeroSeq.allFinite, "All-skip Control Sequencer must not stall or emit NaNs");

    // 3. Arpeggiator modes & NRPN test
    eng.reset();
    p = Dm12Program::initProgram();
    p.set(P_ARP_ON, 1);
    p.set(P_ARP_RATE, 140);
    p.set(P_ARP_CLOCK, 9); // 1/16
    p.set(P_ARP_OCTAVES, 2);
    p.set(P_ARP_GATE, 140);
    for (int mode : {0, 1, 2, 8, 10}) {
        p.set(P_ARP_MODE, static_cast<uint8_t>(mode));
        eng.reset();
        eng.loadProgram(p);
        eng.noteOn(48, 0.9f);
        eng.noteOn(52, 0.9f);
        eng.noteOn(55, 0.9f);
        const auto stArp = renderSamples(eng, 16000);
        check(stArp.allFinite && stArp.rmsL > 0.01 && eng.telemetry().arpRunning,
              "Arpeggiator mode " + std::to_string(mode) + " must trigger audible notes");
    }

    // 4. 14-bit NRPN decode (NRPN 39 = VCF Freq -> set to 211 = (1<<7) | 83)
    eng.handleMidiCc(99, 0);
    eng.handleMidiCc(98, 39);
    eng.handleMidiCc(6, 1);
    eng.handleMidiCc(38, 83);
    check(eng.getParam(P_VCF_FREQ) == 211, "14-bit NRPN decode must set VCF Freq to 211");
}

void testPhase1BugFixesAndPhase2Features()
{
    Dm12Engine eng;
    eng.prepare(48000.0, 256);

    // 1. Phase-Spread LFO with Delay/Fade + Slew + S&H must modulate cleanly (was stuck with dt=0!)
    {
        auto p = Dm12Program::initProgram();
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_VCF_FREQ, 96);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_VCF_LFO_DEPTH, 220);
        p.set(P_LFO1_SHAPE, LFO_SH);
        p.set(P_LFO1_RATE, 200);
        p.set(P_LFO1_DELAY, 30);
        p.set(P_LFO1_SLEW, 40);
        p.set(P_LFO1_MONO_MODE, 64); // Phase Spread!
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        std::vector<float> earlyBuf, lateBuf;
        (void)renderSamples(eng, 4000, &earlyBuf);
        const auto stLate = renderSamples(eng, 24000, &lateBuf);
        check(stLate.allFinite && stLate.rmsL > 0.02, "Phase-Spread LFO with Delay/Slew/S&H must stay finite and audible");
        // Verify fade-in actually changed the spectral energy over time
        check(std::abs(highFreqEnergy(lateBuf) - highFreqEnergy(earlyBuf)) > 1e-4,
              "Phase-Spread LFO fade/S&H must advance with real dt");
    }

    // 2. Exclusive RPN vs NRPN & CC 38 safety for maxVal <= 127 and signed int8 params
    {
        eng.reset();
        auto p = Dm12Program::initProgram();
        p.set(P_VCF_FREQ, 100);
        p.set(P_PBEND_UP, 2);
        eng.loadProgram(p);
        // Select NRPN 39 (VCF Freq), then select RPN 0,0 (PB Sens) -> CC 6 must NOT touch VCF Freq!
        eng.handleMidiCc(99, 0);
        eng.handleMidiCc(98, 39);
        eng.handleMidiCc(101, 0);
        eng.handleMidiCc(100, 0);
        eng.handleMidiCc(6, 12);
        check(eng.getParam(P_VCF_FREQ) == 100, "RPN Data Entry must not corrupt previously selected NRPN parameter");
        check(eng.getParam(P_PBEND_UP) == 12, "RPN 0,0 Data Entry must update Pitch Bend Sensitivity");

        // NRPN for signed int8 P_PBEND_UP (36): offset-24 encoding (24 + 7 = 31 -> +7 st); CC 38=0 must NOT overwrite it!
        eng.handleMidiCc(99, 0);
        eng.handleMidiCc(98, P_PBEND_UP);
        eng.handleMidiCc(6, 31);
        eng.handleMidiCc(38, 0);
        check(static_cast<int8_t>(eng.getParam(P_PBEND_UP)) == 7,
              "CC 38 LSB must not overwrite signed int8 NRPN parameter");

        // RPN 0,6 MPE MCM sets MPE member channels automatically (0-based MIDI channel 0 = ch 1 Lower Zone master)
        eng.handleMidiCc(101, 0, 0);
        eng.handleMidiCc(100, 6, 0);
        eng.handleMidiCc(6, 7, 0); // Lower zone 7 member channels
        check(eng.isMpeEnabled(), "RPN 0,6 with channels > 0 on ch 1 must enable MPE");
        eng.handleMidiCc(6, 0, 0); // Disable MPE
        check(!eng.isMpeEnabled(), "RPN 0,6 with 0 channels must disable MPE");
    }

    // 3. Octave shift note-off safety (zero stuck notes!)
    {
        eng.reset();
        auto p = Dm12Program::initProgram();
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_R, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.setOctaveShift(0);
        eng.noteOn(60, 0.9f);
        (void)renderSamples(eng, 1024);
        check(eng.activeVoiceCount() == 1, "NoteOn should activate 1 voice");
        eng.setOctaveShift(+2);
        eng.noteOff(60);
        (void)renderSamples(eng, 8192);
        check(eng.activeVoiceCount() == 0, "Octave shift while key held must NOT leave stuck voice on NoteOff");
        eng.setOctaveShift(0);
    }

    // 4. Shared-tone Chord Memory release safety
    {
        eng.reset();
        auto p = Dm12Program::initProgram();
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_R, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        ChordMemory cm;
        cm.chordEnabled = true;
        cm.polyChordEnabled = false;
        cm.chordCount = 3;
        cm.chordIntervals = {0, 4, 7}; // Major triad (C+E+G, E+G#+B share E!)
        eng.chordMemory() = cm;
        eng.noteOn(60, 0.9f); // 60, 64, 67
        eng.noteOn(64, 0.9f); // 64 (shared!), 68, 71
        (void)renderSamples(eng, 1024);
        eng.noteOff(60);      // Must release 60's triad WITHOUT killing 64's triad!
        (void)renderSamples(eng, 4096);
        check(eng.activeVoiceCount() == 3, "Shared-tone chord release must keep other held chord's 3 voices sounding");
        eng.noteOff(64);
        (void)renderSamples(eng, 4096);
        check(eng.activeVoiceCount() == 0, "Releasing second chord must release remaining voices cleanly");
        eng.chordMemory().chordEnabled = false;
    }

    // 5. One-Shot sustain release safety
    {
        eng.reset();
        auto p = Dm12Program::initProgram();
        p.set(P_ENV_TRIG_MODE, 3); // One-Shot
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_D, 160);
        p.set(P_ENV1_S, 200);
        p.set(P_ENV1_R, 10);
        eng.loadProgram(p);
        eng.setSustainPedal(true);
        eng.noteOn(60, 0.9f);
        eng.noteOff(60);
        (void)renderSamples(eng, 2048);
        eng.setSustainPedal(false);
        (void)renderSamples(eng, 1024);
        check(eng.activeVoiceCount() == 1, "One-Shot mode must NOT cut voice on sustain pedal release");
    }

    // 6. Arp CHORD octaves & Hold-off pruning + MidiOutNoteCallback
    {
        eng.reset();
        int midiNoteOnCount = 0;
        eng.setMidiOutCallback([](void *ctx, const MidiOutNoteEvent &ev) noexcept {
            if (ev.isNoteOn) {
                ++(*static_cast<int *>(ctx));
            }
        }, &midiNoteOnCount);

        auto p = Dm12Program::initProgram();
        p.set(P_ARP_ON, 1);
        p.set(P_ARP_MODE, 10); // CHORD
        p.set(P_ARP_OCTAVES, 1); // 2 octaves -> 6 notes per chord step for a triad!
        p.set(P_ARP_RATE, 200);
        p.set(P_ARP_CLOCK, 9);
        p.set(P_ARP_HOLD, 1);
        p.set(P_ENV1_R, 0);
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        eng.noteOn(64, 0.8f);
        eng.noteOn(67, 0.7f);
        eng.noteOff(60);
        eng.noteOff(64);
        eng.noteOff(67);
        (void)renderSamples(eng, 12000);
        check(midiNoteOnCount >= 6, "Arp CHORD with 2 octaves must expand chord across octaves and emit MIDI Out");

        // Turn off HOLD -> latched notes must be pruned immediately
        eng.setParam(P_ARP_HOLD, 0);
        (void)renderSamples(eng, 12000);
        check(!eng.telemetry().arpRunning, "Turning ARP HOLD off with no held keys must stop arp immediately");
        eng.setMidiOutCallback(nullptr, nullptr);
    }

    // 7. Re-Trig (envTrig == 1) hard-reset & wired MDST_VCA_ACTIVE / MDST_DRIFT_RATE / MDST_ARP_GATE / MDST_SEQ_SLEW
    {
        eng.reset();
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_MONO);
        p.set(P_ENV_TRIG_MODE, 1); // Re-Trig
        p.set(P_ENV1_A, 180);      // Long attack so reset to 0 is unmistakable
        p.set(P_ENV1_S, 255);
        p.set(P_VCF_FREQ, 255);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        (void)renderSamples(eng, 48000); // Reach full sustain
        const float levelBeforeRetrig = eng.telemetry().env1Level;
        eng.noteOn(64, 1.0f); // Retrigger in Mono Re-Trig mode!
        (void)renderSamples(eng, 64);
        const float levelRightAfterRetrig = eng.telemetry().env1Level;
        check(levelBeforeRetrig > 0.7f && levelRightAfterRetrig < 0.2f,
              "Re-Trig mode must hard-reset envelope to 0 on retrigger");
    }

    // 8. 1x / 2x / 4x Oversampling & latency + MPE + Microtuning + Dispersion + Poly Cap + Multi-Out
    {
        eng.reset();
        auto p = Dm12Program::initProgram();
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);

        eng.setOversamplingFactor(1);
        check(eng.oversamplerLatencySamples() == 0, "1x OS latency must be 0");
        eng.setOversamplingFactor(2);
        check(eng.oversamplerLatencySamples() == 4, "2x OS latency must be 4");
        eng.noteOn(60, 0.85f);
        const auto st2x = renderSamples(eng, 4096);
        check(st2x.allFinite && st2x.rmsL > 0.02, "2x oversampling must render finite audible audio");

        eng.setOversamplingFactor(4);
        check(eng.oversamplerLatencySamples() == 6, "4x OS latency must be 6");
        const auto st4x = renderSamples(eng, 4096);
        check(st4x.allFinite && st4x.rmsL > 0.02, "4x oversampling must render finite audible audio");
        eng.setOversamplingFactor(1);

        // MPE per-channel pitch bend
        eng.reset();
        eng.setMpeConfig(true, true, 7, 48);
        eng.noteOn(60, 0.9f, 2);
        eng.noteOn(64, 0.9f, 3);
        eng.setPitchWheel(1.0f, 2);
        eng.handleMidiCc(74, 115, 2);
        eng.setAftertouch(0.8f, 2);
        eng.setPolyAftertouch(64, 0.7f);
        const auto stMpe = renderSamples(eng, 2048);
        check(stMpe.allFinite && eng.activeVoiceCount() == 2, "MPE + Poly AT must render cleanly");
        eng.setMpeConfig(false, true, 15, 48);

        // Polyphony limit & voice stealing + vintage dispersion + microtuning + multi-out
        eng.reset();
        eng.setPolyphonyLimit(4);
        eng.setVoiceStealPriority(1); // Quietest
        eng.setVintageDrift(0.5f);
        eng.setVoiceSpread(0.8f);
        std::array<float, 128> customMidi{};
        for (int m = 0; m < 128; ++m) customMidi[static_cast<size_t>(m)] = static_cast<float>(m) - 0.31766f;
        eng.setTuningMidiTable(customMidi);
        for (int n = 48; n < 56; ++n) eng.noteOn(n, 0.8f);
        std::vector<float> ml(256), mr(256), a1l(256), a1r(256), a2l(256), a2r(256);
        eng.renderMultiOut(ml.data(), mr.data(), a1l.data(), a1r.data(), a2l.data(), a2r.data(), 256);
        check(eng.activeVoiceCount() <= 4, "Polyphony limit=4 must cap active voices at 4");
        bool auxFinite = true;
        for (size_t i = 0; i < 256; ++i) {
            if (!std::isfinite(ml[i]) || !std::isfinite(a1l[i]) || !std::isfinite(a2l[i])) auxFinite = false;
        }
        check(auxFinite, "renderMultiOut must produce strictly finite samples across Main and Aux buses");
    }
}

void testDspRegressions()
{
    // 1. 4-pole ZDF ladder must NOT prematurely self-oscillate at high cutoff below k=4 (catches missing (1-G) in S)
    for (int os : {1, 2, 4}) {
        Dm12Engine eng;
        eng.prepare(44100.0, 256);
        eng.setOversamplingFactor(os);
        eng.setBuiltInSoftClip(false);
        auto p = Dm12Program::initProgram();
        p.set(P_OSC1_SAW_EN, 0);
        p.set(P_OSC1_PULSE_EN, 0);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_NOISE_LEVEL, 0);
        p.set(P_VCF_2POLE, 0);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_VCF_LFO_DEPTH, 0);
        p.set(P_VCF_FREQ, 224); // ~8.2 kHz
        p.set(P_VCF_RES, 200);  // k4 ~ 3.08 < 4.0
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        (void)renderSamples(eng, 11025);
        const auto st = renderSamples(eng, 11025);
        check(st.allFinite && st.peak < 0.005f,
              "4-pole VCF os=" + std::to_string(os) + "x at ~8.2 kHz, res=200 must stay stable (peak=" + std::to_string(st.peak) + ")");
    }

    // 2. Built-in soft-clip must stay strictly <= 1.0 under extreme 36-voice overload
    {
        Dm12Engine eng;
        eng.prepare(44100.0, 256);
        eng.setBuiltInSoftClip(true);
        eng.setMasterVolume(1.0f);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_36);
        p.set(P_VCA_LEVEL, 255);
        p.set(P_VCF_FREQ, 255);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        for (int n = 36; n < 72; ++n) eng.noteOn(n, 1.0f);
        const auto st = renderSamples(eng, 4410);
        check(st.allFinite && st.peak <= 1.0f,
              "36-voice VCA=255 with soft-clip must stay <= 1.0 (peak=" + std::to_string(st.peak) + ")");
    }

    // 3. Noise RMS must stay within 1.5 dB across 1x/2x/4x OS at 44.1 kHz
    {
        auto noiseRms = [](int os) {
            Dm12Engine eng;
            eng.prepare(44100.0, 256);
            eng.setOversamplingFactor(os);
            eng.setBuiltInSoftClip(false);
            auto p = Dm12Program::initProgram();
            p.set(P_OSC1_SAW_EN, 0);
            p.set(P_OSC1_PULSE_EN, 0);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_NOISE_LEVEL, 255);
            p.set(P_VCF_FREQ, 255);
            p.set(P_VCF_RES, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            eng.loadProgram(p);
            eng.noteOn(60, 1.0f);
            (void)renderSamples(eng, 4410);
            return renderSamples(eng, 22050).rmsL;
        };
        const double r1 = noiseRms(1), r2 = noiseRms(2), r4 = noiseRms(4);
        const double d2 = std::abs(20.0 * std::log10(r2 / std::max(r1, 1e-12)));
        const double d4 = std::abs(20.0 * std::log10(r4 / std::max(r1, 1e-12)));
        check(d2 < 1.5 && d4 < 1.5,
              "Noise OS drift too high: 1x=" + std::to_string(r1) + " 2x=" + std::to_string(r2) + " 4x=" + std::to_string(r4));
    }

    // 4. Held-key stack must handle >32 simultaneous keys (up to 128) cleanly
    {
        Dm12Engine eng;
        eng.prepare(44100.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_MONO);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_R, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        for (int k = 20; k < 68; ++k) eng.noteOn(k, 0.8f);
        for (int k = 67; k >= 21; --k) eng.noteOff(k);
        (void)renderSamples(eng, 512);
        check(eng.activeVoiceCount() == 1, "MONO 48-key release of top 47 must keep bottom key active");
        eng.noteOff(20);
        (void)renderSamples(eng, 8192);
        check(eng.activeVoiceCount() == 0, "MONO 48-key release of all must leave 0 active voices");
    }

    // 5. Hard-sync split-pulse keeps crossed pre-sync interior edges BLEP-corrected (A4, pitch=243, tmod=200, 1x)
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        eng.setOversamplingFactor(1);
        eng.setVintageDrift(0.0f);
        auto p = Dm12Program::initProgram();
        p.set(P_VCF_FREQ, 255);
        p.set(P_VCF_RES, 0);
        p.set(P_OSC1_SAW_EN, 0);
        p.set(P_OSC1_PULSE_EN, 0);
        p.set(P_OSC2_LEVEL, 255);
        p.set(P_OSC_SYNC_EN, 1);
        p.set(P_OSC2_TMOD_SRC, 0);
        p.set(P_OSC2_TMOD_DEPTH, 200);
        p.set(P_OSC2_PITCH, 243);
        p.set(P_POLY_MODE, POLY_36);
        eng.loadProgram(p);
        eng.noteOn(69, 1.0f);
        constexpr int kWarm = 4096, kN = 32768;
        std::vector<float> bufL(kWarm + kN), bufR(kWarm + kN);
        for (int off = 0; off < kWarm + kN; off += 256)
            eng.render(bufL.data() + off, bufR.data() + off, 256);
        constexpr double kPi = 3.14159265358979323846;
        // 8192-point radix-2 FFT (Hann window) to measure total alias-to-signal ratio
        std::vector<double> re(kN), im(kN, 0.0);
        for (int i = 0; i < kN; ++i)
            re[i] = double(bufL[kWarm + i]) * 0.5 * (1.0 - std::cos(2.0 * kPi * i / (kN - 1)));
        for (int i = 1, j = 0; i < kN; ++i) {
            int bit = kN >> 1;
            for (; j & bit; bit >>= 1) j ^= bit;
            j ^= bit;
            if (i < j) std::swap(re[i], re[j]);
        }
        for (int len = 2; len <= kN; len <<= 1) {
            const double ang = -2.0 * kPi / len;
            const double wRe = std::cos(ang), wIm = std::sin(ang);
            for (int i = 0; i < kN; i += len) {
                double uRe = 1.0, uIm = 0.0;
                for (int j = 0; j < len / 2; ++j) {
                    const double vRe = re[i + j + len / 2] * uRe - im[i + j + len / 2] * uIm;
                    const double vIm = re[i + j + len / 2] * uIm + im[i + j + len / 2] * uRe;
                    re[i + j + len / 2] = re[i + j] - vRe;
                    im[i + j + len / 2] = im[i + j] - vIm;
                    re[i + j] += vRe;
                    im[i + j] += vIm;
                    const double nRe = uRe * wRe - uIm * wIm;
                    uIm = uRe * wIm + uIm * wRe;
                    uRe = nRe;
                }
            }
        }
        double sigP = 0.0, alP = 0.0;
        for (int k = 1; k < kN / 2; ++k) {
            const double f = k * 48000.0 / kN;
            if (f < 100.0 || f > 20000.0) continue;
            const double pwr = re[k] * re[k] + im[k] * im[k];
            const double nearest = std::round(f / 440.0) * 440.0;
            if (nearest >= 440.0 && std::abs(f - nearest) < 25.0) sigP += pwr;
            else alP += pwr;
        }
        const double asrDb = 10.0 * std::log10(alP / std::max(sigP, 1e-18));
        check(asrDb < -50.0, "Hard-sync split-pulse alias-to-signal ratio too high: " + std::to_string(asrDb) + " dB");
    }
}

void testRenderRealSyxBank(const std::string &path)
{
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        std::cerr << "FAIL: Could not open bank for audio render test: " << path << "\n";
        ++gFailures;
        return;
    }
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)),
                               std::istreambuf_iterator<char>());
    const auto bank = parseSyxBank(bytes.data(), bytes.size());
    check(!bank.empty(), "Bank has 0 presets: " + path);

    Dm12Engine eng;
    eng.prepare(48000.0, 256);

    int audibleCount = 0;
    int nonFiniteCount = 0;
    for (size_t i = 0; i < bank.size(); ++i) {
        eng.reset();
        eng.loadProgram(bank[i]);
        eng.noteOn(60, 0.9f);
        eng.noteOn(64, 0.85f);
        eng.noteOn(67, 0.85f);
        const auto st = renderSamples(eng, 12000);
        if (!st.allFinite) {
            ++nonFiniteCount;
        }
        if (st.rmsL > 1e-4 || st.rmsR > 1e-4) {
            ++audibleCount;
        }
        eng.allNotesOff();
    }
    check(nonFiniteCount == 0, path + ": every preset must produce 100% finite audio (bad=" + std::to_string(nonFiniteCount) + ")");
    // Some Behringer SFX/pedal-gated presets require ModWheel/Aftertouch to open VCA/VCF; at least 90% must sound immediately on note-on.
    check(audibleCount >= static_cast<int>(bank.size() * 9 / 10),
          path + ": expected >=90% presets audible on triad, got " + std::to_string(audibleCount) + "/" + std::to_string(bank.size()));
    std::cout << "  OK Audio Render: " << path << " (" << audibleCount << "/" << bank.size()
              << " audible on triad, 0 NaN/Inf)\n";
}

} // namespace

int main(int argc, char **argv)
{
    std::cout << "[dm12_engine_tests] Running 36-voice DSP engine verification...\n";
    test36VoicePolyphonyAndUnison();
    testOscillatorsSyncAndToneMod();
    testFiltersSelfOscHpfAndBassBoost();
    testVariableCurveEnvelopesAndLfos();
    testModMatrixMetaModSeqAndArp();
    testPhase1BugFixesAndPhase2Features();
    testDspRegressions();

    for (int i = 1; i < argc; ++i) {
        testRenderRealSyxBank(argv[i]);
    }

    if (gFailures == 0) {
        std::cout << "ALL dm12_engine_tests PASSED.\n";
        return 0;
    }
    std::cerr << "dm12_engine_tests FAILED with " << gFailures << " failure(s).\n";
    return 1;
}
