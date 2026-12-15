/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "BinaryData.h"

#include <algorithm>
#include <cmath>
#include <cstring>

const juce::String OpenAmDm12Processor::kMasterVolId = "master_volume";
const juce::String OpenAmDm12Processor::kOctaveShiftId = "octave_shift";

juce::String OpenAmDm12Processor::paramIdForOffset(int offset)
{
    return juce::String(dm12::paramMeta(offset).id);
}

juce::AudioProcessorValueTreeState::ParameterLayout OpenAmDm12Processor::createParameterLayout()
{
    std::vector<std::unique_ptr<juce::RangedAudioParameter>> params;
    params.reserve(172);

    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (!dm12::isSynthParam(i)) {
            continue;
        }
        const auto &m = dm12::paramMeta(i);
        params.push_back(std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{m.id, 1},
            juce::String(m.name),
            m.minVal,
            m.maxVal,
            m.defaultVal));
    }

    params.push_back(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{kMasterVolId, 1},
        "MASTER VOLUME",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f),
        0.85f));

    params.push_back(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{kOctaveShiftId, 1},
        "OCTAVE SHIFT",
        -2, 2, 0));

    return {params.begin(), params.end()};
}

OpenAmDm12Processor::OpenAmDm12Processor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      apvts_(*this, nullptr, "PARAMETERS", createParameterLayout())
{
    for (auto &a : activeNotesUi_) {
        a.store(0, std::memory_order_relaxed);
    }

    currentProgram_ = dm12::Dm12Program::initProgram();
    storedProgram_ = currentProgram_;
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(currentProgram_.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }

    // Attach APVTS listeners for every exposed synth parameter
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i)) {
            apvts_.addParameterListener(paramIdForOffset(i), this);
        }
    }
    apvts_.addParameterListener(kMasterVolId, this);
    apvts_.addParameterListener(kOctaveShiftId, this);

    loadFactoryBank();
    rescanUserBanks();
    selectBankAndSlot(0, 0);
}

OpenAmDm12Processor::~OpenAmDm12Processor()
{
    cancelPendingUpdate();
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i)) {
            apvts_.removeParameterListener(paramIdForOffset(i), this);
        }
    }
    apvts_.removeParameterListener(kMasterVolId, this);
    apvts_.removeParameterListener(kOctaveShiftId, this);
}

void OpenAmDm12Processor::loadFactoryBank()
{
    Dm12Bank factory;
    factory.name = "OpenAM-DM12 Factory";
    factory.isFactory = true;
    factory.programs = dm12::parseSyxBank(
        reinterpret_cast<const uint8_t *>(BinaryData::OpenAM_DM12_Factory_syx),
        static_cast<size_t>(BinaryData::OpenAM_DM12_Factory_syxSize));
    if (factory.programs.empty()) {
        factory.programs.push_back(dm12::Dm12Program::initProgram());
    }

    std::lock_guard<std::mutex> lock(stateMutex_);
    banks_.clear();
    banks_.push_back(std::move(factory));
}

juce::File OpenAmDm12Processor::getUserBanksFolder() const
{
    if (customUserBanksDir_ != juce::File()) {
        return customUserBanksDir_;
    }
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("OpenAM-DM12")
        .getChildFile("Banks");
}

void OpenAmDm12Processor::setUserBanksFolderForTesting(const juce::File &dir)
{
    customUserBanksDir_ = dir;
    rescanUserBanks();
}

