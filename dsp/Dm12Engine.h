/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include "AnalogUnison.h"
#include "Dm12Program.h"

#include <array>
#include <cstdint>
#include <vector>

namespace dm12 {

constexpr int MAX_VOICES = 36;
constexpr int MAX_CHORD_NOTES = 12;
constexpr int MAX_ARP_NOTES = 128;
constexpr int NUM_ARP_PATTERNS = 32;
constexpr int MAX_ARP_PATTERN_STEPS = 32;
constexpr int SCOPE_POINTS = 96;
constexpr uint8_t ARP_GATE_REST = 0;
constexpr uint8_t ARP_GATE_TIE = 255;

struct Telemetry {
    std::array<float, MAX_VOICES> voiceLevels{};
    std::array<float, SCOPE_POINTS> scopeWave{};
    bool scopeActive = false;
    int effectiveBpm = 120;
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

struct ArpStep {
    uint8_t velocity = 100; // 0 = rest, 1..127 = % of played velocity (100 = 1.0x)
    uint8_t gate = 100;     // 0 = rest, 1..200 = % of P_ARP_GATE, 255 = tie
};

struct ArpPattern {
    uint8_t length = 16; // 1..32
    std::array<ArpStep, MAX_ARP_PATTERN_STEPS> steps{};
};

struct MidiOutNoteEvent {
    int sampleOffset = 0;
    int midiNote = 60;
    float velocity = 0.8f;
    bool isNoteOn = true;
    int channel = 0;
};

using MidiOutNoteCallback = void (*)(void *ctx, const MidiOutNoteEvent &ev) noexcept;
using MidiParamCallback = void (*)(void *ctx, int offset, uint8_t value,
                                   bool isMasterVol, float masterVolNorm) noexcept;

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
    void setGlobalTranspose(int semitones) noexcept; // -48..+48
    int globalTranspose() const noexcept { return globalTranspose_; }

    void setHostTempo(double bpm, bool hostPlaying) noexcept;
    double effectiveBpm() const noexcept;

    void setPitchBendHeldOnly(bool heldOnly) noexcept { pitchBendHeldOnly_ = heldOnly; }
    bool pitchBendHeldOnly() const noexcept { return pitchBendHeldOnly_; }
    void setPitchBendRangeOverride(int semitones) noexcept;
    void setNrpnEnabled(bool enabled) noexcept { nrpnEnabled_ = enabled; }
    void setBuiltInSoftClip(bool enabled) noexcept { builtInSoftClip_ = enabled; }

    // Oversampling (1x / 2x / 4x half-band FIR decimator, zero heap allocation)
    void setOversamplingFactor(int factor) noexcept;
    int oversamplingFactor() const noexcept { return oversampleFactor_; }
    int oversamplerLatencySamples() const noexcept;

    // MPE (Lower / Upper Zone, per-channel bend / CC74 slide / pressure)
    void setMpeConfig(bool enabled, bool lowerZone, int memberChannels, int pitchBendRange) noexcept;
    bool isMpeEnabled() const noexcept { return mpeEnabled_; }
    bool isMpeLowerZone() const noexcept { return mpeLowerZone_; }
    int mpeMemberChannels() const noexcept { return mpeMemberChannels_; }
    int mpePitchBendRange() const noexcept { return mpePitchBendRange_; }

    // Microtuning (128-entry fractional MIDI note table) & Scale Lock
    void setTuningMidiTable(const std::array<float, 128> &midiFloatTable) noexcept;
    void resetTuningTo12Tet(double a4Hz = 440.0, double fineCents = 0.0) noexcept;
    void setScaleLock(int rootPc, int scaleType) noexcept;

    // Analog dispersion & voice allocation policy
    void setVintageDrift(float norm01) noexcept;
    void setAnalogUnison(int model, float vintage, float body) noexcept;
    int analogUnisonModel() const noexcept { return unison_.model; }
    void setUnisonVoicesOverride(int count) noexcept;
    int unisonVoicesOverride() const noexcept { return unisonVoicesOverride_; }
    void setVoiceSpread(float norm01) noexcept;
    void setPolyphonyLimit(int limit) noexcept;
    void setVoiceStealPriority(int mode) noexcept;   // 0=Oldest,1=Quietest,2=Lowest,3=Highest
    void setNotePriorityOverride(int mode) noexcept; // -1=Follow Patch,0=Last,1=Low,2=High

