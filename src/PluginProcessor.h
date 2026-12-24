/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include "Dm12Engine.h"
#include "Dm12Program.h"
#include "Dm12Syx.h"

#include "suite/AbSlots.h"
#include "suite/ExtendedSettings.h"
#include "suite/LastSessionState.h"
#include "suite/LockFreeQueue.h"
#include "suite/MidiCcMapping.h"
#include "suite/MidiOutFramer.h"
#include "suite/ParameterUndo.h"
#include "suite/PatchBankManager.h"
#include "suite/SafetyLimiter.h"
#include "suite/StandaloneAudioBridge.h"
#include "suite/WavDragButton.h"

#include <array>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <vector>

struct Dm12Bank {
    juce::String id;
    juce::String name;
    bool isFactory = false;
    bool isExternal = false;
    juce::File sourceFile;
    std::vector<dm12::Dm12Program> programs;
};

struct Dm12UiTelemetry {
    dm12::Telemetry dsp{};
    float limiterGrDb = 0.0f;
    bool clipped = false;
    float cpuLoadPct = 0.0f;
    int activeLatencySamples = 0;
    int oversamplingFactor = 1;
};

enum class Dm12SectionKind : int {
    Lfo1 = 0,
    Lfo2,
    Env1,
    Env2,
    Env3,
    Osc12,
    VcfHpf,
    VcaPoly,
    ModMatrix,
    ModSlot,
    CtrlSeq,
    Arp,
    FxBlock,
    FullPatch
};

enum class Dm12RandomizeScope : int {
    Full = 0,
    OscFilter,
    EnvsLfos,
    ModMatrix,
    CtrlSeq,
    Arp
};

