/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dm12 {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr int kCtrlRateStride = 8; // Mod matrix & envelope/LFO control stride

inline uint32_t xorshift32(uint32_t &state) noexcept
{
    uint32_t x = state ? state : 0x6D2B79F5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

inline float randBipolar(uint32_t &state) noexcept
{
    const uint32_t r = xorshift32(state);
    return static_cast<float>(static_cast<int32_t>(r)) * (1.0f / 2147483648.0f);
}

inline float fastTanh(float x) noexcept
{
    const float clamped = std::clamp(x, -4.5f, 4.5f);
    const float x2 = clamped * clamped;
    return clamped * (27.0f + x2) / (27.0f + 9.0f * x2);
}

inline float midiNoteToHz(float midiNote) noexcept
{
    return 440.0f * std::exp2((midiNote - 69.0f) * (1.0f / 12.0f));
}

inline float envTimeSec(float norm01, float minSec, float maxSec) noexcept
{
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    return minSec * std::pow(maxSec / minSec, c);
}

inline float lfoRateHz(float norm01) noexcept
{
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    // DeepMind 12 LFO spans ~0.02 Hz up to ~28 Hz
    return 0.02f * std::pow(1400.0f, c);
}

inline float oscRangeSemitones(uint8_t range) noexcept
{
    if (range == 0) return -12.0f;
    if (range == 2) return +12.0f;
    return 0.0f;
}

inline float osc2PitchSemitones(uint8_t rawVal) noexcept
{
    if (rawVal < 128) {
        return (static_cast<float>(rawVal) - 128.0f) * (12.0f / 128.0f);
    }
    return (static_cast<float>(rawVal) - 128.0f) * (12.0f / 127.0f);
}

inline float portaFixedOffsetSemitones(int mode) noexcept
{
    switch (mode) {
        case 6:  return +2.0f;
        case 7:  return -2.0f;
        case 8:  return +5.0f;
        case 9:  return -5.0f;
        case 10: return +12.0f;
        case 11: return -12.0f;
        case 12: return +24.0f;
        case 13: return -24.0f;
        default: return 0.0f;
    }
}

// 16-step rhythmic gate/accent masks for built-in Arpeggiator patterns 1..32
constexpr uint16_t kArpPresetPatterns[32] = {
    0xFFFF, 0xAAAA, 0xEEEE, 0xD6B5, 0xB5D6, 0xF7BD, 0xDB6D, 0x9249,
    0xEEAA, 0xF5F5, 0xEAEA, 0xDFDF, 0xABAB, 0xD555, 0xB6DB, 0xEE77,
    0xF99F, 0xCFCF, 0xE7E7, 0xB3B3, 0xDD77, 0xF3CF, 0xAEEF, 0xEDB7,
    0xF6F6, 0xE5E5, 0xD9D9, 0xC7C7, 0xB9B9, 0xA7A7, 0x9F9F, 0x7FFF
};

inline bool arpPatternStepActive(int patternIdx, int stepPos) noexcept
{
    if (patternIdx <= 0) {
        return true;
    }
    const int idx = (patternIdx - 1) & 31;
    const uint16_t mask = kArpPresetPatterns[idx];
    return ((mask >> (15 - (stepPos & 15))) & 1u) != 0;
}

inline float evalSplitPulseSquare(float phase, float inc, float notchWidth) noexcept
{
    // DeepMind 12 OSC 2: symmetrical square split in each half-cycle by a centered pulse
    // whose width grows from 0 (50% square) up to 0.30 of the full cycle (60% of each half-cycle).
    const float w = std::clamp(notchWidth, 0.0f, 0.30f);
    if (w < 0.004f) {
        float y = (phase < 0.5f) ? 1.0f : -1.0f;
        // Band-limit transitions at 0.0 and 0.5
        auto blep = [](float t, float dt) -> float {
            if (t < dt) {
                const float x = t / dt;
                return x + x - x * x - 1.0f;
            }
            if (t > 1.0f - dt) {
                const float x = (t - 1.0f) / dt;
                return x * x + x + x + 1.0f;
            }
            return 0.0f;
        };
        y += blep(phase, inc);
        float p2 = phase + 0.5f;
        if (p2 >= 1.0f) p2 -= 1.0f;
        y -= blep(p2, inc);
        return y;
    }

    const float e1 = 0.25f - 0.5f * w;
    const float e2 = 0.25f + 0.5f * w;
    const float e3 = 0.75f - 0.5f * w;
    const float e4 = 0.75f + 0.5f * w;

    float y = 1.0f;
    if (phase < e1) y = 1.0f;
    else if (phase < e2) y = -1.0f;
    else if (phase < 0.5f) y = 1.0f;
    else if (phase < e3) y = -1.0f;
    else if (phase < e4) y = 1.0f;
    else y = -1.0f;

    auto edgeBlep = [&](float edge, float dir) {
        float t = phase - edge;
        if (t < 0.0f) t += 1.0f;
        if (t < inc) {
            const float x = t / inc;
            y += dir * (x + x - x * x - 1.0f);
        } else if (t > 1.0f - inc) {
            const float x = (t - 1.0f) / inc;
            y += dir * (x * x + x + x + 1.0f);
        }
    };

    // Transitions: 0.0 (+2), e1 (-2), e2 (+2), 0.5 (-2), e3 (+2), e4 (-2)
    edgeBlep(0.0f, +1.0f);
    edgeBlep(e1,   -1.0f);
    edgeBlep(e2,   +1.0f);
    edgeBlep(0.5f, -1.0f);
    edgeBlep(e3,   +1.0f);
    edgeBlep(e4,   -1.0f);
    return y;
}

inline float evalSplitPulseRaw(float phase, float notchWidth) noexcept
{
    const float w = std::clamp(notchWidth, 0.0f, 0.30f);
    if (w < 0.004f) {
        return (phase < 0.5f) ? 1.0f : -1.0f;
    }
    const float e1 = 0.25f - 0.5f * w;
    const float e2 = 0.25f + 0.5f * w;
    const float e3 = 0.75f - 0.5f * w;
    const float e4 = 0.75f + 0.5f * w;
    if (phase < e1) return 1.0f;
    if (phase < e2) return -1.0f;
    if (phase < 0.5f) return 1.0f;
    if (phase < e3) return -1.0f;
    if (phase < e4) return 1.0f;
    return -1.0f;
}

} // namespace

ChordMemory::ChordMemory()
{
    // Initialize musical diatonic triads/7ths across the 12 pitch classes for PolyChord
    constexpr int8_t kDefaults[12][4] = {
        {0, 4, 7, 11}, // C maj7
        {0, 4, 7, 10}, // C# 7
        {0, 3, 7, 10}, // D min7
        {0, 4, 7, 11}, // Eb maj7
        {0, 3, 7, 10}, // E min7
        {0, 4, 7, 11}, // F maj7
        {0, 3, 6, 10}, // F# m7b5
        {0, 4, 7, 10}, // G 7
        {0, 4, 7, 11}, // Ab maj7
        {0, 3, 7, 10}, // A min7
        {0, 4, 7, 10}, // Bb 7
        {0, 3, 7, 10}, // B min7
    };
    for (int pc = 0; pc < 12; ++pc) {
        polyCounts[static_cast<size_t>(pc)] = 4;
        polyIntervals[static_cast<size_t>(pc)].fill(0);
        for (int k = 0; k < 4; ++k) {
            polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)] = kDefaults[pc][k];
        }
    }
}

Dm12Engine::Dm12Engine()
{
    program_ = Dm12Program::initProgram();
    for (int i = 0; i < MAX_VOICES; ++i) {
        auto &v = voices_[static_cast<size_t>(i)];
        v.rng = 0x13579BDFu + static_cast<uint32_t>(i) * 0x9E3779B9u;
        v.lfo1.rng = 0x2468ACE1u + static_cast<uint32_t>(i) * 0x45D9F3Bu;
        v.lfo2.rng = 0x7654321Fu + static_cast<uint32_t>(i) * 0x27D4EB2Du;
        v.driftPhase1 = static_cast<float>(i) * 0.271828f;
        v.driftPhase2 = static_cast<float>(i) * 0.618034f;
    }
}

void Dm12Engine::prepare(double sampleRate, int /*maxBlockSize*/)
{
    sampleRate_ = (sampleRate > 8000.0 && sampleRate <= 384000.0) ? sampleRate : 48000.0;
    invSampleRate_ = static_cast<float>(1.0 / sampleRate_);
    reset();
}

void Dm12Engine::reset()
{
    for (auto &v : voices_) {
        v.active = false;
        v.gate = false;
        v.sustained = false;
        v.arpOwned = false;
        v.env1 = EnvState{};
        v.env2 = EnvState{};
        v.env3 = EnvState{};
        v.vcf.reset();
        v.stealFade = 1.0f;
        v.lastLevel = 0.0f;
    }
    heldKeyCount_ = 0;
    arpHeldCount_ = 0;
    arpSeqCount_ = 0;
    arpPlayingCount_ = 0;
    arpSeqPos_ = 0;
    arpPatternPos_ = 0;
    arpStepTimer_ = 0.0;
    arpGateTimer_ = 0.0;
    seqStep_ = 0;
    seqPhaseSamples_ = 0.0;
    seqTargetVal_ = 0.0f;
    seqCurrentVal_ = 0.0f;
    seqStoppedOneShot_ = false;
    sustainDown_ = false;
    hpfStateL_ = hpfStateR_ = 0.0f;
    boostStateL_ = boostStateR_ = 0.0f;
    dcInL_ = dcOutL_ = dcInR_ = dcOutR_ = 0.0f;
    pinkB0_ = pinkB1_ = pinkB2_ = 0.0f;
    telemetry_ = Telemetry{};
}

void Dm12Engine::loadProgram(const Dm12Program &program)
{
    const bool arpWasOn = program_.get(P_ARP_ON) != 0;
    program_ = program;
    if (arpWasOn && program_.get(P_ARP_ON) == 0) {
        stopArpActiveNotes();
    }
    seqStep_ = 0;
    seqPhaseSamples_ = 0.0;
    seqStoppedOneShot_ = false;
}

void Dm12Engine::setParam(int offset, uint8_t value) noexcept
{
    if (offset < 0 || offset >= RAW_PROGRAM_SIZE) {
        return;
    }
    const uint8_t prev = program_.get(offset);
    program_.set(offset, value);

    if (offset == P_ARP_ON && prev != 0 && value == 0) {
        stopArpActiveNotes();
        arpHeldCount_ = 0;
        arpSeqCount_ = 0;
    }
    if (offset == P_ARP_HOLD && prev != 0 && value == 0 && heldKeyCount_ == 0) {
        stopArpActiveNotes();
        arpHeldCount_ = 0;
        arpSeqCount_ = 0;
    }
    if (offset == P_ARP_MODE || offset == P_ARP_OCTAVES) {
        rebuildArpSequence();
    }
}

void Dm12Engine::setMasterVolume(float norm01) noexcept
{
    masterVolume_ = std::clamp(norm01, 0.0f, 1.0f);
}

void Dm12Engine::setOctaveShift(int octaves) noexcept
{
    octaveShift_ = std::clamp(octaves, -2, 2);
}

void Dm12Engine::setHostTempo(double bpm, bool hostPlaying) noexcept
{
    if (bpm >= 20.0 && bpm <= 300.0) {
        hostBpm_ = bpm;
    }
    hostPlaying_ = hostPlaying;
}

double Dm12Engine::effectiveBpm() const noexcept
{
    if (hostPlaying_ && hostBpm_ >= 20.0) {
        return hostBpm_;
    }
    return 20.0 + static_cast<double>(program_.get(P_ARP_RATE));
}

void Dm12Engine::tapTempo(double deltaSeconds) noexcept
{
    if (deltaSeconds < 0.21 || deltaSeconds > 3.0) {
        return;
    }
    const int bpm = std::clamp(static_cast<int>(std::lround(60.0 / deltaSeconds)), 20, 275);
    program_.set(P_ARP_RATE, static_cast<uint8_t>(bpm - 20));
}

