/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "BinaryData.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <random>
#include <set>

const juce::String OpenAmDm12Processor::kMasterVolId = "master_volume";
const juce::String OpenAmDm12Processor::kOctaveShiftId = "octave_shift";
const juce::String OpenAmDm12Processor::kUnisonVoicesId = "unison_voices";
const juce::String OpenAmDm12Processor::kUnisonPolyId = "unison_poly";

namespace {

constexpr int64_t kMaxSyxFileBytes = 16LL * 1024LL * 1024LL;
constexpr int kSpecialMasterVol = -10;
constexpr int kSpecialOctaveShift = -11;
constexpr int kSpecialUnisonVoices = -12;
constexpr int kSpecialUnisonPoly = -13;
constexpr int kSpecialMacroBase = -20; // -20 .. -27 for Macro 1..8

juce::String lockNameForFile(const juce::File &f)
{
    return "OpenAMDM12_Bank_" + juce::String::toHexString(static_cast<juce::int64>(f.getFullPathName().hashCode64()));
}

bool writeFileAtomicLocked(const juce::File &target, const void *data, size_t size)
{
    target.getParentDirectory().createDirectory();
    juce::InterProcessLock ipc(lockNameForFile(target));
    if (!ipc.enter(500)) {
        return false;
    }
    juce::TemporaryFile tmp(target);
    if (!tmp.getFile().replaceWithData(data, size)) {
        return false;
    }
    return tmp.overwriteTargetFileWithTemporary();
}

std::vector<int> offsetsForSection(Dm12SectionKind kind, int modSlotIdx)
{
    std::vector<int> out;
    switch (kind) {
        case Dm12SectionKind::Lfo1:
            for (int i = dm12::P_LFO1_RATE; i <= dm12::P_LFO1_SLEW; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::Lfo2:
            for (int i = dm12::P_LFO2_RATE; i <= dm12::P_LFO2_SLEW; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::Env1:
            for (int i = dm12::P_ENV1_A; i <= dm12::P_ENV1_R_CURVE; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::Env2:
            for (int i = dm12::P_ENV2_A; i <= dm12::P_ENV2_R_CURVE; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::Env3:
            for (int i = dm12::P_ENV3_A; i <= dm12::P_ENV3_R_CURVE; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::Osc12:
            for (int i = dm12::P_OSC1_RANGE; i <= dm12::P_NOISE_LEVEL; ++i) out.push_back(i);
            out.push_back(dm12::P_OSC1_PMOD_MODE);
            break;
        case Dm12SectionKind::VcfHpf:
            for (int i = dm12::P_VCF_FREQ; i <= dm12::P_BASS_BOOST; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::VcaPoly:
            for (int i = dm12::P_PORTA_TIME; i <= dm12::P_PBEND_DOWN; ++i) out.push_back(i);
            for (int i = dm12::P_VCA_LEVEL; i <= dm12::P_OSC_KEY_RESET; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::ModMatrix:
            for (int i = dm12::P_MOD1_SRC; i <= dm12::P_MOD8_DEP; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::ModSlot: {
            const int s = std::clamp(modSlotIdx, 0, dm12::NUM_MOD_SLOTS - 1);
            const int b = dm12::P_MOD1_SRC + s * 3;
            out.push_back(b);
            out.push_back(b + 1);
            out.push_back(b + 2);
            break;
        }
        case Dm12SectionKind::CtrlSeq:
            for (int i = dm12::P_SEQ_ENABLE; i <= dm12::P_SEQ_STEP32; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::Arp:
            for (int i = dm12::P_ARP_ON; i <= dm12::P_ARP_OCTAVES; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::FxBlock:
            for (int i = dm12::P_FX_START; i <= dm12::P_FX_END; ++i) out.push_back(i);
            break;
        case Dm12SectionKind::FullPatch:
            for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) out.push_back(i);
            break;
    }
    return out;
}

bool sectionsCompatible(Dm12SectionKind src, Dm12SectionKind dst) noexcept
{
    if (src == dst) return true;
    const bool bothLfo = (src == Dm12SectionKind::Lfo1 || src == Dm12SectionKind::Lfo2)
                      && (dst == Dm12SectionKind::Lfo1 || dst == Dm12SectionKind::Lfo2);
    const bool bothEnv = (src == Dm12SectionKind::Env1 || src == Dm12SectionKind::Env2 || src == Dm12SectionKind::Env3)
                      && (dst == Dm12SectionKind::Env1 || dst == Dm12SectionKind::Env2 || dst == Dm12SectionKind::Env3);
    return bothLfo || bothEnv;
}

} // namespace

uint8_t OpenAmDm12Processor::categoryFromName(const juce::String &catStr)
{
    const auto trimmed = catStr.trim();
    for (int i = 0; i < dm12::NUM_CATEGORIES; ++i) {
        if (trimmed.equalsIgnoreCase(dm12::categoryName(i))) {
            return static_cast<uint8_t>(i);
        }
    }
    return 5; // POLY default
}

juce::String OpenAmDm12Processor::paramIdForOffset(int offset)
{
    return juce::String(dm12::paramMeta(offset).id);
}

juce::String OpenAmDm12Processor::macroIdForIndex(int idx)
{
    return "macro_" + juce::String(std::clamp(idx, 0, suite::ExtendedSettings::kNumMacros - 1) + 1);
}

juce::AudioProcessorValueTreeState::ParameterLayout OpenAmDm12Processor::createParameterLayout()
{
    auto makeSynthParam = [](int offset) {
        const auto &m = dm12::paramMeta(offset);
        auto attrs = juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([offset, isSigned = m.isSignedInt8](int value, int) {
                const uint8_t rawByte = isSigned
                    ? static_cast<uint8_t>(static_cast<int8_t>(value))
                    : static_cast<uint8_t>(std::clamp(value, 0, 255));
                return juce::String(dm12::formatParamValue(offset, rawByte));
            })
            .withValueFromStringFunction([offset, defVal = m.defaultVal](const juce::String &text) {
                int parsed = defVal;
                if (dm12::parseParamValue(offset, text.toStdString(), parsed)) {
                    return parsed;
                }
                return defVal;
            });

        return std::make_unique<juce::AudioParameterInt>(
            juce::ParameterID{m.id, 1},
            juce::String(m.name),
            m.minVal,
            m.maxVal,
            m.defaultVal,
            attrs);
    };

    auto grpLfo1 = std::make_unique<juce::AudioProcessorParameterGroup>("grp_lfo1", "LFO 1", "|");
    for (int i = dm12::P_LFO1_RATE; i <= dm12::P_LFO1_SLEW; ++i) grpLfo1->addChild(makeSynthParam(i));

    auto grpLfo2 = std::make_unique<juce::AudioProcessorParameterGroup>("grp_lfo2", "LFO 2", "|");
    for (int i = dm12::P_LFO2_RATE; i <= dm12::P_LFO2_SLEW; ++i) grpLfo2->addChild(makeSynthParam(i));

    auto grpOsc = std::make_unique<juce::AudioProcessorParameterGroup>("grp_osc", "OSC 1 & 2", "|");
    for (int i = dm12::P_OSC1_RANGE; i <= dm12::P_NOISE_LEVEL; ++i) grpOsc->addChild(makeSynthParam(i));
    grpOsc->addChild(makeSynthParam(dm12::P_OSC1_PMOD_MODE));

    auto grpVcf = std::make_unique<juce::AudioProcessorParameterGroup>("grp_vcf", "VCF", "|");
    grpVcf->addChild(makeSynthParam(dm12::P_VCF_FREQ));
    for (int i = dm12::P_VCF_RES; i <= dm12::P_VCF_2POLE; ++i) grpVcf->addChild(makeSynthParam(i));

    auto grpHpf = std::make_unique<juce::AudioProcessorParameterGroup>("grp_hpf", "HPF", "|");
    grpHpf->addChild(makeSynthParam(dm12::P_HPF_FREQ));
    grpHpf->addChild(makeSynthParam(dm12::P_BASS_BOOST));

    auto grpVca = std::make_unique<juce::AudioProcessorParameterGroup>("grp_vca", "VCA", "|");
    for (int i = dm12::P_VCA_LEVEL; i <= dm12::P_VCA_PAN_SPREAD; ++i) grpVca->addChild(makeSynthParam(i));

    auto grpEnv1 = std::make_unique<juce::AudioProcessorParameterGroup>("grp_env1", "VCA ENV", "|");
    for (int i = dm12::P_ENV1_A; i <= dm12::P_ENV1_R_CURVE; ++i) grpEnv1->addChild(makeSynthParam(i));

    auto grpEnv2 = std::make_unique<juce::AudioProcessorParameterGroup>("grp_env2", "VCF ENV", "|");
    for (int i = dm12::P_ENV2_A; i <= dm12::P_ENV2_R_CURVE; ++i) grpEnv2->addChild(makeSynthParam(i));

    auto grpEnv3 = std::make_unique<juce::AudioProcessorParameterGroup>("grp_env3", "MOD ENV", "|");
    for (int i = dm12::P_ENV3_A; i <= dm12::P_ENV3_R_CURVE; ++i) grpEnv3->addChild(makeSynthParam(i));

    auto grpPoly = std::make_unique<juce::AudioProcessorParameterGroup>("grp_poly", "POLY", "|");
    for (int i = dm12::P_PORTA_TIME; i <= dm12::P_PBEND_DOWN; ++i) grpPoly->addChild(makeSynthParam(i));
    for (int i = dm12::P_VOICE_PRIORITY; i <= dm12::P_OSC_KEY_RESET; ++i) grpPoly->addChild(makeSynthParam(i));
    grpPoly->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{kUnisonVoicesId, 1},
        "UNISON VOICES",
        2, 24, 4,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) {
                return juce::String(std::clamp(v, 2, 24)) + " Voices";
            })
            .withValueFromStringFunction([](const juce::String &t) {
                return std::clamp(t.trim().getIntValue(), 2, 24);
            })));
    grpPoly->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{kUnisonPolyId, 1},
        "UNISON MODE",
        0, 1, 1,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) {
                return v != 0 ? juce::String("POLY") : juce::String("MONO");
            })
            .withValueFromStringFunction([](const juce::String &t) {
                return t.trim().equalsIgnoreCase("MONO") || t.trim() == "0" ? 0 : 1;
            })));

    auto grpMod = std::make_unique<juce::AudioProcessorParameterGroup>("grp_mod", "MOD MATRIX", "|");
    for (int i = dm12::P_MOD1_SRC; i <= dm12::P_MOD8_DEP; ++i) grpMod->addChild(makeSynthParam(i));

    auto grpSeq = std::make_unique<juce::AudioProcessorParameterGroup>("grp_seq", "CTRL SEQ", "|");
    for (int i = dm12::P_SEQ_ENABLE; i <= dm12::P_SEQ_STEP32; ++i) grpSeq->addChild(makeSynthParam(i));

    auto grpArp = std::make_unique<juce::AudioProcessorParameterGroup>("grp_arp", "ARP", "|");
    for (int i = dm12::P_ARP_ON; i <= dm12::P_ARP_OCTAVES; ++i) grpArp->addChild(makeSynthParam(i));

    auto grpMacros = std::make_unique<juce::AudioProcessorParameterGroup>("grp_macros", "MACROS", "|");
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        auto mAttrs = juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                return juce::String(static_cast<int>(std::lround(v * 100.0f))) + "%";
            })
            .withValueFromStringFunction([](const juce::String &t) {
                const float f = t.trim().getFloatValue();
                return std::clamp((t.contains("%") || f > 1.0f) ? f * 0.01f : f, 0.0f, 1.0f);
            });
        grpMacros->addChild(std::make_unique<juce::AudioParameterFloat>(
            juce::ParameterID{macroIdForIndex(m), 1},
            "MACRO " + juce::String(m + 1),
            juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f),
            0.0f,
            mAttrs));
    }

    auto grpGlobal = std::make_unique<juce::AudioProcessorParameterGroup>("grp_global", "GLOBAL", "|");
    grpGlobal->addChild(makeSynthParam(dm12::P_TRANSPOSE));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterFloat>(
        juce::ParameterID{kMasterVolId, 1},
        "MASTER VOLUME",
        juce::NormalisableRange<float>(0.0f, 1.0f, 0.001f),
        0.85f,
        juce::AudioParameterFloatAttributes()
            .withStringFromValueFunction([](float v, int) {
                return juce::String(static_cast<int>(std::lround(v * 100.0f))) + "%";
            })
            .withValueFromStringFunction([](const juce::String &t) {
                const float f = t.trim().getFloatValue();
                return std::clamp((t.contains("%") || f > 1.0f) ? f * 0.01f : f, 0.0f, 1.0f);
            })));
    grpGlobal->addChild(std::make_unique<juce::AudioParameterInt>(
        juce::ParameterID{kOctaveShiftId, 1},
        "OCTAVE SHIFT",
        -2, 2, 0,
        juce::AudioParameterIntAttributes()
            .withStringFromValueFunction([](int v, int) {
                return (v > 0 ? "+" : "") + juce::String(v) + " Oct";
            })
            .withValueFromStringFunction([](const juce::String &t) {
                const auto tr = t.trim();
                if (tr.equalsIgnoreCase("c") || tr.equalsIgnoreCase("center"))
                    return 0;
                return std::clamp(tr.getIntValue(), -2, 2);
            })));

    juce::AudioProcessorValueTreeState::ParameterLayout layout;
    layout.add(std::move(grpLfo1));
    layout.add(std::move(grpLfo2));
    layout.add(std::move(grpOsc));
    layout.add(std::move(grpVcf));
    layout.add(std::move(grpHpf));
    layout.add(std::move(grpVca));
    layout.add(std::move(grpEnv1));
    layout.add(std::move(grpEnv2));
    layout.add(std::move(grpEnv3));
    layout.add(std::move(grpPoly));
    layout.add(std::move(grpMod));
    layout.add(std::move(grpSeq));
    layout.add(std::move(grpArp));
    layout.add(std::move(grpMacros));
    layout.add(std::move(grpGlobal));
    return layout;
}

OpenAmDm12Processor::OpenAmDm12Processor()
    : AudioProcessor(BusesProperties()
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Aux 1", juce::AudioChannelSet::stereo(), false)
                         .withOutput("Aux 2", juce::AudioChannelSet::stereo(), false)),
      apvts_(*this, nullptr, "PARAMETERS", createParameterLayout()),
      midiCc_(apvts_),
      lastSessionState_(*this, "OpenAM-DM12")
{
    for (auto &a : activeNotesUi_) {
        a.store(0, std::memory_order_relaxed);
    }
    for (auto &bits : apvtsDirtyBits_) {
        bits.store(0, std::memory_order_relaxed);
    }
    for (auto &mv : macroValues_) {
        mv.store(0.0f, std::memory_order_relaxed);
    }

    // Engine outputs linear audio into suite::SafetyLimiter so Off/Soft/Brickwall/Lookahead behave cleanly
    engine_.setBuiltInSoftClip(false);
    engine_.setMidiOutCallback(&OpenAmDm12Processor::engineMidiOutTrampoline, this);
    engine_.setMidiParamCallback(&OpenAmDm12Processor::engineMidiParamTrampoline, this);
    safetyLimiter_.prepare(48000.0);

    // Build immutable O(1) APVTS ID -> offset map
    paramIdToOffset_.reserve(192);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i)) {
            paramIdToOffset_.emplace(paramIdForOffset(i), i);
        }
    }
    paramIdToOffset_.emplace(kMasterVolId, kSpecialMasterVol);
    paramIdToOffset_.emplace(kOctaveShiftId, kSpecialOctaveShift);
    paramIdToOffset_.emplace(kUnisonVoicesId, kSpecialUnisonVoices);
    paramIdToOffset_.emplace(kUnisonPolyId, kSpecialUnisonPoly);
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        paramIdToOffset_.emplace(macroIdForIndex(m), kSpecialMacroBase - m);
    }

    // Wire Macro assignment hooks into MidiCcMapping right-click menu
    midiCc_.getAssignedMacroIndex = [this](const juce::String &pid) {
        return getAssignedMacroForParam(pid);
    };
    midiCc_.onAssignMacro = [this](const juce::String &pid, int macroIdx) {
        assignParamToMacro(pid, macroIdx);
    };
    midiCc_.onParamApplied = [this](const juce::String &pid, float rawVal) {
        parameterChanged(pid, rawVal);
    };

    // Default QWERTY capture: ON in Standalone, OFF in plugin formats (never steal DAW shortcuts)
    extendedSettings_.qwertyCaptureEnabled = (wrapperType == juce::AudioProcessor::wrapperType_Standalone);
    if (!suite::LastSessionState::isPluginHelperProcess()) {
        extendedSettings_.loadDefaults("OpenAM-DM12");
    }
    if (wrapperType != juce::AudioProcessor::wrapperType_Standalone && !extendedSettings_.qwertyCaptureEnabled) {
        extendedSettings_.qwertyCaptureEnabled = false;
    }

    // Apply initial settings to TripleBuffers
    applyExtendedSettings(extendedSettings_, false);
    publishChordMemory();
    publishTuningTable();

    currentProgram_ = dm12::Dm12Program::initProgram();
    storedProgram_ = currentProgram_;
    compareBackup_ = currentProgram_;
    audioBaseRaw_ = currentProgram_.raw;
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(currentProgram_.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
        storedRawCache_[static_cast<size_t>(i)].store(storedProgram_.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
        apvtsPendingBytes_[static_cast<size_t>(i)].store(currentProgram_.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }

    // Attach APVTS listeners
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i)) {
            apvts_.addParameterListener(paramIdForOffset(i), this);
        }
    }
    apvts_.addParameterListener(kMasterVolId, this);
    apvts_.addParameterListener(kOctaveShiftId, this);
    apvts_.addParameterListener(kUnisonVoicesId, this);
    apvts_.addParameterListener(kUnisonPolyId, this);
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        apvts_.addParameterListener(macroIdForIndex(m), this);
    }

    if (!suite::LastSessionState::isPluginHelperProcess()) {
        patchManager_.loadDatabase();
    }
    loadFactoryBank();
    rescanUserBanks();

    const auto defUri = patchManager_.defaultPatchUri();
    if (defUri.isNotEmpty() && patchManager_.findByUri(defUri) != nullptr) {
        selectPatchByUri(defUri);
    } else {
        selectBankAndSlot(0, 0, false);
    }

    undoManager_.reset(captureCompactPatchState());
    abSlots_.captureCurrentIntoActive(captureCompactPatchState());

    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr) {
        startTimerHz(30);
    }

    lastSessionState_.initialize();
}