int OpenAmDm12Processor::loadBankFileInternal(const juce::File &file, bool copyToUserDir, int &firstLoadedBankOut)
{
    if (!file.existsAsFile()) {
        return 0;
    }

    const juce::String ext = file.getFileExtension().toLowerCase();
    int loadedCount = 0;

    auto addBankFromBytes = [&](const juce::String &bankName, const juce::File &srcFile,
                                const uint8_t *data, size_t len) {
        auto progs = dm12::parseSyxBank(data, len);
        if (progs.empty()) {
            return;
        }
        std::lock_guard<std::mutex> lock(stateMutex_);
        // Replace existing user bank with same name if present
        for (size_t i = 1; i < banks_.size(); ++i) {
            if (!banks_[i].isFactory && banks_[i].name.equalsIgnoreCase(bankName)) {
                banks_[i].programs = std::move(progs);
                banks_[i].sourceFile = srcFile;
                if (firstLoadedBankOut < 0) {
                    firstLoadedBankOut = static_cast<int>(i);
                }
                ++loadedCount;
                return;
            }
        }
        Dm12Bank bank;
        bank.name = bankName;
        bank.isFactory = false;
        bank.sourceFile = srcFile;
        bank.programs = std::move(progs);
        banks_.push_back(std::move(bank));
        if (firstLoadedBankOut < 0) {
            firstLoadedBankOut = static_cast<int>(banks_.size()) - 1;
        }
        ++loadedCount;
    };

    if (ext == ".syx") {
        juce::File targetFile = file;
        if (copyToUserDir) {
            const auto userDir = getUserBanksFolder();
            userDir.createDirectory();
            const auto dest = userDir.getChildFile(file.getFileName());
            if (dest != file) {
                file.copyFileTo(dest);
                targetFile = dest;
            }
        }
        juce::MemoryBlock mb;
        if (targetFile.loadFileAsData(mb) && mb.getSize() > 0) {
            addBankFromBytes(targetFile.getFileNameWithoutExtension(), targetFile,
                             static_cast<const uint8_t *>(mb.getData()), mb.getSize());
        }
        return loadedCount;
    }

    if (ext == ".zip") {
        juce::ZipFile zip(file);
        const auto userDir = getUserBanksFolder();
        for (int i = 0; i < zip.getNumEntries(); ++i) {
            const auto *entry = zip.getEntry(i);
            if (!entry || entry->filename.endsWithChar('/')) {
                continue;
            }
            const juce::String entryName = entry->filename;
            if (entryName.startsWith("__MACOSX/") || entryName.contains("/._") || entryName.startsWith("._")) {
                continue;
            }
            if (!entryName.toLowerCase().endsWith(".syx")) {
                continue;
            }
            std::unique_ptr<juce::InputStream> stream(zip.createStreamForEntry(i));
            if (!stream) {
                continue;
            }
            juce::MemoryBlock mb;
            stream->readIntoMemoryBlock(mb);
            if (mb.getSize() == 0) {
                continue;
            }
            const juce::String leafName = juce::File::createFileWithoutCheckingPath(entryName).getFileName();
            juce::File destFile = file;
            if (copyToUserDir) {
                userDir.createDirectory();
                destFile = userDir.getChildFile(leafName);
                destFile.replaceWithData(mb.getData(), mb.getSize());
            }
            addBankFromBytes(juce::File::createFileWithoutCheckingPath(leafName).getFileNameWithoutExtension(),
                             destFile, static_cast<const uint8_t *>(mb.getData()), mb.getSize());
        }
        return loadedCount;
    }

    return 0;
}

void OpenAmDm12Processor::rescanUserBanks()
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (banks_.size() > 1) {
            banks_.erase(banks_.begin() + 1, banks_.end());
        }
    }

    const auto userDir = getUserBanksFolder();
    if (!userDir.isDirectory()) {
        return;
    }

    juce::Array<juce::File> files;
    userDir.findChildFiles(files, juce::File::findFiles, true, "*.syx;*.zip");
    files.sort();

    int dummy = -1;
    for (const auto &f : files) {
        if (f.getFileName().startsWith("._")) {
            continue;
        }
        loadBankFileInternal(f, false, dummy);
    }
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

int OpenAmDm12Processor::importSyxOrZipFiles(const juce::StringArray &paths, juce::String &statusMsg)
{
    int totalBanks = 0;
    int firstBankIdx = -1;
    for (const auto &p : paths) {
        const juce::File f(p);
        if (f.isDirectory()) {
            juce::Array<juce::File> sub;
            f.findChildFiles(sub, juce::File::findFiles, true, "*.syx;*.zip");
            sub.sort();
            for (const auto &sf : sub) {
                if (!sf.getFileName().startsWith("._")) {
                    totalBanks += loadBankFileInternal(sf, true, firstBankIdx);
                }
            }
            continue;
        }
        totalBanks += loadBankFileInternal(f, true, firstBankIdx);
    }

    if (totalBanks > 0 && firstBankIdx >= 0) {
        selectBankAndSlot(firstBankIdx, 0);
        statusMsg = "Imported " + juce::String(totalBanks) + " .syx bank" + (totalBanks > 1 ? "s" : "");
    } else {
        statusMsg = "No valid DeepMind 12 .syx patches found";
    }
    return totalBanks;
}

void OpenAmDm12Processor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    engine_.prepare(sampleRate, samplesPerBlock);
    engine_.setMasterVolume(masterVolCache_.load(std::memory_order_relaxed));
    engine_.setOctaveShift(octaveShiftCache_.load(std::memory_order_relaxed));
    engine_.setPitchBendHeldOnly(pbHeldOnly_.load(std::memory_order_relaxed));
    engine_.chordMemory().chordEnabled = chordEnabled_.load(std::memory_order_relaxed);
    engine_.chordMemory().polyChordEnabled = polyChordEnabled_.load(std::memory_order_relaxed);

    dm12::Dm12Program copy;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        copy = currentProgram_;
    }
    engine_.loadProgram(copy);
}

