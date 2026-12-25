/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Engine.h"
#include "UnisonAudio.h"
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

void testAnalogUnison()
{
    {
        Dm12Engine defEng;
        check(defEng.analogUnisonModel() == 1, "Dm12Engine must default to Analog Unison model 1");
    }

    auto renderMonoSum = [](Dm12Engine &eng, int totalSamples, std::vector<float> &monoOut) {
        constexpr int kBlock = 128;
        std::vector<float> l(kBlock), r(kBlock);
        monoOut.clear();
        monoOut.reserve(static_cast<size_t>(totalSamples));
        int done = 0;
        bool finite = true;
        float peak = 0.0f;
        while (done < totalSamples) {
            const int n = std::min(kBlock, totalSamples - done);
            eng.render(l.data(), r.data(), n);
            for (int i = 0; i < n; ++i) {
                const float li = l[static_cast<size_t>(i)];
                const float ri = r[static_cast<size_t>(i)];
                if (!std::isfinite(li) || !std::isfinite(ri)) finite = false;
                peak = std::max(peak, std::max(std::abs(li), std::abs(ri)));
                monoOut.push_back(0.5f * (li + ri));
            }
            done += n;
        }
        check(finite && peak < 1.5f, "Analog unison stereo render must stay finite and within headroom");
    };

    auto render = [&](int mode, int model, int reset, int detune, uint8_t panSpread = 128) {
        Dm12Engine eng;
        eng.prepare(48000.0, 128);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, mode);
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, 0);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_VCA_PAN_SPREAD, panSpread);
        p.set(P_OSC_KEY_RESET, reset);
        p.set(P_UNISON_DETUNE, detune);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.setVintageDrift(detune ? 0.15f : 0.0f);
        eng.setAnalogUnison(model, 1.0f, 1.0f);
        eng.noteOn(60, 0.9f);
        std::vector<float> mono;
        renderMonoSum(eng, detune ? 96000 : 4800, mono);
        if (model && !reset) {
            double s2 = 0.0;
            for (float x : mono) s2 += static_cast<double>(x) * x;
            check(std::sqrt(s2 / mono.size()) > 0.005, "Analog unison should not cancel at zero detune");
        }
        return mono;
    };
    for (int mode : {POLY_UNI2, POLY_UNI3, POLY_UNI4, POLY_UNI6, POLY_UNI12, POLY_MONO2, POLY_MONO4}) {
        render(mode, 1, 0, 0);
        check(render(mode, 1, 1, 0) == render(mode, 0, 1, 0), "Honor explicit DCO key reset");
    }
    for (int mode : {POLY_UNI2, POLY_UNI3, POLY_UNI4, POLY_UNI6, POLY_UNI12, POLY_MONO2, POLY_MONO3}) {
        const double dipCenter = unison_test::dipDb(render(mode, 1, 0, 51, 128));
        const double dipClassic = unison_test::dipDb(render(mode, 0, 0, 51, 128));
        const double dipWideMono = unison_test::dipDb(render(mode, 1, 0, 51, 255));
        check(dipCenter > -7.0 && dipCenter > dipClassic,
              "Analog DCO fundamental dip mode " + std::to_string(mode) + ": " + std::to_string(dipCenter)
              + " vs classic " + std::to_string(dipClassic));
        check(dipWideMono > -7.0,
              "Wide stereo Analog Unison mono-sum dip mode " + std::to_string(mode) + ": " + std::to_string(dipWideMono));
    }

    // Dual-DCO UNI-2 with zero detune & zero patch drift (classic AA1 Juno/Brass case) must never phase-cancel OSC 2 or f0
    {
        auto runDualUni2 = [&](int model) {
            Dm12Engine eng;
            eng.prepare(48000.0, 128);
            auto p = Dm12Program::initProgram();
            p.set(P_POLY_MODE, POLY_UNI2);
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC2_LEVEL, 240);
            p.set(P_OSC2_PITCH, 128);
            p.set(P_UNISON_DETUNE, 0);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_VCA_PAN_SPREAD, 128);
            p.set(P_VCF_FREQ, 220);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            eng.loadProgram(p);
            eng.setVintageDrift(0.0f);
            eng.setAnalogUnison(model, 1.0f, 1.0f);
            eng.noteOn(48, 0.9f);
            std::vector<float> mono;
            renderMonoSum(eng, 96000, mono);
            return mono;
        };
        const auto anlg = runDualUni2(1);
        const auto clas = runDualUni2(0);
        auto fundRms = [](const std::vector<float> &sig, double hz) {
            double re = 0.0, im = 0.0;
            const double w = 6.283185307179586 * hz / 48000.0;
            for (size_t i = 0; i < 4800; ++i) {
                re += sig[i] * std::cos(w * static_cast<double>(i));
                im += sig[i] * std::sin(w * static_cast<double>(i));
            }
            return std::hypot(re, im) / 2400.0;
        };
        check(fundRms(anlg, 130.81278) > fundRms(clas, 130.81278) * 4.0 && unison_test::dipDb(anlg, 130.81278) > -7.0,
              "Dual-DCO UNI-2 at zero detune must retain full fundamental without 180-deg phase cancellation");
    }

    // Dual-resonator Body must stabilize both main (C4) and sub-octave OSC 2 (-12 st, C3) simultaneously
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 128);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_UNI4);
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC2_LEVEL, 230);
        p.set(P_OSC2_PITCH, 0); // -12 st sub-octave
        p.set(P_UNISON_DETUNE, 64);
        p.set(P_VCA_PAN_SPREAD, 220);
        p.set(P_VCF_FREQ, 230);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        std::vector<float> mono;
        renderMonoSum(eng, 96000, mono);
        check(unison_test::dipDb(mono, 261.625565) > -7.0 && unison_test::dipDb(mono, 130.81278) > -7.0,
              "Dual-resonator Body must stabilize both main C4 and sub-octave C3 fundamentals");
    }

    // Custom unisonVoicesOverride (8 & 24 voices) and click-free live Mono Unison stack resize
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 128);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_UNI6);
        p.set(P_UNISON_DETUNE, 70);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.setUnisonVoicesOverride(8);
        eng.noteOn(60, 0.9f);
        eng.noteOn(64, 0.9f);
        (void)renderSamples(eng, 1024);
        check(eng.activeVoiceCount() == 16, "Poly Unison override=8 x 2 notes must trigger 16 voices");

        eng.reset();
        p.set(P_POLY_MODE, POLY_MONO4);
        p.set(P_ENV1_R, 40);
        eng.loadProgram(p);
        eng.setUnisonVoicesOverride(4);
        eng.noteOn(48, 0.9f);
        std::vector<float> segA, segB;
        (void)renderSamples(eng, 2048, &segA);
        eng.setUnisonVoicesOverride(24);
        const auto st24 = renderSamples(eng, 2048, &segB);
        const float boundaryJump = std::abs(segB.front() - segA.back());
        check(st24.allFinite && eng.activeVoiceCount() == 24 && boundaryJump < 0.25f,
              "Live Mono Unison resize 4 -> 24 voices must stay finite and click-free (jump=" + std::to_string(boundaryJump) + ")");
    }

    // 16 consecutive staccato dual-DCO attacks in POLY_UNI2 and POLY_MONO2 must have consistent attack punch (no 180-deg nulls)
    for (int mode : {POLY_UNI2, POLY_MONO2}) {
        Dm12Engine eng;
        eng.prepare(48000.0, 128);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, mode);
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC2_LEVEL, 235);
        p.set(P_OSC2_PITCH, 128);
        p.set(P_UNISON_DETUNE, 55);
        p.set(P_VCA_PAN_SPREAD, 128);
        p.set(P_VCF_FREQ, 230);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.set(P_ENV1_R, 25);
        eng.loadProgram(p);

        std::vector<double> hitRms;
        for (int hit = 0; hit < 16; ++hit) {
            eng.noteOn(48 + (hit % 3) * 2, 0.9f);
            std::vector<float> atk;
            renderMonoSum(eng, 2400, atk); // 50 ms attack window
            double s2 = 0.0;
            for (float x : atk) s2 += static_cast<double>(x) * x;
            hitRms.push_back(std::sqrt(s2 / atk.size()));
            eng.noteOff(48 + (hit % 3) * 2);
            std::vector<float> gap;
            renderMonoSum(eng, 1100 + (hit * 437) % 1900, gap);
        }
        std::sort(hitRms.begin(), hitRms.end());
        const double minAttackDb = 20.0 * std::log10(hitRms.front() / std::max(1e-9, hitRms[hitRms.size() / 2]));
        check(minAttackDb > -4.0,
              "Staccato unison attack drop too deep for mode " + std::to_string(mode) + ": " + std::to_string(minAttackDb) + " dB");
    }

    // 2-voice stereo pan power law (mean(pan^2) == 0.500), Poly LFO PWM card decorrelation,
    // and Fingered portamento staccato attack screening
    {
        const float p0 = openam_unison::pan(0, 2);
        const float p1 = openam_unison::pan(1, 2);
        check(std::abs(0.5f * (p0 * p0 + p1 * p1) - 0.5f) < 1e-5f,
              "2-voice Analog Unison pan must maintain 0.500 mean squared stereo power");

        Dm12Engine pwmEng;
        pwmEng.prepare(48000.0, 128);
        auto pwmProg = Dm12Program::initProgram();
        pwmProg.set(P_POLY_MODE, POLY_UNI2);
        pwmProg.set(P_OSC1_SAW_EN, 0);
        pwmProg.set(P_OSC1_PULSE_EN, 1);
        pwmProg.set(P_OSC1_PWM_SRC, 1); // LFO 1
        pwmProg.set(P_OSC1_PWM_DEPTH, 220);
        pwmProg.set(P_OSC2_LEVEL, 0);
        pwmProg.set(P_LFO1_RATE, 145);
        pwmProg.set(P_LFO1_KEY_SYNC, 0);
        pwmProg.set(P_LFO1_MONO_MODE, 0); // Poly free-running per card
        pwmProg.set(P_UNISON_DETUNE, 0);
        pwmProg.set(P_VOICE_DRIFT, 0);
        pwmProg.set(P_VCA_PAN_SPREAD, 255);
        pwmProg.set(P_VCF_FREQ, 235);
        pwmProg.set(P_ENV1_A, 0);
        pwmProg.set(P_ENV1_S, 255);
        pwmEng.loadProgram(pwmProg);
        pwmEng.noteOn(60, 0.9f);
        const auto stPwm = renderSamples(pwmEng, 24000);
        std::vector<float> monoPwm;
        renderMonoSum(pwmEng, 72000, monoPwm);
        check(stPwm.allFinite && stPwm.diffRms > 0.015,
              "Poly LFO PWM across unison cards must run at decorrelated phases (diffRms=" + std::to_string(stPwm.diffRms) + ")");
        check(unison_test::dipDb(monoPwm, 261.625565) > -7.0,
              "Poly LFO PWM unison mono fold must retain steady fundamental without phase dropouts");

        Dm12Engine fngEng;
        fngEng.prepare(48000.0, 128);
        auto fngProg = Dm12Program::initProgram();
        fngProg.set(P_POLY_MODE, POLY_UNI4);
        fngProg.set(P_OSC1_SAW_EN, 1);
        fngProg.set(P_OSC2_LEVEL, 235);
        fngProg.set(P_OSC2_PITCH, 128);
        fngProg.set(P_PORTA_MODE, 5); // Fingered Exp
        fngProg.set(P_PORTA_TIME, 55);
        fngProg.set(P_UNISON_DETUNE, 55);
        fngProg.set(P_VCF_FREQ, 230);
        fngProg.set(P_ENV1_A, 0);
        fngProg.set(P_ENV1_S, 255);
        fngProg.set(P_ENV1_R, 25);
        fngEng.loadProgram(fngProg);
        std::vector<double> fngHits;
        for (int hit = 0; hit < 16; ++hit) {
            fngEng.noteOn(48 + (hit % 3) * 2, 0.9f);
            std::vector<float> atk;
            renderMonoSum(fngEng, 2400, atk);
            double s2 = 0.0;
            for (float x : atk) s2 += static_cast<double>(x) * x;
            fngHits.push_back(std::sqrt(s2 / atk.size()));
            fngEng.noteOff(48 + (hit % 3) * 2);
            std::vector<float> gap;
            renderMonoSum(fngEng, 1200 + (hit * 389) % 1700, gap);
        }
        std::sort(fngHits.begin(), fngHits.end());
        const double fngMinDb = 20.0 * std::log10(fngHits.front() / std::max(1e-9, fngHits[fngHits.size() / 2]));
        check(fngMinDb > -4.0,
              "Fingered portamento staccato unison must screen attack phases (minAttackDb=" + std::to_string(fngMinDb) + ")");
    }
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
        p.set(P_VCF_LFO_SEL, 0);
        p.set(P_VCF_LFO_DEPTH, 160);
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        const auto st = renderSamples(eng, 4800);
        check(st.allFinite && st.rmsL > 0.01, "LFO shape " + std::to_string(shape) + " must render cleanly");
    }

    // DM12-c2: decay 255 at curve 0 falls at 0.95 (1 + u) / 7.2 s, so it reaches its end test (u = 5e-4) in 52.4 s.
    // Release 72 then takes 0.4 s.
    auto startSlowDecay = [&](int trigMode, int trigSrc) {
        eng.reset();
        eng.setVintageDrift(0.0f);
        p = Dm12Program::initProgram();
        p.set(P_ENV_TRIG_MODE, static_cast<uint8_t>(trigMode));
        p.set(P_ENV1_TRIG, static_cast<uint8_t>(trigSrc));
        p.set(P_ENV1_D, 255);
        p.set(P_ENV1_D_CURVE, 0);
        p.set(P_ENV1_S, 192);
        p.set(P_ENV1_R, 72);
        p.set(P_ENV1_R_CURVE, 128);
        p.set(P_PARAM_DRIFT, 0);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
    };
    startSlowDecay(3, 0);
    eng.noteOff(60);
    int sec = 0;
    do {
        (void)renderSamples(eng, 48000);
    } while (++sec < 60 && eng.activeVoiceCount() > 0);
    check(eng.activeVoiceCount() == 0 && sec <= 53, "One-Shot decay 255 at curve 0 must end within 53 s ("
          + std::to_string(eng.activeVoiceCount()) + " voices after " + std::to_string(sec) + " s)");

    startSlowDecay(1, 3);
    (void)renderSamples(eng, 4800);
    int restarts = 0;
    for (int i = 0; i < 1100; ++i) {
        const float before = eng.telemetry().env1Level;
        (void)renderSamples(eng, 4800);
        restarts += eng.telemetry().env1Level > before + 0.1f ? 1 : 0;
    }
    check(restarts >= 2, "A Loop envelope at decay 255 and curve 0 must restart every 53 s ("
          + std::to_string(restarts) + " restarts in 110 s)");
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
        p.set(P_VCF_LFO_SEL, 0);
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
        check(eng.oversamplerLatencySamples() == 3, "2x OS latency must be 3");
        eng.noteOn(60, 0.85f);
        const auto st2x = renderSamples(eng, 4096);
        check(st2x.allFinite && st2x.rmsL > 0.02, "2x oversampling must render finite audible audio");

        eng.setOversamplingFactor(4);
        check(eng.oversamplerLatencySamples() == 5, "4x OS latency must be 5");
        const auto st4x = renderSamples(eng, 4096);
        check(st4x.allFinite && st4x.rmsL > 0.02, "4x oversampling must render finite audible audio");
        eng.setOversamplingFactor(1);

        // The reported oversampling latency must be the measured delay against 1x, to the nearest sample.
        {
            auto renderOs = [](int os, int &reported) {
                Dm12Engine osEng;
                osEng.prepare(48000.0, 256);
                osEng.setOversamplingFactor(os);
                osEng.setVintageDrift(0.0f);
                auto osProg = Dm12Program::initProgram();
                osProg.set(P_POLY_MODE, POLY_MONO);
                osProg.set(P_OSC1_SAW_EN, 1);
                osProg.set(P_OSC2_LEVEL, 0);
                osProg.set(P_OSC_KEY_RESET, 1);
                osProg.set(P_VCF_FREQ, 120);
                osProg.set(P_VCF_ENV_DEPTH, 0);
                osProg.set(P_VOICE_DRIFT, 0);
                osProg.set(P_ENV1_A, 0);
                osProg.set(P_ENV1_S, 255);
                osEng.loadProgram(osProg);
                osEng.noteOn(36, 1.0f);
                std::vector<float> out;
                (void)renderSamples(osEng, 9600, &out);
                reported = osEng.oversamplerLatencySamples();
                return out;
            };
            int reported = 0;
            const auto ref = renderOs(1, reported);
            for (int os : {2, 4}) {
                const auto out = renderOs(os, reported);
                std::array<double, 13> corr{};
                for (size_t lag = 0; lag < corr.size(); ++lag) {
                    for (size_t i = 2400; i < 9000; ++i) corr[lag] += static_cast<double>(ref[i]) * out[i + lag];
                }
                const auto best = static_cast<size_t>(std::clamp<long>(std::max_element(corr.begin(), corr.end()) - corr.begin(), 1, 11));
                const double den = corr[best - 1] - 2.0 * corr[best] + corr[best + 1];
                const double measured = static_cast<double>(best) + 0.5 * (corr[best - 1] - corr[best + 1]) / den;
                check(std::abs(reported - measured) <= 0.5,
                      std::to_string(os) + "x OS reports " + std::to_string(reported) + " samples of latency but delays by " + std::to_string(measured));
            }
        }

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
        auto noiseRms = [](int os, std::vector<float> *capture = nullptr) {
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
            return renderSamples(eng, 88200, capture).rmsL;
        };
        const double r1 = noiseRms(1), r2 = noiseRms(2), r4 = noiseRms(4);
        const double d2 = std::abs(20.0 * std::log10(r2 / std::max(r1, 1e-12)));
        const double d4 = std::abs(20.0 * std::log10(r4 / std::max(r1, 1e-12)));
        check(d2 < 1.5 && d4 < 1.5,
              "Noise OS drift too high: 1x=" + std::to_string(r1) + " 2x=" + std::to_string(r2) + " 4x=" + std::to_string(r4));

        // Manual 8.3: the noise is pink, so one-octave bands from 125 Hz to 8 kHz hold equal energy.
        {
            std::vector<float> out;
            (void)noiseRms(1, &out);
            auto bandDb = [&out](double fc) {
                const double w0 = 2.0 * 3.14159265358979323846 * fc / 44100.0;
                const double alpha = std::sin(w0) * std::sinh(0.5 * std::log(2.0) * w0 / std::sin(w0));
                const double b0 = alpha / (1.0 + alpha), a1 = -2.0 * std::cos(w0) / (1.0 + alpha), a2 = (1.0 - alpha) / (1.0 + alpha);
                double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0, energy = 0.0;
                for (const float x : out) {
                    const double y = b0 * (x - x2) - a1 * y1 - a2 * y2;
                    x2 = x1;
                    x1 = x;
                    y2 = y1;
                    y1 = y;
                    energy += y * y;
                }
                return 10.0 * std::log10(energy);
            };
            const double ref = bandDb(1000.0);
            std::string bands;
            double worst = 0.0;
            for (const double fc : {125.0, 250.0, 500.0, 2000.0, 4000.0, 8000.0}) {
                const double rel = bandDb(fc) - ref;
                worst = std::max(worst, std::abs(rel));
                bands += " " + std::to_string(rel);
            }
            check(worst < 1.5, "Noise must be pink (octave bands re 1 kHz:" + bands + " dB)");
        }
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
        p.set(P_VOICE_DRIFT, 0);
        p.set(P_PARAM_DRIFT, 0);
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
            // With drift=0, 48k - 109*440 folds harmonics to m*440 + 40 Hz; +-45 Hz isolates non-harmonic edge errors
            if (nearest >= 440.0 && std::abs(f - nearest) < 45.0) sigP += pwr;
            else alP += pwr;
        }
        const double asrDb = 10.0 * std::log10(alP / std::max(sigP, 1e-18));
        check(asrDb < -50.0, "Hard-sync split-pulse alias-to-signal ratio too high: " + std::to_string(asrDb) + " dB");
    }
}