OpenAmDm12Processor::~OpenAmDm12Processor()
{
    lastSessionState_.shutdown();
    stopTimer();
    endParamGesture();
    endMasterVolGesture();
    endUnisonVoicesGesture();

    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i)) {
            apvts_.removeParameterListener(paramIdForOffset(i), this);
        }
    }
    apvts_.removeParameterListener(kMasterVolId, this);
    apvts_.removeParameterListener(kOctaveShiftId, this);
    apvts_.removeParameterListener(kUnisonVoicesId, this);
    apvts_.removeParameterListener(kUnisonPolyId, this);
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        apvts_.removeParameterListener(macroIdForIndex(m), this);
    }
}

void OpenAmDm12Processor::engineMidiOutTrampoline(void *ctx, const dm12::MidiOutNoteEvent &ev) noexcept
{
    if (auto *self = static_cast<OpenAmDm12Processor *>(ctx)) {
        self->applyMidiOutEvent(ev);
    }
}

void OpenAmDm12Processor::engineMidiParamTrampoline(void *ctx, int offset, uint8_t value,
                                                    bool isMasterVol, float masterVolNorm) noexcept
{
    auto *self = static_cast<OpenAmDm12Processor *>(ctx);
    if (!self) return;

    if (isMasterVol) {
        self->masterVolCache_.store(std::clamp(masterVolNorm, 0.0f, 1.0f), std::memory_order_relaxed);
    } else if (offset >= 0 && offset < dm12::RAW_PROGRAM_SIZE) {
        self->audioBaseRaw_[static_cast<size_t>(offset)] = value;
        self->rawCache_[static_cast<size_t>(offset)].store(value, std::memory_order_relaxed);
        self->lastEditedOffset_.store(offset, std::memory_order_relaxed);
    }
    self->audioParamSyncRing_.push({offset, value, isMasterVol, masterVolNorm});
}

void OpenAmDm12Processor::applyMidiOutEvent(const dm12::MidiOutNoteEvent &ev) noexcept
{
    if (!midiOutEnabledAudio_) {
        return;
    }
    const uint8_t status = static_cast<uint8_t>((ev.isNoteOn ? 0x90 : 0x80) | (ev.channel & 0x0F));
    const uint8_t note = static_cast<uint8_t>(std::clamp(ev.midiNote, 0, 127));
    const uint8_t vel = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(ev.velocity * 127.0f)), ev.isNoteOn ? 1 : 0, 127));
    const uint8_t msg[3] = {status, note, vel};
    midiOutScratch_.addEvent(msg, 3, std::max(0, ev.sampleOffset));
}

void OpenAmDm12Processor::loadFactoryBank()
{
    auto parseBundled = [](const char *id, const char *name, const char *data, int size) {
        Dm12Bank bank;
        bank.id = id;
        bank.name = name;
        bank.isFactory = true;
        bank.programs = dm12::parseSyxBank(reinterpret_cast<const uint8_t *>(data), static_cast<size_t>(size));
        return bank;
    };

    Dm12Bank alanM = parseBundled("factory_alan_m_bank_a", "Alan M Bank A",
                                  BinaryData::Alan_M_DM12_Bank_A_syx, BinaryData::Alan_M_DM12_Bank_A_syxSize);
    Dm12Bank factory = parseBundled("factory_openam_dm12", "OpenAM-DM12 Factory",
                                    BinaryData::OpenAM_DM12_Factory_syx, BinaryData::OpenAM_DM12_Factory_syxSize);
    if (factory.programs.empty()) {
        factory.programs.push_back(dm12::Dm12Program::initProgram());
    }
    Dm12Bank synthWizards = parseBundled("factory_dm12_synth_wizards", "DM12 Synth Wizards",
                                         BinaryData::DM12_Synth_Wizards_syx, BinaryData::DM12_Synth_Wizards_syxSize);
    Dm12Bank retroElectro = parseBundled("factory_dm12_retro_electro", "DM12 Retro Electro",
                                         BinaryData::DM12_Retro_Electro_syx, BinaryData::DM12_Retro_Electro_syxSize);
    Dm12Bank aa1ClassicAnalog = parseBundled("factory_aa1_classic_analog", "AA1 DM12 Classic Analog",
                                             BinaryData::AA1_DM12_Classic_Analog_syx, BinaryData::AA1_DM12_Classic_Analog_syxSize);

    std::lock_guard<std::mutex> lock(stateMutex_);
    banks_.clear();
    if (!alanM.programs.empty()) {
        banks_.push_back(std::move(alanM));
    }
    banks_.push_back(std::move(factory));
    if (!synthWizards.programs.empty()) {
        banks_.push_back(std::move(synthWizards));
    }
    if (!retroElectro.programs.empty()) {
        banks_.push_back(std::move(retroElectro));
    }
    if (!aa1ClassicAnalog.programs.empty()) {
        banks_.push_back(std::move(aa1ClassicAnalog));
    }
}

juce::File OpenAmDm12Processor::getUserBanksFolder() const
{
    if (customUserBanksDir_ != juce::File()) {
        return customUserBanksDir_;
    }
    if (extendedSettings_.userLibraryDir.isNotEmpty()) {
        return juce::File(extendedSettings_.userLibraryDir);
    }
    return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
        .getChildFile("OpenAM-DM12")
        .getChildFile("Banks");
}

void OpenAmDm12Processor::setUserBanksFolderForTesting(const juce::File &dir)
{
    customUserBanksDir_ = dir;
    patchManager_.setDatabaseFile(dir.getParentDirectory().getChildFile("test-patch-db.json"));
    rescanUserBanks();
}

int OpenAmDm12Processor::loadBankFileInternal(const juce::File &file, bool copyToUserDir, int &firstLoadedBankOut)
{
    if (!file.existsAsFile()) {
        return 0;
    }

    const juce::String ext = file.getFileExtension().toLowerCase();
    int loadedCount = 0;

    auto addBankFromBytes = [&](const juce::String &rawBankName, const juce::File &srcFile,
                                const uint8_t *data, size_t len) {
        if (static_cast<int64_t>(len) > kMaxSyxFileBytes) {
            return;
        }
        auto progs = dm12::parseSyxBank(data, len);
        if (progs.empty()) {
            return;
        }
        std::lock_guard<std::mutex> lock(stateMutex_);
        // Replace existing user bank ONLY if same sourceFile; otherwise disambiguate duplicate stems!
        for (size_t i = 1; i < banks_.size(); ++i) {
            if (!banks_[i].isFactory && banks_[i].sourceFile == srcFile && banks_[i].name.equalsIgnoreCase(rawBankName)) {
                banks_[i].programs = std::move(progs);
                if (firstLoadedBankOut < 0) firstLoadedBankOut = static_cast<int>(i);
                ++loadedCount;
                return;
            }
        }

        juce::String bankName = rawBankName;
        auto nameExists = [&](const juce::String &candidate) {
            for (const auto &b : banks_) {
                if (b.name.equalsIgnoreCase(candidate)) return true;
            }
            return false;
        };
        if (nameExists(bankName)) {
            const juce::String parentTag = srcFile.getParentDirectory().getFileName();
            if (parentTag.isNotEmpty() && !parentTag.equalsIgnoreCase("Banks") && !nameExists(bankName + " [" + parentTag + "]")) {
                bankName = bankName + " [" + parentTag + "]";
            } else {
                for (int suffix = 2; suffix < 1000; ++suffix) {
                    const juce::String cand = rawBankName + " (" + juce::String(suffix) + ")";
                    if (!nameExists(cand)) {
                        bankName = cand;
                        break;
                    }
                }
            }
        }

        Dm12Bank bank;
        bank.id = "usr_" + juce::String::toHexString(static_cast<juce::int64>(
                      suite::fnv1a64(bankName.toRawUTF8(), bankName.getNumBytesAsUTF8())));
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
        if (file.getSize() > kMaxSyxFileBytes) {
            return 0;
        }
        juce::File targetFile = file;
        if (copyToUserDir) {
            const auto userDir = getUserBanksFolder();
            userDir.createDirectory();
            auto dest = userDir.getChildFile(file.getFileName());
            if (dest != file) {
                if (dest.existsAsFile()) {
                    const auto stem = file.getFileNameWithoutExtension();
                    for (int s = 2; s < 1000; ++s) {
                        auto cand = userDir.getChildFile(stem + "_" + juce::String(s) + ".syx");
                        if (!cand.existsAsFile()) {
                            dest = cand;
                            break;
                        }
                    }
                }
                juce::MemoryBlock copyMb;
                if (file.loadFileAsData(copyMb) && writeFileAtomicLocked(dest, copyMb.getData(), copyMb.getSize())) {
                    targetFile = dest;
                }
            }
        }
        juce::MemoryBlock mb;
        if (targetFile.loadFileAsData(mb) && mb.getSize() > 0 && static_cast<int64_t>(mb.getSize()) <= kMaxSyxFileBytes) {
            addBankFromBytes(targetFile.getFileNameWithoutExtension(), targetFile,
                             static_cast<const uint8_t *>(mb.getData()), mb.getSize());
        }
        return loadedCount;
    }

    if (ext == ".zip") {
        juce::ZipFile zip(file);
        const auto userDir = getUserBanksFolder();
        std::set<juce::String> usedLeafLower;
        for (int i = 0; i < zip.getNumEntries(); ++i) {
            const auto *entry = zip.getEntry(i);
            if (!entry || entry->filename.endsWithChar('/') || entry->filename.endsWithChar('\\')) {
                continue;
            }
            if (entry->uncompressedSize > kMaxSyxFileBytes) {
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
            stream->readIntoMemoryBlock(mb, static_cast<juce::pointer_sized_int>(kMaxSyxFileBytes + 1));
            if (mb.getSize() == 0 || static_cast<int64_t>(mb.getSize()) > kMaxSyxFileBytes) {
                continue;
            }
            const juce::String rawLeaf = juce::File::createLegalFileName(
                juce::File::createFileWithoutCheckingPath(entryName).getFileName());
            juce::String finalLeaf = rawLeaf;
            if (!usedLeafLower.insert(finalLeaf.toLowerCase()).second) {
                const auto f = juce::File::createFileWithoutCheckingPath(rawLeaf);
                const auto stem = f.getFileNameWithoutExtension();
                for (int s = 2; s < 1000; ++s) {
                    const juce::String cand = stem + "_" + juce::String(s) + ".syx";
                    if (usedLeafLower.insert(cand.toLowerCase()).second) {
                        finalLeaf = cand;
                        break;
                    }
                }
            }
            juce::File destFile = file;
            if (copyToUserDir) {
                userDir.createDirectory();
                destFile = userDir.getChildFile(finalLeaf);
                if (destFile.existsAsFile()) {
                    const auto stem = destFile.getFileNameWithoutExtension();
                    for (int s = 2; s < 1000; ++s) {
                        auto cand = userDir.getChildFile(stem + "_" + juce::String(s) + ".syx");
                        if (!cand.existsAsFile()) {
                            destFile = cand;
                            break;
                        }
                    }
                }
                writeFileAtomicLocked(destFile, mb.getData(), mb.getSize());
            }
            addBankFromBytes(juce::File::createFileWithoutCheckingPath(finalLeaf).getFileNameWithoutExtension(),
                             destFile, static_cast<const uint8_t *>(mb.getData()), mb.getSize());
        }
        return loadedCount;
    }

    return 0;
}

void OpenAmDm12Processor::syncPatchBankManager()
{
    std::vector<suite::BankRecord> records;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        records.reserve(banks_.size());
        for (size_t bi = 0; bi < banks_.size(); ++bi) {
            const auto &b = banks_[bi];
            suite::BankRecord br;
            br.id = b.id;
            br.name = b.name;
            br.kind = b.isFactory ? suite::BankKind::Factory : suite::BankKind::User;
            br.readOnly = b.isFactory || b.isExternal;
            br.originalIndex = static_cast<int>(bi);
            br.folderPath = b.sourceFile;
            br.patches.reserve(b.programs.size());
            for (size_t si = 0; si < b.programs.size(); ++si) {
                const auto &p = b.programs[si];
                suite::PatchRecord pr;
                pr.uri = b.id + "::" + juce::String(static_cast<int>(si));
                pr.bankId = b.id;
                pr.bankIndex = static_cast<int>(bi);
                pr.slotIndex = static_cast<int>(si);
                pr.name = juce::String(p.name());
                pr.nativeCategory = juce::String(dm12::categoryName(p.category()));
                pr.stdCategory = suite::mapNativeCategoryToStandard(pr.nativeCategory);
                pr.contentHash = p.contentHash();
                pr.readOnly = b.isFactory || b.isExternal;
                pr.sourceFile = b.sourceFile;
                br.patches.push_back(std::move(pr));
            }
            records.push_back(std::move(br));
        }
    }
    patchManager_.setBanks(std::move(records));
}

void OpenAmDm12Processor::rescanUserBanks()
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        banks_.erase(std::remove_if(banks_.begin(), banks_.end(),
                                    [](const Dm12Bank &b) { return !b.isFactory; }),
                     banks_.end());
    }

    const auto userDir = getUserBanksFolder();
    int dummy = -1;
    if (userDir.isDirectory()) {
        for (const auto &f : suite::PatchBankManager::collectPatchFiles(
                 userDir, ".syx", patchManager_.zipCacheDirectory(), true)) {
            loadBankFileInternal(f, false, dummy);
        }
    }
    for (const auto &src : patchManager_.externalSources()) {
        if (!src.enabled) continue;
        const juce::File target(src.path);
        if (!target.exists()) continue;
        for (const auto &f : suite::PatchBankManager::collectPatchFiles(
                 target, ".syx", patchManager_.zipCacheDirectory(), true)) {
            size_t before = 0;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                before = banks_.size();
            }
            loadBankFileInternal(f, false, dummy);
            std::lock_guard<std::mutex> lock(stateMutex_);
            for (size_t i = before; i < banks_.size(); ++i)
                banks_[i].isExternal = true;
        }
    }

    const int nBanks = getNumBanks();
    const int curB = std::clamp(currentBank_.load(std::memory_order_relaxed), 0, std::max(0, nBanks - 1));
    currentBank_.store(curB, std::memory_order_relaxed);
    const int curSz = getBankSize(curB);
    currentSlot_.store(std::clamp(currentSlot_.load(std::memory_order_relaxed), 0, std::max(0, curSz - 1)),
                       std::memory_order_relaxed);

    syncPatchBankManager();
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

int OpenAmDm12Processor::importSyxOrZipFiles(const juce::StringArray &paths, juce::String &statusMsg)
{
    int totalBanks = 0;
    int firstBankIdx = -1;
    int tuningLoaded = 0;
    for (const auto &p : paths) {
        const juce::File f(p);
        const auto ext = f.getFileExtension().toLowerCase();
        if (ext == ".scl" && loadScalaFile(f)) { ++tuningLoaded; continue; }
        if (ext == ".kbm" && loadKbmFile(f)) { ++tuningLoaded; continue; }
        if (ext == ".tun" && loadTunFile(f)) { ++tuningLoaded; continue; }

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

    syncPatchBankManager();

    if (totalBanks > 0 && firstBankIdx >= 0) {
        selectBankAndSlot(firstBankIdx, 0);
        statusMsg = "Imported " + juce::String(totalBanks) + " .syx bank" + (totalBanks > 1 ? "s" : "");
    } else if (tuningLoaded > 0) {
        statusMsg = "Loaded microtuning: " + juce::String(tuningTable_.scaleName());
    } else {
        statusMsg = "No valid DeepMind 12 .syx patches found";
    }
    return totalBanks + tuningLoaded;
}

void OpenAmDm12Processor::prepareToPlay(double sampleRate, int samplesPerBlock)
{
    currentSampleRate_ = (sampleRate > 8000.0 && sampleRate <= 384000.0) ? sampleRate : 48000.0;
    engine_.prepare(currentSampleRate_, samplesPerBlock);
    safetyLimiter_.prepare(currentSampleRate_);
    prevAuxLookahead_ = false;
    midiOutScratch_.ensureSize(4096);

    const auto rt = rtSettingsBuf_.read();
    const int qualIdx = rt.zeroLatencyMode ? 0 : (isNonRealtime() ? rt.offlineQuality : rt.realtimeQuality);
    const int osFactor = (qualIdx == 2) ? 4 : ((qualIdx == 1) ? 2 : 1);
    engine_.setOversamplingFactor(osFactor);
    const auto effLimMode = suite::SafetyLimiter::effectiveMode(rt.limiterMode, rt.zeroLatencyMode);
    safetyLimiter_.setMode(effLimMode);
    safetyLimiter_.setCeilingDb(rt.limiterCeilingDb);
    safetyLimiter_.setMasterVolumeDb(0.0f);

    const int lat = engine_.oversamplerLatencySamples() + safetyLimiter_.latencySamples();
    desiredLatencySamples_.store(lat, std::memory_order_release);
    reportedLatencySamples_.store(lat, std::memory_order_release);
    setLatencySamples(lat);

    engine_.setMasterVolume(masterVolCache_.load(std::memory_order_relaxed));
    engine_.setOctaveShift(octaveShiftCache_.load(std::memory_order_relaxed));
    engine_.setPitchBendHeldOnly(pbHeldOnly_.load(std::memory_order_relaxed));
    engine_.setGlobalTranspose(globalTranspose_.load(std::memory_order_relaxed));
    engine_.chordMemory() = chordMemBuf_.read();
    engine_.chordMemory().chordEnabled = chordEnabled_.load(std::memory_order_relaxed);
    engine_.chordMemory().polyChordEnabled = polyChordEnabled_.load(std::memory_order_relaxed);
    engine_.setTuningMidiTable(tuningTableBuf_.read());

    const auto copy = getCurrentProgramCopy();
    audioBaseRaw_ = copy.raw;
    engine_.loadProgram(copy);
    engine_.setAnalogUnison(rt.unisonModel, rt.unisonVintage, rt.unisonBody);
    engine_.setUnisonVoicesOverride(unisonVoicesOverride_.load(std::memory_order_relaxed));
}

void OpenAmDm12Processor::releaseResources()
{
    reset();
}

void OpenAmDm12Processor::reset()
{
    engine_.panic();
    safetyLimiter_.reset();
}

bool OpenAmDm12Processor::isBusesLayoutSupported(const BusesLayout &layouts) const
{
    if (!layouts.inputBuses.isEmpty()) {
        for (const auto &inBus : layouts.inputBuses) {
            if (!inBus.isDisabled()) {
                return false;
            }
        }
    }
    const auto &mainOut = layouts.getMainOutputChannelSet();
    if (mainOut != juce::AudioChannelSet::stereo() && mainOut != juce::AudioChannelSet::mono()) {
        return false;
    }
    for (int i = 1; i < layouts.outputBuses.size(); ++i) {
        const auto &aux = layouts.outputBuses.getReference(i);
        if (!aux.isDisabled() && aux != juce::AudioChannelSet::stereo()) {
            return false;
        }
    }
    return true;
}

void OpenAmDm12Processor::applyAudioThreadMacros() noexcept
{
    const auto &mr = macroRoutingBuf_.read();
    if (!mr.anyActive) {
        return;
    }

    // Recompute affected synth parameter offsets from audioBaseRaw_ + macro sums
    std::array<float, dm12::RAW_PROGRAM_SIZE> deltas{};
    std::array<bool, dm12::RAW_PROGRAM_SIZE> touched{};

    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        const float mv = macroValues_[static_cast<size_t>(m)].load(std::memory_order_relaxed);
        for (int t = 0; t < suite::MacroSlot::kMaxTargets; ++t) {
            const auto &tgt = mr.slots[static_cast<size_t>(m)][static_cast<size_t>(t)];
            if (tgt.offset < 0 || tgt.offset >= dm12::RAW_PROGRAM_SIZE || std::abs(tgt.depth) < 1e-4f) {
                continue;
            }
            const float src = tgt.bipolar ? (mv * 2.0f - 1.0f) : mv;
            deltas[static_cast<size_t>(tgt.offset)] += src * tgt.depth;
            touched[static_cast<size_t>(tgt.offset)] = true;
        }
    }

    for (int off = 0; off < dm12::RAW_PROGRAM_SIZE; ++off) {
        if (!touched[static_cast<size_t>(off)]) continue;
        const auto &meta = dm12::paramMeta(off);
        if (meta.isSignedInt8) {
            const int baseVal = static_cast<int>(static_cast<int8_t>(audioBaseRaw_[static_cast<size_t>(off)]));
            const int span = meta.maxVal - meta.minVal;
            const int next = std::clamp(baseVal + static_cast<int>(std::lround(deltas[static_cast<size_t>(off)] * static_cast<float>(span))),
                                        meta.minVal, meta.maxVal);
            engine_.setParam(off, static_cast<uint8_t>(static_cast<int8_t>(next)));
        } else {
            const int baseVal = static_cast<int>(audioBaseRaw_[static_cast<size_t>(off)]);
            const int span = meta.maxVal - meta.minVal;
            const int next = std::clamp(baseVal + static_cast<int>(std::lround(deltas[static_cast<size_t>(off)] * static_cast<float>(span))),
                                        meta.minVal, meta.maxVal);
            engine_.setParam(off, static_cast<uint8_t>(next));
        }
    }
}