class OpenAmDm12Processor : public juce::AudioProcessor,
                            private juce::AudioProcessorValueTreeState::Listener,
                            private juce::Timer {
public:
    OpenAmDm12Processor();
    ~OpenAmDm12Processor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    void reset() override;
    bool isBusesLayoutSupported(const BusesLayout &layouts) const override;
    void processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midiMessages) override;
    void processBlockBypassed(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midiMessages) override;

    juce::AudioProcessorEditor *createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "OpenAM-DM12"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return true; }
    bool isMidiEffect() const override { return false; }
    // One-Shot ignores note-off, so the longest note after it runs attack 32.0 s, decay 52.4 s at curve 0, and release
    // 47.1 s to -60 dB (R 255 time constant 7.2 s with the slowest R curve). The engine has no FX ring.
    double getTailLengthSeconds() const override { return 132.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String &newName) override;

    void getStateInformation(juce::MemoryBlock &destData) override;
    void setStateInformation(const void *data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState &apvts() noexcept { return apvts_; }
    MidiCcMapping &midiCc() noexcept { return midiCc_; }
    const MidiCcMapping &midiCc() const noexcept { return midiCc_; }
    suite::PatchBankManager &patchBankManager() noexcept { return patchManager_; }
    const suite::PatchBankManager &patchBankManager() const noexcept { return patchManager_; }
    const suite::MtsEspClient &mtsClient() const noexcept { return mtsClient_; }
    suite::LastSessionState &lastSessionState() noexcept { return lastSessionState_; }

    // Program & parameter access for UI (gesture-safe + lock-free reads)
    uint8_t getRawParam(int offset) const noexcept;
    void setRawParamFromUi(int offset, uint8_t value, bool recordUndo = true);
    void beginParamGesture(int offset);
    void setParamDuringGesture(int offset, uint8_t value);
    void endParamGesture();

    void setMasterVolumeFromUi(float norm01);
    void beginMasterVolGesture();
    void setMasterVolDuringGesture(float norm01);
    void endMasterVolGesture();
    float getMasterVolume() const noexcept;

    void setOctaveShiftFromUi(int octaves);
    int getOctaveShift() const noexcept;

    // Front-panel OpenAM-01 style Unison controls
    bool isUnisonActive() const noexcept;
    bool isUnisonPoly() const noexcept;
    int getUnisonVoices() const noexcept;
    int getActiveUnisonVoiceCount() const noexcept;
    int getAnalogUnisonModel() const noexcept;
    void setUnisonActiveFromUi(bool active);
    void setUnisonPolyFromUi(bool poly);
    void setUnisonVoicesFromUi(int voices);
    void beginUnisonVoicesGesture();
    void setUnisonVoicesDuringGesture(int voices);
    void endUnisonVoicesGesture();
    void cycleAnalogUnisonModelFromUi();
    static uint8_t polyModeForUnison(int voices, bool poly) noexcept;

    float getMacroValue(int macroIdx) const noexcept;
    void setMacroValueFromUi(int macroIdx, float norm01, bool duringGesture = false);
    void assignParamToMacro(const juce::String &paramId, int macroIdx);
    int getAssignedMacroForParam(const juce::String &paramId) const;

    dm12::Dm12Program getCurrentProgramCopy() const;
    dm12::Dm12Program getStoredProgramCopy() const;
    bool isProgramModified() const noexcept;
    juce::String currentPatchUri() const;

    // Bank & preset management
    int getNumBanks() const;
    juce::String getBankName(int bankIdx) const;
    juce::String getBankId(int bankIdx) const;
    bool isBankFactory(int bankIdx) const;
    int getBankSize(int bankIdx) const;
    dm12::Dm12Program getBankProgram(int bankIdx, int slotIdx) const;
    int getCurrentBankIndex() const noexcept { return currentBank_.load(std::memory_order_relaxed); }
    int getCurrentSlotIndex() const noexcept { return currentSlot_.load(std::memory_order_relaxed); }

    void selectBankAndSlot(int bankIdx, int slotIdx, bool recordUndo = true);
    void selectPatchByUri(const juce::String &uri);
    void stepProgram(int delta);
    void stepBank(int delta);
    void loadInitPatch();
    void revertCurrentPatch();

    // COMPARE (hardware Edited vs Stored) & Dual-Slot A/B & Coalesced Undo/Redo
    bool isCompareActive() const noexcept { return compareActive_.load(std::memory_order_relaxed); }
    void setCompareActive(bool active);
    void toggleCompare() { setCompareActive(!isCompareActive()); }

    bool canUndo() const noexcept { return undoManager_.canUndo(); }
    bool canRedo() const noexcept { return undoManager_.canRedo(); }
    bool performUndo();
    bool performRedo();
    void recordUndoSnapshot(const juce::String &groupTag = {});

    int abActiveSlot() const noexcept { return abSlots_.activeSlot(); }
    void selectAbSlot(int slot);
    void copyActiveAbSlot();
    void copyAbAtoB();
    void copyAbBtoA();

    // Sound design: Randomize, Mutate, Section Copy/Paste/Reset, Patch Clipboard
    void randomizeSection(Dm12RandomizeScope scope, uint32_t seed = 0);
    void mutateCurrentPatch(float amount01, uint32_t seed = 0);
    bool copySection(Dm12SectionKind kind, int modSlotIndex = 0);
    bool pasteSection(Dm12SectionKind kind, int modSlotIndex = 0);
    bool canPasteSection(Dm12SectionKind kind) const noexcept;
    void resetSection(Dm12SectionKind kind, int modSlotIndex = 0);
    void copyPatchToClipboard() const;
    bool pastePatchFromClipboard();

    // User Bank CRUD, Import/Export .syx & .zip
    bool writeCurrentProgram(const juce::String &newName, uint8_t category, juce::String &statusMsg, bool forceNewSlot = false);
    bool createUserBank(const juce::String &bankName, juce::String &statusMsg);
    bool renameUserBank(const juce::String &bankId, const juce::String &newName, juce::String &statusMsg);
    bool deleteUserBank(const juce::String &bankId, juce::String &statusMsg);
    bool exportCurrentProgramSyx(const juce::File &destFile, juce::String &statusMsg) const;
    bool exportCurrentBankSyx(const juce::File &destFile, juce::String &statusMsg) const;
    bool exportCurrentBankZip(const juce::File &destFile, juce::String &statusMsg) const;
    int importSyxOrZipFiles(const juce::StringArray &paths, juce::String &statusMsg);
    void rescanUserBanks();
    juce::File getUserBanksFolder() const;
    void setUserBanksFolderForTesting(const juce::File &dir);

    // Extended Settings, Microtuning, Built-in CC Profiles, Drag-to-DAW
    suite::ExtendedSettings getExtendedSettings() const;
    void applyExtendedSettings(const suite::ExtendedSettings &settings, bool markDirty = true);
    bool saveDefaultPreferences() const;
    bool loadScalaFile(const juce::File &sclFile);
    bool loadKbmFile(const juce::File &kbmFile);
    bool loadTunFile(const juce::File &tunFile);
    void resetMicrotuning();
    void applyBuiltinCcProfile(const juce::String &profileKey);
    int currentReportedLatencySamples() const noexcept { return reportedLatencySamples_.load(std::memory_order_relaxed); }

    juce::File renderPreviewWavFile() const;
    juce::File renderPatternMidiFile() const;

    // Performance UI -> Audio thread events (lock-free)
    void uiNoteOn(int midiNote, float velocity01);
    void uiNoteOff(int midiNote);
    void uiPitchWheel(float bipolar);
    void uiModWheel(float norm01);
    void uiAftertouch(float norm01);
    void uiPanic();
    void uiTapTempo();
    void triggerAutoAudition(bool start);

    // Chord / PolyChord / Global options
    void setChordEnabled(bool on);
    bool isChordEnabled() const noexcept { return chordEnabled_.load(std::memory_order_relaxed); }
    void setPolyChordEnabled(bool on);
    bool isPolyChordEnabled() const noexcept { return polyChordEnabled_.load(std::memory_order_relaxed); }
    void learnChordFromHeld();
    dm12::ChordMemory getChordMemoryCopy() const;
    void setChordMemoryFromUi(const dm12::ChordMemory &cm);
    void setPitchBendHeldOnly(bool heldOnly);
    bool isPitchBendHeldOnly() const noexcept { return pbHeldOnly_.load(std::memory_order_relaxed); }
    void setGlobalTranspose(int semitones);
    int getGlobalTranspose() const noexcept { return globalTranspose_.load(std::memory_order_relaxed); }

    // Live UI telemetry snapshot (wait-free TripleBuffer read)
    Dm12UiTelemetry getFullTelemetrySnapshot() noexcept;
    dm12::Telemetry getTelemetrySnapshot() noexcept;
    int getLastEditedParamOffset() const noexcept { return lastEditedOffset_.load(std::memory_order_relaxed); }
    bool isKeyDownUi(int midiNote) const noexcept;
    uint32_t getUiChangeCounter() const noexcept { return uiChangeCounter_.load(std::memory_order_relaxed); }
    std::vector<suite::ParamChoiceItem> getSynthParamChoices() const;

    static juce::String paramIdForOffset(int offset);
    static juce::String macroIdForIndex(int idx);
    static uint8_t categoryFromName(const juce::String &catStr);
    static const juce::String kMasterVolId;
    static const juce::String kOctaveShiftId;
    static const juce::String kUnisonVoicesId;
    static const juce::String kUnisonPolyId;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged(const juce::String &parameterID, float newValue) override;
    void timerCallback() override;

    void syncUnisonCachesFromPolyMode(uint8_t polyMode) noexcept;
    void pushProgramToApvts(const dm12::Dm12Program &prog, bool notifyHost);
    void queueProgramToAudio(const dm12::Dm12Program &prog);
    void publishMacroRoutingSnapshot();
    void publishTuningTable();
    void publishChordMemory();
    void syncPatchBankManager();
    void updateModifiedFlagLocked();
    void loadFactoryBank();
    int loadBankFileInternal(const juce::File &file, bool copyToUserDir, int &firstLoadedBankOut);
    juce::MemoryBlock captureCompactPatchState() const;
    void applyCompactPatchState(const juce::MemoryBlock &block);

    struct UiEvent {
        enum Type : uint8_t { NoteOn, NoteOff, PitchWheel, ModWheel, Aftertouch, Panic, Param, ChordCfg, LearnChord };
        Type type = NoteOn;
        int i1 = 0;
        int i2 = 0;
        float f1 = 0.0f;
    };

    struct IncomingPcEvent {
        int bankMsb = 0;
        int bankLsb = 0;
        int program = 0;
    };

    struct AudioParamSyncEvent {
        int offset = -1; // -1 when isMasterVol
        uint8_t value = 0;
        bool isMasterVol = false;
        float masterVolNorm = 0.85f;
    };

    struct MacroTargetResolved {
        int offset = -1;
        float depth = 0.0f;
        bool bipolar = false;
    };

    struct MacroRoutingSnapshot {
        std::array<std::array<MacroTargetResolved, suite::MacroSlot::kMaxTargets>, suite::ExtendedSettings::kNumMacros> slots{};
        std::array<float, suite::ExtendedSettings::kNumMacros> values{};
        bool anyActive = false;
    };

    static void engineMidiOutTrampoline(void *ctx, const dm12::MidiOutNoteEvent &ev) noexcept;
    static void engineMidiParamTrampoline(void *ctx, int offset, uint8_t value,
                                          bool isMasterVol, float masterVolNorm) noexcept;

    void pushUiEvent(const UiEvent &ev) noexcept;
    void applyMidiOutEvent(const dm12::MidiOutNoteEvent &ev) noexcept;
    void applyAudioThreadMacros() noexcept;

    juce::AudioProcessorValueTreeState apvts_;
    MidiCcMapping midiCc_;
    dm12::Dm12Engine engine_;
    suite::SafetyLimiter safetyLimiter_;

    // O(1) APVTS ID -> offset / special ID map (built once in constructor, immutable thereafter)
    std::unordered_map<juce::String, int> paramIdToOffset_;
    std::array<std::atomic<uint8_t>, dm12::RAW_PROGRAM_SIZE> apvtsPendingBytes_{};
    std::array<std::atomic<uint64_t>, 4> apvtsDirtyBits_{};
    std::atomic<bool> apvtsHasDirty_{false};
    std::atomic<uint32_t> programSwapGen_{0};
    std::atomic<uint32_t> paramEditGen_{0};

    // Gesture tracking on message thread
    int activeGestureOffset_ = -1;
    bool activeMasterVolGesture_ = false;
    bool activeUnisonVoicesGesture_ = false;
    std::atomic<bool> updatingPolyFromUnisonUi_{false};

    mutable std::mutex stateMutex_;
    std::vector<Dm12Bank> banks_;
    dm12::Dm12Program currentProgram_;
    dm12::Dm12Program storedProgram_;
    dm12::Dm12Program compareBackup_;
    dm12::ChordMemory chordMemHost_;
    suite::ExtendedSettings extendedSettings_;
    suite::TuningTable tuningTable_;
    suite::MtsEspClient mtsClient_;
    suite::PatchBankManager patchManager_{"OpenAM-DM12"};
    suite::StateUndoManager undoManager_;
    suite::AbCompareSlots abSlots_;
    suite::LastSessionState lastSessionState_;

    // Section clipboard
    Dm12SectionKind sectionClipKind_ = Dm12SectionKind::FullPatch;
    std::vector<uint8_t> sectionClipBytes_;

    std::atomic<int> currentBank_{0};
    std::atomic<int> currentSlot_{0};
    std::atomic<bool> compareActive_{false};
    std::atomic<bool> programModified_{false};
    std::atomic<bool> suppressApvtsSync_{false};
    std::atomic<int> lastEditedOffset_{dm12::P_UNISON_DETUNE};
    std::atomic<uint32_t> uiChangeCounter_{1};

    // Lock-free inter-thread transports (ZERO SpinLocks!)
    suite::SpscRing<dm12::Dm12Program, 8> pendingProgramRing_;
    suite::SpscRing<dm12::Dm12Program, 8> incomingSyxRing_;
    std::atomic<uint32_t> incomingSyxCounter_{0};
    uint32_t lastHandledSyxCounter_ = 0;

    suite::SpscRing<UiEvent, 512> uiEventRing_;
    suite::SpscRing<IncomingPcEvent, 32> incomingPcRing_;
    suite::SpscRing<AudioParamSyncEvent, 128> audioParamSyncRing_;

    suite::TripleBuffer<Dm12UiTelemetry> telemetryBuf_{};
    suite::TripleBuffer<suite::RtSettings> rtSettingsBuf_{};
    suite::TripleBuffer<std::array<float, 128>> tuningTableBuf_{};
    suite::TripleBuffer<dm12::ChordMemory> chordMemBuf_{};
    suite::TripleBuffer<MacroRoutingSnapshot> macroRoutingBuf_{};

    std::array<std::atomic<uint8_t>, 128> activeNotesUi_{};
    std::array<std::atomic<uint8_t>, dm12::RAW_PROGRAM_SIZE> rawCache_{};
    std::array<std::atomic<uint8_t>, dm12::RAW_PROGRAM_SIZE> storedRawCache_{};
    std::array<std::atomic<float>, suite::ExtendedSettings::kNumMacros> macroValues_{};

    // Audio-thread-only state (touched solely inside prepareToPlay/processBlock)
    double currentSampleRate_ = 48000.0;
    int midiBankMsb_ = 0;
    int midiBankLsb_ = 0;
    int midiChannelFilter_ = 0;
    bool mpeEnabled_ = false;
    bool sustainInverted_ = false;
    static constexpr int kAuxDelaySize = suite::SafetyLimiter::kLookaheadSamples;
    std::array<std::array<float, kAuxDelaySize>, 4> auxDelay_{};
    int auxDelayPos_ = 0;
    bool prevAuxLookahead_ = false;
    bool bypassed_ = false;
    float cpuLoadSmooth_ = 0.0f;
    bool midiOutEnabledAudio_ = true;
    juce::MidiBuffer midiOutScratch_;
    std::array<uint8_t, dm12::RAW_PROGRAM_SIZE> audioBaseRaw_{};

    // Latency PDC tracking (setLatencySamples called ONLY from prepareToPlay or message thread!)
    std::atomic<int> desiredLatencySamples_{0};
    std::atomic<int> reportedLatencySamples_{0};

    // Performance & global flags
    std::atomic<bool> chordEnabled_{false};
    std::atomic<bool> polyChordEnabled_{false};
    std::atomic<bool> pbHeldOnly_{false};
    std::atomic<int> globalTranspose_{0};
    std::atomic<int> octaveShiftCache_{0};
    std::atomic<float> masterVolCache_{0.85f};
    std::atomic<int> unisonVoicesCache_{4};
    std::atomic<int> unisonVoicesOverride_{0};
    std::atomic<int> unisonPolyCache_{1};
    std::atomic<int> unisonModelCache_{1};
    std::atomic<uint8_t> lastNonUniPolyMode_{dm12::POLY_36};
    double lastTapTimeSec_ = 0.0;
    bool autoAuditionActive_ = false;
    std::array<int, 3> autoAuditionNotes_{{60, 64, 67}};
    int autoAuditionCount_ = 0;

    juce::File customUserBanksDir_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAmDm12Processor)
};