void Dm12Engine::learnChordFromHeldNotes() noexcept
{
    if (heldKeyCount_ <= 0) {
        return;
    }
    int minNote = heldKeys_[0];
    for (int i = 1; i < heldKeyCount_; ++i) {
        minNote = std::min(minNote, heldKeys_[static_cast<size_t>(i)]);
    }
    const int count = std::min(heldKeyCount_, MAX_CHORD_NOTES);
    std::array<int8_t, MAX_CHORD_NOTES> intervals{};
    for (int i = 0; i < count; ++i) {
        intervals[static_cast<size_t>(i)] = static_cast<int8_t>(
            std::clamp(heldKeys_[static_cast<size_t>(i)] - minNote, -36, 36));
    }
    std::sort(intervals.begin(), intervals.begin() + count);

    if (chordMem_.polyChordEnabled) {
        const int pc = ((minNote % 12) + 12) % 12;
        chordMem_.polyCounts[static_cast<size_t>(pc)] = count;
        chordMem_.polyIntervals[static_cast<size_t>(pc)] = intervals;
        return;
    }
    chordMem_.chordCount = count;
    chordMem_.chordIntervals = intervals;
}

int Dm12Engine::maxVoiceLimitForMode() const noexcept
{
    switch (program_.get(P_POLY_MODE)) {
        case POLY_6:    return 6;
        case POLY_8:    return 8;
        case POLY_MONO: return 1;
        case POLY_MONO2: return 2;
        case POLY_MONO3: return 3;
        case POLY_MONO4: return 4;
        case POLY_MONO6: return 6;
        default:        return MAX_VOICES; // Full 36-voice pool for Poly & Unison 2..12!
    }
}

int Dm12Engine::unisonCountForMode() const noexcept
{
    switch (program_.get(P_POLY_MODE)) {
        case POLY_UNI2:
        case POLY_MONO2: return 2;
        case POLY_UNI3:
        case POLY_MONO3: return 3;
        case POLY_UNI4:
        case POLY_MONO4: return 4;
        case POLY_UNI6:
        case POLY_MONO6: return 6;
        case POLY_UNI12: return 12;
        default:         return 1;
    }
}

bool Dm12Engine::isMonoMode() const noexcept
{
    const uint8_t m = program_.get(P_POLY_MODE);
    return m >= POLY_MONO && m <= POLY_MONO6;
}

int Dm12Engine::allocateVoiceSlot(int maxVoices)
{
    const int limit = std::clamp(maxVoices, 1, MAX_VOICES);

    // 1. Free inactive voice
    for (int i = 0; i < limit; ++i) {
        if (!voices_[static_cast<size_t>(i)].active) {
            return i;
        }
    }

    // 2. Steal quietest / oldest releasing voice
    int bestRel = -1;
    float lowestRelLvl = 1e9f;
    for (int i = 0; i < limit; ++i) {
        const auto &v = voices_[static_cast<size_t>(i)];
        if (!v.gate && v.env1.level < lowestRelLvl) {
            lowestRelLvl = v.env1.level;
            bestRel = i;
        }
    }
    if (bestRel >= 0) {
        return bestRel;
    }

    // 3. Steal oldest voice respecting priority
    int best = 0;
    uint64_t oldestAge = voices_[0].age;
    for (int i = 1; i < limit; ++i) {
        if (voices_[static_cast<size_t>(i)].age < oldestAge) {
            oldestAge = voices_[static_cast<size_t>(i)].age;
            best = i;
        }
    }
    return best;
}

void Dm12Engine::triggerEnvelope(EnvState &env, bool hardReset) noexcept
{
    env.stage = EnvState::Attack;
    env.stagePhase = 0.0f;
    env.sustainElapsed = 0.0f;
    if (hardReset) {
        env.level = 0.0f;
        env.startLevel = 0.0f;
    } else {
        env.startLevel = env.level;
    }
}

void Dm12Engine::triggerNoteDirect(int midiNote, float velocity01, int sourceKey, bool arpOwned)
{
    const int clampedNote = std::clamp(midiNote, 0, 127);
    const float vel = std::clamp(velocity01, 0.01f, 1.0f);
    const int uniCount = unisonCountForMode();
    const int maxLimit = maxVoiceLimitForMode();
    const bool mono = isMonoMode();
    const uint8_t envTrig = program_.get(P_ENV_TRIG_MODE); // 0=Mono,1=ReTrig,2=Legato,3=OneShot
    const uint8_t portaMode = program_.get(P_PORTA_MODE);
    const bool keyReset = program_.get(P_OSC_KEY_RESET) != 0;

    // Control sequencer KeySync / Key&Loop trigger
    if (program_.get(P_SEQ_ENABLE) != 0 && program_.get(P_SEQ_KEY_LOOP) != 0) {
        seqStep_ = 0;
        seqPhaseSamples_ = 0.0;
        seqStoppedOneShot_ = false;
    }

    bool anyGateHeld = false;
    for (int i = 0; i < maxLimit; ++i) {
        if (voices_[static_cast<size_t>(i)].active && voices_[static_cast<size_t>(i)].gate) {
            anyGateHeld = true;
            break;
        }
    }

    const float prevNoteFloat = static_cast<float>(lastTriggeredNote_);
    const bool fingeredMode = (portaMode == 1 || portaMode == 3 || portaMode == 5);
    const float fixedOffset = portaFixedOffsetSemitones(portaMode);

    auto initVoice = [&](int slot, int uniIdx, bool isLegatoReuse) {
        auto &v = voices_[static_cast<size_t>(slot)];
        const bool wasActive = v.active;
        v.active = true;
        v.gate = true;
        v.sustained = false;
        v.arpOwned = arpOwned;
        v.midiNote = clampedNote;
        v.sourceKey = sourceKey;
        v.unisonIndex = uniIdx;
        v.unisonCount = uniCount;
        v.age = ++voiceAgeCounter_;
        v.velocity = vel;
        v.targetNote = static_cast<float>(clampedNote);

        if (fixedOffset != 0.0f) {
            v.currentNote1 = v.targetNote + fixedOffset;
            v.currentNote2 = v.targetNote + fixedOffset;
            v.portaStartNote = v.currentNote1;
        } else if (program_.get(P_PORTA_TIME) > 0 && (!fingeredMode || anyGateHeld || isLegatoReuse)) {
            if (!isLegatoReuse) {
                v.currentNote1 = prevNoteFloat;
                v.currentNote2 = prevNoteFloat;
            }
            v.portaStartNote = v.currentNote1;
        } else {
            v.currentNote1 = v.targetNote;
            v.currentNote2 = v.targetNote;
            v.portaStartNote = v.targetNote;
        }

        if (!isLegatoReuse) {
            if (keyReset || !wasActive) {
                v.osc1Phase = keyReset ? 0.0f : static_cast<float>(uniIdx) / static_cast<float>(std::max(1, uniCount));
                v.osc2Phase = keyReset ? 0.0f : std::fmod(v.osc1Phase + 0.37f, 1.0f);
            }
            if (wasActive && v.env1.level > 0.02f) {
                v.stealFade = 0.0f; // smooth ~1.5 ms cross-in on voice steal
            } else {
                v.stealFade = 1.0f;
                v.vcf.reset();
            }
        }

        // LFO key sync & fade-in
        if (program_.get(P_LFO1_KEY_SYNC) != 0) {
            v.lfo1.phase = 0.0f;
            v.lfo1.fadeGain = (program_.get(P_LFO1_DELAY) > 0) ? 0.0f : 1.0f;
        } else if (!wasActive) {
            v.lfo1.fadeGain = (program_.get(P_LFO1_DELAY) > 0) ? 0.0f : 1.0f;
        }
        if (program_.get(P_LFO2_KEY_SYNC) != 0) {
            v.lfo2.phase = 0.0f;
            v.lfo2.fadeGain = (program_.get(P_LFO2_DELAY) > 0) ? 0.0f : 1.0f;
        } else if (!wasActive) {
            v.lfo2.fadeGain = (program_.get(P_LFO2_DELAY) > 0) ? 0.0f : 1.0f;
        }

        // Envelope trigger logic
        const bool skipRetrig = isLegatoReuse && (envTrig == 0 || envTrig == 2);
        if (!skipRetrig) {
            const bool hardReset = (!wasActive) || (envTrig == 1 && !isLegatoReuse);
            triggerEnvelope(v.env1, hardReset && !wasActive);
            triggerEnvelope(v.env2, hardReset && !wasActive);
            triggerEnvelope(v.env3, hardReset && !wasActive);
        }
    };

    if (mono) {
        // Mono / Mono-2..6 always occupy voices 0..uniCount-1
        for (int u = 0; u < uniCount; ++u) {
            const bool legato = voices_[static_cast<size_t>(u)].active && voices_[static_cast<size_t>(u)].gate;
            initVoice(u, u, legato);
        }
        // Silence any voices above uniCount
        for (int i = uniCount; i < MAX_VOICES; ++i) {
            voices_[static_cast<size_t>(i)].gate = false;
        }
        lastTriggeredNote_ = clampedNote;
        return;
    }

    // Poly / Unison: retrigger same-note unison voices cleanly or allocate fresh slots
    int reused = 0;
    for (int i = 0; i < maxLimit && reused < uniCount; ++i) {
        auto &v = voices_[static_cast<size_t>(i)];
        if (v.active && v.midiNote == clampedNote && v.arpOwned == arpOwned) {
            initVoice(i, reused, false);
            ++reused;
        }
    }
    for (int u = reused; u < uniCount; ++u) {
        const int slot = allocateVoiceSlot(maxLimit);
        initVoice(slot, u, false);
    }
    lastTriggeredNote_ = clampedNote;
}

void Dm12Engine::releaseNoteDirect(int midiNote, float releaseVel01, bool arpOwned)
{
    const float rvel = std::clamp(releaseVel01, 0.0f, 1.0f);
    for (auto &v : voices_) {
        if (!v.active || !v.gate) {
            continue;
        }
        if (v.midiNote == midiNote && v.arpOwned == arpOwned) {
            v.releaseVel = rvel;
            if (sustainDown_ && !arpOwned) {
                v.sustained = true;
            } else {
                v.gate = false;
                if (program_.get(P_ENV_TRIG_MODE) != 3) { // One-shot completes full cycle
                    v.env1.stage = EnvState::Release;
                    v.env1.stagePhase = 0.0f;
                    v.env1.startLevel = v.env1.level;
                    v.env2.stage = EnvState::Release;
                    v.env2.stagePhase = 0.0f;
                    v.env2.startLevel = v.env2.level;
                    v.env3.stage = EnvState::Release;
                    v.env3.stagePhase = 0.0f;
                    v.env3.startLevel = v.env3.level;
                }
            }
        }
    }
}