// A host bypass drops MIDI, so a note-off or pedal-up sent then is lost. The first bypassed block releases every note.
void OpenAmDm12Processor::processBlockBypassed(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &)
{
    if (!bypassed_) {
        engine_.allNotesOff();
        for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
    }
    bypassed_ = true;
    buffer.clear();
}

void OpenAmDm12Processor::processBlock(juce::AudioBuffer<float> &buffer, juce::MidiBuffer &midiMessages)
{
    juce::ScopedNoDenormals noDenormals;
    bypassed_ = false;
    const double blockStartMs = juce::Time::getMillisecondCounterHiRes();

    const int numSamples = buffer.getNumSamples();
    if (numSamples <= 0) {
        return;
    }

    midiOutScratch_.clear();

    // 1. Wait-free RT settings, tuning table & chord memory snapshot reads
    const auto &rt = rtSettingsBuf_.read();
    midiOutEnabledAudio_ = rt.midiOutEnabled;
    if (rt.midiChannelFilter != midiChannelFilter_ || rt.mpeEnabled != mpeEnabled_ || rt.sustainInverted != sustainInverted_) {
        // A new channel filter or MPE setting can drop the note-offs of held keys.
        // A new sustain polarity reads the next pedal-up as pedal-down. So release all notes now.
        midiChannelFilter_ = rt.midiChannelFilter;
        mpeEnabled_ = rt.mpeEnabled;
        sustainInverted_ = rt.sustainInverted;
        engine_.allNotesOff();
        for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
    }
    engine_.setNrpnEnabled(rt.nrpnEnabled);
    engine_.setPitchBendRangeOverride(rt.pitchBendRangeOverride);
    engine_.setMpeConfig(rt.mpeEnabled, rt.mpeLowerZone, rt.mpeMemberChannels, rt.mpePitchBendRange);
    engine_.setScaleLock(rt.scaleLockRoot, rt.scaleLockType);
    engine_.setVintageDrift(rt.vintageDrift);
    engine_.setAnalogUnison(rt.unisonModel, rt.unisonVintage, rt.unisonBody);
    engine_.setVoiceSpread(rt.voiceSpread);
    engine_.setPolyphonyLimit(rt.polyphonyLimit);
    engine_.setVoiceStealPriority(rt.voiceStealPriority);
    engine_.setNotePriorityOverride(rt.notePriority);
    engine_.setTuningMidiTable(tuningTableBuf_.read());

    const auto &cmSnap = chordMemBuf_.read();
    engine_.chordMemory().chordCount = cmSnap.chordCount;
    engine_.chordMemory().chordIntervals = cmSnap.chordIntervals;
    engine_.chordMemory().polyCounts = cmSnap.polyCounts;
    engine_.chordMemory().polyIntervals = cmSnap.polyIntervals;

    const int qualIdx = rt.zeroLatencyMode ? 0 : (isNonRealtime() ? rt.offlineQuality : rt.realtimeQuality);
    const int osFactor = (qualIdx == 2) ? 4 : ((qualIdx == 1) ? 2 : 1);
    engine_.setOversamplingFactor(osFactor);

    const auto effLimMode = suite::SafetyLimiter::effectiveMode(rt.limiterMode, rt.zeroLatencyMode);
    safetyLimiter_.setMode(effLimMode);
    safetyLimiter_.setCeilingDb(rt.limiterCeilingDb);
    safetyLimiter_.setMasterVolumeDb(0.0f);

    // Record desired latency atomically (NEVER call setLatencySamples on audio thread!)
    const int desiredLat = engine_.oversamplerLatencySamples() + safetyLimiter_.latencySamples();
    desiredLatencySamples_.store(desiredLat, std::memory_order_release);

    // 2. Sync host tempo if available
    if (auto *ph = getPlayHead()) {
        if (const auto pos = ph->getPosition()) {
            const double bpm = pos->getBpm().orFallback(120.0);
            const bool playing = pos->getIsPlaying();
            engine_.setHostTempo(bpm, playing);
        }
    }

    // 3. Apply pending full program swaps FIRST (lock-free SPSC) before draining param edits!
    {
        dm12::Dm12Program swapped;
        bool didSwap = false;
        while (pendingProgramRing_.pop(swapped)) {
            didSwap = true;
        }
        if (didSwap) {
            audioBaseRaw_ = swapped.raw;
            engine_.loadProgram(swapped);
        }
    }

    // 4. Drain lock-free APVTS parameter edits (dirty bitmask)
    if (apvtsHasDirty_.exchange(false, std::memory_order_acq_rel)) {
        for (int word = 0; word < 4; ++word) {
            uint64_t mask = apvtsDirtyBits_[static_cast<size_t>(word)].exchange(0, std::memory_order_acq_rel);
            while (mask != 0) {
                int bit = 0;
                while (((mask >> bit) & 1ULL) == 0) ++bit;
                mask &= ~(1ULL << bit);
                const int off = word * 64 + bit;
                if (off < dm12::RAW_PROGRAM_SIZE) {
                    const uint8_t b = apvtsPendingBytes_[static_cast<size_t>(off)].load(std::memory_order_relaxed);
                    audioBaseRaw_[static_cast<size_t>(off)] = b;
                    engine_.setParam(off, b);
                }
            }
        }
    }

    // 5. Drain lock-free UI events (NoteOn, NoteOff, Wheels, Panic, Chord, Param)
    engine_.setCurrentBlockSampleOffset(0);
    {
        UiEvent ev;
        while (uiEventRing_.pop(ev)) {
            switch (ev.type) {
                case UiEvent::NoteOn:
                    engine_.noteOn(ev.i1, ev.f1, 0);
                    if (ev.i1 >= 0 && ev.i1 < 128) activeNotesUi_[static_cast<size_t>(ev.i1)].store(1, std::memory_order_relaxed);
                    if (!engine_.chordMemory().chordEnabled && !engine_.chordMemory().polyChordEnabled && engine_.getParam(dm12::P_ARP_ON) == 0) {
                        applyMidiOutEvent({0, std::clamp(ev.i1 + engine_.octaveShift() * 12, 0, 127), ev.f1, true, 0});
                    }
                    break;
                case UiEvent::NoteOff:
                    engine_.noteOff(ev.i1, 0.5f, 0);
                    if (ev.i1 >= 0 && ev.i1 < 128) activeNotesUi_[static_cast<size_t>(ev.i1)].store(0, std::memory_order_relaxed);
                    if (!engine_.chordMemory().chordEnabled && !engine_.chordMemory().polyChordEnabled && engine_.getParam(dm12::P_ARP_ON) == 0) {
                        applyMidiOutEvent({0, std::clamp(ev.i1 + engine_.octaveShift() * 12, 0, 127), 0.5f, false, 0});
                    }
                    break;
                case UiEvent::PitchWheel: engine_.setPitchWheel(ev.f1, 0); break;
                case UiEvent::ModWheel:   engine_.setModWheel(ev.f1); break;
                case UiEvent::Aftertouch: engine_.setAftertouch(ev.f1, 0); break;
                case UiEvent::Panic:
                    engine_.panic();
                    for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
                    break;
                case UiEvent::Param:
                    if (ev.i1 >= 0 && ev.i1 < dm12::RAW_PROGRAM_SIZE) {
                        audioBaseRaw_[static_cast<size_t>(ev.i1)] = static_cast<uint8_t>(ev.i2);
                        engine_.setParam(ev.i1, static_cast<uint8_t>(ev.i2));
                    }
                    break;
                case UiEvent::ChordCfg:
                    engine_.chordMemory().chordEnabled = (ev.i1 != 0);
                    engine_.chordMemory().polyChordEnabled = (ev.i2 != 0);
                    break;
                case UiEvent::LearnChord:
                    engine_.learnChordFromHeldNotes();
                    break;
            }
        }
    }

    // 6. Apply Master Volume, Octave, PitchBendHeld, Unison Override, Macros, and learned MIDI CC overrides
    engine_.setMasterVolume(masterVolCache_.load(std::memory_order_relaxed));
    engine_.setOctaveShift(octaveShiftCache_.load(std::memory_order_relaxed));
    engine_.setPitchBendHeldOnly(pbHeldOnly_.load(std::memory_order_relaxed));
    engine_.setGlobalTranspose(globalTranspose_.load(std::memory_order_relaxed));
    engine_.setUnisonVoicesOverride(unisonVoicesOverride_.load(std::memory_order_relaxed));
    applyAudioThreadMacros();

    // 7. Resolve Main + optional Aux 1/2 output buffers
    auto mainBus = getBusBuffer(buffer, false, 0);
    const int mainCh = mainBus.getNumChannels();
    float *mainL = mainBus.getWritePointer(0);
    float *mainR = (mainCh >= 2) ? mainBus.getWritePointer(1) : mainL;

    float *aux1L = nullptr, *aux1R = nullptr;
    float *aux2L = nullptr, *aux2R = nullptr;
    if (getBusCount(false) > 1 && getBus(false, 1)->isEnabled()) {
        auto b1 = getBusBuffer(buffer, false, 1);
        if (b1.getNumChannels() >= 2) {
            aux1L = b1.getWritePointer(0);
            aux1R = b1.getWritePointer(1);
        }
    }
    if (getBusCount(false) > 2 && getBus(false, 2)->isEnabled()) {
        auto b2 = getBusBuffer(buffer, false, 2);
        if (b2.getNumChannels() >= 2) {
            aux2L = b2.getWritePointer(0);
            aux2R = b2.getWritePointer(1);
        }
    }

    std::array<float, 512> scratchR{};
    auto renderSlice = [&](int startSample, int count) {
        if (count <= 0) return;
        engine_.setCurrentBlockSampleOffset(startSample);
        if (mainCh >= 2) {
            engine_.renderMultiOut(mainL + startSample, mainR + startSample,
                                   aux1L ? (aux1L + startSample) : nullptr,
                                   aux1R ? (aux1R + startSample) : nullptr,
                                   aux2L ? (aux2L + startSample) : nullptr,
                                   aux2R ? (aux2R + startSample) : nullptr,
                                   count);
            return;
        }
        int done = 0;
        while (done < count) {
            const int n = std::min<int>(static_cast<int>(scratchR.size()), count - done);
            engine_.setCurrentBlockSampleOffset(startSample + done);
            engine_.render(mainL + startSample + done, scratchR.data(), n);
            for (int i = 0; i < n; ++i) {
                mainL[startSample + done + i] = 0.5f * (mainL[startSample + done + i] + scratchR[static_cast<size_t>(i)]);
            }
            done += n;
        }
    };

    // 8. Sample-accurate incoming MIDI processing (ZERO heap allocation!)
    int cursor = 0;
    for (const auto metadata : midiMessages) {
        const int evPos = std::clamp(metadata.samplePosition, cursor, numSamples);
        if (evPos > cursor) {
            renderSlice(cursor, evPos - cursor);
            cursor = evPos;
        }

        const auto msg = metadata.getMessage();
        const int ch1Based = msg.getChannel(); // 1..16 (0 for SysEx/system)
        const int ch0 = std::max(0, ch1Based - 1);

        if (!msg.isSysEx() && ch1Based > 0 && !rt.mpeEnabled && rt.midiChannelFilter > 0 && ch1Based != rt.midiChannelFilter) {
            continue;
        }

        engine_.setCurrentBlockSampleOffset(evPos);

        if (msg.isNoteOn()) {
            const int note = msg.getNoteNumber();
            const float shapedVel = suite::shapeCurve01(msg.getFloatVelocity(), rt.velocityCurve);
            engine_.noteOn(note, shapedVel, ch0);
            if (note >= 0 && note < 128) activeNotesUi_[static_cast<size_t>(note)].store(1, std::memory_order_relaxed);
        } else if (msg.isNoteOff()) {
            const int note = msg.getNoteNumber();
            engine_.noteOff(note, msg.getFloatVelocity(), ch0);
            if (note >= 0 && note < 128) activeNotesUi_[static_cast<size_t>(note)].store(0, std::memory_order_relaxed);
        } else if (msg.isPitchWheel()) {
            const float pb = (static_cast<float>(msg.getPitchWheelValue()) - 8192.0f) / 8192.0f;
            engine_.setPitchWheel(pb, ch0);
        } else if (msg.isChannelPressure()) {
            const float at = suite::shapeCurve01(static_cast<float>(msg.getChannelPressureValue()) / 127.0f, rt.aftertouchCurve);
            engine_.setAftertouch(at, ch0);
        } else if (msg.isAftertouch()) {
            const float pat = suite::shapeCurve01(static_cast<float>(msg.getAfterTouchValue()) / 127.0f, rt.aftertouchCurve);
            engine_.setPolyAftertouch(msg.getNoteNumber(), pat, ch0);
        } else if (msg.isProgramChange()) {
            if (!rt.ignoreProgramChange) {
                incomingPcRing_.push({midiBankMsb_, midiBankLsb_, msg.getProgramChangeNumber()});
            }
        } else if (msg.isController()) {
            const int cc = msg.getControllerNumber();
            const int rawVal = msg.getControllerValue();
            if (cc >= 120) {
                if (cc == 120 || cc == 123) {
                    for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
                }
                engine_.handleMidiCc(cc, rawVal, ch0);
                continue;
            }

            const int engineVal = (cc == 64 && rt.sustainInverted) ? (127 - rawVal) : rawVal;

            // Lock-free MIDI Learn / CC Mapping interception (respects Lock Param!)
            const bool wasLearning = midiCc_.isLearning();
            const bool hasUserMapping = midiCc_.hasMapping(cc);
            const bool mappedApplied = midiCc_.applyCc(cc, rawVal);
            if (mappedApplied) {
                midiCc_.drainDirtyOverrides([this](const juce::String &pid, float effVal) noexcept {
                    const auto it = paramIdToOffset_.find(pid);
                    if (it == paramIdToOffset_.end()) return;
                    const int idCode = it->second;
                    if (idCode == kSpecialMasterVol) {
                        const float v = std::clamp(effVal, 0.0f, 1.0f);
                        masterVolCache_.store(v, std::memory_order_relaxed);
                        engine_.setMasterVolume(v);
                        return;
                    }
                    if (idCode == kSpecialOctaveShift) {
                        const int oct = std::clamp(static_cast<int>(std::lround(effVal)), -2, 2);
                        octaveShiftCache_.store(oct, std::memory_order_relaxed);
                        engine_.setOctaveShift(oct);
                        return;
                    }
                    if (idCode == kSpecialUnisonVoices) {
                        const int v = std::clamp(static_cast<int>(std::lround(effVal)), 2, 24);
                        unisonVoicesCache_.store(v, std::memory_order_relaxed);
                        unisonVoicesOverride_.store(v, std::memory_order_relaxed);
                        engine_.setUnisonVoicesOverride(v);
                        return;
                    }
                    if (idCode == kSpecialUnisonPoly) {
                        const int p = std::clamp(static_cast<int>(std::lround(effVal)), 0, 1);
                        unisonPolyCache_.store(p, std::memory_order_relaxed);
                        if (!midiCc_.isLocked(dm12::paramMeta(dm12::P_POLY_MODE).id)) {
                            const int voices = getUnisonVoices();
                            const bool uniOn = isUnisonActive();
                            const uint8_t nextMode = uniOn
                                ? polyModeForUnison(voices, p != 0)
                                : (p != 0 ? lastNonUniPolyMode_.load(std::memory_order_relaxed) : dm12::POLY_MONO);
                            audioBaseRaw_[dm12::P_POLY_MODE] = nextMode;
                            rawCache_[dm12::P_POLY_MODE].store(nextMode, std::memory_order_relaxed);
                            engine_.setParam(dm12::P_POLY_MODE, nextMode);
                            if (uniOn) {
                                unisonVoicesOverride_.store(voices, std::memory_order_relaxed);
                                engine_.setUnisonVoicesOverride(voices);
                            }
                            engineMidiParamTrampoline(this, dm12::P_POLY_MODE, nextMode, false, 0.0f);
                        }
                        return;
                    }
                    if (idCode <= kSpecialMacroBase && idCode > kSpecialMacroBase - suite::ExtendedSettings::kNumMacros) {
                        const int mi = kSpecialMacroBase - idCode;
                        macroValues_[static_cast<size_t>(mi)].store(std::clamp(effVal, 0.0f, 1.0f), std::memory_order_relaxed);
                        applyAudioThreadMacros();
                        return;
                    }
                    if (idCode >= 0 && idCode < dm12::RAW_PROGRAM_SIZE) {
                        const auto &m = dm12::paramMeta(idCode);
                        const int iv = std::clamp(static_cast<int>(std::lround(effVal)), m.minVal, m.maxVal);
                        const uint8_t b = m.isSignedInt8 ? static_cast<uint8_t>(static_cast<int8_t>(iv)) : static_cast<uint8_t>(iv);
                        audioBaseRaw_[static_cast<size_t>(idCode)] = b;
                        rawCache_[static_cast<size_t>(idCode)].store(b, std::memory_order_relaxed);
                        engine_.setParam(idCode, b);
                    }
                });
            }

            const bool handledByMapping = wasLearning || hasUserMapping || mappedApplied;
            if (!handledByMapping) {
                if (cc == 0)
                    midiBankMsb_ = rawVal;
                if (cc == 32)
                    midiBankLsb_ = rawVal;
            }

            // Respect Lock Param on built-in GM CCs (5, 7, 71, 72, 73, 74) and never fall through if user mapped/learned this CC.
            // Sustain pedal-up still releases held voices so lifting the pedal while learning never sticks notes.
            const bool builtInTargetLocked =
                (cc == 5  && midiCc_.isLocked(dm12::paramMeta(dm12::P_PORTA_TIME).id))
                || (cc == 7  && midiCc_.isLocked(kMasterVolId))
                || (cc == 71 && midiCc_.isLocked(dm12::paramMeta(dm12::P_VCF_RES).id))
                || (cc == 72 && midiCc_.isLocked(dm12::paramMeta(dm12::P_ENV1_R).id))
                || (cc == 73 && midiCc_.isLocked(dm12::paramMeta(dm12::P_ENV1_A).id))
                || (cc == 74 && !(rt.mpeEnabled && ch0 > 0) && midiCc_.isLocked(dm12::paramMeta(dm12::P_VCF_FREQ).id));

            const bool sustainReleasePass = (cc == 64 && engineVal < 64);
            if ((!handledByMapping || sustainReleasePass) && !builtInTargetLocked) {
                engine_.handleMidiCc(cc, engineVal, ch0);
            }
        } else if (msg.isAllNotesOff()) {
            engine_.allNotesOff();
            for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
        } else if (msg.isAllSoundOff()) {
            engine_.panic();
            for (auto &a : activeNotesUi_) a.store(0, std::memory_order_relaxed);
        } else if (msg.isSysEx()) {
            // Zero-allocation live DeepMind 12 SysEx Single Program / Edit Buffer receive!
            dm12::Dm12Program rxProg;
            if (dm12::parseSingleSyxMessageNoAlloc(msg.getRawData(), static_cast<size_t>(msg.getRawDataSize()), rxProg)) {
                dm12::decodeHardwareFields(rxProg);
                audioBaseRaw_ = rxProg.raw;
                for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
                    rawCache_[static_cast<size_t>(i)].store(rxProg.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
                }
                compareActive_.store(false, std::memory_order_release);
                engine_.loadProgram(rxProg);
                if (incomingSyxRing_.push(rxProg)) {
                    incomingSyxCounter_.fetch_add(1, std::memory_order_release);
                }
            }
        }
    }

    if (cursor < numSamples) {
        renderSlice(cursor, numSamples - cursor);
    }

    // 9. Master Safety Limiter + Standalone Metronome & WAV Recorder tap
    safetyLimiter_.process(mainL, (mainCh >= 2) ? mainR : mainL, numSamples);
    // Lookahead delays Main. Aux 1/2 get the same delay, so every bus matches the reported latency.
    const bool auxLookahead = (effLimMode == suite::SafetyLimiter::Mode::Lookahead);
    if (auxLookahead && !prevAuxLookahead_) {
        for (auto &ring : auxDelay_) ring.fill(0.0f);
    }
    prevAuxLookahead_ = auxLookahead;
    float *const auxOut[] = {aux1L, aux1R, aux2L, aux2R};
    for (size_t c = 0; c < auxDelay_.size(); ++c) {
        if (auxOut[c] == nullptr) continue;
        for (int i = 0; i < numSamples; ++i) {
            float x = std::clamp(auxOut[c][i], -1.0f, 1.0f);
            if (auxLookahead) std::swap(x, auxDelay_[c][static_cast<size_t>((auxDelayPos_ + i) % kAuxDelaySize)]);
            auxOut[c][i] = x;
        }
    }
    auxDelayPos_ = (auxDelayPos_ + numSamples) % kAuxDelaySize;

    auto &bridge = suite::StandaloneAudioBridge::instance();
    bridge.mixMetronomeIfEnabled(mainL, (mainCh >= 2) ? mainR : mainL, numSamples, currentSampleRate_);
    if (bridge.isRecordingWav()) {
        const float *ptrs[2] = {mainL, (mainCh >= 2) ? mainR : mainL};
        bridge.tapAudioBlock(ptrs, std::min(mainCh, 2), numSamples);
    }

    // 10. Replace midiMessages with dedicated outgoing MIDI buffer (NEVER echo incoming DAW MIDI!)
    midiMessages.swapWith(midiOutScratch_);

    // 11. Publish wait-free TripleBuffer telemetry snapshot
    const double elapsedMs = std::max(0.0, juce::Time::getMillisecondCounterHiRes() - blockStartMs);
    const double blockDurMs = (static_cast<double>(numSamples) * 1000.0) / std::max(8000.0, currentSampleRate_);
    const float instantCpu = static_cast<float>(std::clamp((elapsedMs / std::max(0.01, blockDurMs)) * 100.0, 0.0, 100.0));
    cpuLoadSmooth_ = cpuLoadSmooth_ * 0.85f + instantCpu * 0.15f;

    auto &slot = telemetryBuf_.writeSlot();
    slot.dsp = engine_.telemetry();
    slot.dsp.peakL = safetyLimiter_.peakL();
    slot.dsp.peakR = safetyLimiter_.peakR();
    slot.limiterGrDb = safetyLimiter_.gainReductionDb();
    slot.clipped = safetyLimiter_.clipped();
    slot.cpuLoadPct = cpuLoadSmooth_;
    slot.activeLatencySamples = desiredLat;
    slot.oversamplingFactor = osFactor;
    telemetryBuf_.publish();
}