    // Zero-alloc callbacks for MIDI Out (Arp/Chord) and MIDI CC/NRPN -> UI sync
    void setMidiOutCallback(MidiOutNoteCallback cb, void *ctx) noexcept;
    void setMidiParamCallback(MidiParamCallback cb, void *ctx) noexcept;
    void setCurrentBlockSampleOffset(int offset) noexcept { blockSampleOffset_ = offset; }

    ChordMemory &chordMemory() noexcept { return chordMem_; }
    const ChordMemory &chordMemory() const noexcept { return chordMem_; }
    void learnChordFromHeldNotes() noexcept;

    static const ArpPattern &presetArpPattern(int index) noexcept; // 0..31
    const ArpPattern &userArpPattern(int index) const noexcept;    // 0..31
    void setUserArpPattern(int index, const ArpPattern &pattern) noexcept;

    // MIDI & performance input (audio-thread safe, zero allocation)
    void noteOn(int midiNote, float velocity01, int midiChannel = 0);
    void noteOff(int midiNote, float releaseVel01 = 0.5f, int midiChannel = 0);
    void allNotesOff();
    void panic();

    void setPitchWheel(float bipolarMinus1To1, int midiChannel = 0) noexcept;
    void setModWheel(float norm01) noexcept;
    void setAftertouch(float norm01, int midiChannel = 0) noexcept;
    void setPolyAftertouch(int midiNote, float norm01, int midiChannel = 0) noexcept;
    void setSustainPedal(bool down);
    void handleMidiCc(int cc, int value, int midiChannel = 0);

    // Tap tempo support (call with elapsed seconds since previous tap)
    void tapTempo(double deltaSeconds) noexcept;

    // Audio rendering (zero heap allocation, stereo L/R or optional multi-out Main + Aux1 + Aux2)
    void render(float *outL, float *outR, int numSamples);
    void renderMultiOut(float *mainL, float *mainR,
                        float *aux1L, float *aux1R,
                        float *aux2L, float *aux2R,
                        int numSamples);

    const Telemetry &telemetry() const noexcept { return telemetry_; }
    int activeVoiceCount() const noexcept { return telemetry_.activeVoiceCount; }

private:
    struct LfoState {
        float phase = 0.0f;
        float delayPhase = 1.0f;
        float fadeGain = 1.0f;
        float shValue = 0.0f;
        float shTarget = 0.0f;
        float slewState = 0.0f;
        float lastOut = 0.0f;
        float prevOut = 0.0f;
        uint32_t rng = 0x12345678u;
        bool wrapped = false;
        bool phaseInit = false;
    };

    struct LfoModCache {
        float rate = 0.0f;
        float delay = 0.0f;
        float slew = 0.0f;
        float shape = 0.0f;
    };

    struct EnvState {
        enum Stage : uint8_t { Idle = 0, Attack, Decay, Sustain, Release };
        Stage stage = Idle;
        float stagePhase = 0.0f;
        // Double: in float, a step under half a float step rounds to zero, and the longest times stall.
        double startLevel = 0.0;
        double level = 0.0;
        float sustainElapsed = 0.0f;
    };

    struct ZdfFilter {
        float s1 = 0.0f;
        float s2 = 0.0f;
        float s3 = 0.0f;
        float s4 = 0.0f;
        void reset() noexcept { s1 = s2 = s3 = s4 = 0.0f; }
    };

    struct HeldKey {
        int rawNote = 60;
        int shiftedNote = 60;
        float velocity = 0.85f;
        int midiChannel = 0;
    };

    struct MpeChannelState {
        float pitchBend = 0.0f; // -1..+1
        float slide = 0.5f;     // CC 74 (0..1, center 0.5)
        float pressure = 0.0f;  // 0..1
    };

    // 15-tap linear-phase half-band FIR decimator (2:1 per stage, zero heap allocation).
    struct HalfBandDecimator {
        static constexpr int kBufSize = 32;
        static constexpr int kBufMask = kBufSize - 1;
        std::array<float, kBufSize> hist{};
        int pos = 0;

        void reset() noexcept
        {
            hist.fill(0.0f);
            pos = 0;
        }

