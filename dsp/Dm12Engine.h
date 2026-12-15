/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include "Dm12Program.h"

#include <array>
#include <cstdint>
#include <vector>

namespace dm12 {

constexpr int MAX_VOICES = 36;
constexpr int MAX_CHORD_NOTES = 12;

struct Telemetry {
    std::array<float, MAX_VOICES> voiceLevels{};
    int activeVoiceCount = 0;
    float lfo1Value = 0.0f;
    float lfo2Value = 0.0f;
    float lfo1Phase = 0.0f;
    float lfo2Phase = 0.0f;
    float env1Level = 0.0f;
    float env2Level = 0.0f;
    float env3Level = 0.0f;
    int seqCurrentStep = 0;
    float seqValue = 0.0f;
    int arpCurrentStep = 0;
    bool arpRunning = false;
    float pitchWheel = 0.0f;
    float modWheel = 0.0f;
    float peakL = 0.0f;
    float peakR = 0.0f;
};

struct ChordMemory {
    bool chordEnabled = false;
    bool polyChordEnabled = false;
    int chordCount = 3;
    std::array<int8_t, MAX_CHORD_NOTES> chordIntervals{0, 4, 7, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    // Per-pitch-class (0..11 = C..B) PolyChord voicings
    std::array<int, 12> polyCounts{};
    std::array<std::array<int8_t, MAX_CHORD_NOTES>, 12> polyIntervals{};

    ChordMemory();
};

class Dm12Engine {
public:
    Dm12Engine();

    void prepare(double sampleRate, int maxBlockSize = 512);
    void reset();

    void loadProgram(const Dm12Program &program);
    const Dm12Program &program() const noexcept { return program_; }

    void setParam(int offset, uint8_t value) noexcept;
    uint8_t getParam(int offset) const noexcept { return program_.get(offset); }

    void setMasterVolume(float norm01) noexcept;
    float masterVolume() const noexcept { return masterVolume_; }

    void setOctaveShift(int octaves) noexcept; // -2..+2
    int octaveShift() const noexcept { return octaveShift_; }

    void setHostTempo(double bpm, bool hostPlaying) noexcept;
    double effectiveBpm() const noexcept;

    void setPitchBendHeldOnly(bool heldOnly) noexcept { pitchBendHeldOnly_ = heldOnly; }
    bool pitchBendHeldOnly() const noexcept { return pitchBendHeldOnly_; }

    ChordMemory &chordMemory() noexcept { return chordMem_; }
    const ChordMemory &chordMemory() const noexcept { return chordMem_; }
    void learnChordFromHeldNotes() noexcept;

    // MIDI & performance input (audio-thread safe, zero allocation)
    void noteOn(int midiNote, float velocity01);
    void noteOff(int midiNote, float releaseVel01 = 0.5f);
    void allNotesOff();
    void panic();

    void setPitchWheel(float bipolarMinus1To1) noexcept;
    void setModWheel(float norm01) noexcept;
    void setAftertouch(float norm01) noexcept;
    void setSustainPedal(bool down);
    void handleMidiCc(int cc, int value);

    // Tap tempo support (call with elapsed seconds since previous tap)
    void tapTempo(double deltaSeconds) noexcept;

    // Audio rendering (zero heap allocation, stereo L/R)
    void render(float *outL, float *outR, int numSamples);

    const Telemetry &telemetry() const noexcept { return telemetry_; }
    int activeVoiceCount() const noexcept { return telemetry_.activeVoiceCount; }

private:
    struct LfoState {
        float phase = 0.0f;
        float fadeGain = 1.0f;
        float shValue = 0.0f;
        float shTarget = 0.0f;
        float slewState = 0.0f;
        float lastOut = 0.0f;
        float prevOut = 0.0f;
        uint32_t rng = 0x12345678u;
        bool wrapped = false;
    };