void OpenAmDm12Processor::timerCallback()
{
    // 1. Apply pending PDC latency changes strictly on the message thread (JUCE 8.0.9 requirement!)
    const int desiredLat = desiredLatencySamples_.load(std::memory_order_acquire);
    if (desiredLat != reportedLatencySamples_.load(std::memory_order_relaxed)) {
        reportedLatencySamples_.store(desiredLat, std::memory_order_relaxed);
        setLatencySamples(desiredLat);
    }

    // 2. Drain live incoming SysEx dumps (zero-alloc on audio thread, synced here)
    const uint32_t syxCount = incomingSyxCounter_.load(std::memory_order_acquire);
    if (syxCount != lastHandledSyxCounter_) {
        lastHandledSyxCounter_ = syxCount;
        dm12::Dm12Program rx;
        bool gotAny = false;
        while (incomingSyxRing_.pop(rx)) {
            gotAny = true;
        }
        if (gotAny) {
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                currentProgram_ = rx;
                storedProgram_ = rx;
                compareBackup_ = rx;
                updateModifiedFlagLocked();
            }
            compareActive_.store(false, std::memory_order_relaxed);
            for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
                rawCache_[static_cast<size_t>(i)].store(rx.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
                storedRawCache_[static_cast<size_t>(i)].store(rx.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
            }
            pushProgramToApvts(rx, false);
            uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
            lastSessionState_.markDirty();
        }
    }

    // 3. Drain Audio -> UI CC/NRPN parameter sync events
    {
        AudioParamSyncEvent syncEv;
        bool anySynced = false;
        while (audioParamSyncRing_.pop(syncEv)) {
            anySynced = true;
            suppressApvtsSync_.store(true, std::memory_order_relaxed);
            if (syncEv.isMasterVol) {
                if (auto *p = apvts_.getParameter(kMasterVolId)) {
                    p->setValue(std::clamp(syncEv.masterVolNorm, 0.0f, 1.0f));
                }
            } else if (syncEv.offset >= 0 && syncEv.offset < dm12::RAW_PROGRAM_SIZE) {
                {
                    std::lock_guard<std::mutex> lock(stateMutex_);
                    currentProgram_.raw[static_cast<size_t>(syncEv.offset)] = syncEv.value;
                    updateModifiedFlagLocked();
                }
                if (syncEv.offset == dm12::P_POLY_MODE) {
                    syncUnisonCachesFromPolyMode(syncEv.value);
                }
                if (dm12::isSynthParam(syncEv.offset)) {
                    const auto &m = dm12::paramMeta(syncEv.offset);
                    if (auto *p = apvts_.getParameter(m.id)) {
                        const int v = m.isSignedInt8 ? static_cast<int>(static_cast<int8_t>(syncEv.value))
                                                     : static_cast<int>(syncEv.value);
                        p->setValue(p->convertTo0to1(static_cast<float>(std::clamp(v, m.minVal, m.maxVal))));
                    }
                }
            }
            suppressApvtsSync_.store(false, std::memory_order_relaxed);
        }
        if (anySynced) {
            uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // 4. Drain incoming MIDI Program Change + Bank Select
    {
        IncomingPcEvent pc;
        bool gotPc = false;
        while (incomingPcRing_.pop(pc)) {
            gotPc = true;
        }
        if (gotPc) {
            // Check playlists first for a PC 0..127 mapping
            juce::String playlistUri;
            for (const auto &pl : patchManager_.playlists()) {
                playlistUri = patchManager_.resolvePlaylistProgramChange(pl.id, pc.program);
                if (playlistUri.isNotEmpty()) break;
            }
            if (playlistUri.isNotEmpty()) {
                selectPatchByUri(playlistUri);
            } else {
                const int bank = (pc.bankLsb > 0) ? pc.bankLsb : pc.bankMsb;
                const int targetBank = (bank >= 0 && bank < getNumBanks()) ? bank : getCurrentBankIndex();
                selectBankAndSlot(targetBank, pc.program, false);
            }
        }
    }

    // 5. Refresh MTS-ESP live tuning table if master is active
    if (mtsClient_.hasMaster()) {
        publishTuningTable();
    }
}

void OpenAmDm12Processor::parameterChanged(const juce::String &parameterID, float newValue)
{
    // Strictly lock-free, O(1), zero mutex, zero SPSC push!
    const auto it = paramIdToOffset_.find(parameterID);
    if (it == paramIdToOffset_.end()) {
        return;
    }
    const int code = it->second;

    if (code == kSpecialMasterVol) {
        masterVolCache_.store(std::clamp(newValue, 0.0f, 1.0f), std::memory_order_relaxed);
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (code == kSpecialOctaveShift) {
        octaveShiftCache_.store(std::clamp(static_cast<int>(std::lround(newValue)), -2, 2), std::memory_order_relaxed);
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (code == kSpecialUnisonVoices) {
        const int v = std::clamp(static_cast<int>(std::lround(newValue)), 2, 24);
        unisonVoicesCache_.store(v, std::memory_order_relaxed);
        if (!suppressApvtsSync_.load(std::memory_order_relaxed)) {
            unisonVoicesOverride_.store(v, std::memory_order_relaxed);
        }
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (code == kSpecialUnisonPoly) {
        const int p = std::clamp(static_cast<int>(std::lround(newValue)), 0, 1);
        unisonPolyCache_.store(p, std::memory_order_relaxed);
        if (!suppressApvtsSync_.load(std::memory_order_relaxed)
            && !updatingPolyFromUnisonUi_.load(std::memory_order_relaxed)
            && !midiCc_.isLocked(dm12::paramMeta(dm12::P_POLY_MODE).id)) {
            const int voices = getUnisonVoices();
            const bool uniOn = isUnisonActive();
            const uint8_t nextMode = uniOn
                ? polyModeForUnison(voices, p != 0)
                : (p != 0 ? lastNonUniPolyMode_.load(std::memory_order_relaxed) : dm12::POLY_MONO);
            rawCache_[dm12::P_POLY_MODE].store(nextMode, std::memory_order_relaxed);
            apvtsPendingBytes_[dm12::P_POLY_MODE].store(nextMode, std::memory_order_relaxed);
            apvtsDirtyBits_[dm12::P_POLY_MODE >> 6].fetch_or(1ULL << (dm12::P_POLY_MODE & 63), std::memory_order_release);
            apvtsHasDirty_.store(true, std::memory_order_release);
            if (uniOn) {
                unisonVoicesOverride_.store(voices, std::memory_order_relaxed);
            }
        }
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (code <= kSpecialMacroBase && code > kSpecialMacroBase - suite::ExtendedSettings::kNumMacros) {
        const int mi = kSpecialMacroBase - code;
        macroValues_[static_cast<size_t>(mi)].store(std::clamp(newValue, 0.0f, 1.0f), std::memory_order_relaxed);
        uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    if (suppressApvtsSync_.load(std::memory_order_relaxed)) {
        return;
    }

    if (code < 0 || code >= dm12::RAW_PROGRAM_SIZE) {
        return;
    }

    const auto &m = dm12::paramMeta(code);
    const int iv = std::clamp(static_cast<int>(std::lround(newValue)), m.minVal, m.maxVal);
    const uint8_t rawByte = m.isSignedInt8
        ? static_cast<uint8_t>(static_cast<int8_t>(iv))
        : static_cast<uint8_t>(iv);

    rawCache_[static_cast<size_t>(code)].store(rawByte, std::memory_order_relaxed);
    if (code == dm12::P_POLY_MODE && !updatingPolyFromUnisonUi_.load(std::memory_order_relaxed)) {
        syncUnisonCachesFromPolyMode(rawByte);
    }
    apvtsPendingBytes_[static_cast<size_t>(code)].store(rawByte, std::memory_order_relaxed);
    apvtsDirtyBits_[static_cast<size_t>(code >> 6)].fetch_or(1ULL << (code & 63), std::memory_order_release);
    apvtsHasDirty_.store(true, std::memory_order_release);
    paramEditGen_.fetch_add(1, std::memory_order_release);

    if (rawByte != storedRawCache_[static_cast<size_t>(code)].load(std::memory_order_relaxed)) {
        programModified_.store(true, std::memory_order_relaxed);
    }
    lastEditedOffset_.store(code, std::memory_order_relaxed);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::syncUnisonCachesFromPolyMode(uint8_t polyMode) noexcept
{
    unisonVoicesOverride_.store(0, std::memory_order_relaxed);
    switch (polyMode) {
        case dm12::POLY_UNI2:  unisonPolyCache_.store(1, std::memory_order_relaxed); unisonVoicesCache_.store(2, std::memory_order_relaxed); break;
        case dm12::POLY_UNI3:  unisonPolyCache_.store(1, std::memory_order_relaxed); unisonVoicesCache_.store(3, std::memory_order_relaxed); break;
        case dm12::POLY_UNI4:  unisonPolyCache_.store(1, std::memory_order_relaxed); unisonVoicesCache_.store(4, std::memory_order_relaxed); break;
        case dm12::POLY_UNI6:  unisonPolyCache_.store(1, std::memory_order_relaxed); unisonVoicesCache_.store(6, std::memory_order_relaxed); break;
        case dm12::POLY_UNI12: unisonPolyCache_.store(1, std::memory_order_relaxed); unisonVoicesCache_.store(12, std::memory_order_relaxed); break;
        case dm12::POLY_MONO2: unisonPolyCache_.store(0, std::memory_order_relaxed); unisonVoicesCache_.store(2, std::memory_order_relaxed); break;
        case dm12::POLY_MONO3: unisonPolyCache_.store(0, std::memory_order_relaxed); unisonVoicesCache_.store(3, std::memory_order_relaxed); break;
        case dm12::POLY_MONO4: unisonPolyCache_.store(0, std::memory_order_relaxed); unisonVoicesCache_.store(4, std::memory_order_relaxed); break;
        case dm12::POLY_MONO6: unisonPolyCache_.store(0, std::memory_order_relaxed); unisonVoicesCache_.store(6, std::memory_order_relaxed); break;
        case dm12::POLY_MONO:  unisonPolyCache_.store(0, std::memory_order_relaxed); break;
        default:
            lastNonUniPolyMode_.store(polyMode, std::memory_order_relaxed);
            unisonPolyCache_.store(1, std::memory_order_relaxed);
            break;
    }
}

void OpenAmDm12Processor::pushProgramToApvts(const dm12::Dm12Program &prog, bool notifyHost)
{
    syncUnisonCachesFromPolyMode(prog.get(dm12::P_POLY_MODE));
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
            const float norm = p->convertTo0to1(static_cast<float>(std::clamp(v, m.minVal, m.maxVal)));
            if (notifyHost) {
                p->setValueNotifyingHost(norm);
            } else {
                p->setValue(norm);
            }
        }
    }
    if (auto *pv = apvts_.getParameter(kUnisonVoicesId)) {
        pv->setValue(pv->convertTo0to1(static_cast<float>(unisonVoicesCache_.load(std::memory_order_relaxed))));
    }
    if (auto *pp = apvts_.getParameter(kUnisonPolyId)) {
        pp->setValue(pp->convertTo0to1(static_cast<float>(unisonPolyCache_.load(std::memory_order_relaxed))));
    }
    suppressApvtsSync_.store(false, std::memory_order_relaxed);
}

void OpenAmDm12Processor::queueProgramToAudio(const dm12::Dm12Program &prog)
{
    programSwapGen_.fetch_add(1, std::memory_order_release);
    if (!pendingProgramRing_.push(prog)) {
        dm12::Dm12Program discard;
        (void)pendingProgramRing_.pop(discard);
        (void)pendingProgramRing_.push(prog);
    }
}

void OpenAmDm12Processor::pushUiEvent(const UiEvent &ev) noexcept
{
    (void)uiEventRing_.push(ev);
}

void OpenAmDm12Processor::updateModifiedFlagLocked()
{
    bool diff = false;
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        const uint8_t cur = dm12::isSynthParam(i)
            ? rawCache_[static_cast<size_t>(i)].load(std::memory_order_relaxed)
            : currentProgram_.raw[static_cast<size_t>(i)];
        if (cur != storedProgram_.raw[static_cast<size_t>(i)]) {
            diff = true;
            break;
        }
    }
    programModified_.store(diff, std::memory_order_relaxed);
}

uint8_t OpenAmDm12Processor::getRawParam(int offset) const noexcept
{
    if (offset < 0 || offset >= dm12::RAW_PROGRAM_SIZE) {
        return 0;
    }
    return rawCache_[static_cast<size_t>(offset)].load(std::memory_order_relaxed);
}

void OpenAmDm12Processor::setRawParamFromUi(int offset, uint8_t value, bool recordUndo)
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
            if (recordUndo) {
                recordUndoSnapshot(m.id);
            }
            return;
        }
    }

    rawCache_[static_cast<size_t>(offset)].store(value, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_.raw[static_cast<size_t>(offset)] = value;
        updateModifiedFlagLocked();
    }
    pushUiEvent({UiEvent::Param, offset, static_cast<int>(value), 0.0f});
    lastEditedOffset_.store(offset, std::memory_order_relaxed);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
    if (recordUndo) {
        recordUndoSnapshot(m.id);
    }
}

void OpenAmDm12Processor::beginParamGesture(int offset)
{
    endParamGesture();
    if (offset < 0 || offset >= dm12::RAW_PROGRAM_SIZE) {
        return;
    }
    if (compareActive_.load(std::memory_order_relaxed)) {
        setCompareActive(false);
    }
    if (dm12::isSynthParam(offset)) {
        if (auto *p = apvts_.getParameter(dm12::paramMeta(offset).id)) {
            p->beginChangeGesture();
            activeGestureOffset_ = offset;
        }
    }
}

void OpenAmDm12Processor::setParamDuringGesture(int offset, uint8_t value)
{
    if (offset < 0 || offset >= dm12::RAW_PROGRAM_SIZE) {
        return;
    }
    if (activeGestureOffset_ == offset && dm12::isSynthParam(offset)) {
        const auto &m = dm12::paramMeta(offset);
        if (auto *p = apvts_.getParameter(m.id)) {
            const int v = m.isSignedInt8 ? static_cast<int>(static_cast<int8_t>(value)) : static_cast<int>(value);
            p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(std::clamp(v, m.minVal, m.maxVal))));
            return;
        }
    }
    setRawParamFromUi(offset, value, false);
}