void OpenAmDm12Processor::releaseResources()
{
    engine_.allNotesOff();
}

bool OpenAmDm12Processor::isBusesLayoutSupported(const BusesLayout &layouts) const
{
    const auto &out = layouts.getMainOutputChannelSet();
    return out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono();
}

void OpenAmDm12Processor::processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midiMessages)
{
    juce::ScopedNoDenormals noDenormals;

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0) {
        return;
    }

    // 1. Sync host tempo if available
    if (auto *ph = getPlayHead()) {
        if (const auto pos = ph->getPosition()) {
            const double bpm = pos->getBpm().orFallback(120.0);
            const bool playing = pos->getIsPlaying();
            engine_.setHostTempo(bpm, playing);
        }
    }

    // 2. Apply pending full program swap (non-blocking tryLock on SpinLock)
    if (hasPendingProgram_.load(std::memory_order_acquire)) {
        const juce::SpinLock::ScopedTryLockType sl(pendingProgLock_);
        if (sl.isLocked()) {
            engine_.loadProgram(pendingProgram_);
            hasPendingProgram_.store(false, std::memory_order_release);
        }
    }

    // 3. Drain lock-free UI event FIFO
    {
        int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
        uiFifo_.prepareToRead(uiFifo_.getNumReady(), start1, size1, start2, size2);
        auto handleEv = [&](const UiEvent &ev) {
            switch (ev.type) {
                case UiEvent::NoteOn:
                    engine_.noteOn(ev.i1, ev.f1);
                    if (ev.i1 >= 0 && ev.i1 < 128) activeNotesUi_[static_cast<size_t>(ev.i1)].store(1, std::memory_order_relaxed);
                    break;
                case UiEvent::NoteOff:
                    engine_.noteOff(ev.i1);
                    if (ev.i1 >= 0 && ev.i1 < 128) activeNotesUi_[static_cast<size_t>(ev.i1)].store(0, std::memory_order_relaxed);
                    break;
                case UiEvent::PitchWheel: engine_.setPitchWheel(ev.f1); break;
                case UiEvent::ModWheel:   engine_.setModWheel(ev.f1); break;
                case UiEvent::Aftertouch: engine_.setAftertouch(ev.f1); break;
                case UiEvent::Panic:
                    engine_.panic();
                    for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
                    break;
                case UiEvent::TapTempo:
                    engine_.tapTempo(static_cast<double>(ev.f1));
                    rawCache_[dm12::P_ARP_RATE].store(engine_.getParam(dm12::P_ARP_RATE), std::memory_order_relaxed);
                    break;
                case UiEvent::Param:
                    engine_.setParam(ev.i1, static_cast<uint8_t>(ev.i2));
                    break;
                case UiEvent::ChordCfg:
                    engine_.chordMemory().chordEnabled = (ev.i1 != 0);
                    engine_.chordMemory().polyChordEnabled = (ev.i2 != 0);
                    break;
                case UiEvent::LearnChord:
                    engine_.learnChordFromHeldNotes();
                    break;
            }
        };
        for (int i = 0; i < size1; ++i) handleEv(uiFifoBuf_[static_cast<size_t>(start1 + i)]);
        for (int i = 0; i < size2; ++i) handleEv(uiFifoBuf_[static_cast<size_t>(start2 + i)]);
        uiFifo_.finishedRead(size1 + size2);
    }

    engine_.setMasterVolume(masterVolCache_.load(std::memory_order_relaxed));
    engine_.setOctaveShift(octaveShiftCache_.load(std::memory_order_relaxed));
    engine_.setPitchBendHeldOnly(pbHeldOnly_.load(std::memory_order_relaxed));

    // 4. Sample-accurate MIDI rendering
    const int numCh = buffer.getNumChannels();
    float *outL = buffer.getWritePointer(0);
    float *outR = (numCh >= 2) ? buffer.getWritePointer(1) : outL;
    for (int ch = 2; ch < numCh; ++ch) {
        buffer.clear(ch, 0, numSamples);
    }

    // For mono output, render into a tiny stack scratch for R when needed
    std::array<float, 512> scratchR{};
    auto renderSlice = [&](int startSample, int count) {
        if (count <= 0) return;
        if (numCh >= 2) {
            engine_.render(outL + startSample, outR + startSample, count);
            return;
        }
        int done = 0;
        while (done < count) {
            const int n = std::min<int>(static_cast<int>(scratchR.size()), count - done);
            engine_.render(outL + startSample + done, scratchR.data(), n);
            for (int i = 0; i < n; ++i) {
                outL[startSample + done + i] = 0.5f * (outL[startSample + done + i] + scratchR[static_cast<size_t>(i)]);
            }
            done += n;
        }
    };

    int cursor = 0;
    for (const auto metadata : midiMessages) {
        const int evPos = std::clamp(metadata.samplePosition, cursor, numSamples);
        if (evPos > cursor) {
            renderSlice(cursor, evPos - cursor);
            cursor = evPos;
        }

        const auto msg = metadata.getMessage();
        if (msg.isNoteOn()) {
            const int note = msg.getNoteNumber();
            engine_.noteOn(note, msg.getFloatVelocity());
            if (note >= 0 && note < 128) activeNotesUi_[static_cast<size_t>(note)].store(1, std::memory_order_relaxed);
        } else if (msg.isNoteOff()) {
            const int note = msg.getNoteNumber();
            engine_.noteOff(note, msg.getFloatVelocity());
            if (note >= 0 && note < 128) activeNotesUi_[static_cast<size_t>(note)].store(0, std::memory_order_relaxed);
        } else if (msg.isPitchWheel()) {
            const float pb = (static_cast<float>(msg.getPitchWheelValue()) - 8192.0f) / 8192.0f;
            engine_.setPitchWheel(pb);
        } else if (msg.isChannelPressure()) {
            engine_.setAftertouch(static_cast<float>(msg.getChannelPressureValue()) / 127.0f);
        } else if (msg.isController()) {
            engine_.handleMidiCc(msg.getControllerNumber(), msg.getControllerValue());
        } else if (msg.isAllNotesOff()) {
            engine_.allNotesOff();
            for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
        } else if (msg.isAllSoundOff()) {
            engine_.panic();
            for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
        } else if (msg.isSysEx()) {
            // Live DeepMind 12 SysEx Single Program or Edit Buffer dump receive!
            dm12::Dm12Program rxProg;
            if (dm12::parseSingleSyxMessage(msg.getRawData(), static_cast<size_t>(msg.getRawDataSize()), rxProg)) {
                engine_.loadProgram(rxProg);
                const juce::SpinLock::ScopedTryLockType sl(incomingSyxLock_);
                if (sl.isLocked()) {
                    incomingSyxProgram_ = rxProg;
                    hasIncomingSyx_.store(true, std::memory_order_release);
                    triggerAsyncUpdate();
                }
            }
        }
    }

    if (cursor < numSamples) {
        renderSlice(cursor, numSamples - cursor);
    }

    // 5. Publish telemetry snapshot (non-blocking)
    {
        const juce::SpinLock::ScopedTryLockType sl(telemetryLock_);
        if (sl.isLocked()) {
            telemetryCache_ = engine_.telemetry();
        }
    }
}