void Dm12Engine::noteOn(int midiNote, float velocity01)
{
    const int shiftedNote = std::clamp(midiNote + octaveShift_ * 12, 0, 127);
    const float vel = std::clamp(velocity01, 0.01f, 1.0f);

    // Track physical held keys
    bool exists = false;
    for (int i = 0; i < heldKeyCount_; ++i) {
        if (heldKeys_[static_cast<size_t>(i)] == shiftedNote) {
            heldKeyVels_[static_cast<size_t>(i)] = vel;
            exists = true;
            break;
        }
    }
    if (!exists && heldKeyCount_ < static_cast<int>(heldKeys_.size())) {
        heldKeys_[static_cast<size_t>(heldKeyCount_)] = shiftedNote;
        heldKeyVels_[static_cast<size_t>(heldKeyCount_)] = vel;
        ++heldKeyCount_;
    }

    // Expand Chord / PolyChord notes
    std::array<int, MAX_CHORD_NOTES> notes{};
    int noteCount = 0;
    if (chordMem_.polyChordEnabled) {
        const int pc = ((shiftedNote % 12) + 12) % 12;
        const int cnt = std::clamp(chordMem_.polyCounts[static_cast<size_t>(pc)], 1, MAX_CHORD_NOTES);
        for (int k = 0; k < cnt; ++k) {
            const int n = shiftedNote + static_cast<int>(chordMem_.polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)]);
            if (n >= 0 && n <= 127) {
                notes[static_cast<size_t>(noteCount++)] = n;
            }
        }
    } else if (chordMem_.chordEnabled) {
        const int cnt = std::clamp(chordMem_.chordCount, 1, MAX_CHORD_NOTES);
        for (int k = 0; k < cnt; ++k) {
            const int n = shiftedNote + static_cast<int>(chordMem_.chordIntervals[static_cast<size_t>(k)]);
            if (n >= 0 && n <= 127) {
                notes[static_cast<size_t>(noteCount++)] = n;
            }
        }
    } else {
        notes[0] = shiftedNote;
        noteCount = 1;
    }

    // Route through Arpeggiator if enabled
    if (program_.get(P_ARP_ON) != 0) {
        // If Hold was latching old notes and this is a fresh press with no keys held before, clear old latched set
        if (program_.get(P_ARP_HOLD) != 0 && heldKeyCount_ == 1) {
            arpHeldCount_ = 0;
        }
        const bool wasEmpty = (arpHeldCount_ == 0);
        for (int k = 0; k < noteCount; ++k) {
            const int n = notes[static_cast<size_t>(k)];
            bool dup = false;
            for (int j = 0; j < arpHeldCount_; ++j) {
                if (arpHeldNotes_[static_cast<size_t>(j)] == n) {
                    arpHeldVels_[static_cast<size_t>(j)] = vel;
                    dup = true;
                    break;
                }
            }
            if (!dup && arpHeldCount_ < static_cast<int>(arpHeldNotes_.size())) {
                arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = n;
                arpHeldVels_[static_cast<size_t>(arpHeldCount_)] = vel;
                ++arpHeldCount_;
            }
        }
        rebuildArpSequence();
        if (wasEmpty && program_.get(P_ARP_KEY_SYNC) != 0) {
            arpSeqPos_ = 0;
            arpPatternPos_ = 0;
            arpStepTimer_ = 0.0; // trigger immediately on first sample!
        }
        return;
    }

    for (int k = 0; k < noteCount; ++k) {
        triggerNoteDirect(notes[static_cast<size_t>(k)], vel, shiftedNote, false);
    }
}

void Dm12Engine::noteOff(int midiNote, float releaseVel01)
{
    const int shiftedNote = std::clamp(midiNote + octaveShift_ * 12, 0, 127);

    // Remove from heldKeys_
    for (int i = 0; i < heldKeyCount_; ++i) {
        if (heldKeys_[static_cast<size_t>(i)] == shiftedNote) {
            for (int j = i + 1; j < heldKeyCount_; ++j) {
                heldKeys_[static_cast<size_t>(j - 1)] = heldKeys_[static_cast<size_t>(j)];
                heldKeyVels_[static_cast<size_t>(j - 1)] = heldKeyVels_[static_cast<size_t>(j)];
            }
            --heldKeyCount_;
            break;
        }
    }

    if (program_.get(P_ARP_ON) != 0) {
        if (program_.get(P_ARP_HOLD) == 0 && !sustainDown_) {
            // Rebuild arpHeldNotes_ from remaining held keys
            arpHeldCount_ = 0;
            for (int h = 0; h < heldKeyCount_; ++h) {
                const int base = heldKeys_[static_cast<size_t>(h)];
                const float v = heldKeyVels_[static_cast<size_t>(h)];
                if (chordMem_.polyChordEnabled) {
                    const int pc = ((base % 12) + 12) % 12;
                    const int cnt = std::clamp(chordMem_.polyCounts[static_cast<size_t>(pc)], 1, MAX_CHORD_NOTES);
                    for (int k = 0; k < cnt && arpHeldCount_ < 32; ++k) {
                        const int n = base + chordMem_.polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)];
                        if (n >= 0 && n <= 127) {
                            arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = n;
                            arpHeldVels_[static_cast<size_t>(arpHeldCount_++)] = v;
                        }
                    }
                } else if (chordMem_.chordEnabled) {
                    const int cnt = std::clamp(chordMem_.chordCount, 1, MAX_CHORD_NOTES);
                    for (int k = 0; k < cnt && arpHeldCount_ < 32; ++k) {
                        const int n = base + chordMem_.chordIntervals[static_cast<size_t>(k)];
                        if (n >= 0 && n <= 127) {
                            arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = n;
                            arpHeldVels_[static_cast<size_t>(arpHeldCount_++)] = v;
                        }
                    }
                } else if (arpHeldCount_ < 32) {
                    arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = base;
                    arpHeldVels_[static_cast<size_t>(arpHeldCount_++)] = v;
                }
            }
            rebuildArpSequence();
            if (arpHeldCount_ == 0) {
                stopArpActiveNotes();
            }
        }
        return;
    }

    // Mono voice priority recovery when a higher/lower/earlier key is still held
    if (isMonoMode() && heldKeyCount_ > 0 && !sustainDown_) {
        const uint8_t prio = program_.get(P_VOICE_PRIORITY);
        int chosenIdx = heldKeyCount_ - 1; // Last
        if (prio == 0) { // Lowest
            for (int i = 0; i < heldKeyCount_; ++i) {
                if (heldKeys_[static_cast<size_t>(i)] < heldKeys_[static_cast<size_t>(chosenIdx)]) {
                    chosenIdx = i;
                }
            }
        } else if (prio == 1) { // Highest
            for (int i = 0; i < heldKeyCount_; ++i) {
                if (heldKeys_[static_cast<size_t>(i)] > heldKeys_[static_cast<size_t>(chosenIdx)]) {
                    chosenIdx = i;
                }
            }
        }
        triggerNoteDirect(heldKeys_[static_cast<size_t>(chosenIdx)],
                          heldKeyVels_[static_cast<size_t>(chosenIdx)],
                          heldKeys_[static_cast<size_t>(chosenIdx)], false);
        return;
    }

    // Release all voices triggered by this source key
    for (auto &v : voices_) {
        if (v.active && v.gate && !v.arpOwned && v.sourceKey == shiftedNote) {
            releaseNoteDirect(v.midiNote, releaseVel01, false);
        }
    }
}

void Dm12Engine::allNotesOff()
{
    heldKeyCount_ = 0;
    sustainDown_ = false;
    stopArpActiveNotes();
    arpHeldCount_ = 0;
    arpSeqCount_ = 0;
    for (auto &v : voices_) {
        if (v.active && v.gate) {
            v.gate = false;
            v.sustained = false;
            v.env1.stage = EnvState::Release;
            v.env1.stagePhase = 0.0f;
            v.env1.startLevel = v.env1.level;
            v.env2.stage = EnvState::Release;
            v.env2.stagePhase = 0.0f;
            v.env2.startLevel = v.env2.level;
            v.env3.stage = EnvState::Release;
            v.env3.stagePhase = 0.0f;
            v.env3.startLevel = v.env3.level;
        }
    }
}

void Dm12Engine::panic()
{
    reset();
}

void Dm12Engine::setPitchWheel(float bipolarMinus1To1) noexcept
{
    pitchWheel_ = std::clamp(bipolarMinus1To1, -1.0f, 1.0f);
}

void Dm12Engine::setModWheel(float norm01) noexcept
{
    modWheel_ = std::clamp(norm01, 0.0f, 1.0f);
}

void Dm12Engine::setAftertouch(float norm01) noexcept
{
    aftertouch_ = std::clamp(norm01, 0.0f, 1.0f);
}

void Dm12Engine::setSustainPedal(bool down)
{
    if (sustainDown_ == down) {
        return;
    }
    sustainDown_ = down;
    if (!down) {
        for (auto &v : voices_) {
            if (v.active && v.sustained) {
                v.sustained = false;
                v.gate = false;
                v.env1.stage = EnvState::Release;
                v.env1.stagePhase = 0.0f;
                v.env1.startLevel = v.env1.level;
                v.env2.stage = EnvState::Release;
                v.env2.stagePhase = 0.0f;
                v.env2.startLevel = v.env2.level;
                v.env3.stage = EnvState::Release;
                v.env3.stagePhase = 0.0f;
                v.env3.startLevel = v.env3.level;
            }
        }
        if (program_.get(P_ARP_ON) != 0 && program_.get(P_ARP_HOLD) == 0 && heldKeyCount_ == 0) {
            stopArpActiveNotes();
            arpHeldCount_ = 0;
            arpSeqCount_ = 0;
        }
    }
}

void Dm12Engine::handleMidiCc(int cc, int value)
{
    const int val = std::clamp(value, 0, 127);
    const float norm = static_cast<float>(val) / 127.0f;
    const uint8_t scaled255 = static_cast<uint8_t>((val * 255 + 63) / 127);

    switch (cc) {
        case 1:   setModWheel(norm); return;
        case 2:   breathCtrl_ = norm; return;
        case 4:   footCtrl_ = norm; return;
        case 5:   setParam(P_PORTA_TIME, scaled255); return;
        case 7:   setMasterVolume(norm); return;
        case 11:  expression_ = norm; return;
        case 64:  setSustainPedal(val >= 64); return;
        case 71:  setParam(P_VCF_RES, scaled255); return;
        case 72:  setParam(P_ENV1_R, scaled255); return;
        case 73:  setParam(P_ENV1_A, scaled255); return;
        case 74:  setParam(P_VCF_FREQ, scaled255); return;
        case 98:  nrpnLsb_ = val; return;
        case 99:  nrpnMsb_ = val; return;
        case 6: { // NRPN Data Entry MSB
            nrpnDataMsb_ = val;
            if (nrpnMsb_ >= 0 && nrpnLsb_ >= 0) {
                const int paramId = (nrpnMsb_ << 7) | nrpnLsb_;
                if (paramId >= 0 && paramId < RAW_PROGRAM_SIZE) {
                    const auto &meta = paramMeta(paramId);
                    if (meta.maxVal <= 127 && !meta.isSignedInt8) {
                        setParam(paramId, static_cast<uint8_t>(std::clamp(val, meta.minVal, meta.maxVal)));
                    } else if (meta.isSignedInt8) {
                        setParam(paramId, static_cast<uint8_t>(static_cast<int8_t>(std::clamp(val - 24, -24, 24))));
                    }
                }
            }
            return;
        }
        case 38: { // NRPN Data Entry LSB (14-bit value = MSB*128 + LSB, clamped to 0..255)
            if (nrpnMsb_ >= 0 && nrpnLsb_ >= 0) {
                const int paramId = (nrpnMsb_ << 7) | nrpnLsb_;
                if (paramId >= 0 && paramId < RAW_PROGRAM_SIZE) {
                    const int full14 = (nrpnDataMsb_ << 7) | val;
                    setParam(paramId, static_cast<uint8_t>(std::clamp(full14, 0, 255)));
                }
            }
            return;
        }
        case 115: ccX_ = norm; return;
        case 116: ccY_ = norm; return;
        case 117: ccZ_ = norm; return;
        case 120: panic(); return;
        case 121:
            pitchWheel_ = 0.0f;
            modWheel_ = 0.0f;
            aftertouch_ = 0.0f;
            footCtrl_ = 0.0f;
            breathCtrl_ = 0.0f;
            expression_ = 1.0f;
            setSustainPedal(false);
            return;
        case 123: allNotesOff(); return;
        default: break;
    }
}

float Dm12Engine::polyBlep(float t, float dt) noexcept
{
    if (dt <= 0.0f) {
        return 0.0f;
    }
    if (t < dt) {
        const float x = t / dt;
        return x + x - x * x - 1.0f;
    }
    if (t > 1.0f - dt) {
        const float x = (t - 1.0f) / dt;
        return x * x + x + x + 1.0f;
    }
    return 0.0f;
}

float Dm12Engine::warpCurve(float t, float curveNorm) noexcept
{
    // curveNorm in [-1, +1]: 0 = linear, -1 = concave exponential (slow start, fast end),
    // +1 = convex reverse-exponential (fast punchy start, slow tail).
    const float u = std::clamp(t, 0.0f, 1.0f);
    const float c = std::clamp(curveNorm, -1.0f, 1.0f);
    if (std::abs(c) < 0.01f) {
        return u;
    }
    // Smooth rational Bezier-like warp (fast, exact endpoints 0 and 1, monotonic)
    const float k = c * 3.8f;
    if (k > 0.0f) {
        return (1.0f + k) * u / (1.0f + k * u);
    }
    const float ak = -k;
    return u / (1.0f + ak * (1.0f - u));
}