void OpenAmDm12Processor::endParamGesture()
{
    if (activeGestureOffset_ >= 0 && dm12::isSynthParam(activeGestureOffset_)) {
        const auto &m = dm12::paramMeta(activeGestureOffset_);
        if (auto *p = apvts_.getParameter(m.id)) {
            p->endChangeGesture();
        }
        recordUndoSnapshot(m.id);
    }
    activeGestureOffset_ = -1;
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

void OpenAmDm12Processor::beginMasterVolGesture()
{
    endMasterVolGesture();
    if (auto *p = apvts_.getParameter(kMasterVolId)) {
        p->beginChangeGesture();
        activeMasterVolGesture_ = true;
    }
}

void OpenAmDm12Processor::setMasterVolDuringGesture(float norm01)
{
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    if (activeMasterVolGesture_) {
        if (auto *p = apvts_.getParameter(kMasterVolId)) {
            p->setValueNotifyingHost(clamped);
            return;
        }
    }
    setMasterVolumeFromUi(clamped);
}

void OpenAmDm12Processor::endMasterVolGesture()
{
    if (activeMasterVolGesture_) {
        if (auto *p = apvts_.getParameter(kMasterVolId)) {
            p->endChangeGesture();
        }
        activeMasterVolGesture_ = false;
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

uint8_t OpenAmDm12Processor::polyModeForUnison(int voices, bool poly) noexcept
{
    const int v = std::clamp(voices, 2, 24);
    if (poly) {
        if (v <= 2) return dm12::POLY_UNI2;
        if (v == 3) return dm12::POLY_UNI3;
        if (v <= 5) return dm12::POLY_UNI4;
        if (v <= 11) return dm12::POLY_UNI6;
        return dm12::POLY_UNI12;
    }
    if (v <= 2) return dm12::POLY_MONO2;
    if (v == 3) return dm12::POLY_MONO3;
    if (v <= 5) return dm12::POLY_MONO4;
    return dm12::POLY_MONO6;
}

bool OpenAmDm12Processor::isUnisonActive() const noexcept
{
    const uint8_t m = getRawParam(dm12::P_POLY_MODE);
    return (m >= dm12::POLY_UNI2 && m <= dm12::POLY_UNI12)
        || (m >= dm12::POLY_MONO2 && m <= dm12::POLY_MONO6);
}

bool OpenAmDm12Processor::isUnisonPoly() const noexcept
{
    return unisonPolyCache_.load(std::memory_order_relaxed) != 0;
}

int OpenAmDm12Processor::getUnisonVoices() const noexcept
{
    return std::clamp(unisonVoicesCache_.load(std::memory_order_relaxed), 2, 24);
}

int OpenAmDm12Processor::getActiveUnisonVoiceCount() const noexcept
{
    if (!isUnisonActive()) {
        return 1;
    }
    const int ovr = unisonVoicesOverride_.load(std::memory_order_relaxed);
    if (ovr >= 2) {
        return std::clamp(ovr, 2, 24);
    }
    switch (getRawParam(dm12::P_POLY_MODE)) {
        case dm12::POLY_UNI2:
        case dm12::POLY_MONO2: return 2;
        case dm12::POLY_UNI3:
        case dm12::POLY_MONO3: return 3;
        case dm12::POLY_UNI4:
        case dm12::POLY_MONO4: return 4;
        case dm12::POLY_UNI6:
        case dm12::POLY_MONO6: return 6;
        case dm12::POLY_UNI12: return 12;
        default:               return 1;
    }
}

int OpenAmDm12Processor::getAnalogUnisonModel() const noexcept
{
    return std::clamp(unisonModelCache_.load(std::memory_order_relaxed), 0, 2);
}

void OpenAmDm12Processor::setUnisonActiveFromUi(bool active)
{
    const int voices = getUnisonVoices();
    const bool poly = isUnisonPoly();
    updatingPolyFromUnisonUi_.store(true, std::memory_order_relaxed);
    if (active) {
        if (getAnalogUnisonModel() > 0 && getRawParam(dm12::P_OSC_KEY_RESET) != 0
            && !midiCc_.isLocked(dm12::paramMeta(dm12::P_OSC_KEY_RESET).id)) {
            setRawParamFromUi(dm12::P_OSC_KEY_RESET, 0, false);
        }
        setRawParamFromUi(dm12::P_POLY_MODE, polyModeForUnison(voices, poly), false);
        unisonVoicesOverride_.store(voices, std::memory_order_relaxed);
    } else {
        unisonVoicesOverride_.store(0, std::memory_order_relaxed);
        const uint8_t targetMode = poly ? lastNonUniPolyMode_.load(std::memory_order_relaxed) : dm12::POLY_MONO;
        setRawParamFromUi(dm12::P_POLY_MODE, targetMode, false);
    }
    updatingPolyFromUnisonUi_.store(false, std::memory_order_relaxed);
    recordUndoSnapshot("unison_on");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::setUnisonPolyFromUi(bool poly)
{
    updatingPolyFromUnisonUi_.store(true, std::memory_order_relaxed);
    if (auto *p = apvts_.getParameter(kUnisonPolyId)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(poly ? 1.0f : 0.0f));
        p->endChangeGesture();
    }
    if (!midiCc_.isLocked(dm12::paramMeta(dm12::P_POLY_MODE).id)) {
        const int voices = getUnisonVoices();
        if (isUnisonActive()) {
            setRawParamFromUi(dm12::P_POLY_MODE, polyModeForUnison(voices, poly), false);
            unisonVoicesOverride_.store(voices, std::memory_order_relaxed);
        } else {
            const uint8_t targetMode = poly ? lastNonUniPolyMode_.load(std::memory_order_relaxed) : dm12::POLY_MONO;
            setRawParamFromUi(dm12::P_POLY_MODE, targetMode, false);
        }
    }
    updatingPolyFromUnisonUi_.store(false, std::memory_order_relaxed);
    recordUndoSnapshot("unison_poly");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::beginUnisonVoicesGesture()
{
    endUnisonVoicesGesture();
    if (compareActive_.load(std::memory_order_relaxed)) {
        setCompareActive(false);
    }
    if (auto *p = apvts_.getParameter(kUnisonVoicesId)) {
        p->beginChangeGesture();
        activeUnisonVoicesGesture_ = true;
    }
}

void OpenAmDm12Processor::setUnisonVoicesDuringGesture(int voices)
{
    const int clamped = std::clamp(voices, 2, 24);
    if (activeUnisonVoicesGesture_) {
        if (auto *p = apvts_.getParameter(kUnisonVoicesId)) {
            p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(clamped)));
            return;
        }
    }
    setUnisonVoicesFromUi(clamped);
}

void OpenAmDm12Processor::endUnisonVoicesGesture()
{
    if (activeUnisonVoicesGesture_) {
        if (auto *p = apvts_.getParameter(kUnisonVoicesId)) {
            p->endChangeGesture();
        }
        activeUnisonVoicesGesture_ = false;
        if (isUnisonActive() && !midiCc_.isLocked(dm12::paramMeta(dm12::P_POLY_MODE).id)) {
            const int v = getUnisonVoices();
            updatingPolyFromUnisonUi_.store(true, std::memory_order_relaxed);
            setRawParamFromUi(dm12::P_POLY_MODE, polyModeForUnison(v, isUnisonPoly()), false);
            unisonVoicesOverride_.store(v, std::memory_order_relaxed);
            updatingPolyFromUnisonUi_.store(false, std::memory_order_relaxed);
        }
        recordUndoSnapshot(kUnisonVoicesId);
    }
}

void OpenAmDm12Processor::setUnisonVoicesFromUi(int voices)
{
    const int clamped = std::clamp(voices, 2, 24);
    if (auto *p = apvts_.getParameter(kUnisonVoicesId)) {
        p->beginChangeGesture();
        p->setValueNotifyingHost(p->convertTo0to1(static_cast<float>(clamped)));
        p->endChangeGesture();
    }
    if (isUnisonActive() && !midiCc_.isLocked(dm12::paramMeta(dm12::P_POLY_MODE).id)) {
        updatingPolyFromUnisonUi_.store(true, std::memory_order_relaxed);
        setRawParamFromUi(dm12::P_POLY_MODE, polyModeForUnison(clamped, isUnisonPoly()), false);
        unisonVoicesOverride_.store(clamped, std::memory_order_relaxed);
        updatingPolyFromUnisonUi_.store(false, std::memory_order_relaxed);
    }
    recordUndoSnapshot(kUnisonVoicesId);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::cycleAnalogUnisonModelFromUi()
{
    auto ext = getExtendedSettings();
    ext.rt.unisonModel = (ext.rt.unisonModel == 1) ? 2 : ((ext.rt.unisonModel == 2) ? 0 : 1);
    applyExtendedSettings(ext, true);
    if (ext.rt.unisonModel > 0 && isUnisonActive() && getRawParam(dm12::P_OSC_KEY_RESET) != 0
        && !midiCc_.isLocked(dm12::paramMeta(dm12::P_OSC_KEY_RESET).id)) {
        setRawParamFromUi(dm12::P_OSC_KEY_RESET, 0, true);
    }
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

float OpenAmDm12Processor::getMacroValue(int macroIdx) const noexcept
{
    if (macroIdx < 0 || macroIdx >= suite::ExtendedSettings::kNumMacros) {
        return 0.0f;
    }
    return macroValues_[static_cast<size_t>(macroIdx)].load(std::memory_order_relaxed);
}

void OpenAmDm12Processor::setMacroValueFromUi(int macroIdx, float norm01, bool duringGesture)
{
    if (macroIdx < 0 || macroIdx >= suite::ExtendedSettings::kNumMacros) {
        return;
    }
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        extendedSettings_.macros[static_cast<size_t>(macroIdx)].value = clamped;
    }
    if (auto *p = apvts_.getParameter(macroIdForIndex(macroIdx))) {
        if (duringGesture) {
            p->setValueNotifyingHost(clamped);
            return;
        }
        p->beginChangeGesture();
        p->setValueNotifyingHost(clamped);
        p->endChangeGesture();
    }
}

void OpenAmDm12Processor::assignParamToMacro(const juce::String &paramId, int macroIdx)
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        // Remove existing assignment for this param across all macros
        for (auto &m : extendedSettings_.macros) {
            for (auto &t : m.targets) {
                if (t.paramId == paramId) {
                    t = {};
                }
            }
        }
        if (macroIdx >= 0 && macroIdx < suite::ExtendedSettings::kNumMacros) {
            auto &m = extendedSettings_.macros[static_cast<size_t>(macroIdx)];
            for (auto &t : m.targets) {
                if (t.paramId.isEmpty()) {
                    t.paramId = paramId;
                    t.depth = 0.5f;
                    t.bipolar = false;
                    break;
                }
            }
        }
    }
    publishMacroRoutingSnapshot();
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

int OpenAmDm12Processor::getAssignedMacroForParam(const juce::String &paramId) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        for (const auto &t : extendedSettings_.macros[static_cast<size_t>(m)].targets) {
            if (t.paramId == paramId) {
                return m;
            }
        }
    }
    return -1;
}

void OpenAmDm12Processor::publishMacroRoutingSnapshot()
{
    MacroRoutingSnapshot snap{};
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
            const auto &ms = extendedSettings_.macros[static_cast<size_t>(m)];
            snap.values[static_cast<size_t>(m)] = ms.value;
            for (int t = 0; t < suite::MacroSlot::kMaxTargets; ++t) {
                const auto &tgt = ms.targets[static_cast<size_t>(t)];
                if (tgt.paramId.isEmpty()) continue;
                const auto it = paramIdToOffset_.find(tgt.paramId);
                if (it != paramIdToOffset_.end() && it->second >= 0 && it->second < dm12::RAW_PROGRAM_SIZE) {
                    snap.slots[static_cast<size_t>(m)][static_cast<size_t>(t)] = {it->second, tgt.depth, tgt.bipolar};
                    snap.anyActive = true;
                }
            }
        }
    }
    macroRoutingBuf_.publish(snap);
}

void OpenAmDm12Processor::publishTuningTable()
{
    std::array<float, 128> tbl{};
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        for (int n = 0; n < 128; ++n) {
            tbl[static_cast<size_t>(n)] = static_cast<float>(tuningTable_.noteToMidiFloat(n, &mtsClient_));
        }
    }
    tuningTableBuf_.publish(tbl);
}

void OpenAmDm12Processor::publishChordMemory()
{
    dm12::ChordMemory copy;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        copy = chordMemHost_;
    }
    chordMemBuf_.publish(copy);
}

dm12::Dm12Program OpenAmDm12Processor::getCurrentProgramCopy() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    dm12::Dm12Program p = currentProgram_;
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i)) {
            p.raw[static_cast<size_t>(i)] = rawCache_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
        }
    }
    return p;
}

dm12::Dm12Program OpenAmDm12Processor::getStoredProgramCopy() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return storedProgram_;
}

bool OpenAmDm12Processor::isProgramModified() const noexcept
{
    return programModified_.load(std::memory_order_relaxed);
}

juce::String OpenAmDm12Processor::currentPatchUri() const
{
    return getBankId(getCurrentBankIndex()) + "::" + juce::String(getCurrentSlotIndex());
}

int OpenAmDm12Processor::getNumBanks() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return static_cast<int>(banks_.size());
}

juce::String OpenAmDm12Processor::getBankName(int bankIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) return {};
    return banks_[static_cast<size_t>(bankIdx)].name;
}

juce::String OpenAmDm12Processor::getBankId(int bankIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) return {};
    return banks_[static_cast<size_t>(bankIdx)].id;
}

bool OpenAmDm12Processor::isBankFactory(int bankIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) return false;
    return banks_[static_cast<size_t>(bankIdx)].isFactory;
}

int OpenAmDm12Processor::getBankSize(int bankIdx) const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    if (bankIdx < 0 || bankIdx >= static_cast<int>(banks_.size())) return 0;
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