double goertzelMag(const std::vector<float> &sig, double freqHz, double sr)
{
    const double w = 2.0 * 3.14159265358979323846 * freqHz / sr;
    const double c = 2.0 * std::cos(w);
    double s0 = 0.0, s1 = 0.0, s2 = 0.0;
    for (float x : sig) {
        s0 = static_cast<double>(x) + c * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - c * s1 * s2));
}

// Mean frequency from the rising zero crossings, with linear interpolation between samples.
double zeroCrossHz(const std::vector<float> &sig, double sr)
{
    double first = 0.0, last = 0.0;
    int count = 0;
    for (size_t i = 1; i < sig.size(); ++i) {
        if (sig[i - 1] < 0.0f && sig[i] >= 0.0f) {
            last = static_cast<double>(i - 1) + sig[i - 1] / (sig[i - 1] - sig[i]);
            if (count++ == 0) first = last;
        }
    }
    return count > 1 ? (count - 1) * sr / (last - first) : 0.0;
}

void testParityAndAnalogRefinements()
{
    // 1. Arp held-note count > 32 must not overflow rebuildArpSequence() or truncate in rebuildArpHeldFromPhysicalKeys()
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_ARP_ON, 1);
        p.set(P_ARP_MODE, 0);
        p.set(P_ARP_OCTAVES, 0);
        p.set(P_ARP_RATE, 255);
        p.set(P_ARP_CLOCK, 12);
        eng.loadProgram(p);
        for (int k = 20; k < 68; ++k) eng.noteOn(k, 0.8f);
        const auto st48 = renderSamples(eng, 2048);
        for (int k = 67; k >= 58; --k) eng.noteOff(k);
        const auto st38 = renderSamples(eng, 2048);
        check(st48.allFinite && st38.allFinite && eng.telemetry().arpRunning,
              "Arp with 48 held notes (and 38 after release) must stay finite and running");
    }

    // 2. pitchBendHeldOnly_ latches last pitch bend on release (pitch + MSRC_PITCH_BEND) until retriggered
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        eng.setVintageDrift(0.0f);
        eng.setPitchBendHeldOnly(true);
        auto p = Dm12Program::initProgram();
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_VCF_FREQ, 160);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_VOICE_DRIFT, 0);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.set(P_ENV1_R, 210);
        p.setPitchBendUp(12);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        eng.setPitchWheel(1.0f);
        (void)renderSamples(eng, 8192);
        eng.noteOff(60);
        eng.setPitchWheel(0.0f);
        (void)renderSamples(eng, 4096);
        std::vector<float> relBuf;
        (void)renderSamples(eng, 8192, &relBuf);
        const double magC5 = goertzelMag(relBuf, 523.251, 48000.0);
        const double magC4 = goertzelMag(relBuf, 261.626, 48000.0);
        check(magC5 > magC4 * 5.0,
              "Held pitch-bend mode must latch bent C5 across release (C5=" + std::to_string(magC5) + " C4=" + std::to_string(magC4) + ")");
        eng.noteOn(60, 1.0f);
        std::vector<float> retrigBuf;
        (void)renderSamples(eng, 8192, &retrigBuf);
        const double rC4 = goertzelMag(retrigBuf, 261.626, 48000.0);
        const double rC5 = goertzelMag(retrigBuf, 523.251, 48000.0);
        check(rC4 > rC5 * 1.5,
              "Retriggered note in Held pitch-bend mode must use current unbent wheel (C4="
              + std::to_string(rC4) + " C5=" + std::to_string(rC5) + ")");

        // MSRC_PITCH_BEND must also stay latched on release in Held mode vs dropping in All mode
        auto measureModRelHf = [](bool heldOnly) {
            Dm12Engine e;
            e.prepare(48000.0, 256);
            e.setPitchBendHeldOnly(heldOnly);
            auto mp = Dm12Program::initProgram();
            mp.set(P_OSC1_SAW_EN, 1);
            mp.set(P_OSC2_LEVEL, 0);
            mp.set(P_VCF_FREQ, 40);
            mp.set(P_VCF_ENV_DEPTH, 0);
            mp.set(P_ENV1_A, 0);
            mp.set(P_ENV1_S, 255);
            mp.set(P_ENV1_R, 220);
            mp.setModSlot(0, MSRC_PITCH_BEND, MDST_VCF_FREQ, 127);
            e.loadProgram(mp);
            e.noteOn(48, 1.0f);
            e.setPitchWheel(1.0f);
            (void)renderSamples(e, 8192);
            e.noteOff(48);
            e.setPitchWheel(0.0f);
            (void)renderSamples(e, 4096);
            std::vector<float> buf;
            (void)renderSamples(e, 4096, &buf);
            return highFreqEnergy(buf);
        };
        check(measureModRelHf(true) > measureModRelHf(false) * 2.0,
              "MSRC_PITCH_BEND must retain latched bend on release in Held mode");
    }

    // 3. driftPitch has no step jump across drift phase wraps (1.5 s at max drift rate)
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, 0);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_VCF_FREQ, 110);
        p.set(P_VCF_RES, 0);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_VOICE_DRIFT, 255);
        p.set(P_PARAM_DRIFT, 255);
        p.set(P_DRIFT_RATE, 255);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(69, 1.0f);
        (void)renderSamples(eng, 2048);
        std::vector<float> buf;
        const auto st = renderSamples(eng, 72000, &buf);
        double maxFreqJump = 0.0;
        double prevHz = -1.0;
        constexpr int kWin = 1024;
        for (int off = 0; off + kWin <= static_cast<int>(buf.size()); off += kWin) {
            int crossings = 0;
            int firstIdx = -1, lastIdx = -1;
            for (int i = off + 1; i < off + kWin; ++i) {
                if (buf[static_cast<size_t>(i - 1)] <= 0.0f && buf[static_cast<size_t>(i)] > 0.0f) {
                    if (firstIdx < 0) firstIdx = i;
                    lastIdx = i;
                    ++crossings;
                }
            }
            if (crossings >= 2) {
                const double hz = 48000.0 * static_cast<double>(crossings - 1) / static_cast<double>(lastIdx - firstIdx);
                if (prevHz > 0.0) maxFreqJump = std::max(maxFreqJump, std::abs(hz - prevHz));
                prevHz = hz;
            }
        }
        check(st.allFinite && maxFreqJump < 2.5,
              "Voice drift must stay continuous across phase wraps (maxJumpHz=" + std::to_string(maxFreqJump) + ")");
    }

    // 4. 32 distinct preset arp patterns (vel/gate/rest/tie, variable length) & unaliased User 1..32 slots
    {
        bool hasNon16 = false, hasTie = false, hasRest = false, allValid = true, allUnique = true;
        for (int i = 0; i < NUM_ARP_PATTERNS; ++i) {
            const auto &pat = Dm12Engine::presetArpPattern(i);
            if (pat.length < 1 || pat.length > MAX_ARP_PATTERN_STEPS) allValid = false;
            if (pat.length != 16) hasNon16 = true;
            bool hasTrig = false;
            for (int s = 0; s < pat.length; ++s) {
                const auto st = pat.steps[static_cast<size_t>(s)];
                const bool isTie = (st.gate == ARP_GATE_TIE);
                const bool isRest = (!isTie && (st.gate == ARP_GATE_REST || st.velocity == 0));
                hasTie = hasTie || isTie;
                hasRest = hasRest || isRest;
                hasTrig = hasTrig || (!isTie && !isRest);
            }
            if (!hasTrig) allValid = false;
            for (int j = i + 1; j < NUM_ARP_PATTERNS; ++j) {
                const auto &other = Dm12Engine::presetArpPattern(j);
                if (pat.length != other.length) continue;
                bool same = true;
                for (int s = 0; s < pat.length; ++s) {
                    if (pat.steps[static_cast<size_t>(s)].velocity != other.steps[static_cast<size_t>(s)].velocity
                        || pat.steps[static_cast<size_t>(s)].gate != other.steps[static_cast<size_t>(s)].gate) {
                        same = false;
                        break;
                    }
                }
                if (same) allUnique = false;
            }
        }
        check(allValid && allUnique && hasNon16 && hasTie && hasRest,
              "All 32 preset arp patterns must be valid, distinct, and cover variable length, rests, and ties");

        auto countArpNoteOns = [](int patIdx, const ArpPattern *customUser0) {
            Dm12Engine eng;
            eng.prepare(48000.0, 256);
            if (customUser0 != nullptr) eng.setUserArpPattern(0, *customUser0);
            int count = 0;
            eng.setMidiOutCallback([](void *ctx, const MidiOutNoteEvent &ev) noexcept {
                if (ev.isNoteOn) ++(*static_cast<int *>(ctx));
            }, &count);
            auto p = Dm12Program::initProgram();
            p.set(P_ARP_ON, 1);
            p.set(P_ARP_RATE, 220); // 240 BPM -> 1/16 = 0.0625 s = 3000 samples
            p.set(P_ARP_CLOCK, 9);
            p.set(P_ARP_PATTERN, static_cast<uint8_t>(patIdx));
            eng.loadProgram(p);
            eng.noteOn(60, 0.8f);
            eng.noteOn(64, 0.8f);
            (void)renderSamples(eng, 24000); // ~8 steps
            return count;
        };
        const int preset2 = countArpNoteOns(2, nullptr);
        const int user2Default = countArpNoteOns(34, nullptr);
        check(user2Default > preset2,
              "User 2 (34) must not alias onto Preset 2 (2) (preset2=" + std::to_string(preset2) + " user2=" + std::to_string(user2Default) + ")");

        ArpPattern tiePat{};
        tiePat.length = 3;
        tiePat.steps[0] = {120, 100};
        tiePat.steps[1] = {100, ARP_GATE_TIE};
        tiePat.steps[2] = {0, ARP_GATE_REST};
        const int user1Tie = countArpNoteOns(33, &tiePat);
        const int preset1WithUser1 = countArpNoteOns(1, &tiePat);
        check(user1Tie >= 2 && user1Tie <= 4 && preset1WithUser1 >= 7,
              "User 1 tie+rest 3-step pattern must fire once per 3 steps without affecting Preset 1 (u1="
              + std::to_string(user1Tie) + " p1=" + std::to_string(preset1WithUser1) + ")");
    }

    // 5. MSRC_VOICE_NUM scales by active polyphony cap; POLY_UNI12 is mono when capped to 12
    {
        auto measureVoice3Hf = [](int polyCap) {
            Dm12Engine eng;
            eng.prepare(48000.0, 256);
            eng.setPolyphonyLimit(polyCap);
            auto p = Dm12Program::initProgram();
            p.set(P_POLY_MODE, POLY_36);
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_VCF_FREQ, 40);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_ENV1_R, 0);
            p.setModSlot(0, MSRC_VOICE_NUM, MDST_VCF_FREQ, 127);
            eng.loadProgram(p);
            eng.noteOn(48, 1.0f);
            eng.noteOn(50, 1.0f);
            eng.noteOn(52, 1.0f);
            eng.noteOn(53, 1.0f); // slot 3
            (void)renderSamples(eng, 512);
            eng.noteOff(48);
            eng.noteOff(50);
            eng.noteOff(52);
            (void)renderSamples(eng, 4096);
            std::vector<float> buf;
            (void)renderSamples(eng, 2048, &buf);
            return highFreqEnergy(buf);
        };
        check(measureVoice3Hf(4) > measureVoice3Hf(0) * 3.0,
              "MSRC_VOICE_NUM must normalize to active polyphony cap");

        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        eng.setPolyphonyLimit(12);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_UNI12);
        p.set(P_UNISON_DETUNE, 0);
        p.set(P_VOICE_DRIFT, 0);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.set(P_ENV1_R, 0);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        eng.noteOn(64, 1.0f);
        (void)renderSamples(eng, 1024);
        check(eng.activeVoiceCount() == 12, "POLY_UNI12 capped at 12 must hold 12 mono voices");
        eng.noteOff(64);
        std::vector<float> recBuf;
        (void)renderSamples(eng, 4096, &recBuf);
        check(eng.activeVoiceCount() == 12 && goertzelMag(recBuf, 261.626, 48000.0) > goertzelMag(recBuf, 329.628, 48000.0) * 2.0,
              "POLY_UNI12 capped at 12 must recover held lower key C4 on note-off of E4");
    }

    // 6. Global transpose persists across loadProgram, stacks with P_TRANSPOSE, and clamps to [-48, 48]
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        eng.setGlobalTranspose(99);
        check(eng.globalTranspose() == 48, "Global transpose must clamp to +48");
        eng.setGlobalTranspose(-99);
        check(eng.globalTranspose() == -48, "Global transpose must clamp to -48");
        eng.setGlobalTranspose(12);
        auto p = Dm12Program::initProgram();
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_VCF_FREQ, 160);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_VOICE_DRIFT, 0);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.setTransposeSemitones(-5); // +12 - 5 = +7 st (C4 -> G4 = 392.0 Hz)
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        std::vector<float> buf;
        (void)renderSamples(eng, 8192, &buf);
        check(goertzelMag(buf, 391.995, 48000.0) > goertzelMag(buf, 261.626, 48000.0) * 5.0,
              "Global transpose (+12) + program transpose (-5) must shift C4 to G4");
    }

    // 7. Shared 2-pole OTA tap self-oscillates & switches mid-note without reset dropout; VCA/OTA compresses hot drive
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_OSC1_SAW_EN, 0);
        p.set(P_OSC1_PULSE_EN, 0);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_NOISE_LEVEL, 0);
        p.set(P_VCF_2POLE, 1);
        p.set(P_VCF_FREQ, 140);
        p.set(P_VCF_RES, 255);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        const auto st2p = renderSamples(eng, 16000);
        check(st2p.allFinite && st2p.rmsL > 0.01, "Shared 2-pole OTA tap must self-oscillate at max resonance");
        eng.setParam(P_VCF_2POLE, 0);
        const auto stSwitch = renderSamples(eng, 256);
        check(stSwitch.allFinite && stSwitch.rmsL > 0.02, "Mid-note 2-pole -> 4-pole switch must stay smooth without dropping out");

        auto driveRms = [](uint8_t osc2Lvl) {
            Dm12Engine e;
            e.prepare(48000.0, 256);
            e.setBuiltInSoftClip(false);
            auto dp = Dm12Program::initProgram();
            dp.set(P_OSC1_SAW_EN, 0);
            dp.set(P_OSC1_PULSE_EN, 0);
            dp.set(P_OSC2_LEVEL, osc2Lvl);
            dp.set(P_VCF_FREQ, 220);
            dp.set(P_VCF_RES, 0);
            dp.set(P_VCF_ENV_DEPTH, 0);
            dp.set(P_ENV1_A, 0);
            dp.set(P_ENV1_S, 255);
            e.loadProgram(dp);
            e.noteOn(48, 1.0f);
            (void)renderSamples(e, 2048);
            return renderSamples(e, 4096).rmsL;
        };
        const double ratio = driveRms(240) / std::max(driveRms(40), 1e-9);
        check(ratio > 3.0 && ratio < 5.6,
              "OTA VCF + VCA must soft-compress hot input sublinearly (6x drive ratio=" + std::to_string(ratio) + ")");
    }

    // 8. Calibrated LFO rate (0.041..65.4 Hz, modulated up to 1280 Hz), delay (6.59 s), and envelope (0.5 ms..32 s)
    {
        auto countLfoWraps = [](uint8_t rateRaw, bool modUp) {
            Dm12Engine e;
            e.prepare(48000.0, 64);
            auto p = Dm12Program::initProgram();
            p.set(P_LFO1_RATE, rateRaw);
            p.set(P_LFO1_DELAY, 0);
            p.set(P_LFO1_MONO_MODE, 1); // Mono -> telemetry().lfo1Phase tracks globalLfo1_
            if (modUp) {
                p.setModSlot(0, MSRC_MOD_WHEEL, MDST_LFO1_RATE, 127);
            }
            e.loadProgram(p);
            e.setModWheel(modUp ? 1.0f : 0.0f);
            e.noteOn(60, 1.0f);
            float prev = 0.0f;
            int wraps = 0;
            std::vector<float> l(8), r(8);
            for (int b = 0; b < 6000; ++b) { // 48000 samples = 1.0 s (6 kHz stride avoids aliasing 1280 Hz phase)
                e.render(l.data(), r.data(), 8);
                const float ph = e.telemetry().lfo1Phase;
                if (ph < prev - 0.5f) ++wraps;
                prev = ph;
            }
            return std::pair<int, float>{wraps, prev};
        };
        const auto lo = countLfoWraps(0, false);
        const auto hi = countLfoWraps(255, false);
        const auto mod = countLfoWraps(255, true);
        check(lo.first == 0 && lo.second > 0.03f && lo.second < 0.055f,
              "LFO rate=0 must advance at ~0.041 Hz (1s phase=" + std::to_string(lo.second) + ")");
        check(hi.first >= 64 && hi.first <= 67,
              "LFO rate=255 must run at ~65.4 Hz (wraps=" + std::to_string(hi.first) + ")");
        check(mod.first >= 1200 && mod.first <= 1290,
              "Modulated LFO rate above 255 must cap near 1280 Hz (wraps=" + std::to_string(mod.first) + ")");

        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_ENV1_A, 255);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        (void)renderSamples(eng, 48000 * 16); // 16 s of 32 s attack
        const float midA = eng.telemetry().env1Level;
        check(midA > 0.45f && midA < 0.55f,
              "Max attack (255) must reach ~0.5 at 16 s for 32 s max (got " + std::to_string(midA) + ")");

        // Min attack (0) reaches >= 0.9 within 1 ms (0.5 ms target)
        eng.reset();
        p.set(P_ENV1_A, 0);
        eng.loadProgram(p);
        eng.noteOn(60, 1.0f);
        (void)renderSamples(eng, 48);
        check(eng.telemetry().env1Level >= 0.9f,
              "Min attack (0) must reach >= 0.9 within 1 ms (got " + std::to_string(eng.telemetry().env1Level) + ")");

        // LFO delay max (~6.59 s)
        eng.reset();
        p = Dm12Program::initProgram();
        p.set(P_LFO1_SHAPE, LFO_SQUARE);
        p.set(P_LFO1_RATE, 0);
        p.set(P_LFO1_DELAY, 255);
        p.set(P_LFO1_KEY_SYNC, 1);
        p.set(P_LFO1_MONO_MODE, 0); // voice LFO fades from 0 on key-on
        p.set(P_VCF_FREQ, 40);
        p.set(P_VCF_LFO_SEL, 0);
        p.set(P_VCF_LFO_DEPTH, 255);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(48, 1.0f);
        std::vector<float> earlyDelay, lateDelay;
        (void)renderSamples(eng, 4800, &earlyDelay);
        (void)renderSamples(eng, 48000 * 6);
        (void)renderSamples(eng, 4800, &lateDelay);
        check(highFreqEnergy(lateDelay) > highFreqEnergy(earlyDelay) * 2.0,
              "LFO delay=255 must fade modulation in across its ~6.59 s ramp");

        // Sustain slope up vs down vs flat
        auto measureSustain = [](uint8_t sCurve) {
            Dm12Engine e;
            e.prepare(48000.0, 256);
            auto sp = Dm12Program::initProgram();
            sp.set(P_ENV1_A, 0);
            sp.set(P_ENV1_D, 0);
            sp.set(P_ENV1_S, 128);
            sp.set(P_ENV1_S_CURVE, sCurve);
            e.loadProgram(sp);
            e.noteOn(60, 1.0f);
            (void)renderSamples(e, 48000 * 2);
            return e.telemetry().env1Level;
        };
        const float sDown = measureSustain(40);
        const float sFlat = measureSustain(128);
        const float sUp = measureSustain(216);
        check(sDown < 0.45f && std::abs(sFlat - 0.502f) < 0.02f && sUp > 0.55f,
              "Sustain curve must slope down/flat/up (" + std::to_string(sDown) + "/" + std::to_string(sFlat) + "/" + std::to_string(sUp) + ")");
    }

    // Manual p.63: OSC 1 PITCH MOD gives 2.2 semitones at 40% travel and 36 semitones at full travel.
    {
        auto pitchModHz = [](int depthRaw) {
            Dm12Engine eng;
            eng.prepare(48000.0, 256);
            eng.setVintageDrift(0.0f);
            auto p = Dm12Program::initProgram();
            p.set(P_POLY_MODE, POLY_MONO);
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC1_PULSE_EN, 0);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_VCF_FREQ, 160);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_OSC1_PMOD_SEL, 2);
            p.set(P_OSC1_PMOD_DEPTH, static_cast<uint8_t>(depthRaw));
            eng.loadProgram(p);
            eng.noteOn(48, 1.0f);
            (void)renderSamples(eng, 9600);
            std::vector<float> buf;
            (void)renderSamples(eng, 4800, &buf);
            return zeroCrossHz(buf, 48000.0);
        };
        const double base = pitchModHz(0);
        const double st40 = 12.0 * std::log2(pitchModHz(102) / base);
        const double st100 = 12.0 * std::log2(pitchModHz(255) / base);
        check(std::abs(st40 - 2.2) < 0.1 && std::abs(st100 - 36.0) < 0.1,
              "PITCH MOD must give 2.2 st at raw 102 and 36 st at raw 255 (got " + std::to_string(st40) + " / " + std::to_string(st100) + ")");
    }

    // Portamento: the pitch of one oscillator in a 50 ms window that starts atSec after a glide to C4 begins.
    {
        auto glideHz = [](bool osc2, int balance, int time, int mode, int fromNote, double atSec, double sr = 48000.0) {
            Dm12Engine eng;
            eng.prepare(sr, 256);
            eng.setVintageDrift(0.0f);
            auto p = Dm12Program::initProgram();
            p.set(P_POLY_MODE, POLY_MONO);
            p.set(P_OSC1_SAW_EN, osc2 ? 0 : 1);
            p.set(P_OSC1_PULSE_EN, 0);
            p.set(P_OSC2_LEVEL, osc2 ? 255 : 0);
            p.set(P_VCF_FREQ, 160);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_PORTA_TIME, static_cast<uint8_t>(time));
            p.set(P_PORTA_MODE, static_cast<uint8_t>(mode));
            p.set(P_PORTA_BALANCE, static_cast<uint8_t>(balance));
            eng.loadProgram(p);
            // The first note glides from the engine's start note, so play fromNote once to set the glide origin.
            eng.noteOn(fromNote, 1.0f);
            (void)renderSamples(eng, 480);
            eng.noteOff(fromNote);
            (void)renderSamples(eng, 480);
            eng.noteOn(60, 1.0f);
            (void)renderSamples(eng, static_cast<int>(atSec * sr));
            std::vector<float> buf;
            (void)renderSamples(eng, static_cast<int>(0.05 * sr), &buf);
            return zeroCrossHz(buf, sr);
        };
        auto semis = [](double hz, double refHz) { return 12.0 * std::log2(hz / refHz); };
        const double osc1C4 = glideHz(false, 128, 0, 0, 48, 0.05);
        const double osc2C4 = glideHz(true, 128, 0, 0, 48, 0.05);

        // Manual p.78: PORTA-OSC-BAL +127 removes the OSC 1 glide and -127 removes the OSC 2 glide. The other oscillator keeps its time.
        const double osc1Snap = semis(glideHz(false, 255, 255, 0, 48, 0.05), osc1C4);
        const double osc2Snap = semis(glideHz(true, 1, 255, 0, 48, 0.05), osc2C4);
        const double osc2Kept = semis(glideHz(true, 255, 255, 0, 48, 1.0), glideHz(true, 128, 255, 0, 48, 1.0));
        check(std::abs(osc1Snap) < 0.1 && std::abs(osc2Snap) < 0.1 && std::abs(osc2Kept) < 0.05,
              "PORTA-OSC-BAL must remove one glide and keep the other (OSC 1 at +127: " + std::to_string(osc1Snap)
              + " st, OSC 2 at -127: " + std::to_string(osc2Snap) + " st, OSC 2 at +127 vs 0: " + std::to_string(osc2Kept) + " st)");

        // Manual p.77: the Fixed modes slide exponentially, so Fixed +2 follows an Exponential glide from D4.
        const double fixedVsExp = semis(glideHz(false, 128, 255, 6, 60, 1.0), glideHz(false, 128, 255, 4, 62, 1.0));
        check(std::abs(fixedVsExp) < 0.05,
              "Fixed +2 portamento must slide exponentially (" + std::to_string(fixedVsExp) + " st from the Exponential glide)");

        // Manual p.77: PORTA TIME 255 glides for 10 s, so a C3 to C4 glide is at F#3 after 5 s.
        const double halfway = semis(glideHz(false, 128, 255, 0, 48, 5.0), osc1C4);
        check(std::abs(halfway + 6.0) < 0.3, "PORTA TIME 255 must glide for 10 s (" + std::to_string(halfway) + " st after 5 s)");

        // DM12-c2: the Exponential glide at PORTA TIME 255 has tau 3.5 s, so 30 s after C3 it is 0.23 cents under C4.
        for (const double sr : {48000.0, 192000.0}) {
            const double cents = 100.0 * semis(glideHz(false, 128, 255, 4, 48, 30.0, sr), glideHz(false, 128, 0, 0, 48, 0.05, sr));
            check(std::abs(cents) < 1.0, "The Exponential glide at PORTA TIME 255 must reach C4 within 1 cent at "
                  + std::to_string(static_cast<int>(sr)) + " Hz (" + std::to_string(cents) + " cents after 30 s)");
        }
    }

    // Manual p.64: OSC 1 PWM reaches 99%, so the short part of the pulse is 1% of the period.
    {
        auto renderPulse = [](int note, int os, std::vector<float> *buf) {
            Dm12Engine eng;
            eng.prepare(48000.0, 256);
            eng.setOversamplingFactor(os);
            eng.setVintageDrift(0.0f);
            auto p = Dm12Program::initProgram();
            p.set(P_POLY_MODE, POLY_MONO);
            p.set(P_OSC1_SAW_EN, 0);
            p.set(P_OSC1_PULSE_EN, 1);
            p.set(P_OSC1_PWM_SRC, 0);
            p.set(P_OSC1_PWM_DEPTH, 255);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_VCF_FREQ, 255);
            p.set(P_VCF_RES, 0);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            eng.loadProgram(p);
            eng.noteOn(note, 1.0f);
            (void)renderSamples(eng, 9600);
            return renderSamples(eng, 14680, buf);
        };
        std::vector<float> buf;
        (void)renderPulse(36, 1, &buf);
        const auto [lo, hi] = std::minmax_element(buf.begin(), buf.end());
        const float mid = 0.5f * (*lo + *hi);
        const auto below = static_cast<size_t>(std::count_if(buf.begin(), buf.end(), [mid](float x) { return x < mid; }));
        const double shortPart = static_cast<double>(std::min(below, buf.size() - below)) / static_cast<double>(buf.size());
        const auto c7x1 = renderPulse(96, 1, nullptr);
        const auto c7x4 = renderPulse(96, 4, nullptr);
        check(shortPart < 0.02 && c7x1.allFinite && c7x4.allFinite && c7x1.peak < 1.0f && c7x4.peak < 1.0f,
              "PWM 255 must give a 99% pulse (short part " + std::to_string(shortPart) + " of the period; C7 peak "
              + std::to_string(c7x1.peak) + " at 1x, " + std::to_string(c7x4.peak) + " at 4x)");
    }
}