        float decimate2(float x0, float x1) noexcept
        {
            pos = (pos + 1) & kBufMask;
            hist[static_cast<size_t>(pos)] = x0;
            pos = (pos + 1) & kBufMask;
            hist[static_cast<size_t>(pos)] = x1;

            auto at = [&](int delay) noexcept -> float {
                return hist[static_cast<size_t>((pos - delay) & kBufMask)];
            };

            // Symmetric 15-tap half-band FIR (center delay = 7, DC = 1.0, Nyquist = 0.0)
            constexpr float h1 = 0.304547f;
            constexpr float h3 = -0.071396f;
            constexpr float h5 = 0.019418f;
            constexpr float h7 = -0.002568f;
            return 0.5f * at(7)
                 + h1 * (at(6) + at(8))
                 + h3 * (at(4) + at(10))
                 + h5 * (at(2) + at(12))
                 + h7 * (at(0) + at(14));
        }
    };

    struct StereoDecimator {
        HalfBandDecimator stg1L, stg1R; // 4x -> 2x (or 2x -> 1x)
        HalfBandDecimator stg2L, stg2R; // 2x -> 1x (for 4x)
        void reset() noexcept
        {
            stg1L.reset();
            stg1R.reset();
            stg2L.reset();
            stg2R.reset();
        }
    };

    struct Voice {
        bool active = false;
        bool gate = false;
        bool sustained = false;
        bool arpOwned = false;
        int midiNote = 60;
        int sourceKey = 60;   // raw incoming MIDI note (pre-octave shift)
        int midiChannel = 0;  // 0..15 for MPE / poly aftertouch
        int unisonIndex = 0;
        int unisonCount = 1;
        int tuningSlot = 0; // independent of the modulation matrix's Uni Voice index
        openam_unison::Body body;
        openam_unison::Transition transition;
        float stackPan = 0.0f;
        uint64_t idleSamples = 0;
        float lastHz1 = 0.0f, lastHz2 = 0.0f;
        uint64_t age = 0;

        float velocity = 1.0f;
        float releaseVel = 0.5f;
        float polyPressure = 0.0f;

        float osc1Phase = 0.0f;
        float osc2Phase = 0.0f;
        // Double, like EnvState::level: in float, the longest exponential glide stops short of the note.
        double currentNote1 = 60.0;
        double currentNote2 = 60.0;
        float targetNote = 60.0f;
        float portaStartNote = 60.0f;

        float driftPitch = 0.0f;
        float driftParam = 0.0f;
        float driftPhase1 = 0.0f;
        float driftPhase2 = 0.0f;
        float driftPhase3 = 0.0f;
        float driftPhase4 = 0.0f;
        float latchedPitchWheel = 0.0f;
        float latchedMpeBend = 0.0f;
        uint32_t rng = 0xA5A55A5Au;

        // Deterministic static analog component dispersion per voice
        float dispOsc1St = 0.0f;
        float dispOsc2St = 0.0f;
        float dispVcfOct = 0.0f;
        float dispVcfRes = 0.0f;
        float dispEnvScale = 0.0f;
        float dispVcaGain = 1.0f;

        float stealFade = 1.0f;
        float gateEnv = 0.0f;
        float lastLevel = 0.0f;
        float lastSampleL = 0.0f;
        float lastSampleR = 0.0f;
        float declickL = 0.0f;
        float declickR = 0.0f;

        // Per-sample linear smoothing state across control chunks
        bool smoothInit = false;
        float lastPoleMix = 0.0f;
        float lastVcfG = 0.1f;
        float lastVcfSmallG = 0.1f;
        float lastGainL = 0.0f;
        float lastGainR = 0.0f;
        float lastLoGainL = 0.0f;
        float lastLoGainR = 0.0f;

        // Per-voice pink-noise filter state (avoids sharing across voices)
        float pinkB0 = 0.0f;
        float pinkB1 = 0.0f;
        float pinkB2 = 0.0f;
        float pinkLow = 0.0f;

        LfoState lfo1;
        LfoState lfo2;
        LfoModCache lastLfo1Mod;
        LfoModCache lastLfo2Mod;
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

    struct CompiledModSlot {
        uint8_t slot = 0;
        uint8_t src = 0;
        uint8_t dst = 0;
        float baseDepth = 0.0f;
    };

    enum class ParamAddrMode : uint8_t { None = 0, Nrpn, Rpn };