void OpenAmDm12Processor::handleAsyncUpdate()
{
    if (!hasIncomingSyx_.load(std::memory_order_acquire)) {
        return;
    }
    dm12::Dm12Program rx;
    {
        const juce::SpinLock::ScopedLockType sl(incomingSyxLock_);
        rx = incomingSyxProgram_;
        hasIncomingSyx_.store(false, std::memory_order_release);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = rx;
        storedProgram_ = rx;
    }
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(rx.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    pushProgramToApvts(rx);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::parameterChanged(const juce::String &parameterID, float newValue)
{
    if (parameterID == kMasterVolId) {
        masterVolCache_.store(std::clamp(newValue, 0.0f, 1.0f), std::memory_order_relaxed);
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (parameterID == kOctaveShiftId) {
        octaveShiftCache_.store(std::clamp(static_cast<int>(std::lround(newValue)), -2, 2), std::memory_order_relaxed);
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (suppressApvtsSync_.load(std::memory_order_relaxed)) {
        return;
    }

    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (!dm12::isSynthParam(i)) {
            continue;
        }
        const auto &m = dm12::paramMeta(i);
        if (parameterID == m.id) {
            const int iv = std::clamp(static_cast<int>(std::lround(newValue)), m.minVal, m.maxVal);
            const uint8_t rawByte = m.isSignedInt8
                ? static_cast<uint8_t>(static_cast<int8_t>(iv))
                : static_cast<uint8_t>(iv);

            rawCache_[static_cast<size_t>(i)].store(rawByte, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                currentProgram_.raw[static_cast<size_t>(i)] = rawByte;
            }
            pushUiEvent({UiEvent::Param, i, static_cast<int>(rawByte), 0.0f});
            lastEditedOffset_.store(i, std::memory_order_relaxed);
            uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
            return;
        }
    }
}

void OpenAmDm12Processor::pushProgramToApvts(const dm12::Dm12Program &prog)
{
    suppressApvtsSync_.store(true, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (!dm12::isSynthParam(i)) {
            continue;
        }
        const auto &m = dm12::paramMeta(i);
        if (auto *p = apvts_.getParameter(m.id)) {
            const int v = m.isSignedInt8
                ? static_cast<int>(static_cast<int8_t>(prog.raw[static_cast<size_t>(i)]))
                : static_cast<int>(prog.raw[static_cast<size_t>(i)]);
            p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(std::clamp(v, m.minVal, m.maxVal))));
        }
    }
    suppressApvtsSync_.store(false, std::memory_order_relaxed);
}

void OpenAmDm12Processor::queueProgramToAudio(const dm12::Dm12Program &prog)
{
    const juce::SpinLock::ScopedLockType sl(pendingProgLock_);
    pendingProgram_ = prog;
    hasPendingProgram_.store(true, std::memory_order_release);
}

void OpenAmDm12Processor::pushUiEvent(const UiEvent &ev) noexcept
{
    int start1 = 0, size1 = 0, start2 = 0, size2 = 0;
    uiFifo_.prepareToWrite(1, start1, size1, start2, size2);
    if (size1 > 0) {
        uiFifoBuf_[static_cast<size_t>(start1)] = ev;
        uiFifo_.finishedWrite(1);
    }
}

uint8_t OpenAmDm12Processor::getRawParam(int offset) const noexcept
{
    if (offset < 0 || offset >= dm12::RAW_PROGRAM_SIZE) {
        return 0;
    }
    return rawCache_[static_cast<size_t>(offset)].load(std::memory_order_relaxed);
}

void OpenAmDm12Processor::setRawParamFromUi(int offset, uint8_t value)
{
    if (offset < 0 || offset >= dm12::RAW_PROGRAM_SIZE) {
        return;
    }
    if (compareActive_.load(std::memory_order_relaxed)) {
        setCompareActive(false);
    }

    const auto &m = dm12::paramMeta(offset);
    if (dm12::isSynthParam(offset)) {
        if (auto *p = apvts_.getParameter(m.id)) {
            const int v = m.isSignedInt8 ? static_cast<int>(static_cast<int8_t>(value)) : static_cast<int>(value);
            p->beginChangeGesture();
            p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(std::clamp(v, m.minVal, m.maxVal))));
            p->endChangeGesture();
            return;
        }
    }

    rawCache_[static_cast<size_t>(offset)].store(value, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_.raw[static_cast<size_t>(offset)] = value;
    }
    pushUiEvent({UiEvent::Param, offset, static_cast<int>(value), 0.0f});
    lastEditedOffset_.store(offset, std::memory_order_relaxed);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::setMasterVolumeFromUi(float norm01)
{
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    if (auto *p = apvts_.getParameter(kMasterVolId)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(clamped);
        p->endChangeGesture();
    }
}