void testPass1DspFixes()
{
    // 1. DM12-001: DRIFT_RATE polarity (0 = fast 25-50 ms, 255 = slow 2.5-5.0 s), MDST_DRIFT_RATE, multi-SR/OS
    {
        auto countDriftMeanCrossings = [](uint8_t driftRate, float modWheel, double sr = 48000.0, int os = 1) {
            Dm12Engine eng;
            eng.prepare(sr, 256);
            eng.setOversamplingFactor(os);
            auto p = Dm12Program::initProgram();
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC1_PULSE_EN, 0);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_VCF_FREQ, 255);
            p.set(P_VCF_RES, 0);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_VOICE_DRIFT, 255);
            p.set(P_PARAM_DRIFT, 0);
            p.set(P_DRIFT_RATE, driftRate);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            if (modWheel > 0.0f) {
                p.setModSlot(0, MSRC_MOD_WHEEL, MDST_DRIFT_RATE, 127);
                eng.setModWheel(modWheel);
            }
            eng.loadProgram(p);
            eng.noteOn(69, 1.0f);
            (void)renderSamples(eng, static_cast<int>(sr * 0.05));
            std::vector<float> buf;
            const auto st = renderSamples(eng, static_cast<int>(sr), &buf);
            check(st.allFinite, "Drift test must produce finite audio");

            std::vector<double> freqs;
            double prevCross = -1.0;
            for (size_t i = 1; i < buf.size(); ++i) {
                if (buf[i - 1] <= 0.0f && buf[i] > 0.0f) {
                    const double denom = static_cast<double>(buf[i]) - static_cast<double>(buf[i - 1]);
                    const double frac = (denom > 1e-12) ? (-static_cast<double>(buf[i - 1]) / denom) : 0.0;
                    const double cross = static_cast<double>(i - 1) + frac;
                    if (prevCross >= 0.0) {
                        freqs.push_back(sr / (cross - prevCross));
                    }
                    prevCross = cross;
                }
            }
            if (freqs.size() < 4) {
                return 0;
            }
            double sum = 0.0;
            for (double hz : freqs) sum += hz;
            const double meanHz = sum / static_cast<double>(freqs.size());
            int crossings = 0;
            bool above = freqs[0] >= meanHz;
            for (size_t i = 1; i < freqs.size(); ++i) {
                if (!above && freqs[i] >= meanHz + 0.3) {
                    ++crossings;
                    above = true;
                } else if (above && freqs[i] <= meanHz - 0.3) {
                    above = false;
                }
            }
            return crossings;
        };

        const int fastCross = countDriftMeanCrossings(0, 0.0f);
        const int slowCross = countDriftMeanCrossings(255, 0.0f);
        const int modSlowCross = countDriftMeanCrossings(0, 1.0f);
        check(fastCross >= 20 && fastCross <= 45,
              "DRIFT_RATE=0 must modulate near 20-40 Hz (got " + std::to_string(fastCross) + " cycles/s)");
        check(slowCross <= 2,
              "DRIFT_RATE=255 must modulate slowly near 0.2-0.4 Hz (got " + std::to_string(slowCross) + " cycles/s)");
        check(modSlowCross <= 2,
              "Positive MDST_DRIFT_RATE must slow drift from raw=0 toward raw=255 (got " + std::to_string(modSlowCross) + " cycles/s)");

        for (double sr : {44100.0, 48000.0, 96000.0, 192000.0}) {
            for (int os : {1, 2, 4}) {
                Dm12Engine eng;
                eng.prepare(sr, 256);
                eng.setOversamplingFactor(os);
                auto p = Dm12Program::initProgram();
                p.set(P_VOICE_DRIFT, 255);
                p.set(P_PARAM_DRIFT, 255);
                p.set(P_DRIFT_RATE, 0);
                p.set(P_ENV1_A, 0);
                p.set(P_ENV1_S, 255);
                eng.loadProgram(p);
                eng.noteOn(69, 0.9f);
                const auto st = renderSamples(eng, 2048);
                check(st.allFinite, "DRIFT_RATE=0 must stay finite at all SR/OS");
            }
        }
    }

    // 2. DM12-002: LFO Phase Spread exact degree offsets (LFO1 & LFO2) and 36-voice wrap
    {
        auto wrapDeg = [](double deg) {
            while (deg <= -180.0) deg += 360.0;
            while (deg > 180.0) deg -= 360.0;
            return deg;
        };
        auto checkSpread90 = [&](bool useLfo2) {
            Dm12Engine eng;
            eng.prepare(48000.0, 256);
            auto p = Dm12Program::initProgram();
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC1_PULSE_EN, 0);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_VCF_FREQ, 255);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_VCA_PAN_SPREAD, 128);
            p.set(P_VCA_LEVEL, 80);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_PARAM_DRIFT, 0);
            const int base = useLfo2 ? P_LFO2_RATE : P_LFO1_RATE;
            p.set(base + 0, 135); // ~2 Hz
            p.set(base + 1, 0);   // delay = 0
            p.set(base + 2, LFO_SINE);
            p.set(base + 3, 0);   // key sync off
            p.set(base + 5, 91);  // SPREAD 90 deg
            p.setModSlot(0, useLfo2 ? MSRC_LFO2 : MSRC_LFO1, MDST_VCA_ALL, 64);
            eng.loadProgram(p);
            eng.noteOn(60, 0.9f);
            eng.noteOn(64, 0.9f);
            eng.noteOn(67, 0.9f);

            constexpr int kBlock = 128;
            constexpr int kBlocks = 750; // 2.0 s
            std::vector<float> ml(kBlock), mr(kBlock), a1l(kBlock), a1r(kBlock), a2l(kBlock), a2r(kBlock);
            std::array<std::vector<double>, 3> rms{};
            std::vector<double> sinRef, cosRef;
            sinRef.reserve(kBlocks);
            cosRef.reserve(kBlocks);
            constexpr double kTwoPi = 6.28318530717958647692;
            for (int b = 0; b < kBlocks; ++b) {
                eng.renderMultiOut(ml.data(), mr.data(), a1l.data(), a1r.data(), a2l.data(), a2r.data(), kBlock);
                const float *outs[3] = {ml.data(), a1l.data(), a2l.data()};
                for (int v = 0; v < 3; ++v) {
                    double s2 = 0.0;
                    for (int n = 0; n < kBlock; ++n) s2 += static_cast<double>(outs[v][n]) * outs[v][n];
                    rms[static_cast<size_t>(v)].push_back(std::sqrt(s2 / kBlock));
                }
                const double ph = useLfo2 ? eng.telemetry().lfo2Phase : eng.telemetry().lfo1Phase;
                sinRef.push_back(std::sin(kTwoPi * ph));
                cosRef.push_back(std::cos(kTwoPi * ph));
            }
            std::array<double, 3> deg{};
            for (int v = 0; v < 3; ++v) {
                double mean = 0.0;
                for (double x : rms[static_cast<size_t>(v)]) mean += x;
                mean /= static_cast<double>(kBlocks);
                double sc = 0.0, cc = 0.0;
                for (int b = 0; b < kBlocks; ++b) {
                    const double centered = rms[static_cast<size_t>(v)][static_cast<size_t>(b)] - mean;
                    sc += centered * sinRef[static_cast<size_t>(b)];
                    cc += centered * cosRef[static_cast<size_t>(b)];
                }
                deg[static_cast<size_t>(v)] = std::atan2(cc, sc) * (180.0 / 3.14159265358979323846);
            }
            const double d01 = wrapDeg(deg[1] - deg[0]);
            const double d12 = wrapDeg(deg[2] - deg[1]);
            const std::string tag = useLfo2 ? "LFO2" : "LFO1";
            check(std::abs(d01 - 90.0) < 5.0 && std::abs(d12 - 90.0) < 5.0,
                  tag + " SPREAD 90 must offset voices by 90 deg (got " + std::to_string(d01) + ", " + std::to_string(d12) + ")");
        };
        checkSpread90(false);
        checkSpread90(true);

        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_36);
        p.set(P_LFO1_MONO_MODE, 255);
        p.set(P_LFO2_MONO_MODE, 255);
        p.set(P_VCF_LFO_SEL, 0);
        p.set(P_VCF_LFO_DEPTH, 128);
        eng.loadProgram(p);
        for (int n = 36; n < 72; ++n) eng.noteOn(n, 0.7f);
        const auto st = renderSamples(eng, 2048);
        check(st.allFinite && eng.activeVoiceCount() == 36, "SPREAD 254 must wrap cleanly across 36 voices");
    }

    // 3. DM12-003: LFO Delay Time 40% silent delay / 60% linear fade-in split (6.59 s max)
    {
        auto renderAtDelay = [](uint8_t lfoDepth) {
            Dm12Engine eng;
            eng.prepare(48000.0, 256);
            auto p = Dm12Program::initProgram();
            p.set(P_LFO1_SHAPE, LFO_SQUARE);
            p.set(P_LFO1_RATE, 0);
            p.set(P_LFO1_DELAY, 255);
            p.set(P_LFO1_KEY_SYNC, 1);
            p.set(P_LFO1_MONO_MODE, 0);
            p.set(P_VCF_FREQ, 40);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_VCF_LFO_SEL, 0);
            p.set(P_VCF_LFO_DEPTH, lfoDepth);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_PARAM_DRIFT, 0);
            eng.loadProgram(p);
            eng.noteOn(48, 1.0f);
            (void)renderSamples(eng, 48000 * 2); // 2.0 s < 2.636 s (40% of 6.59 s)
            std::vector<float> buf;
            (void)renderSamples(eng, 4096, &buf);
            return highFreqEnergy(buf);
        };
        check(std::abs(renderAtDelay(255) - renderAtDelay(0)) < 1e-6,
              "LFO delay=255 must produce zero VCF LFO modulation at t=2.0 s (< 40% of 6.59 s)");

        auto makeFadeEng = [](Dm12Engine &eng, int depth) {
            eng.prepare(48000.0, 256);
            auto p = Dm12Program::initProgram();
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC1_PULSE_EN, 0);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_VCF_FREQ, 255);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_VCA_LEVEL, 60);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_PARAM_DRIFT, 0);
            p.set(P_LFO1_DELAY, 255);
            p.set(P_LFO1_KEY_SYNC, 1);
            p.set(P_LFO1_MONO_MODE, 0);
            p.setModSlot(0, MSRC_LFO1_FADE, MDST_VCA_ACTIVE, depth);
            eng.loadProgram(p);
            eng.noteOn(60, 0.9f);
        };
        Dm12Engine engBase, engFade;
        makeFadeEng(engBase, 0);
        makeFadeEng(engFade, 127);

        auto measureRatio = [&](int advanceSamples) {
            if (advanceSamples > 0) {
                (void)renderSamples(engBase, advanceSamples);
                (void)renderSamples(engFade, advanceSamples);
            }
            const auto b = renderSamples(engBase, 4096);
            const auto f = renderSamples(engFade, 4096);
            return f.rmsL / std::max(1e-9, b.rmsL);
        };
        const double r2s = measureRatio(96000);   // ~2.0 s (fade = 0.0 -> gain 1.0)
        const double rMid = measureRatio(121328); // ~4.613 s (fade = 0.5 -> gain 1.5)
        const double rEnd = measureRatio(96080);  // ~6.7 s (fade = 1.0 -> gain 2.0)
        check(std::abs(r2s - 1.0) < 0.002,
              "MSRC_LFO1_FADE must remain 0 at t=2.0 s (ratio=" + std::to_string(r2s) + ")");
        check(rMid > 1.44 && rMid < 1.56,
              "MSRC_LFO1_FADE must reach ~0.5 at midpoint ~4.61 s (ratio=" + std::to_string(rMid) + ")");
        check(rEnd > 1.92 && rEnd < 2.05,
              "MSRC_LFO1_FADE must reach 1.0 after 6.59 s (ratio=" + std::to_string(rEnd) + ")");
    }

    // 4. DM12-004: BASS_BOOST +12 dB @ 100 Hz across 44.1/48/96/192 kHz & 36-voice stability
    {
        auto measureBoostDb = [](double sr, int midiNote, int cycles) {
            const double freq = 440.0 * std::exp2((static_cast<double>(midiNote) - 69.0) / 12.0);
            const int settleSamples = static_cast<int>(sr * 0.15);
            const int measSamples = std::max(256, static_cast<int>(std::lround(sr * static_cast<double>(cycles) / freq)));
            auto run = [&](uint8_t boost) {
                Dm12Engine eng;
                eng.prepare(sr, 256);
                auto p = Dm12Program::initProgram();
                p.set(P_OSC1_SAW_EN, 1);
                p.set(P_OSC1_PULSE_EN, 0);
                p.set(P_OSC2_LEVEL, 0);
                p.set(P_VCF_FREQ, 255);
                p.set(P_VCF_RES, 0);
                p.set(P_VCF_ENV_DEPTH, 0);
                p.set(P_ENV1_A, 0);
                p.set(P_ENV1_S, 255);
                p.set(P_HPF_FREQ, 0);
                p.set(P_BASS_BOOST, boost);
                p.set(P_VCA_LEVEL, 40);
                p.set(P_VOICE_DRIFT, 0);
                p.set(P_PARAM_DRIFT, 0);
                p.set(P_OSC_KEY_RESET, 1);
                eng.loadProgram(p);
                eng.noteOn(midiNote, 1.0f);
                (void)renderSamples(eng, settleSamples);
                std::vector<float> buf;
                const auto st = renderSamples(eng, measSamples, &buf);
                check(st.allFinite, "BASS_BOOST measurement must stay finite");
                double re = 0.0, im = 0.0;
                const double w = 6.28318530717958647692 * freq / sr;
                for (size_t i = 0; i < buf.size(); ++i) {
                    const double ang = w * static_cast<double>(i);
                    re += static_cast<double>(buf[i]) * std::cos(ang);
                    im += static_cast<double>(buf[i]) * std::sin(ang);
                }
                return std::hypot(re, im);
            };
            const double offMag = run(0);
            const double onMag = run(1);
            return 20.0 * std::log10(onMag / std::max(1e-12, offMag));
        };

        for (double sr : {44100.0, 48000.0, 96000.0, 192000.0}) {
            const double g31 = measureBoostDb(sr, 23, 8);
            const double g98 = measureBoostDb(sr, 43, 16);
            const double g1k = measureBoostDb(sr, 84, 64);
            check(g31 > 11.2 && g31 < 12.1,
                  "BASS_BOOST @ 30.9 Hz must be ~+11.6 dB (got " + std::to_string(g31) + " dB)");
            check(g98 > 8.8 && g98 < 9.9,
                  "BASS_BOOST @ 98 Hz must be ~+9.4 dB (got " + std::to_string(g98) + " dB)");
            check(g1k > 0.0 && g1k < 1.0,
                  "BASS_BOOST @ 1046.5 Hz must be < +1 dB (got " + std::to_string(g1k) + " dB)");
        }

        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_36);
        p.set(P_BASS_BOOST, 1);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        for (int n = 24; n < 60; ++n) eng.noteOn(n, 1.0f);
        (void)renderSamples(eng, 48000);
        std::vector<float> buf;
        const auto st = renderSamples(eng, 24000, &buf);
        double mean = 0.0;
        for (float x : buf) mean += x;
        mean /= static_cast<double>(std::max<size_t>(1, buf.size()));
        check(st.allFinite && std::abs(mean) < 0.02,
              "36-voice BASS_BOOST=1 must remain finite with no DC runaway (mean=" + std::to_string(mean) + ")");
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
    int silentCount = 0;
    int defaultProgCount = 0;
    int unexpectedSilentCount = 0;
    int badKeyResetUnisonCount = 0;
    for (size_t i = 0; i < bank.size(); ++i) {
        const uint8_t polyMode = bank[i].get(P_POLY_MODE);
        const bool isPresetUnison = (polyMode >= POLY_UNI2 && polyMode <= POLY_UNI12)
                                 || (polyMode >= POLY_MONO2 && polyMode <= POLY_MONO6);
        if (isPresetUnison && bank[i].get(P_OSC_KEY_RESET) != 0) {
            ++badKeyResetUnisonCount;
        }
        eng.reset();
        eng.loadProgram(bank[i]);
        eng.noteOn(60, 0.9f);
        eng.noteOn(64, 0.85f);
        eng.noteOn(67, 0.85f);
        auto st = renderSamples(eng, 24000); // 0.5 s @ 48 kHz
        if (st.rmsL <= 1e-4 || st.rmsR <= 1e-4) {
            const auto stLate = renderSamples(eng, 48000); // +1.0 s (1.5 s total for slow-attack pads)
            st.allFinite = st.allFinite && stLate.allFinite;
            st.peak = std::max(st.peak, stLate.peak);
            st.rmsL = std::max(st.rmsL, stLate.rmsL);
            st.rmsR = std::max(st.rmsR, stLate.rmsR);
        }
        if (!st.allFinite) {
            ++nonFiniteCount;
        }
        const std::string name = bank[i].name();
        const bool isDefaultName = (name == "Default Program");
        if (isDefaultName) {
            ++defaultProgCount;
        }
        if (st.rmsL > 1e-4 && st.rmsR > 1e-4) {
            ++audibleCount;
        } else {
            ++silentCount;
            // Synth Wizards slot 24 'LEON?' has zero osc/noise and 2-pole VCF RES=228 (< self-osc threshold);
            // AA1 Classic Analog pads 100 patches out to 128 slots with 28 blank-named osc-less trailing slots.
            const bool isOscLess = bank[i].get(P_OSC1_SAW_EN) == 0 && bank[i].get(P_OSC1_PULSE_EN) == 0
                && bank[i].get(P_OSC2_LEVEL) == 0 && bank[i].get(P_NOISE_LEVEL) == 0;
            const bool isKnownSilent = isOscLess && (name.empty() || (name == "LEON?" && bank[i].get(P_VCF_RES) == 228));
            if (!isKnownSilent) {
                ++unexpectedSilentCount;
            }
            std::cout << "  SILENT " << path << " slot " << i << " '" << name << "'"
                      << (isKnownSilent ? " [known osc-less 2-pole res=228]" : " [UNEXPECTED]")
                      << " rmsL=" << st.rmsL << " rmsR=" << st.rmsR << " peak=" << st.peak << "\n";
        }
        eng.allNotesOff();
    }
    check(nonFiniteCount == 0, path + ": every preset must produce 100% finite audio (bad=" + std::to_string(nonFiniteCount) + ")");
    check(unexpectedSilentCount == 0, path + ": unexpected silent preset slots found (count=" + std::to_string(unexpectedSilentCount) + ")");
    check(badKeyResetUnisonCount == 0, path + ": multi-voice unison presets must not hard-reset osc phase to 0 (bad=" + std::to_string(badKeyResetUnisonCount) + ")");

    for (size_t i = 0; i < bank.size(); ++i) {
        const std::string nm = bank[i].name();
        if (nm != "BA 01A 2-03 Uni" && nm != "LD 01A 3-01 Uni" && nm != "PD JP08 33 2Sw"
            && nm != "Reese Unison 6" && nm != "Titan Unison 12"
            && nm != "JX Polysynth 1" && nm != "3 VCO Bass" && nm != "Crockett's BASS"
            && nm != "Juno Pad" && nm != "Warm PWM Pad") {
            continue;
        }
        Dm12Program p = bank[i];
        p.set(P_ARP_ON, 0);
        p.set(P_BASS_BOOST, 0);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_VCF_LFO_DEPTH, 0);
        p.set(P_OSC1_PWM_DEPTH, 0);
        p.set(P_VCF_FREQ, 225);
        const bool osc1On = p.get(P_OSC1_SAW_EN) != 0 || p.get(P_OSC1_PULSE_EN) != 0;
        const int rangeByte = osc1On ? p.get(P_OSC1_RANGE) : p.get(P_OSC2_RANGE);
        const int rangeSt = (rangeByte == 0) ? -12 : ((rangeByte == 2) ? 12 : 0);
        const int testNote = 60;
        const double f0 = 440.0 * std::exp2((static_cast<double>(testNote + rangeSt + p.transposeSemitones()) - 69.0) / 12.0);
        auto measurePresetDip = [&](const Dm12Program &prog) {
            eng.reset();
            eng.loadProgram(prog);
            eng.noteOn(testNote, 0.9f);
            std::vector<float> l(128), r(128), mono;
            mono.reserve(96000);
            for (int b = 0; b < 750; ++b) {
                eng.render(l.data(), r.data(), 128);
                for (int k = 0; k < 128; ++k) {
                    mono.push_back(0.5f * (l[static_cast<size_t>(k)] + r[static_cast<size_t>(k)]));
                }
            }
            return unison_test::dipDb(mono, f0);
        };
        Dm12Program pSingle = p;
        pSingle.set(P_POLY_MODE, POLY_MONO);
        const double singleDip = measurePresetDip(pSingle);
        const double dip = measurePresetDip(p);
        const double floorDb = std::min(-7.5, singleDip - 4.0);
        check(dip > floorDb, path + " '" + nm + "' Analog Unison fundamental dip too deep: "
              + std::to_string(dip) + " dB (1-voice=" + std::to_string(singleDip) + " dB)");
    }
    std::cout << "  OK Audio Render: " << path << " (" << audibleCount << "/" << bank.size()
              << " audible on triad, defaultNamed=" << defaultProgCount
              << ", silent=" << silentCount << ", nonFinite=" << nonFiniteCount << ")\n";
}