    // Internal note triggering (post chord / arp)
    void triggerNoteDirect(int midiNote, float velocity01, int sourceKey, bool arpOwned, int midiChannel);
    void releaseNoteDirect(int midiNote, float releaseVel01, bool arpOwned, int sourceKey = -1, int midiChannel = -1);

    int maxVoiceLimitForMode() const noexcept;
    int unisonCountForMode() const noexcept;
    bool isMonoMode() const noexcept;
    int allocateVoiceSlot(int maxVoices);
    void resumeFreeRunCard(int slot, float fallbackNote) noexcept;
    void evalCardPhasor(int slot, float &outX, float &outY) const noexcept;
    void syncMonoUnisonStack() noexcept;

    bool isMpeMemberChannel(int ch) const noexcept;
    int mpeMasterChannel() const noexcept { return mpeLowerZone_ ? 0 : 15; }
    float tunedMidiNote(float continuousMidi) const noexcept;
    int applyScaleLockIfEnabled(int midiNote) const noexcept;

    void triggerEnvelope(EnvState &env, bool hardReset) noexcept;
    float advanceEnvelope(EnvState &env, int envIdx, bool gate, float dt,
                          const ModAccum &mod, float paramDrift, float dispEnvScale,
                          uint32_t card, float analogVintage) noexcept;
    float advanceLfo(LfoState &lfo, int lfoIdx, float dt, float rateMod,
                     float delayMod, float slewMod, float shapeMod,
                     bool lockPhase = false, float lockedPhase = 0.0f) noexcept;
    void rebuildModMatrixCache() noexcept;
    void evaluateModMatrix(const Voice &v, float lfo1Val, float lfo2Val,
                           ModAccum &out) const noexcept;
    static void applyModDest(int dst, float amt, ModAccum &out) noexcept;
    float readModSource(const Voice &v, int src, float lfo1Val, float lfo2Val) const noexcept;
    float effectivePitchWheel(const Voice &v) const noexcept;
    float effectiveMpeBend(const Voice &v) const noexcept;
    const ArpPattern *activeArpPattern(int patternIdx) const noexcept;

    void initControlSequencerStep() noexcept;
    void advanceControlSequencer(float dt);
    void updateScopeSnapshot(const float *monoBuf, int numSamples, int activeVoices) noexcept;
    void advanceArpeggiator(float dt, int sampleOffsetInBlock);
    void rebuildArpHeldFromPhysicalKeys();
    void rebuildArpSequence();
    void stopArpActiveNotes(int sampleOffsetInBlock);
    void emitMidiOut(int sampleOffset, int note, float vel, bool isOn, int ch) noexcept;
    void notifyMidiParam(int offset, uint8_t val, bool isMasterVol = false, float masterVolNorm = 0.0f) noexcept;

    void updateNoiseCoeffs() noexcept;
    float nextNoiseSample(Voice &v) noexcept;
    static float warpCurve(float t, float curveNorm) noexcept;

    Dm12Program program_;
    std::array<CompiledModSlot, NUM_MOD_SLOTS> activeMetaModSlots_{};
    std::array<CompiledModSlot, NUM_MOD_SLOTS> activeModSlots_{};
    int numActiveMetaModSlots_ = 0;
    int numActiveModSlots_ = 0;
    double sampleRate_ = 48000.0;
    float invSampleRate_ = 1.0f / 48000.0f;
    float dcCoeff_ = 0.999345f;
    float boostA_ = 0.00715f;
    float cachedEffHpf_ = -1.0f;
    float cachedHpfA_ = 0.0f;
    int oversampleFactor_ = 1; // 1, 2, or 4
    bool builtInSoftClip_ = true;

    std::array<StereoDecimator, 3> busDecimators_{}; // 0=Main, 1=Aux1, 2=Aux2
    std::array<Voice, MAX_VOICES> voices_{};
    uint64_t voiceAgeCounter_ = 1;
    int lastTriggeredNote_ = 60;

    // Physical keyboard held note stack keyed by raw incoming MIDI note
    std::array<HeldKey, 128> heldKeys_{};
    int heldKeyCount_ = 0;

    // Performance controllers
    float masterVolume_ = 0.85f;
    float masterVolumeSmooth_ = 0.85f;
    int octaveShift_ = 0;
    int globalTranspose_ = 0;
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
    int pitchBendRangeOverride_ = 0;
    bool nrpnEnabled_ = true;