float OpenAmDm12Processor::getMasterVolume() const noexcept
{
    return masterVolCache_.load(std::memory_order_relaxed);
}

void OpenAmDm12Processor::setOctaveShiftFromUi(int octaves)
{
    const int clamped = std::clamp(octaves, -2, 2);
    if (auto *p = apvts_.getParameter(kOctaveShiftId)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(clamped)));
        p->endChangeGesture();
    }
}

int OpenAmDm12Processor::getOctaveShift() const noexcept
{
    return octaveShiftCache_.load(std::memory_order_relaxed);
}

dm12::Dm12Program OpenAmDm12Processor::getCurrentProgramCopy() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return currentProgram_;
}

dm12::Dm12Program OpenAmDm12Processor::getStoredProgramCopy() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return storedProgram_;
}

bool OpenAmDm12Processor::isProgramModified() const noexcept
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return currentProgram_.raw != storedProgram_.raw;
}

int OpenAmDm12Processor::getNumBanks() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return static_cast<int>(banks_.size());
}

juce::String OpenAmDm12Processor::getBankName(int bankIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) {
        return {};
    }
    return banks_[static_cast<size_t>(bankIdx)].name;
}

bool OpenAmDm12Processor::isBankFactory(int bankIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) {
        return false;
    }
    return banks_[static_cast<size_t>(bankIdx)].isFactory;
}

int OpenAmDm12Processor::getBankSize(int bankIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) {
        return 0;
    }
    return static_cast<int>(banks_[static_cast<size_t>(bankIdx)].programs.size());
}