float Dm12Engine::advanceEnvelope(EnvState &env, int envIdx, bool gate, float dt,
                                  const ModAccum &mod, float paramDrift) noexcept
{
    const int base = P_ENV1_A + envIdx * 9;
    const float aNorm = std::clamp(static_cast<float>(program_.get(base + 0)) / 255.0f + mod.envA[envIdx] + paramDrift * 0.04f, 0.0f, 1.0f);
    const float dNorm = std::clamp(static_cast<float>(program_.get(base + 1)) / 255.0f + mod.envD[envIdx] + paramDrift * 0.04f, 0.0f, 1.0f);
    const float sNorm = std::clamp(static_cast<float>(program_.get(base + 2)) / 255.0f + mod.envS[envIdx], 0.0f, 1.0f);
    const float rNorm = std::clamp(static_cast<float>(program_.get(base + 3)) / 255.0f + mod.envR[envIdx], 0.0f, 1.0f);

    const float aCurve = std::clamp((static_cast<float>(program_.get(base + 5)) - 128.0f) / 127.0f + mod.envAC[envIdx], -1.0f, 1.0f);
    const float dCurve = std::clamp((static_cast<float>(program_.get(base + 6)) - 128.0f) / 127.0f + mod.envDC[envIdx], -1.0f, 1.0f);
    const float sCurve = std::clamp((static_cast<float>(program_.get(base + 7)) - 128.0f) / 127.0f + mod.envSC[envIdx], -1.0f, 1.0f);
    const float rCurve = std::clamp((static_cast<float>(program_.get(base + 8)) - 128.0f) / 127.0f + mod.envRC[envIdx], -1.0f, 1.0f);

    const uint8_t trigSrc = program_.get(base + 4); // 0=Key,1=LFO1,2=LFO2,3=Loop,4=CtrlSeq

    if (env.stage == EnvState::Idle) {
        env.level = 0.0f;
        return 0.0f;
    }

    if (env.stage == EnvState::Attack) {
        const float dur = envTimeSec(aNorm, 0.0012f, 12.0f);
        env.stagePhase += dt / dur;
        if (env.stagePhase >= 1.0f) {
            env.level = 1.0f;
            env.stage = EnvState::Decay;
            env.stagePhase = 0.0f;
            env.startLevel = 1.0f;
        } else {
            const float w = warpCurve(env.stagePhase, aCurve);
            env.level = env.startLevel + (1.0f - env.startLevel) * w;
        }
        return env.level;
    }

    if (env.stage == EnvState::Decay) {
        const float dur = envTimeSec(dNorm, 0.002f, 16.0f);
        env.stagePhase += dt / dur;
        if (env.stagePhase >= 1.0f) {
            env.level = sNorm;
            if (trigSrc == 3 && gate) { // Loop mode
                env.stage = EnvState::Attack;
                env.stagePhase = 0.0f;
                env.startLevel = env.level;
            } else if (!gate && program_.get(P_ENV_TRIG_MODE) == 3) { // One-Shot proceeds directly to Release
                env.stage = EnvState::Release;
                env.stagePhase = 0.0f;
                env.startLevel = env.level;
            } else {
                env.stage = EnvState::Sustain;
                env.stagePhase = 0.0f;
                env.sustainElapsed = 0.0f;
            }
        } else {
            // Note: For Decay, positive curve makes decay drop faster initially (exponential punch),
            // negative curve holds high then drops (reverse-exp).
            const float w = warpCurve(env.stagePhase, dCurve);
            env.level = env.startLevel + (sNorm - env.startLevel) * w;
        }
        return env.level;
    }

    if (env.stage == EnvState::Sustain) {
        if (!gate) {
            env.stage = EnvState::Release;
            env.stagePhase = 0.0f;
            env.startLevel = env.level;
            return env.level;
        }
        // DeepMind 12 Sustain Curve: center (0) = flat sustain; non-zero gradually slopes level
        if (std::abs(sCurve) > 0.08f) {
            env.sustainElapsed += dt;
            const float slopeRate = sCurve * 0.25f; // gentle musical rise/fall during hold
            env.level = std::clamp(env.level + slopeRate * dt, 0.0f, 1.0f);
        } else {
            env.level += (sNorm - env.level) * std::min(1.0f, dt * 80.0f);
        }
        return env.level;
    }

    // Release stage
    const float dur = envTimeSec(rNorm, 0.003f, 18.0f);
    env.stagePhase += dt / dur;
    if (env.stagePhase >= 1.0f) {
        env.level = 0.0f;
        env.stage = EnvState::Idle;
    } else {
        const float w = warpCurve(env.stagePhase, rCurve);
        env.level = env.startLevel * (1.0f - w);
    }
    return env.level;
}

float Dm12Engine::advanceLfo(LfoState &lfo, int lfoIdx, float dt, float rateMod,
                             float delayMod, float slewMod, float shapeMod) noexcept
{
    const int base = (lfoIdx == 0) ? P_LFO1_RATE : P_LFO2_RATE;
    const float rateNorm = std::clamp(static_cast<float>(program_.get(base + 0)) / 255.0f + rateMod, 0.0f, 1.0f);
    const float delayNorm = std::clamp(static_cast<float>(program_.get(base + 1)) / 255.0f + delayMod, 0.0f, 1.0f);
    const int baseShape = static_cast<int>(program_.get(base + 2));
    const int shape = std::clamp(baseShape + static_cast<int>(std::lround(shapeMod * 6.0f)), 0, NUM_LFO_SHAPES - 1);
    const bool arpSync = program_.get(base + 4) != 0;
    const float slewNorm = std::clamp(static_cast<float>(program_.get(base + 6)) / 255.0f + slewMod, 0.0f, 1.0f);

    float freqHz = 1.0f;
    if (arpSync) {
        const int divIdx = std::clamp(static_cast<int>(rateNorm * static_cast<float>(NUM_SEQ_CLOCKS - 1) + 0.5f),
                                      0, NUM_SEQ_CLOCKS - 1);
        const double beatsPerCycle = lfoSyncBeatsPerCycle(divIdx);
        const double secPerCycle = (60.0 / effectiveBpm()) * beatsPerCycle;
        freqHz = static_cast<float>(1.0 / std::max(0.01, secPerCycle));
    } else {
        freqHz = lfoRateHz(rateNorm);
    }

    lfo.prevOut = lfo.lastOut;
    lfo.phase += freqHz * dt;
    lfo.wrapped = false;
    if (lfo.phase >= 1.0f) {
        lfo.phase -= std::floor(lfo.phase);
        lfo.wrapped = true;
        lfo.shValue = lfo.shTarget;
        lfo.shTarget = randBipolar(lfo.rng);
    }

    // Delay / Fade-in ramp
    if (delayNorm <= 0.004f) {
        lfo.fadeGain = 1.0f;
    } else {
        const float fadeTime = envTimeSec(delayNorm, 0.02f, 8.0f);
        lfo.fadeGain = std::min(1.0f, lfo.fadeGain + dt / fadeTime);
    }

    float rawWave = 0.0f;
    switch (shape) {
        case LFO_SINE:    rawWave = std::sin(lfo.phase * kTwoPi); break;
        case LFO_TRI:     rawWave = (lfo.phase < 0.25f) ? (lfo.phase * 4.0f)
                                  : (lfo.phase < 0.75f) ? (2.0f - lfo.phase * 4.0f)
                                                        : (lfo.phase * 4.0f - 4.0f); break;
        case LFO_SQUARE:  rawWave = (lfo.phase < 0.5f) ? 1.0f : -1.0f; break;
        case LFO_RAMP_UP: rawWave = 2.0f * lfo.phase - 1.0f; break;
        case LFO_RAMP_DN: rawWave = 1.0f - 2.0f * lfo.phase; break;
        case LFO_SH:      rawWave = lfo.shValue; break;
        case LFO_SG:      rawWave = lfo.shValue + (lfo.shTarget - lfo.shValue) * lfo.phase; break;
        default:          rawWave = std::sin(lfo.phase * kTwoPi); break;
    }

    if (slewNorm > 0.005f) {
        const float slewTau = 0.001f + slewNorm * slewNorm * 0.45f;
        const float coeff = 1.0f - std::exp(-dt / slewTau);
        lfo.slewState += (rawWave - lfo.slewState) * coeff;
        rawWave = lfo.slewState;
    } else {
        lfo.slewState = rawWave;
    }

    lfo.lastOut = rawWave * lfo.fadeGain;
    return lfo.lastOut;
}

float Dm12Engine::readModSource(const Voice &v, int src, float lfo1Val, float lfo2Val) const noexcept
{
    switch (src) {
        case MSRC_NONE:        return 0.0f;
        case MSRC_PITCH_BEND:  return pitchWheelSmooth_;
        case MSRC_MOD_WHEEL:   return modWheelSmooth_;
        case MSRC_FOOT_CTRL:   return footCtrl_;
        case MSRC_BREATH_CTRL: return breathCtrl_;
        case MSRC_PRESSURE:    return aftertouchSmooth_;
        case MSRC_LFO1:        return lfo1Val;
        case MSRC_LFO2:        return lfo2Val;
        case MSRC_ENV1:        return v.env1.level;
        case MSRC_ENV2:        return v.env2.level;
        case MSRC_ENV3:        return v.env3.level;
        case MSRC_NOTE_NUM:    return (static_cast<float>(v.midiNote) - 60.0f) / 60.0f;
        case MSRC_NOTE_VEL:    return v.velocity;
        case MSRC_CTRL_SEQ:    return seqCurrentVal_;
        case MSRC_LFO1_UNI:    return 0.5f * (lfo1Val + 1.0f);
        case MSRC_LFO2_UNI:    return 0.5f * (lfo2Val + 1.0f);
        case MSRC_LFO1_FADE:   return v.lfo1.fadeGain;
        case MSRC_LFO2_FADE:   return v.lfo2.fadeGain;
        case MSRC_NOTEOFF_VEL: return v.releaseVel;
        case MSRC_VOICE_NUM:   return static_cast<float>(&v - voices_.data()) / static_cast<float>(MAX_VOICES - 1);
        case MSRC_CC_X:        return ccX_;
        case MSRC_CC_Y:        return ccY_;
        case MSRC_CC_Z:        return ccZ_;
        case MSRC_UNI_VOICE:   return (v.unisonCount > 1)
                                    ? (2.0f * static_cast<float>(v.unisonIndex) / static_cast<float>(v.unisonCount - 1) - 1.0f)
                                    : 0.0f;
        case MSRC_EXPRESSION:  return expression_;
        default:               return 0.0f;
    }
}