    // MPE state
    bool mpeEnabled_ = false;
    bool mpeLowerZone_ = true;
    int mpeMemberChannels_ = 15;
    int mpePitchBendRange_ = 48;
    std::array<MpeChannelState, 16> mpeChannels_{};

    // Microtuning & Scale Lock
    std::array<float, 128> tuningMidiTable_{};
    int scaleLockRoot_ = 0;
    int scaleLockType_ = 0;

    // Dispersion & voice policy
    openam_unison::Settings unison_;
    openam_unison::SumStage sumStage_;
    double analogTime_ = 0.0;
    float thermal_ = 0.0f;
    int unisonVoicesOverride_ = 0;
    int voiceRobin_ = 0;
    float uniDetuneSmooth_ = 0.0f;
    float panSpreadSmooth_ = 0.0f;
    bool unisonSmoothSnap_ = true;
    float vintageDrift_ = 0.0f;
    float voiceSpread_ = 0.0f;
    int polyphonyLimit_ = 0;
    int voiceStealPriority_ = 0;
    int notePriorityOverride_ = -1;

    // Exclusive RPN / NRPN decoder state
    ParamAddrMode paramAddrMode_ = ParamAddrMode::None;
    int nrpnMsb_ = -1;
    int nrpnLsb_ = -1;
    int nrpnDataMsb_ = 0;
    int rpnMsb_ = -1;
    int rpnLsb_ = -1;

    // Global LFOs (for Mono mode, Phase Spread master clock & LCD preview)
    LfoState globalLfo1_;
    LfoState globalLfo2_;
    LfoModCache lastGlobalLfo1Mod_;
    LfoModCache lastGlobalLfo2Mod_;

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
    std::array<int, MAX_ARP_NOTES> arpHeldNotes_{};
    std::array<float, MAX_ARP_NOTES> arpHeldVels_{};
    int arpHeldCount_ = 0;
    std::array<int, MAX_ARP_NOTES> arpSeqNotes_{};
    std::array<float, MAX_ARP_NOTES> arpSeqVels_{};
    int arpSeqCount_ = 0;
    int arpSeqPos_ = 0;
    int arpChordOctPos_ = 0;
    int arpPatternPos_ = 0;
    double arpStepTimer_ = 0.0;
    double arpGateTimer_ = 0.0;
    std::array<int, 36> arpPlayingNotes_{};
    int arpPlayingCount_ = 0;
    uint32_t arpRng_ = 0x5EED1234u;

    // Chord / Poly-Chord memory & independent User arp patterns (33..64)
    ChordMemory chordMem_;
    std::array<ArpPattern, NUM_ARP_PATTERNS> userArpPatterns_{};

    // Noise generator sample-rate-invariant pink-filter coefficients (at osSampleRate)
    float pinkA0_ = 0.99765f, pinkA1_ = 0.96300f, pinkA2_ = 0.57000f;
    float pinkG0_ = 0.0990460f, pinkG1_ = 0.2965164f, pinkG2_ = 1.0526913f;
    float pinkLowA_ = 0.99573f;
    float noiseSrScale_ = 1.0f;

    // Global HPF + Bass Boost + DC Blocker
    float hpfStateL_ = 0.0f;
    float hpfStateR_ = 0.0f;
    float boostStateL_ = 0.0f;
    float boostStateR_ = 0.0f;
    float dcInL_ = 0.0f, dcOutL_ = 0.0f;
    float dcInR_ = 0.0f, dcOutR_ = 0.0f;

    // Global mod smoothers (for HPF / Arp Gate / Seq Slew)
    float globalHpfMod_ = 0.0f;
    float globalArpGateMod_ = 0.0f;
    float globalSeqSlewMod_ = 0.0f;

    // Callbacks
    MidiOutNoteCallback midiOutCb_ = nullptr;
    void *midiOutCtx_ = nullptr;
    MidiParamCallback midiParamCb_ = nullptr;
    void *midiParamCtx_ = nullptr;
    int blockSampleOffset_ = 0;

    Telemetry telemetry_{};
    std::array<float, 1024> scopeRing_{};
    int scopeWritePos_ = 0;
    int scopeSamplesSinceUpdate_ = 0;
};

} // namespace dm12