void OpenAmDm12Processor::selectBankAndSlot(int bankIdx, int slotIdx, bool recordUndo)
{
    dm12::Dm12Program chosen;
    int clampedBank = 0;
    int clampedSlot = 0;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (banks_.empty()) return;
        clampedBank = std::clamp(bankIdx, 0, static_cast<int>(banks_.size()) - 1);
        const auto &progs = banks_[static_cast<size_t>(clampedBank)].programs;
        if (progs.empty()) return;
        clampedSlot = std::clamp(slotIdx, 0, static_cast<int>(progs.size()) - 1);
        chosen = progs[static_cast<size_t>(clampedSlot)];
        storedProgram_ = chosen;

        // Respect Lock Param on preset load (FX bytes 165..222 always follow preset losslessly)
        for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
            if (dm12::isSynthParam(i) && midiCc_.isLocked(dm12::paramMeta(i).id)) {
                chosen.raw[static_cast<size_t>(i)] = rawCache_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
            }
        }
        currentProgram_ = chosen;
    }

    compareActive_.store(false, std::memory_order_relaxed);
    currentBank_.store(clampedBank, std::memory_order_relaxed);
    currentSlot_.store(clampedSlot, std::memory_order_relaxed);

    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(chosen.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
        storedRawCache_[static_cast<size_t>(i)].store(storedProgram_.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }

    queueProgramToAudio(chosen);
    pushProgramToApvts(chosen, false);
    if (recordUndo) {
        recordUndoSnapshot("preset_load");
    }
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::selectPatchByUri(const juce::String &uri)
{
    if (const auto *rec = patchManager_.findByUri(uri)) {
        selectBankAndSlot(rec->bankIndex, rec->slotIndex, true);
    }
}

void OpenAmDm12Processor::stepProgram(int delta)
{
    const int b = getCurrentBankIndex();
    const int sz = getBankSize(b);
    if (sz <= 0) return;
    const int step = (delta >= 0) ? 1 : -1;
    int next = (getCurrentSlotIndex() + delta) % sz;
    if (next < 0) next += sz;
    for (int tries = 0; tries < sz; ++tries) {
        if (!getBankProgram(b, next).name().empty()) {
            break;
        }
        next = (next + step + sz) % sz;
    }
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
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i) && midiCc_.isLocked(dm12::paramMeta(i).id)) {
            p.raw[static_cast<size_t>(i)] = rawCache_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
        }
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = p;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(p.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }
    queueProgramToAudio(p);
    pushProgramToApvts(p, false);
    recordUndoSnapshot("init_patch");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::revertCurrentPatch()
{
    dm12::Dm12Program sto;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        sto = storedProgram_;
        currentProgram_ = sto;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(sto.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    programModified_.store(false, std::memory_order_relaxed);
    queueProgramToAudio(sto);
    pushProgramToApvts(sto, false);
    recordUndoSnapshot("revert_patch");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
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
            for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
                if (dm12::isSynthParam(i)) {
                    compareBackup_.raw[static_cast<size_t>(i)] = rawCache_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
                }
            }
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
    pushProgramToApvts(target, false);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

juce::MemoryBlock OpenAmDm12Processor::captureCompactPatchState() const
{
    const auto prog = getCurrentProgramCopy();
    auto bytes = dm12::serializeProgramDump(prog);
    bytes.push_back(static_cast<uint8_t>(getUnisonVoices()));
    bytes.push_back(static_cast<uint8_t>(unisonVoicesOverride_.load(std::memory_order_relaxed)));
    bytes.push_back(static_cast<uint8_t>(isUnisonPoly() ? 1 : 0));
    return juce::MemoryBlock(bytes.data(), bytes.size());
}

void OpenAmDm12Processor::applyCompactPatchState(const juce::MemoryBlock &block)
{
    const auto *rawBytes = static_cast<const uint8_t *>(block.getData());
    size_t syxSize = block.getSize();
    for (size_t i = 1; i < block.getSize(); ++i) {
        if (rawBytes[i] == 0xF7) {
            syxSize = i + 1;
            break;
        }
    }
    dm12::Dm12Program parsed;
    if (!dm12::parseSingleSyxMessageNoAlloc(rawBytes, syxSize, parsed)) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = parsed;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(parsed.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }
    queueProgramToAudio(parsed);
    pushProgramToApvts(parsed, false);
    if (block.getSize() >= syxSize + 3) {
        const auto *tail = static_cast<const uint8_t *>(block.getData()) + syxSize;
        const int uv = std::clamp(static_cast<int>(tail[0]), 2, 24);
        const int uo = (tail[1] >= 2) ? std::clamp(static_cast<int>(tail[1]), 2, 24) : 0;
        const int up = tail[2] != 0 ? 1 : 0;
        unisonVoicesCache_.store(uv, std::memory_order_relaxed);
        unisonVoicesOverride_.store(uo, std::memory_order_relaxed);
        unisonPolyCache_.store(up, std::memory_order_relaxed);
        suppressApvtsSync_.store(true, std::memory_order_relaxed);
        if (auto *pv = apvts_.getParameter(kUnisonVoicesId)) pv->setValue(pv->convertTo0to1(static_cast<float>(uv)));
        if (auto *pp = apvts_.getParameter(kUnisonPolyId)) pp->setValue(pp->convertTo0to1(static_cast<float>(up)));
        suppressApvtsSync_.store(false, std::memory_order_relaxed);
    }
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::recordUndoSnapshot(const juce::String &groupTag)
{
    undoManager_.pushSnapshot(captureCompactPatchState(), groupTag);
}

bool OpenAmDm12Processor::performUndo()
{
    juce::MemoryBlock state;
    if (!undoManager_.undo(state)) return false;
    applyCompactPatchState(state);
    return true;
}

bool OpenAmDm12Processor::performRedo()
{
    juce::MemoryBlock state;
    if (!undoManager_.redo(state)) return false;
    applyCompactPatchState(state);
    return true;
}

void OpenAmDm12Processor::selectAbSlot(int slot)
{
    abSlots_.selectSlot(slot,
        [this]() { return captureCompactPatchState(); },
        [this](const juce::MemoryBlock &b) {
            applyCompactPatchState(b);
            recordUndoSnapshot("ab_switch");
        });
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::copyActiveAbSlot()
{
    abSlots_.copyActiveToOther([this]() { return captureCompactPatchState(); });
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::copyAbAtoB()
{
    abSlots_.copyAtoB([this]() { return captureCompactPatchState(); },
                      [this](const juce::MemoryBlock &b) { applyCompactPatchState(b); });
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::copyAbBtoA()
{
    abSlots_.copyBtoA([this]() { return captureCompactPatchState(); },
                      [this](const juce::MemoryBlock &b) { applyCompactPatchState(b); });
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
}

void OpenAmDm12Processor::randomizeSection(Dm12RandomizeScope scope, uint32_t seed)
{
    std::mt19937 rng(seed != 0 ? seed : std::random_device{}());
    auto randInt = [&](int lo, int hi) {
        std::uniform_int_distribution<int> dist(lo, hi);
        return dist(rng);
    };

    auto prog = getCurrentProgramCopy(); // preserves FX bytes 165..222 & v7Tail losslessly!
    auto setIfUnlocked = [&](int off, int val) {
        if (!dm12::isSynthParam(off)) return;
        const auto &m = dm12::paramMeta(off);
        if (midiCc_.isLocked(m.id)) return;
        const int c = std::clamp(val, m.minVal, m.maxVal);
        prog.raw[static_cast<size_t>(off)] = m.isSignedInt8
            ? static_cast<uint8_t>(static_cast<int8_t>(c))
            : static_cast<uint8_t>(c);
    };

    const bool doOsc = (scope == Dm12RandomizeScope::Full || scope == Dm12RandomizeScope::OscFilter);
    const bool doEnv = (scope == Dm12RandomizeScope::Full || scope == Dm12RandomizeScope::EnvsLfos);
    const bool doMod = (scope == Dm12RandomizeScope::Full || scope == Dm12RandomizeScope::ModMatrix);
    const bool doSeq = (scope == Dm12RandomizeScope::CtrlSeq);
    const bool doArp = (scope == Dm12RandomizeScope::Arp);

    if (doOsc) {
        setIfUnlocked(dm12::P_OSC1_RANGE, randInt(0, 2));
        setIfUnlocked(dm12::P_OSC2_RANGE, randInt(0, 2));
        const int wavePick = randInt(0, 2);
        setIfUnlocked(dm12::P_OSC1_SAW_EN, wavePick == 1 ? 0 : 1);
        setIfUnlocked(dm12::P_OSC1_PULSE_EN, wavePick == 0 ? 0 : 1);
        setIfUnlocked(dm12::P_OSC1_PWM_DEPTH, randInt(0, 220));
        setIfUnlocked(dm12::P_OSC1_PWM_SRC, randInt(0, 5));
        setIfUnlocked(dm12::P_OSC2_LEVEL, randInt(40, 240));
        setIfUnlocked(dm12::P_OSC2_PITCH, 128 + randInt(-12, 12));
        setIfUnlocked(dm12::P_OSC2_TMOD_DEPTH, randInt(0, 200));
        setIfUnlocked(dm12::P_OSC2_TMOD_SRC, randInt(0, 5));
        setIfUnlocked(dm12::P_OSC_SYNC_EN, randInt(0, 4) == 0 ? 1 : 0);
        setIfUnlocked(dm12::P_NOISE_LEVEL, randInt(0, 48));
        setIfUnlocked(dm12::P_VCF_FREQ, randInt(60, 235));
        setIfUnlocked(dm12::P_VCF_RES, randInt(10, 175));
        setIfUnlocked(dm12::P_VCF_ENV_DEPTH, randInt(30, 210));
        setIfUnlocked(dm12::P_VCF_LFO_DEPTH, randInt(0, 100));
        setIfUnlocked(dm12::P_VCF_KYBD, randInt(40, 210));
        setIfUnlocked(dm12::P_VCF_2POLE, randInt(0, 1));
        setIfUnlocked(dm12::P_HPF_FREQ, randInt(0, 70));
        setIfUnlocked(dm12::P_BASS_BOOST, randInt(0, 1));
        setIfUnlocked(dm12::P_UNISON_DETUNE, randInt(10, 120));
    }
    if (doEnv) {
        setIfUnlocked(dm12::P_LFO1_RATE, randInt(20, 190));
        setIfUnlocked(dm12::P_LFO1_DELAY, randInt(0, 120));
        setIfUnlocked(dm12::P_LFO1_SHAPE, randInt(0, dm12::NUM_LFO_SHAPES - 1));
        setIfUnlocked(dm12::P_LFO2_RATE, randInt(20, 180));
        setIfUnlocked(dm12::P_LFO2_SHAPE, randInt(0, dm12::NUM_LFO_SHAPES - 1));
        setIfUnlocked(dm12::P_ENV1_A, randInt(0, 120));
        setIfUnlocked(dm12::P_ENV1_D, randInt(30, 190));
        setIfUnlocked(dm12::P_ENV1_S, randInt(80, 245));
        setIfUnlocked(dm12::P_ENV1_R, randInt(25, 165));
        setIfUnlocked(dm12::P_ENV2_A, randInt(0, 140));
        setIfUnlocked(dm12::P_ENV2_D, randInt(30, 210));
        setIfUnlocked(dm12::P_ENV2_S, randInt(20, 200));
        setIfUnlocked(dm12::P_ENV2_R, randInt(30, 170));
        for (int e = 0; e < 3; ++e) {
            const int b = dm12::P_ENV1_A + e * 9;
            for (int c = 5; c <= 8; ++c) setIfUnlocked(b + c, randInt(48, 208));
        }
    }
    if (doMod) {
        static constexpr int kMusicalDests[] = {
            dm12::MDST_VCF_FREQ, dm12::MDST_VCF_RES, dm12::MDST_PWM_DEPTH,
            dm12::MDST_TMOD_DEPTH, dm12::MDST_OSC12_FINE, dm12::MDST_VCA_PAN,
            dm12::MDST_LFO1_RATE, dm12::MDST_OSC2_LVL
        };
        for (int s = 0; s < 4; ++s) {
            setIfUnlocked(dm12::P_MOD1_SRC + s * 3, randInt(1, 13));
            setIfUnlocked(dm12::P_MOD1_DST + s * 3, kMusicalDests[randInt(0, 7)]);
            setIfUnlocked(dm12::P_MOD1_DEP + s * 3, 128 + randInt(-64, 64));
        }
    }
    if (doSeq) {
        setIfUnlocked(dm12::P_SEQ_ENABLE, 1);
        setIfUnlocked(dm12::P_SEQ_LENGTH, randInt(7, 15));
        setIfUnlocked(dm12::P_SEQ_SLEW, randInt(0, 96));
        for (int s = 0; s < dm12::NUM_SEQ_STEPS; ++s) {
            setIfUnlocked(dm12::P_SEQ_STEP1 + s, randInt(0, 7) == 0 ? 0 : randInt(24, 232));
        }
    }
    if (doArp) {
        setIfUnlocked(dm12::P_ARP_ON, 1);
        setIfUnlocked(dm12::P_ARP_MODE, randInt(0, dm12::NUM_ARP_MODES - 1));
        setIfUnlocked(dm12::P_ARP_CLOCK, randInt(5, 11));
        setIfUnlocked(dm12::P_ARP_OCTAVES, randInt(0, 3));
        setIfUnlocked(dm12::P_ARP_GATE, randInt(64, 210));
        setIfUnlocked(dm12::P_ARP_SWING, randInt(0, 14));
        setIfUnlocked(dm12::P_ARP_PATTERN, randInt(0, 32));
    }

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = prog;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(prog.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }
    queueProgramToAudio(prog);
    pushProgramToApvts(prog, false);
    recordUndoSnapshot("randomize");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::mutateCurrentPatch(float amount01, uint32_t seed)
{
    if (amount01 >= 0.95f) {
        randomizeSection(Dm12RandomizeScope::Full, seed);
        return;
    }
    std::mt19937 rng(seed != 0 ? seed : std::random_device{}());
    std::uniform_real_distribution<float> uni(-1.0f, 1.0f);
    const float amt = std::clamp(amount01, 0.01f, 0.90f);

    auto prog = getCurrentProgramCopy(); // FX bytes 165..222 untouched!
    for (int i = 0; i < dm12::P_FX_START; ++i) {
        if (!dm12::isSynthParam(i)) continue;
        // Skip structural/pitch-bend/mode switches during subtle/medium mutation so pitch & playability stay musical
        if (i == dm12::P_PBEND_UP || i == dm12::P_PBEND_DOWN || i == dm12::P_POLY_MODE
            || i == dm12::P_ARP_ON || i == dm12::P_ARP_HOLD || i == dm12::P_SEQ_ENABLE) {
            continue;
        }
        const auto &m = dm12::paramMeta(i);
        if (midiCc_.isLocked(m.id)) continue;
        const int span = m.maxVal - m.minVal;
        if (span < 8) continue;
        const int cur = m.isSignedInt8 ? static_cast<int>(static_cast<int8_t>(prog.raw[static_cast<size_t>(i)]))
                                       : static_cast<int>(prog.raw[static_cast<size_t>(i)]);
        const int delta = static_cast<int>(std::lround(uni(rng) * amt * static_cast<float>(span)));
        const int next = std::clamp(cur + delta, m.minVal, m.maxVal);
        prog.raw[static_cast<size_t>(i)] = m.isSignedInt8 ? static_cast<uint8_t>(static_cast<int8_t>(next))
                                                          : static_cast<uint8_t>(next);
    }

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = prog;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(prog.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }
    queueProgramToAudio(prog);
    pushProgramToApvts(prog, false);
    recordUndoSnapshot("mutate");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

bool OpenAmDm12Processor::copySection(Dm12SectionKind kind, int modSlotIndex)
{
    if (kind == Dm12SectionKind::FullPatch) {
        copyPatchToClipboard();
    }
    const auto prog = getCurrentProgramCopy();
    const auto offs = offsetsForSection(kind, modSlotIndex);
    sectionClipKind_ = kind;
    sectionClipBytes_.clear();
    sectionClipBytes_.reserve(offs.size());
    for (int off : offs) {
        sectionClipBytes_.push_back(prog.raw[static_cast<size_t>(off)]);
    }
    return !sectionClipBytes_.empty();
}

bool OpenAmDm12Processor::canPasteSection(Dm12SectionKind kind) const noexcept
{
    return !sectionClipBytes_.empty() && sectionsCompatible(sectionClipKind_, kind);
}

bool OpenAmDm12Processor::pasteSection(Dm12SectionKind kind, int modSlotIndex)
{
    if (kind == Dm12SectionKind::FullPatch && sectionClipBytes_.empty()) {
        return pastePatchFromClipboard();
    }
    if (!canPasteSection(kind)) {
        return false;
    }
    const auto offs = offsetsForSection(kind, modSlotIndex);
    if (offs.size() != sectionClipBytes_.size()) {
        return false;
    }
    auto prog = getCurrentProgramCopy();
    for (size_t idx = 0; idx < offs.size(); ++idx) {
        const int off = offs[idx];
        if (dm12::isSynthParam(off) && midiCc_.isLocked(dm12::paramMeta(off).id)) {
            continue;
        }
        prog.raw[static_cast<size_t>(off)] = sectionClipBytes_[idx];
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = prog;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(prog.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }
    queueProgramToAudio(prog);
    pushProgramToApvts(prog, false);
    recordUndoSnapshot("paste_section");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
    return true;
}

void OpenAmDm12Processor::resetSection(Dm12SectionKind kind, int modSlotIndex)
{
    const auto defProg = dm12::Dm12Program::initProgram();
    auto prog = getCurrentProgramCopy();
    for (int off : offsetsForSection(kind, modSlotIndex)) {
        if (dm12::isSynthParam(off) && midiCc_.isLocked(dm12::paramMeta(off).id)) {
            continue;
        }
        prog.raw[static_cast<size_t>(off)] = defProg.raw[static_cast<size_t>(off)];
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = prog;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(prog.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }
    queueProgramToAudio(prog);
    pushProgramToApvts(prog, false);
    recordUndoSnapshot("reset_section");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::copyPatchToClipboard() const
{
    const auto prog = getCurrentProgramCopy();
    const auto syx = dm12::serializeProgramDump(prog);
    juce::SystemClipboard::copyTextToClipboard("OPENAM-DM12-SYX:" + juce::Base64::toBase64(syx.data(), syx.size()));
}

bool OpenAmDm12Processor::pastePatchFromClipboard()
{
    const auto txt = juce::SystemClipboard::getTextFromClipboard().trim();
    const juce::String prefix = "OPENAM-DM12-SYX:";
    if (!txt.startsWith(prefix)) {
        return false;
    }
    juce::MemoryOutputStream mos;
    if (!juce::Base64::convertFromBase64(mos, txt.fromFirstOccurrenceOf(prefix, false, false))) {
        return false;
    }
    dm12::Dm12Program parsed;
    if (!dm12::parseSingleSyxMessageNoAlloc(static_cast<const uint8_t *>(mos.getData()), mos.getDataSize(), parsed)) {
        return false;
    }
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (dm12::isSynthParam(i) && midiCc_.isLocked(dm12::paramMeta(i).id)) {
            parsed.raw[static_cast<size_t>(i)] = rawCache_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
        }
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = parsed;
    }
    compareActive_.store(false, std::memory_order_relaxed);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(parsed.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        updateModifiedFlagLocked();
    }
    queueProgramToAudio(parsed);
    pushProgramToApvts(parsed, false);
    recordUndoSnapshot("paste_patch");
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
    return true;
}

bool OpenAmDm12Processor::writeCurrentProgram(const juce::String &newName, uint8_t category,
                                              juce::String &statusMsg, bool forceNewSlot)
{
    dm12::Dm12Program prog = getCurrentProgramCopy();
    prog.setName(newName.trim().isEmpty() ? prog.name() : newName.trim().toStdString());
    prog.setCategory(std::min<uint8_t>(category, dm12::NUM_CATEGORIES - 1));
    prog.protocolVersion = dm12::SYX_PROTO_V7;

    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_ = prog;
        storedProgram_ = prog;
    }
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        rawCache_[static_cast<size_t>(i)].store(prog.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
        storedRawCache_[static_cast<size_t>(i)].store(prog.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
    }
    programModified_.store(false, std::memory_order_relaxed);

    const auto userDir = getUserBanksFolder();
    userDir.createDirectory();

    // Overflow cleanly to User_Bank_2.syx, User_Bank_3.syx... instead of silently overwriting slot 127!
    juce::File targetBankFile;
    std::vector<dm12::Dm12Program> userProgs;
    int savedSlot = -1;
    juce::String targetBankStem = "User_Bank";

    for (int bankNum = 1; bankNum <= 64; ++bankNum) {
        targetBankStem = (bankNum == 1) ? "User_Bank" : ("User_Bank_" + juce::String(bankNum));
        targetBankFile = userDir.getChildFile(targetBankStem + ".syx");
        userProgs.clear();
        if (targetBankFile.existsAsFile()) {
            juce::MemoryBlock mb;
            if (targetBankFile.loadFileAsData(mb) && mb.getSize() > 0) {
                userProgs = dm12::parseSyxBank(static_cast<const uint8_t *>(mb.getData()), mb.getSize());
            }
        }
        if (!forceNewSlot) {
            for (size_t i = 0; i < userProgs.size(); ++i) {
                if (userProgs[i].name() == prog.name()) {
                    prog.programNumber = static_cast<uint8_t>(i);
                    userProgs[i] = prog;
                    savedSlot = static_cast<int>(i);
                    break;
                }
            }
            if (savedSlot >= 0) break;
        }
        if (userProgs.size() < 128) {
            prog.programNumber = static_cast<uint8_t>(userProgs.size());
            userProgs.push_back(prog);
            savedSlot = static_cast<int>(userProgs.size()) - 1;
            break;
        }
    }

    if (savedSlot < 0) {
        statusMsg = "Write failed: all 64 user banks are full";
        return false;
    }

    const auto bytes = dm12::serializeSyxBank(userProgs);
    if (!writeFileAtomicLocked(targetBankFile, bytes.data(), bytes.size())) {
        statusMsg = "Write failed: cannot write " + targetBankFile.getFileName();
        return false;
    }

    rescanUserBanks();
    for (int b = 1; b < getNumBanks(); ++b) {
        if (!isBankFactory(b) && getBankName(b).equalsIgnoreCase(targetBankStem)) {
            selectBankAndSlot(b, savedSlot, false);
            break;
        }
    }
    statusMsg = "Saved '" + juce::String(prog.name()) + "' to " + targetBankStem;
    return true;
}

bool OpenAmDm12Processor::createUserBank(const juce::String &bankName, juce::String &statusMsg)
{
    const auto clean = juce::File::createLegalFileName(bankName.trim());
    if (clean.isEmpty()) {
        statusMsg = "Bank name cannot be empty";
        return false;
    }
    const auto userDir = getUserBanksFolder();
    userDir.createDirectory();
    const auto dest = userDir.getChildFile(clean + ".syx");
    if (dest.existsAsFile()) {
        statusMsg = "User bank '" + clean + "' already exists";
        return false;
    }
    std::vector<dm12::Dm12Program> initList{getCurrentProgramCopy()};
    const auto bytes = dm12::serializeSyxBank(initList);
    if (!writeFileAtomicLocked(dest, bytes.data(), bytes.size())) {
        statusMsg = "Could not create user bank file";
        return false;
    }
    rescanUserBanks();
    statusMsg = "Created user bank '" + clean + "'";
    return true;
}

bool OpenAmDm12Processor::renameUserBank(const juce::String &bankId, const juce::String &newName, juce::String &statusMsg)
{
    const auto clean = juce::File::createLegalFileName(newName.trim());
    if (clean.isEmpty()) {
        statusMsg = "New bank name cannot be empty";
        return false;
    }
    juce::File oldFile;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        for (const auto &b : banks_) {
            if (b.id == bankId && !b.isFactory && !b.isExternal) {
                oldFile = b.sourceFile;
                break;
            }
        }
    }
    if (!oldFile.existsAsFile()) {
        statusMsg = "Cannot rename factory or missing bank";
        return false;
    }
    const auto newFile = oldFile.getSiblingFile(clean + oldFile.getFileExtension());
    if (!oldFile.moveFileTo(newFile)) {
        statusMsg = "Failed to rename bank file";
        return false;
    }
    rescanUserBanks();
    statusMsg = "Renamed bank to '" + clean + "'";
    return true;
}

bool OpenAmDm12Processor::deleteUserBank(const juce::String &bankId, juce::String &statusMsg)
{
    juce::File targetFile;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        for (const auto &b : banks_) {
            if (b.id == bankId && !b.isFactory && !b.isExternal) {
                targetFile = b.sourceFile;
                break;
            }
        }
    }
    if (!targetFile.existsAsFile()) {
        statusMsg = "Cannot delete factory bank";
        return false;
    }
    if (!targetFile.deleteFile()) {
        statusMsg = "Failed to delete bank file";
        return false;
    }
    rescanUserBanks();
    statusMsg = "Deleted user bank";
    return true;
}

bool OpenAmDm12Processor::exportCurrentProgramSyx(const juce::File &destFile, juce::String &statusMsg) const
{
    const auto prog = getCurrentProgramCopy();
    const auto bytes = dm12::serializeProgramDump(dm12::encodeHardwareFields(prog));
    if (!writeFileAtomicLocked(destFile, bytes.data(), bytes.size())) {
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
    if (!writeFileAtomicLocked(destFile, bytes.data(), bytes.size())) {
        statusMsg = "Failed to export bank";
        return false;
    }
    statusMsg = "Exported " + juce::String(static_cast<int>(progs.size())) + " patches (" + juce::String(static_cast<int>(bytes.size())) + " B)";
    return true;
}

bool OpenAmDm12Processor::exportCurrentBankZip(const juce::File &destFile, juce::String &statusMsg) const
{
    const auto tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("openam_dm12_zip_exp");
    tmpDir.createDirectory();
    const auto stem = suite::WavDragButton::sanitizeStem(getBankName(getCurrentBankIndex()), "DM12_Bank");
    const auto syxFile = tmpDir.getChildFile(stem + ".syx");
    if (!exportCurrentBankSyx(syxFile, statusMsg)) {
        return false;
    }
    const bool ok = suite::PatchBankManager::exportFilesToZip(destFile, {syxFile});
    syxFile.deleteFile();
    statusMsg = ok ? ("Exported " + destFile.getFileName()) : "Failed to write .zip archive";
    return ok;
}

suite::ExtendedSettings OpenAmDm12Processor::getExtendedSettings() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    auto s = extendedSettings_;
    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        s.macros[static_cast<size_t>(m)].value = macroValues_[static_cast<size_t>(m)].load(std::memory_order_relaxed);
    }
    return s;
}

void OpenAmDm12Processor::applyExtendedSettings(const suite::ExtendedSettings &settings, bool markDirty)
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        const bool tuneChanged = (std::abs(extendedSettings_.rt.masterTuneA4Hz - settings.rt.masterTuneA4Hz) > 1e-4)
                              || (std::abs(extendedSettings_.rt.masterTuneCents - settings.rt.masterTuneCents) > 1e-4);
        extendedSettings_ = settings;
        if (tuneChanged && !tuningTable_.isCustomLoaded()) {
            tuningTable_.resetTo12Tet(settings.rt.masterTuneA4Hz, settings.rt.masterTuneCents);
        }
    }

    for (int m = 0; m < suite::ExtendedSettings::kNumMacros; ++m) {
        const float v = std::clamp(settings.macros[static_cast<size_t>(m)].value, 0.0f, 1.0f);
        macroValues_[static_cast<size_t>(m)].store(v, std::memory_order_relaxed);
        suppressApvtsSync_.store(true, std::memory_order_relaxed);
        if (auto *p = apvts_.getParameter(macroIdForIndex(m))) {
            p->setValue(v);
        }
        suppressApvtsSync_.store(false, std::memory_order_relaxed);
    }

    unisonModelCache_.store(std::clamp(settings.rt.unisonModel, 0, 2), std::memory_order_relaxed);
    rtSettingsBuf_.publish(settings.rt);
    publishMacroRoutingSnapshot();
    publishTuningTable();

    // Update desired latency immediately for non-audio inspection too
    const int qualIdx = settings.rt.zeroLatencyMode ? 0 : (isNonRealtime() ? settings.rt.offlineQuality : settings.rt.realtimeQuality);
    const int osLat = (qualIdx == 2) ? 6 : ((qualIdx == 1) ? 4 : 0);
    const int limLat = suite::SafetyLimiter::latencyForMode(
        suite::SafetyLimiter::effectiveMode(settings.rt.limiterMode, settings.rt.zeroLatencyMode));
    const int totalLat = osLat + limLat;
    desiredLatencySamples_.store(totalLat, std::memory_order_release);
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr && juce::MessageManager::getInstance()->isThisTheMessageThread()) {
        if (totalLat != reportedLatencySamples_.load(std::memory_order_relaxed)) {
            reportedLatencySamples_.store(totalLat, std::memory_order_relaxed);
            setLatencySamples(totalLat);
        }
    }

    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    if (markDirty) {
        lastSessionState_.markDirty();
    }
}

bool OpenAmDm12Processor::saveDefaultPreferences() const
{
    return getExtendedSettings().saveDefaults("OpenAM-DM12");
}

bool OpenAmDm12Processor::loadScalaFile(const juce::File &sclFile)
{
    if (!sclFile.existsAsFile()) return false;
    const auto sclTxt = sclFile.loadFileAsString().toStdString();
    std::string kbmTxt;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (extendedSettings_.kbmFilePath.isNotEmpty()) {
            const juce::File kf(extendedSettings_.kbmFilePath);
            if (kf.existsAsFile()) kbmTxt = kf.loadFileAsString().toStdString();
        }
        if (!tuningTable_.loadSclText(sclTxt, kbmTxt)) return false;
        extendedSettings_.sclFilePath = sclFile.getFullPathName();
        extendedSettings_.tunFilePath.clear();
    }
    publishTuningTable();
    lastSessionState_.markDirty();
    return true;
}

bool OpenAmDm12Processor::loadKbmFile(const juce::File &kbmFile)
{
    if (!kbmFile.existsAsFile()) return false;
    const auto kbmTxt = kbmFile.loadFileAsString().toStdString();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        extendedSettings_.kbmFilePath = kbmFile.getFullPathName();
        if (extendedSettings_.sclFilePath.isNotEmpty()) {
            const juce::File sf(extendedSettings_.sclFilePath);
            if (sf.existsAsFile()) {
                tuningTable_.loadSclText(sf.loadFileAsString().toStdString(), kbmTxt);
            }
        }
    }
    publishTuningTable();
    lastSessionState_.markDirty();
    return true;
}

bool OpenAmDm12Processor::loadTunFile(const juce::File &tunFile)
{
    if (!tunFile.existsAsFile()) return false;
    const auto tunTxt = tunFile.loadFileAsString().toStdString();
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        if (!tuningTable_.loadTunText(tunTxt)) return false;
        extendedSettings_.tunFilePath = tunFile.getFullPathName();
        extendedSettings_.sclFilePath.clear();
        extendedSettings_.kbmFilePath.clear();
    }
    publishTuningTable();
    lastSessionState_.markDirty();
    return true;
}