void Dm12Engine::evaluateModMatrix(const Voice &v, float lfo1Val, float lfo2Val,
                                   ModAccum &out) const noexcept
{
    out = ModAccum{};
    std::array<float, NUM_MOD_SLOTS> srcVals{};
    std::array<float, NUM_MOD_SLOTS> depths{};

    // Pass 1: Read sources and compute meta-modulation targeting Mod 1..8 depths (dests 70..77)
    for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
        const int src = program_.modSource(s);
        srcVals[static_cast<size_t>(s)] = readModSource(v, src, lfo1Val, lfo2Val);
        depths[static_cast<size_t>(s)] = static_cast<float>(program_.modDepthSigned(s)) / 128.0f;
    }

    for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
        const int dst = program_.modDest(s);
        if (dst >= MDST_MOD1_DEP && dst <= MDST_MOD8_DEP) {
            const int targetSlot = dst - MDST_MOD1_DEP;
            depths[static_cast<size_t>(targetSlot)] = std::clamp(
                depths[static_cast<size_t>(targetSlot)] + srcVals[static_cast<size_t>(s)] * depths[static_cast<size_t>(s)],
                -1.5f, 1.5f);
        }
    }

    // Pass 2: Route all 8 slots to synth destinations (FX dests 78..129 cleanly ignored)
    for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
        const int src = program_.modSource(s);
        const int dst = program_.modDest(s);
        if (src == MSRC_NONE || dst == MDST_NONE) {
            continue;
        }
        if (dst >= MDST_MOD1_DEP && dst <= MDST_FX_LAST) {
            continue;
        }
        const float amt = srcVals[static_cast<size_t>(s)] * depths[static_cast<size_t>(s)];
        if (amt == 0.0f) {
            continue;
        }

        switch (dst) {
            case MDST_LFO1_RATE:  out.lfo1Rate  += amt; break;
            case MDST_LFO1_DELAY: out.lfo1Delay += amt; break;
            case MDST_LFO1_SLEW:  out.lfo1Slew  += amt; break;
            case MDST_LFO1_SHAPE: out.lfo1Shape += amt; break;
            case MDST_LFO2_RATE:  out.lfo2Rate  += amt; break;
            case MDST_LFO2_DELAY: out.lfo2Delay += amt; break;
            case MDST_LFO2_SLEW:  out.lfo2Slew  += amt; break;
            case MDST_LFO2_SHAPE: out.lfo2Shape += amt; break;
            case MDST_OSC12_PITCH: out.osc12Pitch += amt * 24.0f; break;
            case MDST_OSC1_PITCH:  out.osc1Pitch  += amt * 24.0f; break;
            case MDST_OSC2_PITCH:  out.osc2Pitch  += amt * 24.0f; break;
            case MDST_OSC1_PM_DEP: out.osc1PmDep  += amt; break;
            case MDST_PWM_DEPTH:   out.pwmDep     += amt; break;
            case MDST_TMOD_DEPTH:  out.tmodDep    += amt; break;
            case MDST_OSC2_PM_DEP: out.osc2PmDep  += amt; break;
            case MDST_PORTA_TIME:  out.portaTime  += amt; break;
            case MDST_VCF_FREQ:    out.vcfFreq    += amt; break;
            case MDST_VCF_RES:     out.vcfRes     += amt; break;
            case MDST_VCF_ENV:     out.vcfEnv     += amt; break;
            case MDST_VCF_LFO:     out.vcfLfo     += amt; break;
            case MDST_ENV_RATES:
                for (int e = 0; e < 3; ++e) {
                    out.envA[e] += amt;
                    out.envD[e] += amt;
                    out.envR[e] += amt;
                }
                break;
            case MDST_ALL_ATK: for (int e = 0; e < 3; ++e) out.envA[e] += amt; break;
            case MDST_ALL_DEC: for (int e = 0; e < 3; ++e) out.envD[e] += amt; break;
            case MDST_ALL_SUS: for (int e = 0; e < 3; ++e) out.envS[e] += amt; break;
            case MDST_ALL_REL: for (int e = 0; e < 3; ++e) out.envR[e] += amt; break;
            case MDST_ENV1_RATES: out.envA[0] += amt; out.envD[0] += amt; out.envR[0] += amt; break;
            case MDST_ENV2_RATES: out.envA[1] += amt; out.envD[1] += amt; out.envR[1] += amt; break;
            case MDST_ENV3_RATES: out.envA[2] += amt; out.envD[2] += amt; out.envR[2] += amt; break;
            case MDST_ENV1_CURVES: out.envAC[0] += amt; out.envDC[0] += amt; out.envSC[0] += amt; out.envRC[0] += amt; break;
            case MDST_ENV2_CURVES: out.envAC[1] += amt; out.envDC[1] += amt; out.envSC[1] += amt; out.envRC[1] += amt; break;
            case MDST_ENV3_CURVES: out.envAC[2] += amt; out.envDC[2] += amt; out.envSC[2] += amt; out.envRC[2] += amt; break;
            case MDST_ENV1_A:  out.envA[0]  += amt; break;
            case MDST_ENV1_D:  out.envD[0]  += amt; break;
            case MDST_ENV1_S:  out.envS[0]  += amt; break;
            case MDST_ENV1_R:  out.envR[0]  += amt; break;
            case MDST_ENV1_AC: out.envAC[0] += amt; break;
            case MDST_ENV1_DC: out.envDC[0] += amt; break;
            case MDST_ENV1_SC: out.envSC[0] += amt; break;
            case MDST_ENV1_RC: out.envRC[0] += amt; break;
            case MDST_ENV2_A:  out.envA[1]  += amt; break;
            case MDST_ENV2_D:  out.envD[1]  += amt; break;
            case MDST_ENV2_S:  out.envS[1]  += amt; break;
            case MDST_ENV2_R:  out.envR[1]  += amt; break;
            case MDST_ENV2_AC: out.envAC[1] += amt; break;
            case MDST_ENV2_DC: out.envDC[1] += amt; break;
            case MDST_ENV2_SC: out.envSC[1] += amt; break;
            case MDST_ENV2_RC: out.envRC[1] += amt; break;
            case MDST_ENV3_A:  out.envA[2]  += amt; break;
            case MDST_ENV3_D:  out.envD[2]  += amt; break;
            case MDST_ENV3_S:  out.envS[2]  += amt; break;
            case MDST_ENV3_R:  out.envR[2]  += amt; break;
            case MDST_ENV3_AC: out.envAC[2] += amt; break;
            case MDST_ENV3_DC: out.envDC[2] += amt; break;
            case MDST_ENV3_SC: out.envSC[2] += amt; break;
            case MDST_ENV3_RC: out.envRC[2] += amt; break;
            case MDST_VCA_ALL:    out.vcaAll    += amt; break;
            case MDST_VCA_ACTIVE: out.vcaActive += amt; break;
            case MDST_VCA_ENV_DEP: out.vcaEnvDep += amt; break;
            case MDST_PAN_SPREAD: out.panSpread += amt; break;
            case MDST_VCA_PAN:    out.vcaPan    += amt; break;
            case MDST_OSC2_LVL:   out.osc2Lvl   += amt; break;
            case MDST_NOISE_LVL:  out.noiseLvl  += amt; break;
            case MDST_HPF_FREQ:   out.hpfFreq   += amt; break;
            case MDST_UNI_DETUNE: out.uniDetune += amt; break;
            case MDST_OSC_DRIFT:  out.oscDrift  += amt; break;
            case MDST_PARAM_DRIFT: out.paramDrift += amt; break;
            case MDST_DRIFT_RATE: out.driftRate += amt; break;
            case MDST_ARP_GATE:   out.arpGate   += amt; break;
            case MDST_SEQ_SLEW:   out.seqSlew   += amt; break;
            case MDST_OSC12_FINE: out.osc12Fine += amt * 2.0f; break;
            case MDST_OSC1_FINE:  out.osc1Fine  += amt * 2.0f; break;
            case MDST_OSC2_FINE:  out.osc2Fine  += amt * 2.0f; break;
            default: break;
        }
    }
}

void Dm12Engine::advanceControlSequencer(float dt)
{
    seqStepPulse_ = false;
    if (program_.get(P_SEQ_ENABLE) == 0) {
        seqCurrentVal_ = 0.0f;
        return;
    }

    const int length = std::clamp(static_cast<int>(program_.get(P_SEQ_LENGTH)) + 1, 1, NUM_SEQ_STEPS);
    const double beatsPerStep = seqClockBeatsPerStep(program_.get(P_SEQ_CLOCK));
    const double baseStepSec = (60.0 / effectiveBpm()) * beatsPerStep;
    const double swingFrac = static_cast<double>(std::min<uint8_t>(program_.get(P_SEQ_SWING), 25)) / 50.0; // 0..0.5
    const double stepSec = baseStepSec * ((seqStep_ & 1) ? (1.0 - swingFrac * 0.5) : (1.0 + swingFrac * 0.5));
    const double stepSamples = std::max(64.0, stepSec * sampleRate_);

    if (!seqStoppedOneShot_) {
        seqPhaseSamples_ += static_cast<double>(dt) * sampleRate_;
        if (seqPhaseSamples_ >= stepSamples) {
            seqPhaseSamples_ -= stepSamples;
            // Advance past skip steps (raw == 0), bounded to prevent infinite loop if all steps are 0
            int attempts = 0;
            do {
                ++seqStep_;
                if (seqStep_ >= length) {
                    if (program_.get(P_SEQ_KEY_LOOP) == 1) { // KeySync one-shot
                        seqStep_ = length - 1;
                        seqStoppedOneShot_ = true;
                        break;
                    }
                    seqStep_ = 0;
                }
                ++attempts;
            } while (program_.get(P_SEQ_STEP1 + seqStep_) == 0 && attempts < length);

            const uint8_t rawStep = program_.get(P_SEQ_STEP1 + seqStep_);
            if (rawStep != 0) {
                seqTargetVal_ = (static_cast<float>(rawStep) - 128.0f) / 127.0f;
                seqStepPulse_ = true;
            }
        }
    }

    // Ensure initial step value is active even before first wrap
    if (seqPhaseSamples_ < static_cast<double>(dt) * sampleRate_ * 2.0 && !seqStoppedOneShot_) {
        const uint8_t rawStep = program_.get(P_SEQ_STEP1 + std::clamp(seqStep_, 0, length - 1));
        if (rawStep != 0) {
            seqTargetVal_ = (static_cast<float>(rawStep) - 128.0f) / 127.0f;
        }
    }

    const float slewNorm = static_cast<float>(program_.get(P_SEQ_SLEW)) / 255.0f;
    if (slewNorm < 0.01f) {
        seqCurrentVal_ = seqTargetVal_;
    } else {
        const float tau = 0.002f + slewNorm * slewNorm * 0.6f;
        const float coeff = 1.0f - std::exp(-dt / tau);
        seqCurrentVal_ += (seqTargetVal_ - seqCurrentVal_) * coeff;
    }
}

void Dm12Engine::rebuildArpSequence()
{
    arpSeqCount_ = 0;
    if (arpHeldCount_ <= 0) {
        return;
    }

    const int mode = std::clamp<int>(program_.get(P_ARP_MODE), 0, NUM_ARP_MODES - 1);
    const int octaves = std::clamp<int>(program_.get(P_ARP_OCTAVES), 0, 5) + 1;

    std::array<int, 32> base{};
    for (int i = 0; i < arpHeldCount_; ++i) {
        base[static_cast<size_t>(i)] = arpHeldNotes_[static_cast<size_t>(i)];
    }

    if (mode != 9) { // Mode 9 = AS-PLAYED preserves input order
        std::sort(base.begin(), base.begin() + arpHeldCount_);
    }

    auto pushNote = [&](int n) {
        if (arpSeqCount_ < static_cast<int>(arpSeqNotes_.size()) && n >= 0 && n <= 127) {
            arpSeqNotes_[static_cast<size_t>(arpSeqCount_++)] = n;
        }
    };

    // Expand across octaves into a sorted/ordered ladder
    std::array<int, 128> ladder{};
    int ladderLen = 0;
    for (int oct = 0; oct < octaves; ++oct) {
        for (int i = 0; i < arpHeldCount_ && ladderLen < 128; ++i) {
            const int n = base[static_cast<size_t>(i)] + oct * 12;
            if (n <= 127) {
                ladder[static_cast<size_t>(ladderLen++)] = n;
            }
        }
    }
    if (ladderLen == 0) {
        return;
    }

    switch (mode) {
        case 0: // UP
        case 8: // RAND (picks randomly at trigger time)
        case 9: // AS-PLAYED
        case 10: // CHORD (plays whole chord per step)
            for (int i = 0; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)]);
            break;
        case 1: // DOWN
            for (int i = ladderLen - 1; i >= 0; --i) pushNote(ladder[static_cast<size_t>(i)]);
            break;
        case 2: // UP-DOWN
            for (int i = 0; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)]);
            for (int i = ladderLen - 2; i >= 1; --i) pushNote(ladder[static_cast<size_t>(i)]);
            break;
        case 3: // UP-INV (2nd inversion bounce per octave)
            for (int i = 1; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)]);
            pushNote(ladder[0] + 12);
            break;
        case 4: // DOWN-INV
            pushNote(ladder[static_cast<size_t>(ladderLen - 1)] - 12);
            for (int i = ladderLen - 2; i >= 0; --i) pushNote(ladder[static_cast<size_t>(i)]);
            break;
        case 5: // UP-DN-INV
            for (int i = 1; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)]);
            pushNote(ladder[0] + 12);
            for (int i = ladderLen - 1; i >= 1; --i) pushNote(ladder[static_cast<size_t>(i)]);
            break;
        case 6: // UP-ALT (lowest alternates with rising notes)
            for (int i = 1; i < ladderLen; ++i) {
                pushNote(ladder[0]);
                pushNote(ladder[static_cast<size_t>(i)]);
            }
            if (ladderLen == 1) pushNote(ladder[0]);
            break;
        case 7: // DOWN-ALT (highest alternates with descending notes)
            for (int i = ladderLen - 2; i >= 0; --i) {
                pushNote(ladder[static_cast<size_t>(ladderLen - 1)]);
                pushNote(ladder[static_cast<size_t>(i)]);
            }
            if (ladderLen == 1) pushNote(ladder[0]);
            break;
        default:
            for (int i = 0; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)]);
            break;
    }

    if (arpSeqPos_ >= arpSeqCount_) {
        arpSeqPos_ = 0;
    }
}