void testSmoothReleaseTailsScopeAndQuietPresets()
{
    // 1. Quantitative smooth envelope release verification across all rCurve shapes (0, 64, 128, 192, 255)
    // and release fader settings: must fade monotonically & asymptotically with zero abrupt step drop.
    for (uint8_t rCurve : {uint8_t(0), uint8_t(64), uint8_t(128), uint8_t(192), uint8_t(255)}) {
        for (uint8_t rVal : {uint8_t(48), uint8_t(96), uint8_t(148)}) {
            Dm12Engine eng;
            eng.prepare(48000.0, 128);
            eng.setVintageDrift(0.0f);
            auto p = Dm12Program::initProgram();
            p.set(P_POLY_MODE, POLY_MONO);
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC1_PULSE_EN, 0);
            p.set(P_OSC2_LEVEL, 0);
            p.set(P_VCF_FREQ, 240);
            p.set(P_VCF_ENV_DEPTH, 0);
            p.set(P_VOICE_DRIFT, 0);
            p.set(P_PARAM_DRIFT, 0);
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_D, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_ENV1_R, rVal);
            p.set(P_ENV1_R_CURVE, rCurve);
            eng.loadProgram(p);
            eng.noteOn(60, 0.9f);
            (void)renderSamples(eng, 4800);
            const float startEnv = eng.telemetry().env1Level;
            check(startEnv > 0.95f, "Sustain level before release must be ~1.0");

            eng.noteOff(60);
            float prevEnv = startEnv;
            float maxStepDb = 0.0f;
            bool monotonic = true;
            bool reachedTail = false;
            constexpr int kWin = 480; // 10 ms windows
            for (int w = 0; w < 600; ++w) {
                const auto st = renderSamples(eng, kWin);
                check(st.allFinite, "Release audio must stay strictly finite");
                const float curEnv = eng.telemetry().env1Level;
                if (curEnv > prevEnv + 1e-6f) {
                    monotonic = false;
                }
                if (prevEnv > 1e-3f && curEnv > 1e-5f) {
                    const float stepDb = 20.0f * std::log10(prevEnv / curEnv);
                    maxStepDb = std::max(maxStepDb, stepDb);
                }
                // Guard against abrupt cliff from > -35 dB straight to 0 in a single 10 ms window
                check(!(prevEnv > 0.018f && curEnv == 0.0f),
                      "Release must never cut abruptly from > -35 dB to 0 (rVal=" + std::to_string(rVal)
                      + " rCurve=" + std::to_string(rCurve) + " prevEnv=" + std::to_string(prevEnv) + ")");
                if (curEnv > 0.0f && curEnv < 5e-4f) {
                    reachedTail = true;
                }
                prevEnv = curEnv;
                if (eng.activeVoiceCount() == 0) {
                    break;
                }
            }
            check(monotonic, "Release envelope must be strictly monotonic non-increasing");
            check(reachedTail, "Release must pass smoothly through deep <-66 dB tail before idle (rVal="
                  + std::to_string(rVal) + " rCurve=" + std::to_string(rCurve) + ")");
            check(maxStepDb < 14.0f, "Release 10 ms dB drop too steep: " + std::to_string(maxStepDb) + " dB");
            check(eng.activeVoiceCount() == 0, "Releasing voice must reach clean idle state");
        }
    }

    // 2. Concave (rCurve=0, hardware default) drops faster initially than Convex (rCurve=255)
    {
        auto envAfterMs = [](uint8_t rCurve, int samples) {
            Dm12Engine eng;
            eng.prepare(48000.0, 128);
            auto p = Dm12Program::initProgram();
            p.set(P_ENV1_A, 0);
            p.set(P_ENV1_S, 255);
            p.set(P_ENV1_R, 128);
            p.set(P_ENV1_R_CURVE, rCurve);
            eng.loadProgram(p);
            eng.noteOn(60, 1.0f);
            (void)renderSamples(eng, 2400);
            eng.noteOff(60);
            (void)renderSamples(eng, samples);
            return eng.telemetry().env1Level;
        };
        const float eConcave = envAfterMs(0, 7200);   // 150 ms into R=128 release
        const float eConvex  = envAfterMs(255, 7200);
        check(eConcave < eConvex * 0.75f,
              "Concave R_CURVE=0 must drop faster initially than Convex R_CURVE=255 ("
              + std::to_string(eConcave) + " vs " + std::to_string(eConvex) + ")");
    }

    // 3. Phase-locked oscilloscope telemetry & global LFO reset determinism
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 256);
        auto p = Dm12Program::initProgram();
        p.set(P_LFO1_MONO_MODE, 1);
        p.set(P_LFO1_RATE, 140);
        p.set(P_VCF_LFO_SEL, 0);
        p.set(P_VCF_LFO_DEPTH, 160);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.set(P_ENV1_R, 0);
        eng.loadProgram(p);
        (void)renderSamples(eng, 1024);
        check(!eng.telemetry().scopeActive, "Oscilloscope telemetry must be inactive at silence");

        eng.reset();
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        std::vector<float> run1;
        (void)renderSamples(eng, 4096, &run1);
        check(eng.telemetry().scopeActive, "Oscilloscope telemetry must activate when voices sound");
        float scopePeak = 0.0f;
        for (float s : eng.telemetry().scopeWave) scopePeak = std::max(scopePeak, std::abs(s));
        check(scopePeak > 0.25f && scopePeak <= 1.0f, "Scope snapshot must capture normalized waveform");

        eng.noteOff(60);
        (void)renderSamples(eng, 8192);
        check(!eng.telemetry().scopeActive, "Oscilloscope telemetry must return to idle after release tail");

        // Advance arbitrary time, then reset() -> next render must be bit-identical to run1
        (void)renderSamples(eng, 7777);
        eng.reset();
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        std::vector<float> run2;
        (void)renderSamples(eng, 4096, &run2);
        check(run1 == run2, "Dm12Engine::reset() must reset global Mono LFOs deterministically");
    }

    // 4. Zero-click voice steal / re-strike declick continuity + signed negative Mod Matrix depths
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 128);
        eng.setPolyphonyLimit(1);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_36);
        p.set(P_OSC1_SAW_EN, 0);
        p.set(P_OSC1_PULSE_EN, 1);
        p.set(P_OSC1_PWM_DEPTH, 0);
        p.set(P_OSC2_LEVEL, 0);
        p.set(P_VCF_FREQ, 140);
        p.set(P_VCF_ENV_DEPTH, 0);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.set(P_ENV1_R, 140);
        // Signed negative Mod Matrix depth on VCF Env when slider base = 0
        p.setModSlot(0, MSRC_MOD_WHEEL, MDST_VCF_ENV, -96);
        eng.loadProgram(p);

        eng.setModWheel(0.0f);
        eng.noteOn(60, 0.95f);
        std::vector<float> baseBuf;
        (void)renderSamples(eng, 2048, &baseBuf);
        check(!baseBuf.empty(), "Base render must produce samples");
        const float preStealSample = baseBuf.back();

        // Steal the single active voice with a different note -> boundary sample step must be smooth (no cliff pop)
        eng.noteOn(67, 0.95f);
        std::vector<float> postBuf;
        (void)renderSamples(eng, 256, &postBuf);
        const float boundaryStep = std::abs(postBuf.front() - preStealSample);
        check(boundaryStep < 0.08f, "Voice-steal declick must prevent boundary pop (step=" + std::to_string(boundaryStep) + ")");

        // Negative Mod Matrix depth on MDST_VCF_ENV must darken filter when ModWheel=1
        eng.setModWheel(1.0f);
        std::vector<float> negModBuf;
        (void)renderSamples(eng, 2048, &negModBuf);
        check(highFreqEnergy(negModBuf) < highFreqEnergy(baseBuf) * 0.75,
              "Negative Mod Matrix depth on MDST_VCF_ENV must modulate below zero slider base");
    }

    // 5. Overlapping Mono/Mono-Unison note-offs must NOT re-reset active note envelopes or kill release tail,
    //    and Gate-mode VCA (P_VCA_ENV_DEPTH=0) must fade smoothly via analog gate RC without an 8-sample chop.
    {
        Dm12Engine eng;
        eng.prepare(48000.0, 128);
        auto p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_MONO4);
        p.set(P_ENV_TRIG_MODE, 1); // Re-Trig
        p.set(P_VOICE_PRIORITY, 2); // Last-note priority
        p.set(P_ENV1_A, 60); // ~55 ms attack so an unwanted re-reset drops level to ~0
        p.set(P_ENV1_D, 120);
        p.set(P_ENV1_S, 220);
        p.set(P_ENV1_R, 150);
        eng.loadProgram(p);

        eng.noteOn(48, 0.9f);
        (void)renderSamples(eng, 2400);
        eng.noteOn(60, 0.9f);
        (void)renderSamples(eng, 12000); // reach full sustain on note 60
        const float envBeforeBgLift = eng.telemetry().env1Level;
        check(envBeforeBgLift > 0.80f, "Mono-4 lead must reach sustain on overlapped top note");

        // Lifting earlier background key 48 while 60 is sounding must NOT retrigger/drop env1!
        eng.noteOff(48);
        (void)renderSamples(eng, 256);
        check(eng.telemetry().env1Level > envBeforeBgLift * 0.95f,
              "Lifting non-sounding background mono key must not reset active note envelope");

        // Releasing 60 now must preserve smooth long release tail
        eng.noteOff(60);
        const auto rel20ms = renderSamples(eng, 960);
        check(rel20ms.rmsL > 0.04, "Mono-4 release after overlapping keys must preserve full release tail");

        // Gate-mode VCA (P_VCA_ENV_DEPTH = 0, P_ENV1_R = 0): note-off must decay smoothly over ~14 ms tau
        eng.reset();
        p = Dm12Program::initProgram();
        p.set(P_VCA_ENV_DEPTH, 0);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 0);
        p.set(P_ENV1_R, 0);
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        const auto gateHold = renderSamples(eng, 2400);
        eng.noteOff(60);
        const auto gateRel5ms = renderSamples(eng, 240);
        check(gateRel5ms.rmsL > gateHold.rmsL * 0.35 && gateRel5ms.rmsL < gateHold.rmsL * 0.95,
              "Gate-mode VCA release must decay smoothly via analog RC instead of chopping in 1 chunk");
        (void)renderSamples(eng, 12000);
        check(eng.activeVoiceCount() == 0, "Gate-mode VCA voice must reach clean idle after RC tail");

        // Mono-Unison overlapping finger + Sustain Pedal (CC 64) parity with OpenAM-01
        eng.reset();
        p = Dm12Program::initProgram();
        p.set(P_POLY_MODE, POLY_MONO4);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        p.set(P_ENV1_R, 20);
        eng.loadProgram(p);
        eng.setSustainPedal(true);
        eng.noteOn(60, 0.9f);
        (void)renderSamples(eng, 1024);
        eng.noteOn(64, 0.9f);
        (void)renderSamples(eng, 1024);
        eng.noteOff(64); // C4 (60) is still physically held -> must recover to 60 and stay gated when pedal lifts!
        (void)renderSamples(eng, 1024);
        eng.setSustainPedal(false);
        const auto afterPedalUp = renderSamples(eng, 8192);
        check(eng.activeVoiceCount() == 4 && afterPedalUp.rmsL > 0.08,
              "Mono-Unison must remain gated on physically held finger after sustain pedal release");
        eng.noteOff(60);
        (void)renderSamples(eng, 24000);
        check(eng.activeVoiceCount() == 0, "Mono-Unison must fade to idle after releasing final held finger");

        // OpenAM-01 multi-card Unison gain authority: 4-voice Mono Unison must deliver stronger RMS weight than 1-voice Mono
        auto measureSteadyRms = [&](uint8_t mode) {
            Dm12Engine e;
            e.prepare(48000.0, 128);
            auto pr = Dm12Program::initProgram();
            pr.set(P_POLY_MODE, mode);
            pr.set(P_UNISON_DETUNE, 55);
            pr.set(P_ENV1_A, 0);
            pr.set(P_ENV1_S, 255);
            e.loadProgram(pr);
            e.noteOn(48, 0.9f);
            const auto st = renderSamples(e, 24000);
            return 0.5 * (st.rmsL + st.rmsR);
        };
        const double rmsMono1 = measureSteadyRms(POLY_MONO);
        const double rmsMono4 = measureSteadyRms(POLY_MONO4);
        check(rmsMono4 > rmsMono1 * 1.25,
              "4-voice Mono Unison must have noticeably greater analog multi-card weight than 1-voice Mono");

        // AC-coupled extreme 95% PWM + Bass Boost must remain zero-DC centered without asymmetric thump
        eng.reset();
        p = Dm12Program::initProgram();
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, 1);
        p.set(P_OSC1_PWM_SRC, 0);
        p.set(P_OSC1_PWM_DEPTH, 255);
        p.set(P_BASS_BOOST, 1);
        p.set(P_ENV1_A, 0);
        p.set(P_ENV1_S, 255);
        eng.loadProgram(p);
        eng.noteOn(60, 0.9f);
        std::vector<float> pwmBoostBuf;
        (void)renderSamples(eng, 24000, &pwmBoostBuf);
        double pwmMean = 0.0;
        for (float x : pwmBoostBuf) pwmMean += x;
        pwmMean = std::abs(pwmMean / static_cast<double>(pwmBoostBuf.size()));
        check(pwmMean < 0.015, "Extreme 95% PWM with Bass Boost must stay AC-centered (dc=" + std::to_string(pwmMean) + ")");
    }
}

} // namespace