    struct EnvState {
        enum Stage : uint8_t { Idle = 0, Attack, Decay, Sustain, Release };
        Stage stage = Idle;
        float stagePhase = 0.0f;
        float startLevel = 0.0f;
        float level = 0.0f;
        float sustainElapsed = 0.0f;
    };

    struct ZdfFilter {
        float s1 = 0.0f;
        float s2 = 0.0f;
        float s3 = 0.0f;
        float s4 = 0.0f;
        void reset() noexcept { s1 = s2 = s3 = s4 = 0.0f; }
    };

    struct Voice {
        bool active = false;
        bool gate = false;
        bool sustained = false;
        bool arpOwned = false;
        int midiNote = 60;
        int sourceKey = 60;
        int unisonIndex = 0;
        int unisonCount = 1;
        uint64_t age = 0;

        float velocity = 1.0f;
        float releaseVel = 0.5f;

        float osc1Phase = 0.0f;
        float osc2Phase = 0.0f;
        float currentNote1 = 60.0f;
        float currentNote2 = 60.0f;
        float targetNote = 60.0f;
        float portaStartNote = 60.0f;

        float driftPitch = 0.0f;
        float driftParam = 0.0f;
        float driftPhase1 = 0.0f;
        float driftPhase2 = 0.0f;
        uint32_t rng = 0xA5A55A5Au;

        float stealFade = 1.0f;
        float lastLevel = 0.0f;

        LfoState lfo1;
        LfoState lfo2;
        EnvState env1; // VCA
        EnvState env2; // VCF
        EnvState env3; // MOD
        ZdfFilter vcf;
    };

    struct ModAccum {
        float lfo1Rate = 0.0f, lfo1Delay = 0.0f, lfo1Slew = 0.0f, lfo1Shape = 0.0f;
        float lfo2Rate = 0.0f, lfo2Delay = 0.0f, lfo2Slew = 0.0f, lfo2Shape = 0.0f;
        float osc12Pitch = 0.0f, osc1Pitch = 0.0f, osc2Pitch = 0.0f;
        float osc12Fine = 0.0f, osc1Fine = 0.0f, osc2Fine = 0.0f;
        float osc1PmDep = 0.0f, pwmDep = 0.0f, tmodDep = 0.0f, osc2PmDep = 0.0f;
        float portaTime = 0.0f;
        float vcfFreq = 0.0f, vcfRes = 0.0f, vcfEnv = 0.0f, vcfLfo = 0.0f;
        float envA[3]{}, envD[3]{}, envS[3]{}, envR[3]{};
        float envAC[3]{}, envDC[3]{}, envSC[3]{}, envRC[3]{};
        float vcaAll = 0.0f, vcaActive = 0.0f, vcaEnvDep = 0.0f;
        float panSpread = 0.0f, vcaPan = 0.0f;
        float osc2Lvl = 0.0f, noiseLvl = 0.0f, hpfFreq = 0.0f;
        float uniDetune = 0.0f, oscDrift = 0.0f, paramDrift = 0.0f, driftRate = 0.0f;
        float arpGate = 0.0f, seqSlew = 0.0f;
    };

    // Internal note triggering (post chord / arp)
    void triggerNoteDirect(int midiNote, float velocity01, int sourceKey, bool arpOwned);
    void releaseNoteDirect(int midiNote, float releaseVel01, bool arpOwned);

    int maxVoiceLimitForMode() const noexcept;
    int unisonCountForMode() const noexcept;
    bool isMonoMode() const noexcept;
    int allocateVoiceSlot(int maxVoices);

    void triggerEnvelope(EnvState &env, bool hardReset) noexcept;
    float advanceEnvelope(EnvState &env, int envIdx, bool gate, float dt,
                          const ModAccum &mod, float paramDrift) noexcept;
    float advanceLfo(LfoState &lfo, int lfoIdx, float dt, float rateMod,
                     float delayMod, float slewMod, float shapeMod) noexcept;
    void evaluateModMatrix(const Voice &v, float lfo1Val, float lfo2Val,
                           ModAccum &out) const noexcept;
    float readModSource(const Voice &v, int src, float lfo1Val, float lfo2Val) const noexcept;