void Dm12Engine::stopArpActiveNotes()
{
    for (int i = 0; i < arpPlayingCount_; ++i) {
        releaseNoteDirect(arpPlayingNotes_[static_cast<size_t>(i)], 0.5f, true);
    }
    arpPlayingCount_ = 0;
}

void Dm12Engine::advanceArpeggiator(float dt)
{
    if (program_.get(P_ARP_ON) == 0 || arpSeqCount_ <= 0) {
        telemetry_.arpRunning = false;
        return;
    }

    telemetry_.arpRunning = true;

    // Release active arp notes when gate timer expires
    if (arpPlayingCount_ > 0) {
        arpGateTimer_ -= static_cast<double>(dt);
        if (arpGateTimer_ <= 0.0) {
            stopArpActiveNotes();
        }
    }

    arpStepTimer_ -= static_cast<double>(dt);
    if (arpStepTimer_ > 0.0) {
        return;
    }

    const double beatsPerStep = arpClockBeatsPerStep(program_.get(P_ARP_CLOCK));
    const double baseSec = (60.0 / effectiveBpm()) * beatsPerStep;
    const double swingFrac = static_cast<double>(std::min<uint8_t>(program_.get(P_ARP_SWING), 25)) / 50.0;
    const double stepSec = std::max(0.012, baseSec * ((arpPatternPos_ & 1) ? (1.0 - swingFrac * 0.5) : (1.0 + swingFrac * 0.5)));
    arpStepTimer_ += stepSec;
    if (arpStepTimer_ < 0.0) {
        arpStepTimer_ = stepSec;
    }

    const int patternIdx = program_.get(P_ARP_PATTERN);
    const bool playStep = arpPatternStepActive(patternIdx, arpPatternPos_);
    telemetry_.arpCurrentStep = arpPatternPos_ & 15;
    arpPatternPos_ = (arpPatternPos_ + 1) & 31;

    stopArpActiveNotes();
    if (!playStep) {
        return;
    }

    const float gateFrac = std::clamp(0.08f + (static_cast<float>(program_.get(P_ARP_GATE)) / 255.0f) * 0.90f, 0.08f, 0.98f);
    arpGateTimer_ = stepSec * static_cast<double>(gateFrac);

    const float vel = (arpHeldCount_ > 0) ? arpHeldVels_[0] : 0.85f;
    const int mode = program_.get(P_ARP_MODE);

    if (mode == 10) { // CHORD mode triggers all notes together
        const int count = std::min(arpHeldCount_, static_cast<int>(arpPlayingNotes_.size()));
        for (int i = 0; i < count; ++i) {
            const int n = arpHeldNotes_[static_cast<size_t>(i)];
            triggerNoteDirect(n, vel, n, true);
            arpPlayingNotes_[static_cast<size_t>(arpPlayingCount_++)] = n;
        }
        return;
    }

    int idx = arpSeqPos_;
    if (mode == 8) { // RAND
        idx = static_cast<int>(xorshift32(arpRng_) % static_cast<uint32_t>(arpSeqCount_));
    } else {
        arpSeqPos_ = (arpSeqPos_ + 1) % arpSeqCount_;
    }

    const int note = arpSeqNotes_[static_cast<size_t>(idx)];
    triggerNoteDirect(note, vel, note, true);
    arpPlayingNotes_[0] = note;
    arpPlayingCount_ = 1;
}

float Dm12Engine::nextNoiseSample() noexcept
{
    const float white = randBipolar(noiseRng_);
    // Warm analog pink-tilted blend
    pinkB0_ = 0.9970f * pinkB0_ + white * 0.0299f;
    pinkB1_ = 0.9850f * pinkB1_ + white * 0.0324f;
    pinkB2_ = 0.9500f * pinkB2_ + white * 0.0480f;
    const float pink = (pinkB0_ + pinkB1_ + pinkB2_ + white * 0.184f) * 1.45f;
    return 0.55f * pink + 0.45f * white;
}