dm12::Dm12Program OpenAmDm12Processor::getBankProgram(int bankIdx, int slotIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) {
        return dm12::Dm12Program::initProgram();
    }
    const auto &progs = banks_[static_cast<size_t>(bankIdx)].programs;
    if (slotIdx < 0 || slotIdx >= static_cast<int>(progs.size())) {
        return dm12::Dm12Program::initProgram();
    }
    return progs[static_cast<size_t>(slotIdx)];
}

void OpenAmDm12Processor::selectBankAndSlot(int bankIdx, int slotIdx)
{
    dm12::Dm12Program chosen;
    int clampedBank = 0;
    int clampedSlot = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (banks_.empty()) {
            return;
        }
        clampedBank = std::clamp(bankIdx, 0, static_cast<int>(banks_.size()) - 1);
        const auto &progs = banks_[static_cast<size_t>(clampedBank)].programs;
        if (progs.empty()) {
            return;
        }
        clampedSlot = std::clamp(slotIdx, 0, static_cast<int>(progs.size()) - 1);
        chosen = progs[static_cast<size_t>(clampedSlot)];
        currentProgram_ = chosen;
        storedProgram_ = chosen;
    }

    compareActive_.store(false, std::memory_order_relaxed);
    currentBank_.store(clampedBank, std::memory_order_relaxed);
    currentSlot_.store(clampedSlot, std::memory_order_relaxed);

    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(chosen.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }

    queueProgramToAudio(chosen);
    pushProgramToApvts(chosen);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::stepProgram(int delta)
{
    const int b = getCurrentBankIndex();
    const int sz = getBankSize(b);
    if (sz <= 0) return;
    int next = (getCurrentSlotIndex() + delta) % sz;
    if (next < 0) next += sz;
    selectBankAndSlot(b, next);
}

void OpenAmDm12Processor::stepBank(int delta)
{
    const int n = getNumBanks();
    if (n <= 0) return;
    int next = (getCurrentBankIndex() + delta) % n;
    if (next < 0) next += n;
    selectBankAndSlot(next, 0);
}