    void advanceControlSequencer(float dt);
    void advanceArpeggiator(float dt);
    void rebuildArpSequence();
    void stopArpActiveNotes();

    float nextNoiseSample() noexcept;
    static float polyBlep(float t, float dt) noexcept;
    static float warpCurve(float t, float curveNorm) noexcept;

    Dm12Program program_;
    double sampleRate_ = 48000.0;
    float invSampleRate_ = 1.0f / 48000.0f;

    std::array<Voice, MAX_VOICES> voices_{};
    uint64_t voiceAgeCounter_ = 1;
    int lastTriggeredNote_ = 60;

    // Physical keyboard held note stack (for mono priority + legato + chord learning)
    std::array<int, 32> heldKeys_{};
    std::array<float, 32> heldKeyVels_{};
    int heldKeyCount_ = 0;

    // Performance controllers
    float masterVolume_ = 0.85f;
    float masterVolumeSmooth_ = 0.85f;
    int octaveShift_ = 0;
    float pitchWheel_ = 0.0f;
    float pitchWheelSmooth_ = 0.0f;
    float modWheel_ = 0.0f;
    float modWheelSmooth_ = 0.0f;
    float aftertouch_ = 0.0f;
    float aftertouchSmooth_ = 0.0f;
    float footCtrl_ = 0.0f;
    float breathCtrl_ = 0.0f;
    float expression_ = 1.0f;
    float ccX_ = 0.0f;
    float ccY_ = 0.0f;
    float ccZ_ = 0.0f;
    bool sustainDown_ = false;
    bool pitchBendHeldOnly_ = false;

    // NRPN decoder state
    int nrpnMsb_ = -1;
    int nrpnLsb_ = -1;
    int nrpnDataMsb_ = 0;

    // Global LFOs (for Mono mode & LCD preview)
    LfoState globalLfo1_;
    LfoState globalLfo2_;

    // Global host tempo & clock
    double hostBpm_ = 120.0;
    bool hostPlaying_ = false;

    // Control Sequencer state
    int seqStep_ = 0;
    double seqPhaseSamples_ = 0.0;
    float seqTargetVal_ = 0.0f;
    float seqCurrentVal_ = 0.0f;
    bool seqStepPulse_ = false;
    bool seqStoppedOneShot_ = false;

    // Arpeggiator state
    std::array<int, 32> arpHeldNotes_{};
    std::array<float, 32> arpHeldVels_{};
    int arpHeldCount_ = 0;
    std::array<int, 128> arpSeqNotes_{};
    int arpSeqCount_ = 0;
    int arpSeqPos_ = 0;
    int arpPatternPos_ = 0;
    double arpStepTimer_ = 0.0;
    double arpGateTimer_ = 0.0;
    std::array<int, 16> arpPlayingNotes_{};
    int arpPlayingCount_ = 0;
    uint32_t arpRng_ = 0x5EED1234u;

    // Chord / Poly-Chord memory
    ChordMemory chordMem_;

    // Global Noise generator (pink-tilted analog noise)
    uint32_t noiseRng_ = 0x9E3779B9u;
    float pinkB0_ = 0.0f;
    float pinkB1_ = 0.0f;
    float pinkB2_ = 0.0f;

    // Global HPF + Bass Boost + DC Blocker
    float hpfStateL_ = 0.0f;
    float hpfStateR_ = 0.0f;
    float boostStateL_ = 0.0f;
    float boostStateR_ = 0.0f;
    float dcInL_ = 0.0f, dcOutL_ = 0.0f;
    float dcInR_ = 0.0f, dcOutR_ = 0.0f;

    // Global mod smoothers (for HPF / global targets)
    float globalHpfMod_ = 0.0f;

    Telemetry telemetry_{};
};

} // namespace dm12
