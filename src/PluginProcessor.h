/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include "Dm12Engine.h"
#include "Dm12Program.h"
#include "Dm12Syx.h"

#include <array>
#include <atomic>
#include <mutex>
#include <vector>

struct Dm12Bank {
    juce::String name;
    bool isFactory = false;
    juce::File sourceFile;
    std::vector<dm12::Dm12Program> programs;
};

class OpenAmDm12Processor : public juce::AudioProcessor,
                            private juce::AudioProcessorValueTreeState::Listener,
                            private juce::AsyncUpdater {
public:
    OpenAmDm12Processor();
    ~OpenAmDm12Processor() override;

    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override;
    bool isBusesLayoutSupported(const BusesLayout &layouts) const override;
    void processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midiMessages) override;

    juce::AudioProcessorEditor *createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return "OpenAM-DM12"; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 4.0; }

    int getNumPrograms() override;
    int getCurrentProgram() override;
    void setCurrentProgram(int index) override;
    const juce::String getProgramName(int index) override;
    void changeProgramName(int index, const juce::String &newName) override;

    void getStateInformation(juce::MemoryBlock &destData) override;
    void setStateInformation(const void *data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState &apvts() noexcept { return apvts_; }

    // Program & parameter access for UI
    uint8_t getRawParam(int offset) const noexcept;
    void setRawParamFromUi(int offset, uint8_t value);
    void setMasterVolumeFromUi(float norm01);
    float getMasterVolume() const noexcept;
    void setOctaveShiftFromUi(int octaves);
    int getOctaveShift() const noexcept;

    dm12::Dm12Program getCurrentProgramCopy() const;
    dm12::Dm12Program getStoredProgramCopy() const;
    bool isProgramModified() const noexcept;

    // Bank & preset management
    int getNumBanks() const;
    juce::String getBankName(int bankIdx) const;
    bool isBankFactory(int bankIdx) const;
    int getBankSize(int bankIdx) const;
    dm12::Dm12Program getBankProgram(int bankIdx, int slotIdx) const;
    int getCurrentBankIndex() const noexcept { return currentBank_.load(std::memory_order_relaxed); }
    int getCurrentSlotIndex() const noexcept { return currentSlot_.load(std::memory_order_relaxed); }

    void selectBankAndSlot(int bankIdx, int slotIdx);
    void stepProgram(int delta);
    void stepBank(int delta);
    void loadInitPatch();

    // COMPARE & WRITE / EXPORT / IMPORT
    bool isCompareActive() const noexcept { return compareActive_.load(std::memory_order_relaxed); }
    void setCompareActive(bool active);
    void toggleCompare() { setCompareActive(!isCompareActive()); }

    bool writeCurrentProgram(const juce::String &newName, uint8_t category, juce::String &statusMsg);
    bool exportCurrentProgramSyx(const juce::File &destFile, juce::String &statusMsg) const;
    bool exportCurrentBankSyx(const juce::File &destFile, juce::String &statusMsg) const;
    int importSyxOrZipFiles(const juce::StringArray &paths, juce::String &statusMsg);
    void rescanUserBanks();
    juce::File getUserBanksFolder() const;
    void setUserBanksFolderForTesting(const juce::File &dir);

    // Performance UI -> Audio thread events (lock-free)
    void uiNoteOn(int midiNote, float velocity01);
    void uiNoteOff(int midiNote);
    void uiPitchWheel(float bipolar);
    void uiModWheel(float norm01);
    void uiAftertouch(float norm01);
    void uiPanic();
    void uiTapTempo();

    // Chord / PolyChord / Global options
    void setChordEnabled(bool on);
    bool isChordEnabled() const noexcept { return chordEnabled_.load(std::memory_order_relaxed); }
    void setPolyChordEnabled(bool on);
    bool isPolyChordEnabled() const noexcept { return polyChordEnabled_.load(std::memory_order_relaxed); }
    void learnChordFromHeld();
    void setPitchBendHeldOnly(bool heldOnly);
    bool isPitchBendHeldOnly() const noexcept { return pbHeldOnly_.load(std::memory_order_relaxed); }

    // Live UI telemetry snapshot
    dm12::Telemetry getTelemetrySnapshot() const noexcept;
    int getLastEditedParamOffset() const noexcept { return lastEditedOffset_.load(std::memory_order_relaxed); }
    bool isKeyDownUi(int midiNote) const noexcept;
    uint32_t getUiChangeCounter() const noexcept { return uiChangeCounter_.load(std::memory_order_relaxed); }

    // Helper mapping parameter offset -> APVTS ID
    static juce::String paramIdForOffset(int offset);
    static const juce::String kMasterVolId;
    static const juce::String kOctaveShiftId;

private:
    static juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    void parameterChanged(const juce::String &parameterID, float newValue) override;
    void handleAsyncUpdate() override;

    void pushProgramToApvts(const dm12::Dm12Program &prog);
    void queueProgramToAudio(const dm12::Dm12Program &prog);
    void loadFactoryBank();
    int loadBankFileInternal(const juce::File &file, bool copyToUserDir, int &firstLoadedBankOut);

    struct UiEvent {
        enum Type : uint8_t { NoteOn, NoteOff, PitchWheel, ModWheel, Aftertouch, Panic, TapTempo, Param, ChordCfg, LearnChord };
        Type type = NoteOn;
        int i1 = 0;
        int i2 = 0;
        float f1 = 0.0f;
    };

    void pushUiEvent(const UiEvent &ev) noexcept;

    juce::AudioProcessorValueTreeState apvts_;
    dm12::Dm12Engine engine_;

    mutable std::mutex stateMutex_;
    std::vector<Dm12Bank> banks_;
    dm12::Dm12Program currentProgram_;
    dm12::Dm12Program storedProgram_;
    dm12::Dm12Program compareBackup_;
    std::atomic<int> currentBank_{0};
    std::atomic<int> currentSlot_{0};
    std::atomic<bool> compareActive_{false};
    std::atomic<bool> suppressApvtsSync_{false};
    std::atomic<int> lastEditedOffset_{dm12::P_UNISON_DETUNE};
    std::atomic<uint32_t> uiChangeCounter_{1};

    // Pending program transfer UI -> Audio
    juce::SpinLock pendingProgLock_;
    dm12::Dm12Program pendingProgram_;
    std::atomic<bool> hasPendingProgram_{false};

    // Incoming SysEx transfer Audio -> UI
    juce::SpinLock incomingSyxLock_;
    dm12::Dm12Program incomingSyxProgram_;
    std::atomic<bool> hasIncomingSyx_{false};

    // Lock-free SPSC ring buffer for UI events -> Audio thread
    static constexpr int kUiFifoSize = 512;
    juce::AbstractFifo uiFifo_{kUiFifoSize};
    std::array<UiEvent, kUiFifoSize> uiFifoBuf_{};

    // Telemetry snapshot (updated at end of processBlock)
    mutable juce::SpinLock telemetryLock_;
    dm12::Telemetry telemetryCache_{};
    std::array<std::atomic<uint8_t>, 128> activeNotesUi_{};

    // Performance & global flags
    std::atomic<bool> chordEnabled_{false};
    std::atomic<bool> polyChordEnabled_{false};
    std::atomic<bool> pbHeldOnly_{false};
    std::atomic<int> octaveShiftCache_{0};
    std::atomic<float> masterVolCache_{0.85f};
    double lastTapTimeSec_ = 0.0;

    // Raw parameter cache for instant lock-free UI reads
    std::array<std::atomic<uint8_t>, dm12::RAW_PROGRAM_SIZE> rawCache_{};

    juce::File customUserBanksDir_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAmDm12Processor)
};