// Current-firmware programs store each bend range as semitones + 232 (234 = +2 st).
void testHardwareBendBytes(const std::string &path)
{
    if (path.find("Retro_Electro") == std::string::npos) {
        return;
    }
    std::ifstream ifs(path, std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const auto bank = parseSyxBank(bytes.data(), bytes.size());
    check(!bank.empty(), path + ": bank must parse");
    if (bank.empty()) {
        return;
    }
    const auto &src = bank.front();
    Dm12Engine e;
    e.prepare(48000.0, 256);
    e.setVintageDrift(0.0f);
    auto p = Dm12Program::initProgram();
    p.set(P_POLY_MODE, POLY_MONO);
    p.set(P_OSC1_SAW_EN, 1);
    p.set(P_OSC1_PULSE_EN, 0);
    p.set(P_OSC2_LEVEL, 0);
    p.set(P_VCF_FREQ, 160);
    p.set(P_VCF_ENV_DEPTH, 0);
    p.set(P_VOICE_DRIFT, 0);
    p.set(P_ENV1_A, 0);
    p.set(P_ENV1_S, 255);
    p.set(P_PBEND_UP, src.get(P_PBEND_UP));
    p.set(P_PBEND_DOWN, src.get(P_PBEND_DOWN));
    e.loadProgram(p);
    e.noteOn(48, 1.0f);
    std::vector<float> b0, b1;
    (void)renderSamples(e, 4800);
    (void)renderSamples(e, 9600, &b0);
    e.setPitchWheel(1.0f);
    (void)renderSamples(e, 9600);
    (void)renderSamples(e, 9600, &b1);
    const double shiftSt = 12.0 * std::log2(zeroCrossHz(b1, 48000.0) / zeroCrossHz(b0, 48000.0));
    check(src.pitchBendUp() == 2 && src.pitchBendDown() == 2 && std::abs(shiftSt - 2.0) < 0.05,
          "'" + src.name() + "' stores bend bytes 234/234 (+2 st on the hardware) and must bend +2 st at wheel +1 (got "
              + std::to_string(src.pitchBendUp()) + "/" + std::to_string(src.pitchBendDown()) + ", "
              + std::to_string(shiftSt) + " st)");
}

// The hardware stores SEQ LENGTH as steps - 2 (byte 14 = 16 steps).
void testHardwareSeqLength(const std::string &path)
{
    std::ifstream ifs(path, std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const bool pluginBank = path.find("OpenAM_DM12_Factory") != std::string::npos
        || path.find("Alan_M_DM12_Bank_A") != std::string::npos;
    for (const auto &prog : parseSyxBank(bytes.data(), bytes.size())) {
        if (pluginBank || prog.name() == "TCS BASS 1") {
            const auto steps = formatParamValue(P_SEQ_LENGTH, prog.get(P_SEQ_LENGTH));
            check(steps == "16 steps", path + " '" + prog.name() + "' must play 16 sequencer steps (got " + steps + ")");
        }
    }
}

void testHardwareDefaultProgram(const std::string &path)
{
    if (path.find("DM12_Synth_Wizards") == std::string::npos) {
        return;
    }
    std::ifstream ifs(path, std::ios::binary);
    const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
    const auto bank = parseSyxBank(bytes.data(), bytes.size());
    const auto it = std::find_if(bank.begin(), bank.end(), [](const Dm12Program &p) { return p.name() == "Default Program"; });
    check(it != bank.end(), "DM12_Synth_Wizards.syx must include a 'Default Program' slot");
    if (it == bank.end()) {
        return;
    }
    const auto init = Dm12Program::initProgram();
    int mismatches = 0;
    int off = 0;
    while (off <= P_TRANSPOSE) {
        const bool synthesisOrMeta = (off <= P_ARP_OCTAVES) || (off >= P_CATEGORY);
        const bool deliberateDiff = (off == P_OSC2_PITCH) || (off == P_VCA_LEVEL)
            || (off == P_SEQ_CLOCK) || (off == P_ARP_RATE);
        if (synthesisOrMeta && !deliberateDiff && init.get(off) != it->get(off)) {
            ++mismatches;
        }
        ++off;
    }
    check(mismatches == 0, "Dm12Program::initProgram() must match hardware Default Program ("
          + std::to_string(mismatches) + " synthesis/meta byte mismatches)");
}

int main(int argc, char **argv)
{
    std::cout << "[dm12_engine_tests] Running 36-voice DSP engine verification...\n";
    test36VoicePolyphonyAndUnison();
    testAnalogUnison();
    testOscillatorsSyncAndToneMod();
    testFiltersSelfOscHpfAndBassBoost();
    testVariableCurveEnvelopesAndLfos();
    testModMatrixMetaModSeqAndArp();
    testPhase1BugFixesAndPhase2Features();
    testDspRegressions();
    testParityAndAnalogRefinements();
    testPass1DspFixes();
    testSmoothReleaseTailsScopeAndQuietPresets();

    for (int i = 1; i < argc; ++i) {
        testRenderRealSyxBank(argv[i]);
        testHardwareSeqLength(argv[i]);
        testHardwareBendBytes(argv[i]);
        testHardwareDefaultProgram(argv[i]);
    }

    if (gFailures == 0) {
        std::cout << "ALL dm12_engine_tests PASSED.\n";
        return 0;
    }
    std::cerr << "dm12_engine_tests FAILED with " << gFailures << " failure(s).\n";
    return 1;
}