void Dm12Engine::render(float *outL, float *outR, int numSamples)
{
    if (!outL || !outR || numSamples <= 0) {
        return;
    }

    std::memset(outL, 0, sizeof(float) * static_cast<size_t>(numSamples));
    std::memset(outR, 0, sizeof(float) * static_cast<size_t>(numSamples));

    const float ctrlDt = invSampleRate_ * static_cast<float>(kCtrlRateStride);
    const float smoothCoeff = 1.0f - std::exp(-ctrlDt / 0.008f);

    const float osc1RangeSt = oscRangeSemitones(program_.get(P_OSC1_RANGE));
    const float osc2RangeSt = oscRangeSemitones(program_.get(P_OSC2_RANGE));
    const float osc2PitchBaseSt = osc2PitchSemitones(program_.get(P_OSC2_PITCH));
    const float transposeSt = static_cast<float>(program_.transposeSemitones());
    const bool osc1SawEn = program_.get(P_OSC1_SAW_EN) != 0;
    const bool osc1PulseEn = program_.get(P_OSC1_PULSE_EN) != 0;
    const bool oscSyncEn = program_.get(P_OSC_SYNC_EN) != 0;
    const bool osc1PmOnly = program_.get(P_OSC1_PMOD_MODE) != 0;
    const int osc1PwmSrc = program_.get(P_OSC1_PWM_SRC);
    const int osc2TmodSrc = program_.get(P_OSC2_TMOD_SRC);
    const int osc1PmSel = program_.get(P_OSC1_PMOD_SEL);
    const int osc2PmSel = program_.get(P_OSC2_PMOD_SEL);
    const float osc1PwmBase = static_cast<float>(program_.get(P_OSC1_PWM_DEPTH)) / 255.0f;
    const float osc2TmodBase = static_cast<float>(program_.get(P_OSC2_TMOD_DEPTH)) / 255.0f;
    const float osc1PmBase = static_cast<float>(program_.get(P_OSC1_PMOD_DEPTH)) / 255.0f;
    const float osc2PmBase = static_cast<float>(program_.get(P_OSC2_PMOD_DEPTH)) / 255.0f;
    const float osc1AftPm = static_cast<float>(program_.get(P_OSC1_AFT_PITCH)) / 255.0f;
    const float osc1MwPm = static_cast<float>(program_.get(P_OSC1_MW_PITCH)) / 255.0f;
    const float osc2AftPm = static_cast<float>(program_.get(P_OSC2_AFT_PITCH)) / 255.0f;
    const float osc2MwPm = static_cast<float>(program_.get(P_OSC2_MW_PITCH)) / 255.0f;
    const float osc2LvlBase = static_cast<float>(program_.get(P_OSC2_LEVEL)) / 255.0f;
    const float noiseLvlBase = static_cast<float>(program_.get(P_NOISE_LEVEL)) / 255.0f;

    const float vcfFreqBase = static_cast<float>(program_.get(P_VCF_FREQ)) / 255.0f;
    const float vcfResBase = static_cast<float>(program_.get(P_VCF_RES)) / 255.0f;
    const float vcfEnvBase = static_cast<float>(program_.get(P_VCF_ENV_DEPTH)) / 255.0f;
    const float vcfEnvVel = static_cast<float>(program_.get(P_VCF_ENV_VEL)) / 255.0f;
    const float vcfPbFreq = static_cast<float>(program_.get(P_VCF_PBEND_FREQ)) / 255.0f;
    const float vcfLfoBase = static_cast<float>(program_.get(P_VCF_LFO_DEPTH)) / 255.0f;
    const int vcfLfoSel = program_.get(P_VCF_LFO_SEL);
    const float vcfAftLfo = static_cast<float>(program_.get(P_VCF_AFT_LFO)) / 255.0f;
    const float vcfMwLfo = static_cast<float>(program_.get(P_VCF_MW_LFO)) / 255.0f;
    const float vcfKybd = static_cast<float>(program_.get(P_VCF_KYBD)) / 255.0f;
    const float vcfEnvPol = (program_.get(P_VCF_ENV_POL) != 0) ? 1.0f : -1.0f;
    const bool vcf2Pole = program_.get(P_VCF_2POLE) != 0;

    const float vcaLvlDb = (static_cast<float>(program_.get(P_VCA_LEVEL)) / 255.0f) * 24.0f - 18.0f;
    const float vcaLvlGain = std::pow(10.0f, vcaLvlDb * (1.0f / 20.0f));
    const float vcaEnvDepBase = static_cast<float>(program_.get(P_VCA_ENV_DEPTH)) / 255.0f;
    const float vcaVelSens = static_cast<float>(program_.get(P_VCA_VEL_SENS)) / 255.0f;
    const float panSpreadBase = (static_cast<float>(program_.get(P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f;
    const float uniDetuneBase = static_cast<float>(program_.get(P_UNISON_DETUNE)) / 255.0f;
    const float voiceDriftBase = static_cast<float>(program_.get(P_VOICE_DRIFT)) / 255.0f;
    const float paramDriftBase = static_cast<float>(program_.get(P_PARAM_DRIFT)) / 255.0f;
    const float driftRateBase = static_cast<float>(program_.get(P_DRIFT_RATE)) / 255.0f;

    const float portaTimeBase = static_cast<float>(program_.get(P_PORTA_TIME)) / 255.0f;
    const int portaMode = program_.get(P_PORTA_MODE);
    const float portaBal = (static_cast<float>(program_.get(P_PORTA_BALANCE)) - 128.0f) / 127.0f;
    const int pbUp = std::clamp<int>(program_.pitchBendUp(), -24, 24);
    const int pbDn = std::clamp<int>(program_.pitchBendDown(), -24, 24);

    const uint8_t lfo1MonoMode = program_.get(P_LFO1_MONO_MODE);
    const uint8_t lfo2MonoMode = program_.get(P_LFO2_MONO_MODE);

    const float hpfRawBase = static_cast<float>(program_.get(P_HPF_FREQ)) / 255.0f;
    const bool bassBoostOn = program_.get(P_BASS_BOOST) != 0;

    float peakL = 0.0f;
    float peakR = 0.0f;

    // Render in control-rate chunks of up to kCtrlRateStride samples
    int offset = 0;
    while (offset < numSamples) {
        const int chunk = std::min(kCtrlRateStride, numSamples - offset);
        const float dt = invSampleRate_ * static_cast<float>(chunk);

        // Smooth continuous performance controllers
        pitchWheelSmooth_ += (pitchWheel_ - pitchWheelSmooth_) * smoothCoeff;
        modWheelSmooth_ += (modWheel_ - modWheelSmooth_) * smoothCoeff;
        aftertouchSmooth_ += (aftertouch_ - aftertouchSmooth_) * smoothCoeff;
        masterVolumeSmooth_ += (masterVolume_ - masterVolumeSmooth_) * smoothCoeff;

        // Global LFOs (always tick for Mono mode & LCD visualization)
        const float gLfo1 = advanceLfo(globalLfo1_, 0, dt, 0.0f, 0.0f, 0.0f, 0.0f);
        const float gLfo2 = advanceLfo(globalLfo2_, 1, dt, 0.0f, 0.0f, 0.0f, 0.0f);

        // Sequencer & Arpeggiator
        advanceControlSequencer(dt);
        advanceArpeggiator(dt);

        // Per-chunk voice processing
        int activeCount = 0;
        float lastEnv1 = 0.0f, lastEnv2 = 0.0f, lastEnv3 = 0.0f;
        float chunkHpfMod = 0.0f;

        for (int vi = 0; vi < MAX_VOICES; ++vi) {
            auto &v = voices_[static_cast<size_t>(vi)];
            if (!v.active) {
                telemetry_.voiceLevels[static_cast<size_t>(vi)] = 0.0f;
                continue;
            }

            // Analog voice & parameter drift
            const float dRateHz = 0.08f + driftRateBase * 1.4f;
            v.driftPhase1 += dRateHz * dt;
            if (v.driftPhase1 >= 1.0f) v.driftPhase1 -= 1.0f;
            v.driftPhase2 += (dRateHz * 0.713f) * dt;
            if (v.driftPhase2 >= 1.0f) v.driftPhase2 -= 1.0f;
            v.driftPitch = std::sin(v.driftPhase1 * kTwoPi) * 0.65f + std::sin(v.driftPhase2 * kTwoPi * 1.7f) * 0.35f;
            v.driftParam = std::cos(v.driftPhase2 * kTwoPi) * 0.7f + std::sin(v.driftPhase1 * kTwoPi * 0.5f) * 0.3f;

            // Voice LFO values (Poly / Mono / Phase Spread)
            float lfo1Val = gLfo1;
            if (lfo1MonoMode == 0) {
                lfo1Val = advanceLfo(v.lfo1, 0, dt, 0.0f, 0.0f, 0.0f, 0.0f);
            } else if (lfo1MonoMode >= 2) {
                const float spreadShift = static_cast<float>(lfo1MonoMode - 1) / 254.0f;
                v.lfo1.phase = std::fmod(globalLfo1_.phase + spreadShift * (static_cast<float>(vi) / 12.0f), 1.0f);
                lfo1Val = advanceLfo(v.lfo1, 0, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            }

            float lfo2Val = gLfo2;
            if (lfo2MonoMode == 0) {
                lfo2Val = advanceLfo(v.lfo2, 1, dt, 0.0f, 0.0f, 0.0f, 0.0f);
            } else if (lfo2MonoMode >= 2) {
                const float spreadShift = static_cast<float>(lfo2MonoMode - 1) / 254.0f;
                v.lfo2.phase = std::fmod(globalLfo2_.phase + spreadShift * (static_cast<float>(vi) / 12.0f), 1.0f);
                lfo2Val = advanceLfo(v.lfo2, 1, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f);
            }

            // Evaluate 8-slot Modulation Matrix
            ModAccum mod;
            evaluateModMatrix(v, lfo1Val, lfo2Val, mod);
            chunkHpfMod += mod.hpfFreq;

            // Re-evaluate LFOs if rate/delay/slew/shape modulated (subtle control-rate nudge)
            if (lfo1MonoMode == 0 && (mod.lfo1Rate != 0.0f || mod.lfo1Shape != 0.0f || mod.lfo1Slew != 0.0f)) {
                lfo1Val = advanceLfo(v.lfo1, 0, dt * 0.5f, mod.lfo1Rate, mod.lfo1Delay, mod.lfo1Slew, mod.lfo1Shape);
            }
            if (lfo2MonoMode == 0 && (mod.lfo2Rate != 0.0f || mod.lfo2Shape != 0.0f || mod.lfo2Slew != 0.0f)) {
                lfo2Val = advanceLfo(v.lfo2, 1, dt * 0.5f, mod.lfo2Rate, mod.lfo2Delay, mod.lfo2Slew, mod.lfo2Shape);
            }

            // Auto-trigger envelopes from LFO1 / LFO2 / CtrlSeq
            auto checkAutoTrig = [&](EnvState &env, int envIdx) {
                const uint8_t trig = program_.get(P_ENV1_TRIG + envIdx * 9);
                if (!v.gate) return;
                if (trig == 1 && ((lfo1MonoMode == 0 ? v.lfo1.wrapped : globalLfo1_.wrapped))) {
                    triggerEnvelope(env, false);
                } else if (trig == 2 && ((lfo2MonoMode == 0 ? v.lfo2.wrapped : globalLfo2_.wrapped))) {
                    triggerEnvelope(env, false);
                } else if (trig == 4 && seqStepPulse_) {
                    triggerEnvelope(env, false);
                }
            };
            checkAutoTrig(v.env1, 0);
            checkAutoTrig(v.env2, 1);
            checkAutoTrig(v.env3, 2);

            const float pDriftAmt = std::clamp(paramDriftBase + mod.paramDrift, 0.0f, 1.0f) * v.driftParam;
            const float env1 = advanceEnvelope(v.env1, 0, v.gate, dt, mod, pDriftAmt);
            const float env2 = advanceEnvelope(v.env2, 1, v.gate, dt, mod, pDriftAmt);
            const float env3 = advanceEnvelope(v.env3, 2, v.gate, dt, mod, pDriftAmt);

            if (v.env1.stage == EnvState::Idle && !v.gate) {
                v.active = false;
                telemetry_.voiceLevels[static_cast<size_t>(vi)] = 0.0f;
                continue;
            }

            ++activeCount;
            lastEnv1 = std::max(lastEnv1, env1);
            lastEnv2 = std::max(lastEnv2, env2);
            lastEnv3 = std::max(lastEnv3, env3);

            // Portamento glide (independently balanced for OSC 1 & OSC 2)
            const float effPorta = std::clamp(portaTimeBase + mod.portaTime, 0.0f, 1.0f);
            auto glideNote = [&](float &cur, float balSign) {
                if (effPorta <= 0.002f || std::abs(v.targetNote - cur) < 0.0005f) {
                    cur = v.targetNote;
                    return;
                }
                const float balScale = std::clamp(1.0f + balSign * portaBal * 0.75f, 0.2f, 2.0f);
                const float timeSec = envTimeSec(effPorta, 0.008f, 4.5f) * balScale;
                if (portaMode == 2 || portaMode == 3) { // Fixed Rate (constant semitones/sec)
                    const float step = (12.0f / timeSec) * dt;
                    if (cur < v.targetNote) cur = std::min(v.targetNote, cur + step);
                    else cur = std::max(v.targetNote, cur - step);
                } else if (portaMode == 4 || portaMode == 5) { // Exponential
                    const float coeff = 1.0f - std::exp(-dt / (timeSec * 0.35f));
                    cur += (v.targetNote - cur) * coeff;
                } else { // Normal / Fingered / Fixed-interval linear time
                    const float span = std::max(1.0f, std::abs(v.targetNote - v.portaStartNote));
                    const float step = (span / timeSec) * dt;
                    if (cur < v.targetNote) cur = std::min(v.targetNote, cur + step);
                    else cur = std::max(v.targetNote, cur - step);
                }
            };
            glideNote(v.currentNote1, -1.0f);
            glideNote(v.currentNote2, +1.0f);

            // Pitch Bend (supports All vs Held-only mode)
            const bool applyBend = !pitchBendHeldOnly_ || v.gate;
            float bendSt = 0.0f;
            if (applyBend) {
                bendSt = (pitchWheelSmooth_ >= 0.0f)
                    ? (pitchWheelSmooth_ * static_cast<float>(pbUp))
                    : (pitchWheelSmooth_ * static_cast<float>(pbDn));
            }

            // Unison Detune (up to +/-50 cents = +/-0.50 st across unison voices)
            const float effDetune = std::clamp(uniDetuneBase + mod.uniDetune, 0.0f, 1.0f);
            float uniDetuneSt = 0.0f;
            if (v.unisonCount > 1) {
                const float pos = 2.0f * static_cast<float>(v.unisonIndex) / static_cast<float>(v.unisonCount - 1) - 1.0f;
                uniDetuneSt = pos * effDetune * 0.50f;
            }

            // Voice Drift (up to +/-20 cents = +/-0.20 st)
            const float vDriftSt = std::clamp(voiceDriftBase + mod.oscDrift, 0.0f, 1.0f) * v.driftPitch * 0.20f;

            // Dedicated OSC 1 & 2 Pitch Mod sources
            auto evalPitchModSrc = [&](int sel) -> float {
                switch (sel) {
                    case 0: return lfo1Val;
                    case 1: return lfo2Val;
                    case 2: return env1;
                    case 3: return env2;
                    case 4: return env3;
                    case 5: return 0.5f * (lfo1Val + 1.0f);
                    case 6: return 0.5f * (lfo2Val + 1.0f);
                    default: return 0.0f;
                }
            };

            const float osc1PmDep = std::clamp(osc1PmBase + mod.osc1PmDep + aftertouchSmooth_ * osc1AftPm + modWheelSmooth_ * osc1MwPm, 0.0f, 1.5f);
            const float osc2PmDep = std::clamp(osc2PmBase + mod.osc2PmDep + aftertouchSmooth_ * osc2AftPm + modWheelSmooth_ * osc2MwPm, 0.0f, 1.5f);
            const float osc1PmSt = evalPitchModSrc(osc1PmSel) * osc1PmDep * 12.0f;
            const float osc2PmSt = evalPitchModSrc(osc2PmSel) * osc2PmDep * 12.0f;

            const float note1 = v.currentNote1 + transposeSt + osc1RangeSt + bendSt + uniDetuneSt + vDriftSt
                              + osc1PmSt + mod.osc12Pitch + mod.osc1Pitch + mod.osc12Fine + mod.osc1Fine;
            const float note2 = v.currentNote2 + transposeSt + osc2RangeSt + osc2PitchBaseSt + bendSt + uniDetuneSt + vDriftSt
                              + (osc1PmOnly ? 0.0f : osc1PmSt) + osc2PmSt + mod.osc12Pitch + mod.osc2Pitch + mod.osc12Fine + mod.osc2Fine;

            const float freq1 = std::clamp(midiNoteToHz(note1), 8.0f, static_cast<float>(sampleRate_) * 0.45f);
            const float freq2 = std::clamp(midiNoteToHz(note2), 8.0f, static_cast<float>(sampleRate_) * 0.45f);
            const float inc1 = freq1 * invSampleRate_;
            const float inc2 = freq2 * invSampleRate_;

            // OSC 1 PWM & OSC 2 Tone Mod
            auto evalWaveModSrc = [&](int src) -> float {
                switch (src) {
                    case 1: return 0.5f * (lfo1Val + 1.0f);
                    case 2: return 0.5f * (lfo2Val + 1.0f);
                    case 3: return env1;
                    case 4: return env2;
                    case 5: return env3;
                    default: return 1.0f; // Manual
                }
            };
            const float pwmAmt = std::clamp(osc1PwmBase * evalWaveModSrc(osc1PwmSrc) + mod.pwmDep, 0.0f, 1.0f);
            const float pulseWidth = std::clamp(0.50f + pwmAmt * 0.45f, 0.05f, 0.95f);

            const float tmodAmt = std::clamp(osc2TmodBase * evalWaveModSrc(osc2TmodSrc) + mod.tmodDep, 0.0f, 1.0f);
            const float notchWidth = tmodAmt * 0.30f; // up to 60% of half-cycle = 30% of full cycle

            const float effOsc2Lvl = std::clamp(osc2LvlBase + mod.osc2Lvl, 0.0f, 1.0f);
            const float effNoiseLvl = std::clamp(noiseLvlBase + mod.noiseLvl, 0.0f, 1.0f);

            // VCF Cutoff & Resonance (calibrated 1:1 keyboard tracking at Kybd = 1.0 around C4 = 60)
            const float vcfLfoSrc = (vcfLfoSel == 0) ? lfo1Val : lfo2Val;
            const float effVcfLfo = std::clamp(vcfLfoBase + mod.vcfLfo + aftertouchSmooth_ * vcfAftLfo + modWheelSmooth_ * vcfMwLfo, 0.0f, 1.5f);
            const float velEnvScale = (1.0f - vcfEnvVel) + vcfEnvVel * v.velocity;
            const float effVcfEnv = std::clamp(vcfEnvBase + mod.vcfEnv, 0.0f, 1.5f) * velEnvScale;

            // Map 0..1 base cutoff exponentially from 20 Hz .. 19000 Hz (~9.89 octaves)
            const float baseCutOct = vcfFreqBase * 9.89f;
            const float kybdOct = vcfKybd * ((v.currentNote1 - 60.0f) / 12.0f);
            const float envOct = vcfEnvPol * effVcfEnv * env2 * 8.0f;
            const float lfoOct = vcfLfoSrc * effVcfLfo * 4.0f;
            const float pbOct = (applyBend ? pitchWheelSmooth_ : 0.0f) * vcfPbFreq * 3.0f;
            const float modOct = mod.vcfFreq * 7.0f + pDriftAmt * 0.25f;

            const float cutoffHz = std::clamp(20.0f * std::exp2(baseCutOct + kybdOct + envOct + lfoOct + pbOct + modOct),
                                              18.0f, static_cast<float>(sampleRate_) * 0.44f);
            const float g = std::tan(kPi * cutoffHz * invSampleRate_);
            const float G = g / (1.0f + g);

            const float effRes = std::clamp(vcfResBase + mod.vcfRes, 0.0f, 1.0f);
            // Musical resonance entering gentle tanh-stabilized self-oscillation above ~88%
            const float resCurve = effRes * effRes * 0.45f + effRes * 0.55f;
            const float k4 = resCurve * 4.35f; // 4-pole self-oscillates cleanly near Res 225..255
            const float k2 = resCurve * 1.98f; // 2-pole resonant Q

            // VCA amplitude & equal-power stereo panning
            const float vcaVelScale = (1.0f - vcaVelSens) + vcaVelSens * v.velocity;
            const float effVcaEnvDep = std::clamp(vcaEnvDepBase + mod.vcaEnvDep, 0.0f, 1.0f);
            const float vcaEnvMult = (1.0f - effVcaEnvDep) * (v.gate ? 1.0f : env1) + effVcaEnvDep * env1;
            const float vcaModMult = std::clamp(1.0f + mod.vcaAll + mod.vcaActive, 0.0f, 2.0f);
            const float uniNorm = 1.0f / std::sqrt(static_cast<float>(std::max(1, v.unisonCount)));
            const float voiceGain = vcaLvlGain * vcaVelScale * vcaEnvMult * vcaModMult * uniNorm * 0.28f;

            // Pan Spread across voices or unison members
            const float effPanSpread = std::clamp(panSpreadBase + mod.panSpread, -1.0f, 1.0f);
            float voiceSlotPan = 0.0f;
            if (v.unisonCount > 1) {
                voiceSlotPan = 2.0f * static_cast<float>(v.unisonIndex) / static_cast<float>(v.unisonCount - 1) - 1.0f;
            } else {
                voiceSlotPan = ((vi & 1) ? 1.0f : -1.0f) * (0.35f + 0.65f * static_cast<float>(vi % 6) / 5.0f);
            }
            const float pan = std::clamp(voiceSlotPan * effPanSpread + mod.vcaPan, -1.0f, 1.0f);
            const float panAngle = (pan + 1.0f) * (0.25f * kPi);
            const float gainL = voiceGain * std::cos(panAngle);
            const float gainR = voiceGain * std::sin(panAngle);

            telemetry_.voiceLevels[static_cast<size_t>(vi)] = std::clamp(env1 * vcaVelScale, 0.0f, 1.0f);

            // Sample-rate inner loop for this voice
            for (int n = 0; n < chunk; ++n) {
                v.osc1Phase += inc1;
                bool osc1Wrapped = false;
                float wrapFrac = 0.0f;
                if (v.osc1Phase >= 1.0f) {
                    v.osc1Phase -= 1.0f;
                    osc1Wrapped = true;
                    wrapFrac = (inc1 > 1e-7f) ? std::clamp(v.osc1Phase / inc1, 0.0f, 1.0f) : 0.0f;
                }

                float osc1 = 0.0f;
                if (osc1SawEn) {
                    osc1 += (2.0f * v.osc1Phase - 1.0f) - polyBlep(v.osc1Phase, inc1);
                }
                if (osc1PulseEn) {
                    float p = (v.osc1Phase < pulseWidth) ? 1.0f : -1.0f;
                    p += polyBlep(v.osc1Phase, inc1);
                    float pwPhase = v.osc1Phase - pulseWidth;
                    if (pwPhase < 0.0f) pwPhase += 1.0f;
                    p -= polyBlep(pwPhase, inc1);
                    osc1 += p * 0.85f;
                }
                if (osc1SawEn && osc1PulseEn) {
                    osc1 *= 0.68f;
                }

                // OSC 2 with Hard Sync + PolyBLEP discontinuity correction
                float osc2 = 0.0f;
                if (effOsc2Lvl > 0.001f) {
                    float syncStepCorr = 0.0f;
                    if (oscSyncEn && osc1Wrapped) {
                        const float preVal = evalSplitPulseRaw(v.osc2Phase, notchWidth);
                        v.osc2Phase = wrapFrac * inc2;
                        if (v.osc2Phase >= 1.0f) v.osc2Phase -= std::floor(v.osc2Phase);
                        const float postVal = evalSplitPulseRaw(v.osc2Phase, notchWidth);
                        // Band-limited step discontinuity correction at subsample wrapFrac
                        const float jump = postVal - preVal;
                        if (std::abs(jump) > 0.01f) {
                            const float x = wrapFrac;
                            syncStepCorr = 0.5f * jump * (x + x - x * x - 1.0f);
                        }
                    } else {
                        v.osc2Phase += inc2;
                        if (v.osc2Phase >= 1.0f) {
                            v.osc2Phase -= 1.0f;
                        }
                    }
                    osc2 = evalSplitPulseSquare(v.osc2Phase, inc2, notchWidth) + syncStepCorr;
                } else {
                    v.osc2Phase += inc2;
                    if (v.osc2Phase >= 1.0f) v.osc2Phase -= 1.0f;
                }

                const float noise = (effNoiseLvl > 0.001f) ? nextNoiseSample() * effNoiseLvl * 0.65f : 0.0f;
                float mix = osc1 * 0.65f + osc2 * effOsc2Lvl * 0.60f + noise;

                // Subtle analog filter input warmth + tiny noise floor to excite self-oscillation smoothly
                mix = fastTanh(mix * 1.15f) + 1e-6f * (static_cast<float>((vi & 1) ? 1 : -1));

                float filtOut = 0.0f;
                if (!vcf2Pole) {
                    // 4-pole (24 dB/oct) ZDF TPT Ladder with nonlinear feedback stabilization
                    const float G2 = G * G;
                    const float G3 = G2 * G;
                    const float G4 = G2 * G2;
                    const float S = G3 * v.vcf.s1 + G2 * v.vcf.s2 + G * v.vcf.s3 + v.vcf.s4;
                    const float u = (mix - k4 * fastTanh(S)) / (1.0f + k4 * G4);

                    const float v1 = (u - v.vcf.s1) * G;
                    const float y1 = v1 + v.vcf.s1;
                    v.vcf.s1 = y1 + v1;

                    const float v2 = (y1 - v.vcf.s2) * G;
                    const float y2 = v2 + v.vcf.s2;
                    v.vcf.s2 = y2 + v2;

                    const float v3 = (y2 - v.vcf.s3) * G;
                    const float y3 = v3 + v.vcf.s3;
                    v.vcf.s3 = y3 + v3;

                    const float v4 = (y3 - v.vcf.s4) * G;
                    const float y4 = v4 + v.vcf.s4;
                    v.vcf.s4 = y4 + v4;

                    // Compensate passband loudness drop slightly under high resonance (Juno/Curtis style)
                    filtOut = y4 * (1.0f + resCurve * 0.55f);
                } else {
                    // 2-pole (12 dB/oct) ZDF SVF lowpass (resonant & musical)
                    const float r = std::max(0.03f, 1.0f - k2 * 0.495f);
                    const float h = 1.0f / (1.0f + 2.0f * r * g + g * g);
                    const float hp = (mix - (2.0f * r + g) * v.vcf.s1 - v.vcf.s2) * h;
                    const float bp = g * hp + v.vcf.s1;
                    const float lp = g * bp + v.vcf.s2;
                    v.vcf.s1 = fastTanh(g * hp + bp);
                    v.vcf.s2 = g * bp + lp;
                    filtOut = lp;
                }

                if (v.stealFade < 1.0f) {
                    v.stealFade = std::min(1.0f, v.stealFade + invSampleRate_ * 650.0f);
                }
                const float sample = filtOut * v.stealFade;
                outL[offset + n] += sample * gainL;
                outR[offset + n] += sample * gainR;
            }
        }

        // Global HPF (6 dB/oct) + Bass Boost (+6 dB warm low-shelf @ ~110 Hz) + DC Blocker + Soft Master Saturation
        if (activeCount > 0) {
            globalHpfMod_ = chunkHpfMod / static_cast<float>(activeCount);
        } else {
            globalHpfMod_ *= 0.9f;
        }
        const float effHpf = std::clamp(hpfRawBase + globalHpfMod_, 0.0f, 1.0f);
        const bool hpfActive = effHpf > 0.004f;
        const float hpfHz = 20.0f * std::pow(200.0f, effHpf); // 20 Hz .. 4000 Hz
        const float hpfG = std::tan(kPi * std::min(hpfHz, static_cast<float>(sampleRate_) * 0.4f) * invSampleRate_);
        const float hpfA = hpfG / (1.0f + hpfG);

        const float boostG = std::tan(kPi * 110.0f * invSampleRate_);
        const float boostA = boostG / (1.0f + boostG);
        const float masterGain = masterVolumeSmooth_ * masterVolumeSmooth_ * 1.35f;

        for (int n = 0; n < chunk; ++n) {
            float l = outL[offset + n];
            float r = outR[offset + n];

            if (hpfActive) {
                const float lpL = hpfStateL_ + hpfA * (l - hpfStateL_);
                hpfStateL_ = lpL + hpfA * (l - hpfStateL_);
                l -= lpL;

                const float lpR = hpfStateR_ + hpfA * (r - hpfStateR_);
                hpfStateR_ = lpR + hpfA * (r - hpfStateR_);
                r -= lpR;
            }

            if (bassBoostOn) {
                const float lowL = boostStateL_ + boostA * (l - boostStateL_);
                boostStateL_ = lowL + boostA * (l - boostStateL_);
                l += lowL * 0.98f; // ~+6 dB warm analog low shelf

                const float lowR = boostStateR_ + boostA * (r - boostStateR_);
                boostStateR_ = lowR + boostA * (r - boostStateR_);
                r += lowR * 0.98f;
            }

            // DC blocker (~5 Hz)
            const float yL = l - dcInL_ + 0.9993f * dcOutL_;
            dcInL_ = l;
            dcOutL_ = yL;
            const float yR = r - dcInR_ + 0.9993f * dcOutR_;
            dcInR_ = r;
            dcOutR_ = yR;

            // Gentle analog output saturation & hard safety ceiling
            const float finL = fastTanh(yL * masterGain);
            const float finR = fastTanh(yR * masterGain);
            outL[offset + n] = std::isfinite(finL) ? finL : 0.0f;
            outR[offset + n] = std::isfinite(finR) ? finR : 0.0f;

            peakL = std::max(peakL, std::abs(outL[offset + n]));
            peakR = std::max(peakR, std::abs(outR[offset + n]));
        }

        telemetry_.activeVoiceCount = activeCount;
        telemetry_.lfo1Value = gLfo1;
        telemetry_.lfo2Value = gLfo2;
        telemetry_.lfo1Phase = globalLfo1_.phase;
        telemetry_.lfo2Phase = globalLfo2_.phase;
        telemetry_.env1Level = lastEnv1;
        telemetry_.env2Level = lastEnv2;
        telemetry_.env3Level = lastEnv3;
        telemetry_.seqCurrentStep = seqStep_;
        telemetry_.seqValue = seqCurrentVal_;
        telemetry_.pitchWheel = pitchWheelSmooth_;
        telemetry_.modWheel = modWheelSmooth_;

        offset += chunk;
    }

    telemetry_.peakL = peakL;
    telemetry_.peakR = peakR;
}

} // namespace dm12