void OpenAmDm12Processor::loadInitPatch()
{
    auto p = dm12::Dm12Program::initProgram();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = p;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(p.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    queueProgramToAudio(p);
    pushProgramToApvts(p);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::setCompareActive(bool active)
{
    if (compareActive_.load(std::memory_order_relaxed) == active) {
        return;
    }
    dm12::Dm12Program target;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (active) {
            compareBackup_ = currentProgram_;
            currentProgram_ = storedProgram_;
        } else {
            currentProgram_ = compareBackup_;
        }
        target = currentProgram_;
    }
    compareActive_.store(active, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(target.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    queueProgramToAudio(target);
    pushProgramToApvts(target);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

bool OpenAmDm12Processor::writeCurrentProgram(const juce::String &newName, uint8_t category, juce::String &statusMsg)
{
    dm12::Dm12Program prog;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_.setName(newName.toStdString());
        currentProgram_.setCategory(std::min<uint8_t>(category, dm12::NUM_CATEGORIES - 1));
        currentProgram_.protocolVersion = dm12::SYX_PROTO_V7;
        prog = currentProgram_;
        storedProgram_ = currentProgram_;
    }

    const auto userDir = getUserBanksFolder();
    userDir.createDirectory();
    const auto userBankFile = userDir.getChildFile("User_Bank.syx");

    std::vector<dm12::Dm12Program> userProgs;
    if (userBankFile.existsAsFile()) {
        juce::MemoryBlock mb;
        if (userBankFile.loadFileAsData(mb) && mb.getSize() > 0) {
            userProgs = dm12::parseSyxBank(static_cast<const uint8_t *>(mb.getData()), mb.getSize());
        }
    }

    // Overwrite matching name or append up to 128
    int savedSlot = -1;
    for (size_t i = 0; i < userProgs.size(); ++i) {
        if (userProgs[i].name() == prog.name()) {
            prog.programNumber = static_cast<uint8_t>(i);
            userProgs[i] = prog;
            savedSlot = static_cast<int>(i);
            break;
        }
    }
    if (savedSlot < 0) {
        if (userProgs.size() >= 128) {
            prog.programNumber = 127;
            userProgs[127] = prog;
            savedSlot = 127;
        } else {
            prog.programNumber = static_cast<uint8_t>(userProgs.size());
            userProgs.push_back(prog);
            savedSlot = static_cast<int>(userProgs.size()) - 1;
        }
    }

    const auto bytes = dm12::serializeSyxBank(userProgs);
    if (!userBankFile.replaceWithData(bytes.data(), bytes.size())) {
        statusMsg = "Write failed: cannot write User_Bank.syx";
        return false;
    }

    rescanUserBanks();
    for (int b = 1; b < getNumBanks(); ++b) {
        if (getBankName(b).equalsIgnoreCase("User_Bank")) {
            selectBankAndSlot(b, savedSlot);
            break;
        }
    }
    statusMsg = "Saved '" + juce::String(prog.name()) + "' to User_Bank";
    return true;
}

bool OpenAmDm12Processor::exportCurrentProgramSyx(const juce::File &destFile, juce::String &statusMsg) const
{
    const auto prog = getCurrentProgramCopy();
    const auto bytes = dm12::serializeProgramDump(prog);
    if (!destFile.replaceWithData(bytes.data(), bytes.size())) {
        statusMsg = "Failed to write " + destFile.getFileName();
        return false;
    }
    statusMsg = "Exported " + destFile.getFileName() + " (" + juce::String(static_cast<int>(bytes.size())) + " B)";
    return true;
}

bool OpenAmDm12Processor::exportCurrentBankSyx(const juce::File &destFile, juce::String &statusMsg) const
{
    std::vector<dm12::Dm12Program> progs;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const int b = std::clamp(currentBank_.load(std::memory_order_relaxed), 0, static_cast<int>(banks_.size()) - 1);
        progs = banks_[static_cast<size_t>(b)].programs;
    }
    const auto bytes = dm12::serializeSyxBank(progs);
    if (!destFile.replaceWithData(bytes.data(), bytes.size())) {
        statusMsg = "Failed to export bank";
        return false;
    }
    statusMsg = "Exported " + juce::String(static_cast<int>(progs.size())) + " patches (" + juce::String(static_cast<int>(bytes.size())) + " B)";
    return true;
}

void OpenAmDm12Processor::uiNoteOn(int midiNote, float velocity01)
{
    pushUiEvent({UiEvent::NoteOn, midiNote, 0, velocity01});
}

void OpenAmDm12Processor::uiNoteOff(int midiNote)
{
    pushUiEvent({UiEvent::NoteOff, midiNote, 0, 0.0f});
}

void OpenAmDm12Processor::uiPitchWheel(float bipolar)
{
    pushUiEvent({UiEvent::PitchWheel, 0, 0, std::clamp(bipolar, -1.0f, 1.0f)});
}

void OpenAmDm12Processor::uiModWheel(float norm01)
{
    pushUiEvent({UiEvent::ModWheel, 0, 0, std::clamp(norm01, 0.0f, 1.0f)});
}

void OpenAmDm12Processor::uiAftertouch(float norm01)
{
    pushUiEvent({UiEvent::Aftertouch, 0, 0, std::clamp(norm01, 0.0f, 1.0f)});
}

void OpenAmDm12Processor::uiPanic()
{
    pushUiEvent({UiEvent::Panic, 0, 0, 0.0f});
}

void OpenAmDm12Processor::uiTapTempo()
{
    const double now = juce::Time::getMillisecondCounterHiRes() * 0.001;
    if (lastTapTimeSec_ > 0.0) {
        const double delta = now - lastTapTimeSec_;
        if (delta >= 0.21 && delta <= 3.0) {
            const int bpm = std::clamp(static_cast<int>(std::lround(60.0 / delta)), 20, 275);
            setRawParamFromUi(dm12::P_ARP_RATE, static_cast<uint8_t>(bpm - 20));
        }
    }
    lastTapTimeSec_ = now;
}

void OpenAmDm12Processor::setChordEnabled(bool on)
{
    chordEnabled_.store(on, std::memory_order_relaxed);
    if (on) polyChordEnabled_.store(false, std::memory_order_relaxed);
    pushUiEvent({UiEvent::ChordCfg, chordEnabled_.load() ? 1 : 0, polyChordEnabled_.load() ? 1 : 0, 0.0f});
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::setPolyChordEnabled(bool on)
{
    polyChordEnabled_.store(on, std::memory_order_relaxed);
    if (on) chordEnabled_.store(false, std::memory_order_relaxed);
    pushUiEvent({UiEvent::ChordCfg, chordEnabled_.load() ? 1 : 0, polyChordEnabled_.load() ? 1 : 0, 0.0f});
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::learnChordFromHeld()
{
    pushUiEvent({UiEvent::LearnChord, 0, 0, 0.0f});
}

void OpenAmDm12Processor::setPitchBendHeldOnly(bool heldOnly)
{
    pbHeldOnly_.store(heldOnly, std::memory_order_relaxed);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

dm12::Telemetry OpenAmDm12Processor::getTelemetrySnapshot() const noexcept
{
    const juce::SpinLock::ScopedLockType sl(telemetryLock_);
    return telemetryCache_;
}

bool OpenAmDm12Processor::isKeyDownUi(int midiNote) const noexcept
{
    if (midiNote < 0 || midiNote >= 128) return false;
    return activeNotesUi_[static_cast<size_t>(midiNote)].load(std::memory_order_relaxed) != 0;
}

int OpenAmDm12Processor::getNumPrograms()
{
    return std::max(1, getBankSize(0));
}

int OpenAmDm12Processor::getCurrentProgram()
{
    return getCurrentSlotIndex();
}

void OpenAmDm12Processor::setCurrentProgram(int index)
{
    selectBankAndSlot(0, index);
}

const juce::String OpenAmDm12Processor::getProgramName(int index)
{
    return juce::String(getBankProgram(0, index).name());
}

void OpenAmDm12Processor::changeProgramName(int /*index*/, const juce::String &newName)
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    currentProgram_.setName(newName.toStdString());
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::getStateInformation(juce::MemoryBlock &destData)
{
    juce::ValueTree root("OpenAMDM12State");
    root.setProperty("version", 1, nullptr);
    root.setProperty("bank", getCurrentBankIndex(), nullptr);
    root.setProperty("slot", getCurrentSlotIndex(), nullptr);
    root.setProperty("masterVol", getMasterVolume(), nullptr);
    root.setProperty("octaveShift", getOctaveShift(), nullptr);
    root.setProperty("chordOn", isChordEnabled(), nullptr);
    root.setProperty("polyChordOn", isPolyChordEnabled(), nullptr);
    root.setProperty("pbHeldOnly", isPitchBendHeldOnly(), nullptr);

    const auto prog = getCurrentProgramCopy();
    const auto syx = dm12::serializeProgramDump(prog);
    root.setProperty("programSyx", juce::Base64::toBase64(syx.data(), syx.size()), nullptr);

    const auto stored = getStoredProgramCopy();
    const auto storedSyx = dm12::serializeProgramDump(stored);
    root.setProperty("storedSyx", juce::Base64::toBase64(storedSyx.data(), storedSyx.size()), nullptr);

    if (auto xml = root.createXml()) {
        copyXmlToBinary(*xml, destData);
    }
}

void OpenAmDm12Processor::setStateInformation(const void *data, int sizeInBytes)
{
    if (!data || sizeInBytes <= 0) {
        return;
    }
    auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml) {
        return;
    }
    const auto root = juce::ValueTree::fromXml(*xml);
    if (!root.isValid() || !root.hasType("OpenAMDM12State")) {
        return;
    }

    const int bankIdx = static_cast<int>(root.getProperty("bank", 0));
    const int slotIdx = static_cast<int>(root.getProperty("slot", 0));
    setMasterVolumeFromUi(static_cast<float>(root.getProperty("masterVol", 0.85)));
    setOctaveShiftFromUi(static_cast<int>(root.getProperty("octaveShift", 0)));
    setChordEnabled(static_cast<bool>(root.getProperty("chordOn", false)));
    setPolyChordEnabled(static_cast<bool>(root.getProperty("polyChordOn", false)));
    setPitchBendHeldOnly(static_cast<bool>(root.getProperty("pbHeldOnly", false)));

    auto decodeSyx = [](const juce::String &b64, dm12::Dm12Program &out) -> bool {
        if (b64.isEmpty()) return false;
        juce::MemoryOutputStream mos;
        if (!juce::Base64::convertFromBase64(mos, b64)) return false;
        return dm12::parseSingleSyxMessage(static_cast<const uint8_t *>(mos.getData()), mos.getDataSize(), out);
    };

    dm12::Dm12Program loaded, stored;
    const bool okLoaded = decodeSyx(root.getProperty("programSyx").toString(), loaded);
    const bool okStored = decodeSyx(root.getProperty("storedSyx").toString(), stored);

    if (okLoaded) {
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            currentProgram_ = loaded;
            storedProgram_ = okStored ? stored : loaded;
        }
        currentBank_.store(std::clamp(bankIdx, 0, std::max(0, getNumBanks() - 1)), std::memory_order_relaxed);
        currentSlot_.store(std::clamp(slotIdx, 0, std::max(0, getBankSize(currentBank_.load()) - 1)), std::memory_order_relaxed);
        compareActive_.store(false, std::memory_order_relaxed);

        for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
            rawCache_[static_cast<size_t>(i)].store(loaded.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
        }
        queueProgramToAudio(loaded);
        pushProgramToApvts(loaded);
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    }
}

juce::AudioProcessorEditor *OpenAmDm12Processor::createEditor()
{
    return new OpenAmDm12Editor(*this);
}

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter()
{
    return new OpenAmDm12Processor();
}