void OpenAmDm12Processor::resetMicrotuning()
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        tuningTable_.resetTo12Tet(extendedSettings_.rt.masterTuneA4Hz, extendedSettings_.rt.masterTuneCents);
        extendedSettings_.sclFilePath.clear();
        extendedSettings_.kbmFilePath.clear();
        extendedSettings_.tunFilePath.clear();
    }
    publishTuningTable();
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::applyBuiltinCcProfile(const juce::String &profileKey)
{
    // Clear existing assignments cleanly
    for (const auto &m : midiCc_.allMappings(true)) {
        midiCc_.assignCc(m.paramId, -1);
    }
    if (profileKey == "gm_cc") {
        midiCc_.assignCc("vcf_freq", 74);
        midiCc_.assignCc("vcf_res", 71);
        midiCc_.assignCc("vca_env_a", 73);
        midiCc_.assignCc("vca_env_r", 72);
        midiCc_.assignCc("porta_time", 5);
        midiCc_.assignCc("vca_pan_spread", 10);
        midiCc_.assignCc(kMasterVolId, 7);
    } else if (profileKey == "dm12_nrpn") {
        // Standard DeepMind 12 hardware NRPN mode: leave CCs clean except performance CCs
        midiCc_.assignCc("vcf_freq", 74);
        midiCc_.assignCc("vcf_res", 71);
        midiCc_.assignCc("lfo1_rate", 76);
        midiCc_.assignCc("lfo1_delay", 77);
        midiCc_.assignCc("unison_detune", 94);
    }
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

juce::File OpenAmDm12Processor::renderPreviewWavFile() const
{
    const double sr = 48000.0;
    const int totalSamples = static_cast<int>(sr * 2.2);
    juce::AudioBuffer<float> buf(2, totalSamples);
    buf.clear();

    dm12::Dm12Engine offline;
    offline.prepare(sr, 256);
    offline.setBuiltInSoftClip(false);
    const auto settings = getExtendedSettings();
    const int osFac = (settings.rt.offlineQuality == 2) ? 4 : ((settings.rt.offlineQuality == 1) ? 2 : 1);
    offline.setOversamplingFactor(osFac);
    offline.setMasterVolume(getMasterVolume());
    offline.setVintageDrift(settings.rt.vintageDrift);
    offline.setAnalogUnison(settings.rt.unisonModel, settings.rt.unisonVintage, settings.rt.unisonBody);
    offline.setVoiceSpread(settings.rt.voiceSpread);
    {
        std::array<float, 128> tbl{};
        std::lock_guard<std::mutex> lock(stateMutex_);
        for (int n = 0; n < 128; ++n) tbl[static_cast<size_t>(n)] = static_cast<float>(tuningTable_.noteToMidiFloat(n, &mtsClient_));
        offline.setTuningMidiTable(tbl);
    }
    const auto prog = getCurrentProgramCopy();
    offline.loadProgram(prog);
    offline.setUnisonVoicesOverride(unisonVoicesOverride_.load(std::memory_order_relaxed));

    suite::SafetyLimiter lim;
    lim.prepare(sr);
    lim.setMode(suite::SafetyLimiter::Mode::SoftClip);
    lim.setCeilingDb(settings.rt.limiterCeilingDb);

    // Musical Cmaj7 / triad preview (hold 1.3s, release 0.9s)
    offline.noteOn(48, 0.85f);
    offline.noteOn(55, 0.80f);
    offline.noteOn(60, 0.85f);
    offline.noteOn(64, 0.80f);
    const int holdSamples = static_cast<int>(sr * 1.3);
    offline.render(buf.getWritePointer(0), buf.getWritePointer(1), holdSamples);
    offline.allNotesOff();
    offline.render(buf.getWritePointer(0) + holdSamples, buf.getWritePointer(1) + holdSamples, totalSamples - holdSamples);
    lim.process(buf.getWritePointer(0), buf.getWritePointer(1), totalSamples);

    return suite::WavDragButton::writeTempWav("OpenAM-DM12_" + juce::String(prog.name()), buf, sr);
}

juce::File OpenAmDm12Processor::renderPatternMidiFile() const
{
    const auto prog = getCurrentProgramCopy();
    const double bpm = 20.0 + static_cast<double>(prog.get(dm12::P_ARP_RATE));
    const double beatsPerStep = dm12::arpClockBeatsPerStep(prog.get(dm12::P_ARP_CLOCK));
    const double ticksPerStep = beatsPerStep * 480.0;
    const double gateTicks = ticksPerStep * std::clamp(0.08 + (static_cast<double>(prog.get(dm12::P_ARP_GATE)) / 255.0) * 0.90, 0.10, 0.95);

    juce::MidiMessageSequence seq;
    const auto cm = getChordMemoryCopy();
    std::vector<int> baseNotes;
    if (cm.chordEnabled && cm.chordCount > 0) {
        for (int i = 0; i < std::clamp(cm.chordCount, 1, dm12::MAX_CHORD_NOTES); ++i) {
            baseNotes.push_back(std::clamp(60 + static_cast<int>(cm.chordIntervals[static_cast<size_t>(i)]), 0, 127));
        }
    } else {
        baseNotes = {60, 64, 67, 71};
    }

    const int octaves = std::clamp<int>(prog.get(dm12::P_ARP_OCTAVES), 0, 5) + 1;
    std::vector<int> ladder;
    for (int oct = 0; oct < octaves; ++oct) {
        for (int n : baseNotes) {
            if (n + oct * 12 <= 127) ladder.push_back(n + oct * 12);
        }
    }
    if (ladder.empty()) ladder.push_back(60);

    if (prog.get(dm12::P_ARP_ON) != 0) {
        for (int step = 0; step < 16; ++step) {
            const int note = ladder[static_cast<size_t>(step) % ladder.size()];
            const double t0 = static_cast<double>(step) * ticksPerStep;
            seq.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<uint8_t>(104)), t0);
            seq.addEvent(juce::MidiMessage::noteOff(1, note), t0 + gateTicks);
        }
    } else {
        for (int note : baseNotes) {
            seq.addEvent(juce::MidiMessage::noteOn(1, note, static_cast<uint8_t>(104)), 0.0);
            seq.addEvent(juce::MidiMessage::noteOff(1, note), 480.0 * 4.0);
        }
    }

    return suite::MidiDragButton::writeTempMidi("OpenAM-DM12_" + juce::String(prog.name()), seq, bpm, 480);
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
    autoAuditionActive_ = false;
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

void OpenAmDm12Processor::triggerAutoAudition(bool start)
{
    if (autoAuditionActive_) {
        for (int i = 0; i < autoAuditionCount_; ++i) {
            uiNoteOff(autoAuditionNotes_[static_cast<size_t>(i)]);
        }
        autoAuditionCount_ = 0;
        autoAuditionActive_ = false;
    }
    if (start) {
        const auto prog = getCurrentProgramCopy();
        const uint8_t polyMode = prog.get(dm12::P_POLY_MODE);
        const bool isMono = (polyMode >= dm12::POLY_MONO && polyMode <= dm12::POLY_MONO6)
                         || (polyMode == dm12::POLY_UNI12);
        const bool isBass = (prog.category() == 1);
        if (isBass) {
            autoAuditionNotes_[0] = 48;
            autoAuditionCount_ = 1;
            uiNoteOn(48, 0.85f);
        } else if (isMono) {
            autoAuditionNotes_[0] = 60;
            autoAuditionCount_ = 1;
            uiNoteOn(60, 0.82f);
        } else {
            autoAuditionNotes_ = {{60, 64, 67}};
            autoAuditionCount_ = 3;
            uiNoteOn(60, 0.80f);
            uiNoteOn(64, 0.75f);
            uiNoteOn(67, 0.75f);
        }
        autoAuditionActive_ = true;
    }
}

void OpenAmDm12Processor::setChordEnabled(bool on)
{
    chordEnabled_.store(on, std::memory_order_relaxed);
    if (on) polyChordEnabled_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        chordMemHost_.chordEnabled = chordEnabled_.load(std::memory_order_relaxed);
        chordMemHost_.polyChordEnabled = polyChordEnabled_.load(std::memory_order_relaxed);
    }
    pushUiEvent({UiEvent::ChordCfg, chordEnabled_.load() ? 1 : 0, polyChordEnabled_.load() ? 1 : 0, 0.0f});
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::setPolyChordEnabled(bool on)
{
    polyChordEnabled_.store(on, std::memory_order_relaxed);
    if (on) chordEnabled_.store(false, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        chordMemHost_.chordEnabled = chordEnabled_.load(std::memory_order_relaxed);
        chordMemHost_.polyChordEnabled = polyChordEnabled_.load(std::memory_order_relaxed);
    }
    pushUiEvent({UiEvent::ChordCfg, chordEnabled_.load() ? 1 : 0, polyChordEnabled_.load() ? 1 : 0, 0.0f});
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::learnChordFromHeld()
{
    pushUiEvent({UiEvent::LearnChord, 0, 0, 0.0f});
    lastSessionState_.markDirty();
}

dm12::ChordMemory OpenAmDm12Processor::getChordMemoryCopy() const
{
    std::lock_guard<std::mutex> lock(stateMutex_);
    return chordMemHost_;
}

void OpenAmDm12Processor::setChordMemoryFromUi(const dm12::ChordMemory &cm)
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        chordMemHost_ = cm;
    }
    chordEnabled_.store(cm.chordEnabled, std::memory_order_relaxed);
    polyChordEnabled_.store(cm.polyChordEnabled, std::memory_order_relaxed);
    publishChordMemory();
    pushUiEvent({UiEvent::ChordCfg, cm.chordEnabled ? 1 : 0, cm.polyChordEnabled ? 1 : 0, 0.0f});
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::setPitchBendHeldOnly(bool heldOnly)
{
    pbHeldOnly_.store(heldOnly, std::memory_order_relaxed);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::setGlobalTranspose(int semitones)
{
    globalTranspose_.store(std::clamp(semitones, -48, 48), std::memory_order_relaxed);
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

Dm12UiTelemetry OpenAmDm12Processor::getFullTelemetrySnapshot() noexcept
{
    return telemetryBuf_.copyLatest();
}

dm12::Telemetry OpenAmDm12Processor::getTelemetrySnapshot() noexcept
{
    return telemetryBuf_.copyLatest().dsp;
}

bool OpenAmDm12Processor::isKeyDownUi(int midiNote) const noexcept
{
    if (midiNote < 0 || midiNote >= 128) return false;
    return activeNotesUi_[static_cast<size_t>(midiNote)].load(std::memory_order_relaxed) != 0;
}

std::vector<suite::ParamChoiceItem> OpenAmDm12Processor::getSynthParamChoices() const
{
    std::vector<suite::ParamChoiceItem> out;
    out.reserve(166);
    for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
        if (!dm12::isSynthParam(i)) continue;
        const auto &m = dm12::paramMeta(i);
        out.push_back({m.id, juce::String(m.section) + ": " + juce::String(m.name)});
    }
    return out;
}

int OpenAmDm12Processor::getNumPrograms()
{
    return std::max(1, getBankSize(getCurrentBankIndex()));
}

int OpenAmDm12Processor::getCurrentProgram()
{
    return getCurrentSlotIndex();
}

void OpenAmDm12Processor::setCurrentProgram(int index)
{
    selectBankAndSlot(getCurrentBankIndex(), index, false);
}

const juce::String OpenAmDm12Processor::getProgramName(int index)
{
    return juce::String(getBankProgram(getCurrentBankIndex(), index).name());
}

void OpenAmDm12Processor::changeProgramName(int /*index*/, const juce::String &newName)
{
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        currentProgram_.setName(newName.toStdString());
        updateModifiedFlagLocked();
    }
    uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
    lastSessionState_.markDirty();
}

void OpenAmDm12Processor::getStateInformation(juce::MemoryBlock &destData)
{
    juce::ValueTree root("OpenAMDM12State");
    root.setProperty("version", 2, nullptr);
    const int bankIdx = getCurrentBankIndex();
    const int slotIdx = getCurrentSlotIndex();
    root.setProperty("bank", bankIdx, nullptr);
    root.setProperty("bankName", getBankName(bankIdx), nullptr);
    root.setProperty("slot", slotIdx, nullptr);
    root.setProperty("masterVol", getMasterVolume(), nullptr);
    root.setProperty("octaveShift", getOctaveShift(), nullptr);
    root.setProperty("unisonVoices", getUnisonVoices(), nullptr);
    root.setProperty("unisonVoicesOverride", unisonVoicesOverride_.load(std::memory_order_relaxed), nullptr);
    root.setProperty("unisonPoly", isUnisonPoly() ? 1 : 0, nullptr);
    root.setProperty("chordOn", isChordEnabled(), nullptr);
    root.setProperty("polyChordOn", isPolyChordEnabled(), nullptr);
    root.setProperty("pbHeldOnly", isPitchBendHeldOnly(), nullptr);
    root.setProperty("globalTranspose", getGlobalTranspose(), nullptr);

    const bool cmpActive = isCompareActive();
    root.setProperty("compareActive", cmpActive, nullptr);

    // Always serialize the true edited patch (even if COMPARE is currently auditioning stored!)
    dm12::Dm12Program editedProg;
    dm12::Dm12Program storedProg;
    dm12::ChordMemory cmCopy;
    {
        std::lock_guard<std::mutex> lock(stateMutex_);
        editedProg = cmpActive ? compareBackup_ : currentProgram_;
        if (!cmpActive) {
            for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
                if (dm12::isSynthParam(i)) {
                    editedProg.raw[static_cast<size_t>(i)] = rawCache_[static_cast<size_t>(i)].load(std::memory_order_relaxed);
                }
            }
        }
        storedProg = storedProgram_;
        cmCopy = chordMemHost_;
    }

    const auto syx = dm12::serializeProgramDump(editedProg);
    root.setProperty("programSyx", juce::Base64::toBase64(syx.data(), syx.size()), nullptr);
    root.setProperty("storedHash", juce::String::toHexString(static_cast<juce::int64>(storedProg.contentHash())), nullptr);

    const auto storedSyx = dm12::serializeProgramDump(storedProg);
    root.setProperty("storedSyx", juce::Base64::toBase64(storedSyx.data(), storedSyx.size()), nullptr);

    // Persist full ChordMemory (chordCount, chordIntervals, polyCounts, polyIntervals)
    juce::ValueTree chordTree("ChordMemory");
    chordTree.setProperty("chordCount", cmCopy.chordCount, nullptr);
    juce::StringArray ciStr;
    for (int i = 0; i < dm12::MAX_CHORD_NOTES; ++i) ciStr.add(juce::String(static_cast<int>(cmCopy.chordIntervals[static_cast<size_t>(i)])));
    chordTree.setProperty("chordIntervals", ciStr.joinIntoString(","), nullptr);
    for (int pc = 0; pc < 12; ++pc) {
        juce::ValueTree pcTree("PolyPc");
        pcTree.setProperty("pc", pc, nullptr);
        pcTree.setProperty("count", cmCopy.polyCounts[static_cast<size_t>(pc)], nullptr);
        juce::StringArray piStr;
        for (int k = 0; k < dm12::MAX_CHORD_NOTES; ++k) {
            piStr.add(juce::String(static_cast<int>(cmCopy.polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)])));
        }
        pcTree.setProperty("intervals", piStr.joinIntoString(","), nullptr);
        chordTree.appendChild(pcTree, nullptr);
    }
    root.appendChild(chordTree, nullptr);

    // Persist MIDI CC mappings & Locked Params
    midiCc_.writeState(root);

    if (auto xml = root.createXml()) {
        if (auto abXml = abSlots_.toXml()) xml->addChildElement(abXml.release());
        if (auto extXml = getExtendedSettings().toXml()) xml->addChildElement(extXml.release());
        copyXmlToBinary(*xml, destData);
    }
}

void OpenAmDm12Processor::setStateInformation(const void *data, int sizeInBytes)
{
    if (lastSessionState_.shouldIgnoreIncomingState()) {
        return;
    }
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

    {
        const auto suppress = lastSessionState_.suppressMarkingDirty();

        // Restore Extended Settings & A/B Slots & MIDI CC Mappings (silently, no host gestures!)
        if (auto *extXml = xml->getChildByName("OpenAMExtendedSettings")) {
            auto ext = getExtendedSettings();
            ext.fromXml(extXml);
            applyExtendedSettings(ext, false);
            if (ext.sclFilePath.isNotEmpty()) loadScalaFile(juce::File(ext.sclFilePath));
            else if (ext.tunFilePath.isNotEmpty()) loadTunFile(juce::File(ext.tunFilePath));
        } else {
            auto ext = getExtendedSettings();
            ext.rt.unisonModel = 0;
            ext.rt.unisonVintage = 1.0f;
            ext.rt.unisonBody = 1.0f;
            applyExtendedSettings(ext, false);
        }
        if (auto *abXml = xml->getChildByName("OpenAMAbCompare")) {
            abSlots_.fromXml(abXml);
        }
        midiCc_.restoreState(root);

        // Silently restore Master Volume & Octave Shift (NO beginChangeGesture / setValueNotifyingHost!)
        const float masterVol = std::clamp(static_cast<float>(root.getProperty("masterVol", 0.85)), 0.0f, 1.0f);
        const int octShift = std::clamp(static_cast<int>(root.getProperty("octaveShift", 0)), -2, 2);
        masterVolCache_.store(masterVol, std::memory_order_relaxed);
        octaveShiftCache_.store(octShift, std::memory_order_relaxed);
        suppressApvtsSync_.store(true, std::memory_order_relaxed);
        if (auto *p = apvts_.getParameter(kMasterVolId)) p->setValue(masterVol);
        if (auto *p = apvts_.getParameter(kOctaveShiftId)) p->setValue(p->convertTo0to1(static_cast<float>(octShift)));
        suppressApvtsSync_.store(false, std::memory_order_relaxed);

        // Restore full ChordMemory silently via wait-free TripleBuffer (NO SPSC uiEventRing_ push!)
        const bool chordOn = static_cast<bool>(root.getProperty("chordOn", false));
        const bool polyChordOn = static_cast<bool>(root.getProperty("polyChordOn", false));
        const bool pbHeld = static_cast<bool>(root.getProperty("pbHeldOnly", false));
        const int globalTrans = std::clamp(static_cast<int>(root.getProperty("globalTranspose", 0)), -48, 48);
        chordEnabled_.store(chordOn, std::memory_order_relaxed);
        polyChordEnabled_.store(polyChordOn, std::memory_order_relaxed);
        pbHeldOnly_.store(pbHeld, std::memory_order_relaxed);
        globalTranspose_.store(globalTrans, std::memory_order_relaxed);

        dm12::ChordMemory cm;
        cm.chordEnabled = chordOn;
        cm.polyChordEnabled = polyChordOn;
        if (const auto chordTree = root.getChildWithName("ChordMemory"); chordTree.isValid()) {
            cm.chordCount = std::clamp(static_cast<int>(chordTree.getProperty("chordCount", 3)), 1, dm12::MAX_CHORD_NOTES);
            const auto ciToks = juce::StringArray::fromTokens(chordTree.getProperty("chordIntervals").toString(), ",", "");
            for (int i = 0; i < std::min(ciToks.size(), dm12::MAX_CHORD_NOTES); ++i) {
                cm.chordIntervals[static_cast<size_t>(i)] = static_cast<int8_t>(std::clamp(ciToks[i].getIntValue(), -36, 36));
            }
            for (const auto &pcTree : chordTree) {
                if (!pcTree.hasType("PolyPc")) continue;
                const int pc = std::clamp(static_cast<int>(pcTree.getProperty("pc", 0)), 0, 11);
                cm.polyCounts[static_cast<size_t>(pc)] = std::clamp(static_cast<int>(pcTree.getProperty("count", 4)), 1, dm12::MAX_CHORD_NOTES);
                const auto piToks = juce::StringArray::fromTokens(pcTree.getProperty("intervals").toString(), ",", "");
                for (int k = 0; k < std::min(piToks.size(), dm12::MAX_CHORD_NOTES); ++k) {
                    cm.polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)] =
                        static_cast<int8_t>(std::clamp(piToks[k].getIntValue(), -36, 36));
                }
            }
        }
        {
            std::lock_guard<std::mutex> lock(stateMutex_);
            chordMemHost_ = cm;
        }
        chordMemBuf_.publish(cm);

        auto decodeSyx = [](const juce::String &b64, dm12::Dm12Program &out) -> bool {
            if (b64.isEmpty()) return false;
            juce::MemoryOutputStream mos;
            if (!juce::Base64::convertFromBase64(mos, b64)) return false;
            return dm12::parseSingleSyxMessageNoAlloc(static_cast<const uint8_t *>(mos.getData()), mos.getDataSize(), out);
        };

        dm12::Dm12Program loaded, stored;
        const bool okLoaded = decodeSyx(root.getProperty("programSyx").toString(), loaded);
        const bool okStored = decodeSyx(root.getProperty("storedSyx").toString(), stored);
        const bool wantCompare = static_cast<bool>(root.getProperty("compareActive", false));

        if (okLoaded) {
            // Resolve bank & slot by bank name + stored content hash first, index fallback second
            int resolvedBank = std::clamp(static_cast<int>(root.getProperty("bank", 0)), 0, std::max(0, getNumBanks() - 1));
            int resolvedSlot = std::clamp(static_cast<int>(root.getProperty("slot", 0)), 0, std::max(0, getBankSize(resolvedBank) - 1));
            const juce::String savedBankName = root.getProperty("bankName").toString();
            const uint64_t savedHash = okStored ? stored.contentHash() : loaded.contentHash();
            if (savedBankName.isNotEmpty()) {
                std::lock_guard<std::mutex> lock(stateMutex_);
                for (size_t bi = 0; bi < banks_.size(); ++bi) {
                    if (banks_[bi].name.equalsIgnoreCase(savedBankName)) {
                        resolvedBank = static_cast<int>(bi);
                        for (size_t si = 0; si < banks_[bi].programs.size(); ++si) {
                            if (banks_[bi].programs[si].contentHash() == savedHash) {
                                resolvedSlot = static_cast<int>(si);
                                break;
                            }
                        }
                        break;
                    }
                }
            }

            const dm12::Dm12Program &activeProg = (wantCompare && okStored) ? stored : loaded;
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                storedProgram_ = okStored ? stored : loaded;
                compareBackup_ = loaded;
                currentProgram_ = activeProg;
            }
            currentBank_.store(resolvedBank, std::memory_order_relaxed);
            currentSlot_.store(resolvedSlot, std::memory_order_relaxed);
            compareActive_.store(wantCompare && okStored, std::memory_order_relaxed);

            for (int i = 0; i < dm12::RAW_PROGRAM_SIZE; ++i) {
                rawCache_[static_cast<size_t>(i)].store(activeProg.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
                storedRawCache_[static_cast<size_t>(i)].store(storedProgram_.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
                apvtsPendingBytes_[static_cast<size_t>(i)].store(activeProg.raw[static_cast<size_t>(i)], std::memory_order_relaxed);
            }
            {
                std::lock_guard<std::mutex> lock(stateMutex_);
                updateModifiedFlagLocked();
            }

            queueProgramToAudio(activeProg);
            pushProgramToApvts(activeProg, false);
            if (root.hasProperty("unisonVoices")) {
                const int uv = std::clamp(static_cast<int>(root.getProperty("unisonVoices", 4)), 2, 24);
                const int uoRaw = static_cast<int>(root.getProperty("unisonVoicesOverride", 0));
                const int uo = (uoRaw >= 2) ? std::clamp(uoRaw, 2, 24) : 0;
                const int up = static_cast<int>(root.getProperty("unisonPoly", 1)) != 0 ? 1 : 0;
                unisonVoicesCache_.store(uv, std::memory_order_relaxed);
                unisonVoicesOverride_.store(uo, std::memory_order_relaxed);
                unisonPolyCache_.store(up, std::memory_order_relaxed);
                suppressApvtsSync_.store(true, std::memory_order_relaxed);
                if (auto *pv = apvts_.getParameter(kUnisonVoicesId)) pv->setValue(pv->convertTo0to1(static_cast<float>(uv)));
                if (auto *pp = apvts_.getParameter(kUnisonPolyId)) pp->setValue(pp->convertTo0to1(static_cast<float>(up)));
                suppressApvtsSync_.store(false, std::memory_order_relaxed);
            }
            undoManager_.reset(captureCompactPatchState());
            uiChangeCounter_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    updateHostDisplay(ChangeDetails{}.withNonParameterStateChanged(true).withProgramChanged(true));
    lastSessionState_.onExternalStateRestored();
}

juce::AudioProcessorEditor *OpenAmDm12Processor::createEditor()
{
    return new OpenAmDm12Editor(*this);
}

juce::AudioProcessor *JUCE_CALLTYPE createPluginFilter()
{
    return new OpenAmDm12Processor();
}
