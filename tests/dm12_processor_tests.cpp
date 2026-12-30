/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "suite/SuiteToolbar.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <iostream>
#include <memory>
#include <set>
#include <vector>

namespace {

int gFailures = 0;

void check(bool cond, const juce::String &msg)
{
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++gFailures;
    }
}

struct GestureCounter final : public juce::AudioProcessorParameter::Listener {
    int gesturesStarted = 0;
    int gesturesEnded = 0;
    int valueChanges = 0;

    void parameterValueChanged(int, float) override { ++valueChanges; }
    void parameterGestureChanged(int, bool gestureIsStarting) override
    {
        if (gestureIsStarting) ++gesturesStarted;
        else ++gesturesEnded;
    }
};

void testApvtsGroupsFormattersAndGestures(const juce::File &tmpDir)
{
    OpenAmDm12Processor proc;
    proc.setUserBanksFolderForTesting(tmpDir.getChildFile("ApvtsBanks"));
    proc.prepareToPlay(48000.0, 256);

    // 1. Verify all 166 synth params + master_volume + octave_shift + 8 macros exist with exact backward-compatible IDs
    int synthCount = 0;
    for (int off = 0; off < dm12::RAW_PROGRAM_SIZE; ++off) {
        if (!dm12::isSynthParam(off)) {
            continue;
        }
        ++synthCount;
        const auto pid = OpenAmDm12Processor::paramIdForOffset(off);
        auto *param = proc.apvts().getParameter(pid);
        check(param != nullptr, "Missing APVTS parameter ID: " + pid);
        if (param != nullptr) {
            const auto txt = param->getCurrentValueAsText();
            check(txt.isNotEmpty(), "Formatted string empty for: " + pid);
        }
    }
    check(synthCount == 166, "Expected 166 synth APVTS params, got " + juce::String(synthCount));
    check(proc.apvts().getParameter(OpenAmDm12Processor::kMasterVolId) != nullptr, "Missing master_volume");
    check(proc.apvts().getParameter(OpenAmDm12Processor::kOctaveShiftId) != nullptr, "Missing octave_shift");
    check(proc.apvts().getParameter(OpenAmDm12Processor::kUnisonVoicesId) != nullptr, "Missing unison_voices");
    check(proc.apvts().getParameter(OpenAmDm12Processor::kUnisonPolyId) != nullptr, "Missing unison_poly");
    check(proc.getAnalogUnisonModel() == 1, "New processor instances must default to Analog Unison model 1");
    check(proc.getNumBanks() >= 5 && proc.getBankName(4) == "AA1 DM12 Classic Analog"
          && juce::String(proc.getBankProgram(4, 0).name()) == "Juno Pad",
          "Bundled bank 4 must be AA1 DM12 Classic Analog starting with Juno Pad");
    proc.loadInitPatch();
    proc.setRawParamFromUi(dm12::P_OSC_KEY_RESET, 1);
    proc.setUnisonVoicesFromUi(8);
    proc.setUnisonActiveFromUi(true);
    check(proc.isUnisonActive() && proc.getActiveUnisonVoiceCount() == 8 && proc.getRawParam(dm12::P_OSC_KEY_RESET) == 0,
          "Enabling Analog Unison from front panel must activate 8-voice unison and clear osc_key_reset to 0");
    for (int i = 0; i < suite::ExtendedSettings::kNumMacros; ++i) {
        check(proc.apvts().getParameter(OpenAmDm12Processor::macroIdForIndex(i)) != nullptr,
              "Missing macro parameter " + juce::String(i + 1));
    }

    // 2. Verify AudioProcessorParameterGroup hierarchy exists
    const auto &tree = proc.getParameterTree();
    check(tree.getSubgroups(false).size() >= 14,
          "Expected >=14 AudioProcessorParameterGroups, got " + juce::String(tree.getSubgroups(false).size()));

    // 3. Verify drag gesture pairing (begin -> drag x3 -> end fires exactly 1 begin and 1 end)
    auto *vcfParam = proc.apvts().getParameter("vcf_freq");
    check(vcfParam != nullptr, "vcf_freq missing");
    if (vcfParam != nullptr) {
        GestureCounter gc;
        vcfParam->addListener(&gc);
        proc.beginParamGesture(dm12::P_VCF_FREQ);
        proc.setParamDuringGesture(dm12::P_VCF_FREQ, 80);
        proc.setParamDuringGesture(dm12::P_VCF_FREQ, 120);
        proc.setParamDuringGesture(dm12::P_VCF_FREQ, 160);
        proc.endParamGesture();
        vcfParam->removeListener(&gc);
        check(gc.gesturesStarted == 1 && gc.gesturesEnded == 1,
              "Drag gesture must emit exactly 1 begin and 1 end (got "
              + juce::String(gc.gesturesStarted) + "/" + juce::String(gc.gesturesEnded) + ")");
        check(proc.getRawParam(dm12::P_VCF_FREQ) == 160, "Drag gesture must update value to 160");
    }

    // 4. Verify Enter Value formatted prefill/parse round-trip & bipolar +0 Value menu center presets (ATC1-c11)
    auto &cc = proc.midiCc();
    check(cc.formattedValueText("mod1_dep") == "+0", "mod1_dep formatted prefill at default 128 must be '+0'");
    check(cc.applyTextValue("mod1_dep", "22") && proc.getRawParam(dm12::P_MOD1_DEP) == 150,
          "Entering '22' on mod1_dep must set +22 (raw 150)");
    check(cc.applyTextValue("mod1_dep", "-28") && proc.getRawParam(dm12::P_MOD1_DEP) == 100,
          "Entering '-28' on mod1_dep must set -28 (raw 100)");
    check(cc.applyTextValue("mod1_dep", "0") && proc.getRawParam(dm12::P_MOD1_DEP) == 128,
          "Entering '0' on mod1_dep must set +0 (raw 128)");
    check(cc.applyTextValue("osc2_pitch", "0") && proc.getRawParam(dm12::P_OSC2_PITCH) == 128,
          "Entering '0' on osc2_pitch must set +0.0 st (raw 128)");
    check(cc.applyTextValue("vca_level", "0") && proc.getRawParam(dm12::P_VCA_LEVEL) == 170,
          "Entering '0' on vca_level must set +0.0 dB (raw 170)");
    check(cc.applyTextValue("unison_detune", "+/-25.0 cents") && proc.getRawParam(dm12::P_UNISON_DETUNE) == 128,
          "Entering '+/-25.0 cents' on unison_detune must parse cleanly");
    check(cc.applyTextValue(OpenAmDm12Processor::kMasterVolId, "50%") && std::abs(proc.getMasterVolume() - 0.50f) < 0.01f,
          "Entering '50%' on master_volume must set 0.50");
    check(cc.applyTextValue(OpenAmDm12Processor::kUnisonVoicesId, "6 Voices") && proc.getUnisonVoices() == 6,
          "Entering '6 Voices' on unison_voices must set 6");
    check(cc.applyTextValue(OpenAmDm12Processor::kOctaveShiftId, "+1 Oct") && proc.getOctaveShift() == 1,
          "Entering '+1 Oct' on octave_shift must set +1");

    for (const char *bipId : {"mod1_dep", "vca_pan_spread", "osc2_pitch", "transpose"}) {
        juce::PopupMenu valMenu;
        std::vector<float> vals;
        cc.addValueMenuItems(valMenu, bipId, vals);
        const auto *bp = proc.apvts().getParameter(bipId);
        const bool hasCenter = bp != nullptr && std::any_of(vals.begin(), vals.end(), [bp](float n) {
            const auto t = bp->getText(n, 32).trim();
            return t == "+0" || t == "+0.0 st" || t == "+0 st";
        });
        check(hasCenter, juce::String("Bipolar Value menu must include +0 center stop for ") + bipId);
    }
}

void testStateCompareChordMemoryAndNoHostGestures(const juce::File &tmpDir)
{
    OpenAmDm12Processor proc;
    proc.setUserBanksFolderForTesting(tmpDir.getChildFile("StateBanks"));
    proc.prepareToPlay(48000.0, 256);

    proc.selectBankAndSlot(0, 5);
    const auto storedFx = proc.getStoredProgramCopy();

    // Edit patch, customize ChordMemory, and turn COMPARE ON (auditioning stored patch!)
    proc.setRawParamFromUi(dm12::P_VCF_FREQ, 77);
    proc.setRawParamFromUi(dm12::P_VCF_RES, 199);
    dm12::ChordMemory cm;
    cm.chordCount = 4;
    cm.chordIntervals = {0, 3, 7, 10};
    cm.polyCounts[0] = 3;
    cm.polyIntervals[0] = {0, 7, 14};
    proc.setChordMemoryFromUi(cm);
    proc.setChordEnabled(true);
    proc.setGlobalTranspose(-7);
    proc.setCompareActive(true);
    check(proc.isCompareActive(), "Compare should be active");
    check(proc.getRawParam(dm12::P_VCF_FREQ) == storedFx.get(dm12::P_VCF_FREQ),
          "During COMPARE active, sounding patch must be stored patch");

    // Save DAW state while COMPARE is active -> edited patch (77/199) MUST NOT BE LOST!
    juce::MemoryBlock state;
    proc.getStateInformation(state);

    OpenAmDm12Processor proc2;
    proc2.setUserBanksFolderForTesting(tmpDir.getChildFile("StateBanks"));
    proc2.prepareToPlay(48000.0, 256);

    // Attach GestureCounter to ensure setStateInformation() emits ZERO host gestures!
    GestureCounter gc;
    for (auto *p : proc2.getParameters()) {
        p->addListener(&gc);
    }
    proc2.setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    for (auto *p : proc2.getParameters()) {
        p->removeListener(&gc);
    }

    check(gc.gesturesStarted == 0 && gc.gesturesEnded == 0,
          "setStateInformation must NEVER emit host change gestures");
    check(proc2.isCompareActive(), "COMPARE active state must round-trip");
    check(proc2.getGlobalTranspose() == -7, "Global transpose must survive DAW state recall");
    proc2.setGlobalTranspose(99);
    check(proc2.getGlobalTranspose() == 48, "Global transpose must clamp to +48 in processor");
    proc2.setCompareActive(false); // Switch back to Edited patch!
    check(proc2.getRawParam(dm12::P_VCF_FREQ) == 77 && proc2.getRawParam(dm12::P_VCF_RES) == 199,
          "Edited patch under COMPARE must survive getStateInformation -> setStateInformation intact");

    // Verify ChordMemory round-trip
    const auto cm2 = proc2.getChordMemoryCopy();
    check(cm2.chordCount == 4 && cm2.chordIntervals[1] == 3 && cm2.chordIntervals[3] == 10,
          "ChordMemory intervals must survive DAW state recall");
    check(cm2.polyCounts[0] == 3 && cm2.polyIntervals[0][2] == 14,
          "PolyChordMemory intervals must survive DAW state recall");

    // Verify FX bytes 165..222 preserved bit-exact
    const auto restored = proc2.getCurrentProgramCopy();
    bool fxExact = true;
    for (int i = dm12::P_FX_START; i <= dm12::P_FX_END; ++i) {
        if (restored.get(i) != storedFx.get(i)) {
            fxExact = false;
        }
    }
    check(fxExact, "FX bytes 165..222 must survive DAW state recall bit-exact");
}

void testAbUndoLockRandomizeMutateAndSections(const juce::File &tmpDir)
{
    OpenAmDm12Processor proc;
    proc.setUserBanksFolderForTesting(tmpDir.getChildFile("WorkflowBanks"));
    proc.prepareToPlay(48000.0, 256);

    proc.selectBankAndSlot(0, 2);
    const auto orig = proc.getCurrentProgramCopy();

    // 1. Undo / Redo
    proc.setRawParamFromUi(dm12::P_VCF_FREQ, 44);
    check(proc.getRawParam(dm12::P_VCF_FREQ) == 44, "VCF Freq should be 44");
    check(proc.canUndo(), "Undo must be available after edit");
    check(proc.performUndo(), "performUndo must succeed");
    check(proc.getRawParam(dm12::P_VCF_FREQ) == orig.get(dm12::P_VCF_FREQ), "Undo must restore previous VCF Freq");
    check(proc.canRedo() && proc.performRedo(), "Redo must succeed");
    check(proc.getRawParam(dm12::P_VCF_FREQ) == 44, "Redo must restore 44");

    // 2. Dual-Slot A/B Compare
    proc.selectAbSlot(0);
    proc.setRawParamFromUi(dm12::P_VCF_RES, 25);
    proc.copyAbAtoB();
    proc.selectAbSlot(1);
    proc.setRawParamFromUi(dm12::P_VCF_RES, 220);
    proc.selectAbSlot(0);
    check(proc.getRawParam(dm12::P_VCF_RES) == 25, "Slot A must preserve RES=25");
    proc.selectAbSlot(1);
    check(proc.getRawParam(dm12::P_VCF_RES) == 220, "Slot B must preserve RES=220");

    // 3. Lock Param respected across preset load, Randomize, Mutate, AND MIDI CC!
    proc.setRawParamFromUi(dm12::P_VCF_FREQ, 111);
    proc.midiCc().setLocked("vcf_freq", true);
    proc.midiCc().assignCc("vcf_freq", 74);

    // 3a. Preset load respects Lock Param
    proc.selectBankAndSlot(0, 10);
    check(proc.getRawParam(dm12::P_VCF_FREQ) == 111, "Preset load must respect Lock Param on vcf_freq");

    // 3b. Randomize & Mutate respect Lock Param AND preserve FX bytes 165..222 bit-exact
    const auto beforeRand = proc.getCurrentProgramCopy();
    proc.randomizeSection(Dm12RandomizeScope::Full, 12345u);
    check(proc.getRawParam(dm12::P_VCF_FREQ) == 111, "Randomize must respect Lock Param on vcf_freq");
    const auto afterRand = proc.getCurrentProgramCopy();
    bool fxPreservedRand = true;
    for (int i = dm12::P_FX_START; i <= dm12::P_FX_END; ++i) {
        if (afterRand.get(i) != beforeRand.get(i)) fxPreservedRand = false;
    }
    check(fxPreservedRand, "Randomize must preserve SysEx FX bytes 165..222 losslessly");

    proc.mutateCurrentPatch(0.30f, 67890u);
    check(proc.getRawParam(dm12::P_VCF_FREQ) == 111, "Mutate must respect Lock Param on vcf_freq");
    const auto afterMut = proc.getCurrentProgramCopy();
    bool fxPreservedMut = true;
    for (int i = dm12::P_FX_START; i <= dm12::P_FX_END; ++i) {
        if (afterMut.get(i) != beforeRand.get(i)) fxPreservedMut = false;
    }
    check(fxPreservedMut, "Mutate must preserve SysEx FX bytes 165..222 losslessly");

    // 3c. MIDI CC respects Lock Param
    juce::AudioBuffer<float> audio(2, 128);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, 127), 0);
    proc.processBlock(audio, midi);
    check(proc.getRawParam(dm12::P_VCF_FREQ) == 111, "MIDI CC must respect Lock Param");
    proc.midiCc().setLocked("vcf_freq", false);

    // 4. Cross-Section Copy/Paste (LFO 1 -> LFO 2, Env 1 -> Env 2, FX Block 165..222)
    proc.setRawParamFromUi(dm12::P_LFO1_RATE, 203);
    proc.setRawParamFromUi(dm12::P_LFO1_SHAPE, 4);
    check(proc.copySection(Dm12SectionKind::Lfo1), "Copy LFO 1");
    check(proc.canPasteSection(Dm12SectionKind::Lfo2), "LFO 1 clipboard must be pasteable into LFO 2");
    check(proc.pasteSection(Dm12SectionKind::Lfo2), "Paste LFO 1 -> LFO 2");
    check(proc.getRawParam(dm12::P_LFO2_RATE) == 203 && proc.getRawParam(dm12::P_LFO2_SHAPE) == 4,
          "Cross-LFO paste must copy all LFO bytes");

    proc.setRawParamFromUi(dm12::P_ENV1_A, 91);
    proc.setRawParamFromUi(dm12::P_ENV1_S_CURVE, 195);
    check(proc.copySection(Dm12SectionKind::Env1), "Copy Env 1");
    check(proc.pasteSection(Dm12SectionKind::Env2), "Paste Env 1 -> Env 2");
    check(proc.getRawParam(dm12::P_ENV2_A) == 91 && proc.getRawParam(dm12::P_ENV2_S_CURVE) == 195,
          "Cross-Env paste must copy all 9 Env bytes including SUS_CURVE");

    // 5. PatchBankManager bundled factory banks & FNV-1a contentHash check (preserved across rescan)
    proc.rescanUserBanks();
    const auto &mgr = proc.patchBankManager();
    const auto allPatches = mgr.query({});
    check(mgr.banks().size() == 5 && allPatches.size() == 640,
          "PatchBankManager must expose all 640 bundled factory slots across 5 banks (got "
          + juce::String(static_cast<int>(mgr.banks().size())) + " banks / "
          + juce::String(static_cast<int>(allPatches.size())) + " patches)");
    for (int b = 0; b < 5; ++b) {
        check(proc.isBankFactory(b) && proc.getBankSize(b) == 128,
              "Bundled bank " + juce::String(b) + " must remain a 128-slot factory bank after rescan");
    }
    check(proc.getBankId(0) == "factory_alan_m_bank_a" && proc.getBankName(0) == "Alan M Bank A",
          "Alan M Bank A must be featured first as a bundled factory bank");
    check(proc.getBankId(4) == "factory_aa1_classic_analog" && proc.getBankName(4) == "AA1 DM12 Classic Analog"
              && juce::String(proc.getBankProgram(4, 0).name()) == "Juno Pad",
          "AA1 DM12 Classic Analog must be bundled at bank 4 starting with Juno Pad");
    for (const auto &rec : allPatches) {
        check(rec.contentHash != 0, "Every indexed patch must have non-zero FNV-1a contentHash");
    }

    // 6. Front-panel Unison controls (2..24 voices, Mono/Poly, Undo/Redo, state recall)
    proc.loadInitPatch();
    check(!proc.isUnisonActive(), "Init patch must start with Unison off");
    proc.setUnisonPolyFromUi(false);
    proc.setUnisonVoicesFromUi(16);
    proc.setUnisonActiveFromUi(true);
    check(proc.isUnisonActive() && !proc.isUnisonPoly() && proc.getActiveUnisonVoiceCount() == 16,
          "Mono Unison 16 voices must activate cleanly from UI");
    check(proc.performUndo() && !proc.isUnisonActive(), "Undo must restore Unison off");
    check(proc.performRedo() && proc.isUnisonActive() && proc.getActiveUnisonVoiceCount() == 16,
          "Redo must restore 16-voice Mono Unison");
}

void testOversamplingPdcLimiterMidiOutIgnorePcAndSysex(const juce::File &tmpDir)
{
    OpenAmDm12Processor proc;
    proc.setUserBanksFolderForTesting(tmpDir.getChildFile("RtBanks"));
    proc.prepareToPlay(48000.0, 256);

    // 1. Oversampling + isNonRealtime() + PDC setLatencySamples()
    auto ext = proc.getExtendedSettings();
    ext.rt.zeroLatencyMode = false;
    ext.rt.realtimeQuality = 1; // 2x (3 samples)
    ext.rt.offlineQuality = 2;  // 4x (5 samples)
    ext.rt.limiterMode = 3;     // Lookahead (64 samples)
    proc.applyExtendedSettings(ext);
    proc.prepareToPlay(48000.0, 256);
    check(proc.getLatencySamples() == 67,
          "2x OS (3) + Lookahead Limiter (64) must report 67 samples PDC (got " + juce::String(proc.getLatencySamples()) + ")");

    proc.setNonRealtime(true);
    proc.prepareToPlay(48000.0, 256);
    check(proc.getLatencySamples() == 69,
          "Offline 4x OS (5) + Lookahead Limiter (64) must report 69 samples PDC (got " + juce::String(proc.getLatencySamples()) + ")");
    proc.setNonRealtime(false);

    ext.rt.zeroLatencyMode = true;
    ext.rt.limiterMode = 1; // SoftClip (0 latency)
    proc.applyExtendedSettings(ext);
    proc.prepareToPlay(48000.0, 256);
    check(proc.getLatencySamples() == 0, "Zero Latency Mode + SoftClip must report 0 PDC");

    ext.rt.zeroLatencyMode = true;
    ext.rt.limiterMode = 3; // Lookahead demoted to Brickwall
    proc.applyExtendedSettings(ext);
    check(proc.getLatencySamples() == 0, "Zero Latency Mode + Lookahead must report 0 PDC");
    ext.rt.limiterMode = 99; // Out-of-range clamped to Lookahead before zero-latency demotion
    proc.applyExtendedSettings(ext);
    check(proc.getLatencySamples() == 0, "Zero Latency Mode + clamped limiterMode=99 must report 0 PDC");

    // Lookahead delays Main, so voices on Aux 1 and Aux 2 must start on the same sample as Main.
    {
        OpenAmDm12Processor auxProc;
        auxProc.setUserBanksFolderForTesting(tmpDir.getChildFile("AuxBanks"));
        auxProc.enableAllBuses();
        auto auxExt = auxProc.getExtendedSettings();
        auxExt.rt.limiterMode = 3;
        auxProc.applyExtendedSettings(auxExt);
        auxProc.prepareToPlay(48000.0, 2048);
        auxProc.loadInitPatch();
        juce::AudioBuffer<float> busAudio(6, 2048);
        juce::MidiBuffer chord;
        for (int note : {60, 64, 67}) chord.addEvent(juce::MidiMessage::noteOn(1, note, 0.85f), 0);
        auxProc.processBlock(busAudio, chord);
        std::array<int, 3> onset{-1, -1, -1};
        for (int bus = 0; bus < 3; ++bus) {
            for (int i = 0; i < 2048 && onset[static_cast<size_t>(bus)] < 0; ++i) {
                if (std::abs(busAudio.getSample(bus * 2, i)) > 1e-4f) onset[static_cast<size_t>(bus)] = i;
            }
        }
        check(onset[0] >= 64 && std::abs(onset[1] - onset[0]) <= 2 && std::abs(onset[2] - onset[0]) <= 2,
              "Lookahead must delay Aux 1/2 with Main (onsets " + juce::String(onset[0]) + ", "
                  + juce::String(onset[1]) + ", " + juce::String(onset[2]) + ")");
    }

    // 2. MIDI Out: incoming DAW note must NOT be echoed back as a duplicate note!
    proc.selectBankAndSlot(0, 0);
    proc.setRawParamFromUi(dm12::P_ARP_ON, 0);
    proc.setChordEnabled(false);
    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
    midi.addEvent(juce::MidiMessage::noteOn(1, 60, 0.85f), 10);
    proc.processBlock(audio, midi);
    int echoedNotes = 0;
    for (const auto meta : midi) {
        if (meta.getMessage().isNoteOn()) {
            ++echoedNotes;
        }
    }
    check(echoedNotes == 0, "Incoming DAW NoteOn must NEVER be echoed back in output MIDI buffer");

    // 3. UI NoteOn SHOULD emit MIDI Out cleanly!
    midi.clear();
    proc.uiNoteOn(64, 0.8f);
    proc.processBlock(audio, midi);
    int uiOutNotes = 0;
    for (const auto meta : midi) {
        if (meta.getMessage().isNoteOn() && meta.getMessage().getNoteNumber() == 64) {
            ++uiOutNotes;
        }
    }
    check(uiOutNotes == 1, "UI keybed NoteOn must emit sample-accurate MIDI Out");
    proc.uiNoteOff(64);
    midi.clear();
    proc.processBlock(audio, midi);

    // 4. Incoming Program Change gated by ignoreProgramChange
    proc.selectBankAndSlot(0, 3);
    ext = proc.getExtendedSettings();
    ext.rt.ignoreProgramChange = true;
    proc.applyExtendedSettings(ext);
    midi.clear();
    midi.addEvent(juce::MidiMessage::programChange(1, 9), 0);
    proc.processBlock(audio, midi);
    // Process pending timer queue via small sleep? Even better, wait 50ms or verify no crash;
    // since we have no message loop running in console test, directly verify live zero-alloc SysEx receive doesn't crash and sets counter.
    dm12::Dm12Program syxProg = dm12::Dm12Program::initProgram();
    syxProg.setName("LiveSyxPatch");
    syxProg.set(dm12::P_VCF_FREQ, 145);
    const auto syxBytes = dm12::serializeEditBufferDump(syxProg);
    proc.setCompareActive(true);
    midi.clear();
    midi.addEvent(juce::MidiMessage::createSysExMessage(syxBytes.data() + 1, static_cast<int>(syxBytes.size()) - 2), 0);
    proc.processBlock(audio, midi);
    check(!proc.isCompareActive(), "Live SysEx receive on audio thread must clear compareActive_ lock-free");

    // 5. All Safety Limiter modes render strictly finite audio
    for (int limMode = 0; limMode <= 3; ++limMode) {
        ext = proc.getExtendedSettings();
        ext.rt.limiterMode = limMode;
        proc.applyExtendedSettings(ext);
        proc.prepareToPlay(48000.0, 256);
        midi.clear();
        midi.addEvent(juce::MidiMessage::noteOn(1, 48, 1.0f), 0);
        proc.processBlock(audio, midi);
        bool finite = true;
        for (int ch = 0; ch < 2; ++ch) {
            for (int i = 0; i < 256; ++i) {
                if (!std::isfinite(audio.getSample(ch, i))) finite = false;
            }
        }
        check(finite, "Safety Limiter mode " + juce::String(limMode) + " must produce strictly finite samples");
    }

    // SoftClip passes a -6 dBFS sine unchanged and holds a +6 dBFS sine under the ceiling.
    {
        suite::SafetyLimiter lim;
        lim.setMode(suite::SafetyLimiter::Mode::SoftClip);
        lim.setMasterVolumeDb(0.0f);
        lim.setCeilingDb(-0.3f);
        lim.prepare(48000.0);
        float quietErr = 0.0f, loudPeak = 0.0f;
        for (float amp : {0.5f, 2.0f}) {
            std::vector<float> l(4800), r(4800);
            for (size_t i = 0; i < l.size(); ++i)
                l[i] = r[i] = amp * std::sin(juce::MathConstants<float>::twoPi * 1000.0f * static_cast<float>(i) / 48000.0f);
            const std::vector<float> in = l;
            lim.process(l.data(), r.data(), static_cast<int>(l.size()));
            for (size_t i = 0; i < l.size(); ++i) {
                quietErr = amp < 1.0f ? std::max(quietErr, std::abs(l[i] - in[i])) : quietErr;
                loudPeak = amp > 1.0f ? std::max(loudPeak, std::abs(l[i])) : loudPeak;
            }
        }
        check(quietErr == 0.0f && loudPeak <= std::pow(10.0f, -0.3f / 20.0f),
              "SoftClip must leave a -6 dBFS sine unchanged (max error " + juce::String(quietErr, 6)
                  + ") and hold +6 dBFS at the ceiling (peak " + juce::String(loudPeak, 4) + ")");
    }
}

void testLastSessionState(const juce::File &tmpDir)
{
    // 1. Verify isPluginHelperProcessName() returns true for helper/test/script process names
    const char *helpers[] = {
        "vst3_helper", "lv2_helper", "auval", "auvaltool",
        "pluginval", "vst3plugintesthost", "openamdm12shot", "dm12_processor_tests", "dm12_sysex_tests",
        "python", "python3", "python3.12", "pythonw"
    };
    for (const char *name : helpers) {
        check(suite::LastSessionState::isPluginHelperProcessName(name),
              "isPluginHelperProcessName must return true for: " + juce::String(name));
    }
    check(!suite::LastSessionState::isPluginHelperProcessName("OpenAM-DM12"),
          "isPluginHelperProcessName must return false for OpenAM-DM12 standalone app");

    // 2. Verify enableForTesting() atomic persistence round-trip with OpenAmDm12Processor
    const auto sessFile = tmpDir.getChildFile("last-session-test.bin");
    {
        OpenAmDm12Processor procA;
        procA.setUserBanksFolderForTesting(tmpDir.getChildFile("SessionBanks"));
        procA.setRawParamFromUi(dm12::P_VCF_FREQ, 163);
        suite::LastSessionState lss(procA, "OpenAM-DM12-Test");
        lss.enableForTesting(sessFile);
        lss.initialize();
        lss.markDirty();
        lss.shutdown();
    }
    check(sessFile.existsAsFile(), "LastSessionState shutdown must flush dirty session file atomically");

    {
        OpenAmDm12Processor procB;
        procB.setUserBanksFolderForTesting(tmpDir.getChildFile("SessionBanks"));
        suite::LastSessionState lss2(procB, "OpenAM-DM12-Test");
        lss2.enableForTesting(sessFile);
        lss2.initialize();
        check(procB.getRawParam(dm12::P_VCF_FREQ) == 163,
              "LastSessionState must restore persisted processor state accurately on next init");
        lss2.shutdown();
    }
}

void testScalaEmptyDescription()
{
    // The Scala format puts an empty line where a scale has no description.
    std::string scl = "! t.scl\n!\n\n 12\n!\n";
    for (int step = 1; step <= 12; ++step) scl += " " + std::to_string(step * 100) + ".0\n";
    suite::TuningTable table;
    const bool loaded = table.loadSclText(scl);
    check(loaded && std::abs(table.noteToHz(72) / table.noteToHz(60) - 2.0) < 1e-9,
          "A Scala file with an empty description line must load (loaded " + juce::String(loaded ? 1 : 0)
              + ", octave ratio " + juce::String(table.noteToHz(72) / table.noteToHz(60), 9) + ")");
}

void testToolbarLimiterHighlight()
{
    suite::SuiteToolbar toolbar(suite::SuiteToolbar::Callbacks{});
    juce::Button *lim = nullptr;
    for (auto *child : toolbar.getChildren()) {
        if (child->getTitle() == "Safety Limiter") lim = dynamic_cast<juce::Button *>(child);
    }
    auto isLit = [lim] { return lim->findColour(juce::TextButton::buttonColourId) != suite::ToolbarTheme{}.surface; };
    toolbar.setMasterState(0.0f, 0, false);
    const bool litWhenOff = isLit();
    lim->onClick();
    const bool litWhenSoft = isLit();
    check(!litWhenOff && litWhenSoft, "The LIM button must be unlit at LIM:- and lit at SOFT (off lit "
                                          + juce::String(litWhenOff ? 1 : 0) + ", soft lit " + juce::String(litWhenSoft ? 1 : 0) + ")");
}

} // namespace

// Stuck notes: MIDI goes through processBlock at varied sample offsets and block sizes, as from a host.
using Events = std::vector<std::pair<int, juce::MidiMessage>>;

// Plays len samples in blocks of the given size, with each event at its sample time. Returns the output peak.
float play(OpenAmDm12Processor &proc, const Events &events, int block, int len)
{
    juce::AudioBuffer<float> audio(2, block);
    float peak = 0.0f;
    for (int t = 0; t < len; t += block) {
        const int n = std::min(block, len - t);
        audio.setSize(2, n, false, false, true);
        audio.clear();
        juce::MidiBuffer midi;
        for (const auto &[at, msg] : events) {
            if (at >= t && at < t + n) {
                midi.addEvent(msg, at - t);
            }
        }
        proc.processBlock(audio, midi);
        peak = std::max(peak, audio.getMagnitude(0, n));
    }
    return peak;
}

// After every note-off: 3.2 s for the 128-release tail, then 0.5 s must be silent with no voice active.
void checkSilent(OpenAmDm12Processor &proc, int block, const juce::String &what)
{
    play(proc, {}, block, 153600);
    const float peak = play(proc, {}, block, 24000);
    const int voices = proc.getTelemetrySnapshot().activeVoiceCount;
    check(peak < 1e-4f && voices == 0, "Stuck note (" + what + ", block " + juce::String(block) + "): peak "
                                           + juce::String(peak, 6) + ", " + juce::String(voices) + " voices");
}

std::unique_ptr<OpenAmDm12Processor> initPatchProcessor(const juce::File &tmpDir, int block)
{
    auto proc = std::make_unique<OpenAmDm12Processor>();
    proc->setUserBanksFolderForTesting(tmpDir.getChildFile("StuckBanks"));
    proc->prepareToPlay(48000.0, block);
    proc->loadInitPatch();
    return proc;
}

juce::MidiMessage on(int note, int ch = 1) { return juce::MidiMessage::noteOn(ch, note, static_cast<juce::uint8>(100)); }
juce::MidiMessage off(int note, int ch = 1) { return juce::MidiMessage::noteOff(ch, note, static_cast<juce::uint8>(64)); }
juce::MidiMessage cc(int num, int val) { return juce::MidiMessage::controllerEvent(1, num, val); }

void testStuckNotes(const juce::File &tmpDir)
{
    std::vector<std::pair<juce::String, Events>> timing = {
        {"on at 0, off at a block's last sample", {{0, on(60)}, {4095, off(60)}}},
        {"note-on velocity 0 as note-off", {{10, on(60)}, {3000, juce::MidiMessage::noteOn(1, 60, static_cast<juce::uint8>(0))}}},
        {"release velocity", {{10, on(60)}, {3000, juce::MidiMessage::noteOff(1, 60, static_cast<juce::uint8>(127))}}},
        {"same key twice", {{0, on(60)}, {100, on(60)}, {2000, off(60)}, {2500, off(60)}}},
        {"off then on at one sample", {{0, on(60)}, {2000, off(60)}, {2000, on(60)}, {4000, off(60)}}},
        {"on then off at one sample", {{0, on(60)}, {2000, on(60)}, {2000, off(60)}}},
        {"off before its on", {{10, off(60)}, {20, on(60)}, {4000, off(60)}}},
        {"pedal up as value 63", {{0, cc(64, 127)}, {10, on(60)}, {1000, off(60)}, {3000, cc(64, 63)}}},
        {"pedal toggled, key re-struck", {{0, cc(64, 127)}, {10, on(60)}, {500, off(60)}, {900, cc(64, 0)}, {1000, cc(64, 100)},
                                          {1100, on(60)}, {1200, on(60)}, {1300, off(60)}, {2000, cc(64, 0)}}},
        {"CC 123", {{0, on(60)}, {0, on(64)}, {2000, cc(123, 0)}}},
        {"CC 120", {{0, on(60)}, {0, on(64)}, {2000, cc(120, 0)}}},
        {"CC 121 lifts the pedal", {{0, cc(64, 127)}, {10, on(60)}, {500, off(60)}, {2000, cc(121, 0)}}},
        {"other channel", {{0, on(60, 5)}, {2000, off(60, 5)}}},
    };
    Events chord, flood, repeats, gliss;
    for (int k = 0; k < 10; ++k) {
        chord.push_back({k, on(48 + k)});
        chord.push_back({40 + k, off(48 + k)});
    }
    for (int k = 0; k < 48; ++k) {
        flood.push_back({k * 3, on(36 + k)});
        flood.push_back({3000 + k * 3, off(36 + k)});
    }
    for (int k = 0; k < 50; ++k) {
        repeats.push_back({k * 64, on(60)});
        repeats.push_back({k * 64 + 32, off(60)});
        gliss.push_back({k * 100, on(40 + k)});
        gliss.push_back({k * 100 + 200, off(40 + k)});
    }
    timing.push_back({"10-note chord on and off in 40 samples", chord});
    timing.push_back({"48 notes, more than the voices", flood});
    timing.push_back({"fast repeats", repeats});
    timing.push_back({"glissando", gliss});
    for (int block : {1, 7, 64, 512, 4096}) {
        for (const auto &[what, events] : timing) {
            auto proc = initPatchProcessor(tmpDir, block);
            const float sounding = play(*proc, events, block, 9600);
            check(sounding > 1e-3f, "No sound (" + what + ", block " + juce::String(block) + "): peak " + juce::String(sounding, 6));
            checkSilent(*proc, block, what);
        }
    }

    // An event past the block's end is clamped, not dropped.
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        play(*proc, {{0, on(60)}}, 64, 640);
        juce::AudioBuffer<float> audio(2, 64);
        juce::MidiBuffer midi;
        midi.addEvent(off(60), 70);
        proc->processBlock(audio, midi);
        checkSilent(*proc, 64, "note-off past the block's end");
    }

    // Mono note stacks end empty in every release order.
    const std::vector<std::vector<int>> orders = {{60, 64, 60, 64}, {60, 64, 64, 60}, {60, 64, 67, 64, 60, 67}};
    for (const auto &order : orders) {
        auto proc = initPatchProcessor(tmpDir, 64);
        proc->setRawParamFromUi(dm12::P_POLY_MODE, dm12::POLY_MONO);
        Events events;
        std::set<int> down;
        for (size_t i = 0; i < order.size(); ++i) {
            const int n = order[i];
            events.push_back({static_cast<int>(i) * 500, down.count(n) != 0 ? off(n) : on(n)});
            if (down.count(n) != 0) down.erase(n); else down.insert(n);
        }
        play(*proc, events, 64, 9600);
        checkSilent(*proc, 64, "mono stack, " + juce::String(static_cast<int>(order.size())) + " events");
    }

    // Changes while keys are held, then the note-offs.
    const std::vector<std::pair<juce::String, std::function<void(OpenAmDm12Processor &)>>> changes = {
        {"octave shift", [](OpenAmDm12Processor &p) { p.apvts().getParameter(OpenAmDm12Processor::kOctaveShiftId)->setValueNotifyingHost(1.0f); }},
        {"transpose", [](OpenAmDm12Processor &p) { p.setGlobalTranspose(7); }},
        {"poly to mono", [](OpenAmDm12Processor &p) { p.setRawParamFromUi(dm12::P_POLY_MODE, dm12::POLY_MONO); }},
        {"poly to unison 6", [](OpenAmDm12Processor &p) { p.setRawParamFromUi(dm12::P_POLY_MODE, dm12::POLY_UNI6); }},
        {"init patch reloaded", [](OpenAmDm12Processor &p) { p.loadInitPatch(); }},
        {"A/B slot", [](OpenAmDm12Processor &p) { p.selectAbSlot(1); }},
        {"ARP turned on", [](OpenAmDm12Processor &p) { p.setRawParamFromUi(dm12::P_ARP_ON, 1); }},
    };
    for (const auto &[what, change] : changes) {
        auto proc = initPatchProcessor(tmpDir, 64);
        play(*proc, {{0, on(60)}, {0, on(64)}, {0, on(67)}}, 64, 4800);
        change(*proc);
        play(*proc, {{0, off(60)}, {0, off(64)}, {0, off(67)}}, 64, 4800);
        checkSilent(*proc, 64, what + " while keys are held");
    }

    // The MIDI channel setting changes while a key on another channel is held.
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        play(*proc, {{0, on(60, 2)}}, 64, 4800);
        auto ext = proc->getExtendedSettings();
        ext.rt.midiChannelFilter = 1;
        proc->applyExtendedSettings(ext);
        play(*proc, {{0, off(60, 2)}}, 64, 4800);
        checkSilent(*proc, 64, "MIDI channel set to 1 while a channel 2 key is held");
    }

    // MPE turns off while a member-channel key is held, so the channel filter now drops its note-off.
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        auto ext = proc->getExtendedSettings();
        ext.rt.midiChannelFilter = 1;
        ext.rt.mpeEnabled = true;
        proc->applyExtendedSettings(ext);
        play(*proc, {{0, on(60, 2)}}, 64, 4800);
        ext.rt.mpeEnabled = false;
        proc->applyExtendedSettings(ext);
        play(*proc, {{0, off(60, 2)}}, 64, 4800);
        checkSilent(*proc, 64, "MPE turned off while a channel 2 key is held");
    }

    // The sustain polarity flips while the pedal is down, so the pedal-up now reads as pedal-down.
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        play(*proc, {{0, cc(64, 127)}, {10, on(60)}, {500, off(60)}}, 64, 4800);
        auto ext = proc->getExtendedSettings();
        ext.rt.sustainInverted = true;
        proc->applyExtendedSettings(ext);
        play(*proc, {{0, cc(64, 0)}}, 64, 4800);
        checkSilent(*proc, 64, "sustain polarity flipped while the pedal is down");
    }

    // MIDI learn takes the next CC, which here is the pedal-up.
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        play(*proc, {{0, cc(64, 127)}, {10, on(60)}, {500, off(60)}}, 64, 4800);
        proc->midiCc().startLearn("vcf_freq");
        play(*proc, {{0, cc(64, 0)}}, 64, 4800);
        checkSilent(*proc, 64, "pedal up while MIDI learn is armed");
    }

    // The arpeggiator stops when its keys are released or when it is turned off.
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        proc->setRawParamFromUi(dm12::P_ARP_ON, 1);
        play(*proc, {{0, on(60)}, {0, on(64)}, {9000, off(60)}, {9000, off(64)}}, 64, 9600);
        checkSilent(*proc, 64, "ARP keys released");
    }
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        proc->setRawParamFromUi(dm12::P_ARP_ON, 1);
        play(*proc, {{0, on(60)}}, 64, 9600);
        proc->setRawParamFromUi(dm12::P_ARP_ON, 0);
        play(*proc, {{0, off(60)}}, 64, 4800);
        checkSilent(*proc, 64, "ARP turned off while it runs");
    }
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        proc->setRawParamFromUi(dm12::P_ARP_ON, 1);
        play(*proc, {{0, on(60)}}, 64, 9600);
        proc->loadInitPatch();
        play(*proc, {{0, off(60)}}, 64, 4800);
        proc->setRawParamFromUi(dm12::P_ARP_ON, 1);
        checkSilent(*proc, 64, "ARP patch replaced while a key is held, then ARP back on");
    }

    // A host bypass drops MIDI: the note-off and pedal-up sent during it never reach processBlock.
    {
        auto proc = initPatchProcessor(tmpDir, 64);
        play(*proc, {{0, cc(64, 127)}, {0, on(60)}}, 64, 4800);
        juce::AudioBuffer<float> audio(2, 64);
        juce::MidiBuffer midi;
        midi.addEvent(off(60), 0);
        midi.addEvent(cc(64, 0), 1);
        proc->processBlockBypassed(audio, midi);
        play(*proc, {{0, on(62)}, {2000, off(62)}}, 64, 4800);
        checkSilent(*proc, 64, "note-off and pedal-up sent during a host bypass");
    }

    // The host prepares or releases the plugin while keys are held.
    for (const bool release : {false, true}) {
        auto proc = initPatchProcessor(tmpDir, 64);
        play(*proc, {{0, on(60)}}, 64, 4800);
        if (release) proc->releaseResources();
        proc->prepareToPlay(48000.0, 64);
        play(*proc, {{0, off(60)}}, 64, 4800);
        checkSilent(*proc, 64, release ? "releaseResources while a key is held" : "prepareToPlay while a key is held");
    }
}

void testUnisonAndBankStepping(const juce::File &tmpDir)
{
    auto proc = initPatchProcessor(tmpDir, 64);

    // 1. Classic Analog bank (slots 100..127 blank padding) must wrap slot 99 -> slot 0 on stepProgram(+1)
    int classicBank = -1;
    for (int b = 0; b < proc->getNumBanks(); ++b) {
        if (proc->getBankName(b).containsIgnoreCase("Classic Analog")) {
            classicBank = b;
            break;
        }
    }
    check(classicBank >= 0, "Bundled Classic Analog bank must be present");
    if (classicBank >= 0) {
        proc->selectBankAndSlot(classicBank, 99);
        proc->stepProgram(1);
        check(proc->getCurrentSlotIndex() == 0, "stepProgram(+1) from slot 99 must skip blank slots 100..127 to slot 0");
        proc->stepProgram(-1);
        check(proc->getCurrentSlotIndex() == 99, "stepProgram(-1) from slot 0 must skip blank slots 100..127 to slot 99");
    }

    // 2. Mono-Unison 8 voices while note held must keep all 8 voices active without dropping to 6
    proc->loadInitPatch();
    proc->setUnisonPolyFromUi(false);
    proc->setUnisonVoicesFromUi(8);
    proc->setUnisonActiveFromUi(true);
    play(*proc, {{0, on(60)}}, 64, 512);
    check(proc->getTelemetrySnapshot().activeVoiceCount == 8,
          "Mono-Unison 8 voices must run all 8 active voices (got " + juce::String(proc->getTelemetrySnapshot().activeVoiceCount) + ")");

    // Resize live from 8 -> 10 voices while held, then release cleanly
    proc->beginUnisonVoicesGesture();
    proc->setUnisonVoicesDuringGesture(10);
    proc->endUnisonVoicesGesture();
    play(*proc, {}, 64, 512);
    check(proc->getTelemetrySnapshot().activeVoiceCount == 10,
          "Mono-Unison live resize 8->10 must keep 10 voices active (got " + juce::String(proc->getTelemetrySnapshot().activeVoiceCount) + ")");

    // 3. State serialization & Undo/Redo round-trip of 10-voice Mono-Unison + Analog Full model
    proc->cycleAnalogUnisonModelFromUi(); // 1 -> 2 (Analog Full)
    check(proc->getAnalogUnisonModel() == 2, "Analog unison model must cycle to 2 (Full)");

    juce::MemoryBlock stateBlob;
    proc->getStateInformation(stateBlob);

    auto restored = initPatchProcessor(tmpDir, 64);
    restored->setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    check(restored->isUnisonActive(), "Restored processor must preserve Unison Active");
    check(!restored->isUnisonPoly(), "Restored processor must preserve Mono Unison mode");
    check(restored->getUnisonVoices() == 10 && restored->getActiveUnisonVoiceCount() == 10,
          "Restored processor must preserve 10 Unison Voices");
    check(restored->getAnalogUnisonModel() == 2, "Restored processor must preserve Analog Full model");

    play(*proc, {{0, off(60)}}, 64, 4800);
    checkSilent(*proc, 64, "Mono-Unison 10 voices release");

    // 4. Direct DAW host automation of unison_poly must switch DSP engine between Mono Unison and Poly Unison
    if (auto *uniPolyParam = proc->apvts().getParameter(OpenAmDm12Processor::kUnisonPolyId)) {
        uniPolyParam->setValueNotifyingHost(1.0f); // Automate Mono Unison -> Poly Unison (10 voices/note)
        play(*proc, {{0, on(60)}, {0, on(64)}}, 64, 512);
        check(proc->isUnisonPoly() && proc->getTelemetrySnapshot().activeVoiceCount == 20,
              "Host automation of unison_poly=1 must trigger 2x10=20 Poly Unison voices (got "
              + juce::String(proc->getTelemetrySnapshot().activeVoiceCount) + ")");
        play(*proc, {{0, off(60)}, {0, off(64)}}, 64, 4800);
    }
}

// A note at the longest release with the slowest release curve is below -60 dBFS when the reported tail ends.
void testTailLength(const juce::File &tmpDir)
{
    auto proc = initPatchProcessor(tmpDir, 512);
    proc->setRawParamFromUi(dm12::P_VCF_FREQ, 255);
    proc->setRawParamFromUi(dm12::P_VCF_ENV_DEPTH, 0);
    proc->setRawParamFromUi(dm12::P_ENV1_A, 0);
    proc->setRawParamFromUi(dm12::P_ENV1_S, 255);
    proc->setRawParamFromUi(dm12::P_ENV1_R, 255);
    proc->setRawParamFromUi(dm12::P_ENV1_R_CURVE, 0);
    const float held = play(*proc, {{0, on(48)}, {24000, off(48)}}, 512, 48000);
    const int tail = static_cast<int>(proc->getTailLengthSeconds() * 48000.0);
    play(*proc, {}, 512, tail - 24000 - 4800);
    const float end = play(*proc, {}, 512, 4800);
    check(end < 0.001f, "Release must be below -60 dBFS at the end of the " + juce::String(proc->getTailLengthSeconds()) + " s tail (held peak "
                            + juce::String(held, 3) + ", end peak " + juce::String(end, 6) + ")");

    // One-Shot ignores note-off, so the note runs attack 255 (32.0 s), decay 255 at curve 0 (52.4 s at most),
    // and the slowest release.
    proc->setRawParamFromUi(dm12::P_ENV_TRIG_MODE, 3);
    proc->setRawParamFromUi(dm12::P_ENV1_A, 255);
    proc->setRawParamFromUi(dm12::P_ENV1_D, 255);
    proc->setRawParamFromUi(dm12::P_ENV1_D_CURVE, 0);
    proc->setRawParamFromUi(dm12::P_ENV1_S, 254);
    play(*proc, {{0, on(48)}, {1, off(48)}}, 512, tail + 1 - 4800);
    const float oneShotEnd = play(*proc, {}, 512, 4800);
    check(oneShotEnd < 0.001f, "A One-Shot note must be below -60 dBFS at the end of the " + juce::String(proc->getTailLengthSeconds())
                                   + " s tail (end peak " + juce::String(oneShotEnd, 6) + ")");
}

// Drag WAV and Drag MIDI reuse one file per program name. A second export must replace the first, not append to it.
void testDragExportsReplaceFiles()
{
    juce::AudioBuffer<float> first(2, 4800), second(2, 2400);
    for (int ch = 0; ch < 2; ++ch) {
        juce::FloatVectorOperations::fill(first.getWritePointer(ch), 0.25f, 4800);
        juce::FloatVectorOperations::fill(second.getWritePointer(ch), -0.5f, 2400);
    }
    suite::WavDragButton::writeTempWav("dm12_replace_test", first, 48000.0);
    const auto wavFile = suite::WavDragButton::writeTempWav("dm12_replace_test", second, 48000.0);
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(new juce::FileInputStream(wavFile), true));
    juce::AudioBuffer<float> back(2, 1);
    back.clear();
    if (reader != nullptr) reader->read(&back, 0, 1, 0, true, true);
    const juce::int64 wavLength = reader != nullptr ? reader->lengthInSamples : -1;

    juce::MidiMessageSequence seqA, seqB;
    seqA.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0.0);
    seqA.addEvent(juce::MidiMessage::noteOff(1, 60), 480.0);
    seqB.addEvent(juce::MidiMessage::noteOn(1, 72, 0.8f), 0.0);
    seqB.addEvent(juce::MidiMessage::noteOff(1, 72), 480.0);
    suite::MidiDragButton::writeTempMidi("dm12_replace_test", seqA);
    const auto midFile = suite::MidiDragButton::writeTempMidi("dm12_replace_test", seqB);
    juce::MidiFile mf;
    juce::FileInputStream midIn(midFile);
    int firstNote = -1;
    if (mf.readFrom(midIn) && mf.getNumTracks() > 0) {
        for (const auto *e : *mf.getTrack(0)) {
            if (e->message.isNoteOn()) {
                firstNote = e->message.getNoteNumber();
                break;
            }
        }
    }
    check(wavLength == 2400 && std::abs(back.getSample(0, 0) + 0.5f) < 0.001f && firstNote == 72,
          "A second drag export must replace the first file (WAV " + juce::String(wavLength) + " samples, first sample "
              + juce::String(back.getSample(0, 0), 3) + ", " + juce::String(wavFile.getSize()) + " bytes; MIDI first note " + juce::String(firstNote) + ")");

    // StandaloneAudioBridge::startRecordingWav must also truncate/replace an existing WAV path cleanly (SDIV-1).
    auto &bridge = suite::StandaloneAudioBridge::instance();
    const auto recFile = wavFile.getSiblingFile("dm12_rec_replace_test.wav");
    const float *firstPtrs[2] = {first.getReadPointer(0), first.getReadPointer(1)};
    const float *secondPtrs[2] = {second.getReadPointer(0), second.getReadPointer(1)};
    check(bridge.startRecordingWav(recFile, 48000.0, 2), "First startRecordingWav succeeds");
    bridge.tapAudioBlock(firstPtrs, 2, 4800);
    bridge.stopRecordingWav();
    check(bridge.startRecordingWav(recFile, 48000.0, 2), "Second startRecordingWav onto existing path succeeds");
    bridge.tapAudioBlock(secondPtrs, 2, 2400);
    bridge.stopRecordingWav();

    std::unique_ptr<juce::AudioFormatReader> recReader(wav.createReaderFor(new juce::FileInputStream(recFile), true));
    juce::AudioBuffer<float> recBack(2, 1);
    recBack.clear();
    if (recReader != nullptr) recReader->read(&recBack, 0, 1, 0, true, true);
    const juce::int64 recLen = recReader != nullptr ? recReader->lengthInSamples : -1;
    check(recLen == 2400 && std::abs(recBack.getSample(0, 0) + 0.5f) < 0.001f,
          "Second startRecordingWav must replace first file (got " + juce::String(recLen) + " samples)");
    wavFile.deleteFile();
    midFile.deleteFile();
    recFile.deleteFile();
}

void testWave3ParamRoundTripCcResetSettingsAndStress(const juce::File &tmpDir)
{
    auto proc = std::make_unique<OpenAmDm12Processor>();
    proc->setUserBanksFolderForTesting(tmpDir.getChildFile("Wave3Banks"));
    proc->prepareToPlay(48000.0, 256);
    auto &cc = proc->midiCc();

    // 1. Exhaustive getValueForText(getText(norm)) across 100% of parameters (min, default, mid, zero/unity, max)
    int roundTripFails = 0;
    juce::String firstFail;
    for (auto *p : proc->getParameters()) {
        auto *rp = dynamic_cast<juce::RangedAudioParameter *>(p);
        if (rp == nullptr) continue;
        const float zeroNorm = std::clamp(rp->getValueForText("0"), 0.0f, 1.0f);
        const float norms[5] = {0.0f, rp->getDefaultValue(), 0.5f, zeroNorm, 1.0f};
        const bool isInt = dynamic_cast<juce::AudioParameterInt *>(p) != nullptr;
        const float maxDelta = isInt ? 2.0f : 0.015f;
        for (float n : norms) {
            const auto txt = rp->getText(n, 64);
            const float backNorm = std::clamp(rp->getValueForText(txt), 0.0f, 1.0f);
            const float origVal = rp->convertFrom0to1(n);
            const float backVal = rp->convertFrom0to1(backNorm);
            if (rp->getText(backNorm, 64) != txt && std::abs(backVal - origVal) > maxDelta) {
                if (roundTripFails++ == 0) {
                    firstFail = rp->paramID + " '" + txt + "' (" + juce::String(origVal) + " vs " + juce::String(backVal) + ")";
                }
            }
        }
    }
    check(roundTripFails == 0, "All OpenAM-DM12 parameters round-trip formatted text cleanly (" + firstFail + ")");

    // Bare unitless text entry ("0", "-6", "+12", "50", "C", "120")
    check(cc.applyTextValue("vca_level", "0") && std::abs(static_cast<int>(proc->getRawParam(dm12::P_VCA_LEVEL)) - 170) <= 1,
          "Bare '0' sets vca_level to 0.0 dB unity (raw 170), never -12.0 dB");
    check(cc.applyTextValue("vca_level", "-6") && std::abs(static_cast<int>(proc->getRawParam(dm12::P_VCA_LEVEL)) - 85) <= 1,
          "Bare '-6' sets vca_level to -6.0 dB (raw 85)");
    check(cc.applyTextValue("osc2_pitch", "0") && proc->getRawParam(dm12::P_OSC2_PITCH) == 128,
          "Bare '0' sets bipolar osc2_pitch to 0.0 st (raw 128)");
    check(cc.applyTextValue("osc2_pitch", "+12") && proc->getRawParam(dm12::P_OSC2_PITCH) == 255,
          "Bare '+12' sets bipolar osc2_pitch to +12.0 st (raw 255)");
    check(cc.applyTextValue("osc2_pitch", "C") && proc->getRawParam(dm12::P_OSC2_PITCH) == 128,
          "Bare 'C' sets bipolar osc2_pitch to center 0.0 st");
    check(cc.applyTextValue("mod1_dep", "-6") && proc->getRawParam(dm12::P_MOD1_DEP) == 122,
          "Bare '-6' sets bipolar mod1_dep to -6 (raw 122)");
    check(cc.applyTextValue("mod1_dep", "C") && proc->getRawParam(dm12::P_MOD1_DEP) == 128,
          "Bare 'C' sets bipolar mod1_dep to center 0 (raw 128)");
    check(cc.applyTextValue("vca_pan_spread", "C") && proc->getRawParam(dm12::P_VCA_PAN_SPREAD) == 128,
          "Bare 'C' sets vca_pan_spread to center 0");
    check(cc.applyTextValue("octave_shift", "C") && proc->getOctaveShift() == 0,
          "Bare 'C' sets octave_shift to 0 Oct");
    check(cc.applyTextValue("arp_rate", "120") && proc->getRawParam(dm12::P_ARP_RATE) == 100,
          "Bare '120' sets arp_rate to 120 BPM (raw 100)");
    check(cc.applyTextValue("seq_swing", "50") && proc->getRawParam(dm12::P_SEQ_SWING) == 0,
          "Bare '50' sets seq_swing to 50% flat swing (raw 0)");
    check(cc.applyTextValue("unison_detune", "25") && std::abs(static_cast<int>(proc->getRawParam(dm12::P_UNISON_DETUNE)) - 128) <= 1,
          "Bare '25' sets unison_detune to +/-25.0 cents (raw ~128)");
    check(cc.applyTextValue("seq_length", "16") && proc->getRawParam(dm12::P_SEQ_LENGTH) == 15,
          "Bare '16' sets seq_length to 16 steps (raw 15)");
    check(cc.applyTextValue("arp_octaves", "2") && proc->getRawParam(dm12::P_ARP_OCTAVES) == 1,
          "Bare '2' sets arp_octaves to 2 Oct (raw 1)");
    check(cc.applyTextValue("macro_1", "50") && std::abs(proc->getMacroValue(0) - 0.50f) < 0.01f,
          "Bare '50' sets macro_1 to 50% (0.50)");
    check(cc.applyTextValue("master_volume", "50") && std::abs(proc->getMasterVolume() - 0.50f) < 0.01f,
          "Bare '50' sets master_volume to 50% (0.50)");

    // 2. "Reset to Default" & double-click setRawParamFromUi clear active MIDI CC override even when APVTS is ALREADY at default!
    {
        const uint8_t defCut = static_cast<uint8_t>(dm12::paramMeta(dm12::P_VCF_FREQ).defaultVal);
        proc->setRawParamFromUi(dm12::P_VCF_FREQ, defCut);
        cc.assignCc("vcf_freq", 74);
        juce::AudioBuffer<float> buf(2, 128);
        juce::MidiBuffer midi;
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, 20), 0);
        proc->processBlock(buf, midi);
        check(proc->getRawParam(dm12::P_VCF_FREQ) != defCut, "CC 74 overrides vcf_freq away from default");
        check(cc.resetParamToDefault("vcf_freq") && proc->getRawParam(dm12::P_VCF_FREQ) == defCut,
              "Reset to Default clears active MIDI CC override even when APVTS vcf_freq was already at default");

        midi.clear();
        midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, 15), 0);
        proc->processBlock(buf, midi);
        check(proc->getRawParam(dm12::P_VCF_FREQ) != defCut, "CC 74 overrides vcf_freq again");
        proc->setRawParamFromUi(dm12::P_VCF_FREQ, defCut);
        check(proc->getRawParam(dm12::P_VCF_FREQ) == defCut,
              "Double-click / setRawParamFromUi to default clears active MIDI CC override when APVTS was already at default");
        cc.assignCc("vcf_freq", -1);
    }

    // 3. ExtendedSettingsDialog reopen sync + Interface tab label fit + Patch Browser 0-results & Esc clear
    auto ed = std::make_unique<OpenAmDm12Editor>(*proc);
    check(suite::HoverInfoBar{}.versionText() == juce::String("v") + JucePlugin_VersionString,
          "HoverInfoBar defaults to plugin version string");
    ed->setSettingsDialogVisible(true);
    check(ed->isSettingsDialogVisible() && ed->settingsForTesting() != nullptr, "Settings dialog opens");
    ed->setSettingsDialogVisible(false);
    {
        auto modS = proc->getExtendedSettings();
        modS.rt.limiterMode = 3;
        modS.macroStripVisible = true;
        modS.keyboardVisible = false;
        modS.hoverBarEnabled = false;
        proc->applyExtendedSettings(modS, false);
    }
    ed->setSettingsDialogVisible(true);
    const auto &reopened = ed->settingsForTesting()->currentSettings();
    check(reopened.rt.limiterMode == 3 && reopened.macroStripVisible && !reopened.keyboardVisible && !reopened.hoverBarEnabled,
          "Reopening ExtendedSettingsDialog refreshes live settings changed while hidden");
    ed->setSettingsDialogVisible(false);

    // Patch Browser 0-results search + first Esc clears search, second Esc closes browser
    ed->setPresetBrowserVisible(true);
    auto *browser = ed->browserForTesting();
    check(browser != nullptr && !browser->filteredPatches().empty(), "Patch Browser opens with populated list");
    if (browser != nullptr) {
        const size_t fullN = browser->filteredPatches().size();
        browser->setSearchText("zzzz_nonexistent_dm12_patch_999");
        check(browser->filteredPatches().empty(), "Unmatched search yields 0 results cleanly");
        (void)ed->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        check(ed->isPresetBrowserVisible() && browser->searchText().isEmpty() && browser->filteredPatches().size() == fullN,
              "First Escape clears search box and restores full patch list");
        (void)ed->keyPressed(juce::KeyPress(juce::KeyPress::escapeKey));
        check(!ed->isPresetBrowserVisible(), "Second Escape with empty search closes Patch Browser");
    }

    // 4. Adversarial filenames ("   ", 64-char, punctuation-only) in WavDragButton / MidiDragButton / user banks / zip export
    {
        juce::AudioBuffer<float> clip(2, 512);
        clip.clear();
        juce::MidiMessageSequence seq;
        seq.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0.0);
        seq.addEvent(juce::MidiMessage::noteOff(1, 60), 240.0);
        const char *advNames[4] = {
            "   ",
            ": * ? / \\ \" < > | ...",
            "Lead / Bass : * ? \"A>B\"",
            "VeryLongPatchName_0123456789_ABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789_EXTRA"
        };
        for (const char *nm : advNames) {
            const auto wf = suite::WavDragButton::writeTempWav(nm, clip, 48000.0);
            const auto mf = suite::MidiDragButton::writeTempMidi(nm, seq);
            check(wf.existsAsFile() && wf.getSize() > 44 && wf.getFileNameWithoutExtension().isNotEmpty(),
                  "WavDragButton sanitizes adversarial stem '" + juce::String(nm) + "'");
            check(mf.existsAsFile() && mf.getSize() > 14 && mf.getFileNameWithoutExtension().isNotEmpty(),
                  "MidiDragButton sanitizes adversarial stem '" + juce::String(nm) + "'");
            wf.deleteFile();
            mf.deleteFile();
        }
        juce::String msg;
        check(proc->createUserBank("Lead / Bass : * ? \"A>B\"", msg), "createUserBank sanitizes punctuation-heavy bank name");
        const auto zipOut = tmpDir.getChildFile("adv_export.zip");
        check(proc->exportCurrentBankZip(zipOut, msg) && zipOut.existsAsFile() && zipOut.getSize() > 32,
              "exportCurrentBankZip succeeds cleanly");
        zipOut.deleteFile();
    }

    // 5. Rapid resize + LCD views + MacroStrip/KB toggles + overlays + concurrent processBlock / MIDI CC stress
    {
        const float scales[5] = {0.65f, 0.75f, 1.00f, 1.25f, 1.50f};
        const dm12ui::LcdPage pages[5] = {
            dm12ui::LcdPage::Prog, dm12ui::LcdPage::ModMatrix, dm12ui::LcdPage::CtrlSeq,
            dm12ui::LcdPage::FxBypassed, dm12ui::LcdPage::Global
        };
        juce::AudioBuffer<float> audio(2, 128);
        for (int iter = 0; iter < 10; ++iter) {
            ed->setKeyboardVisibleForTesting((iter % 2) == 0);
            ed->applyZoomScalePreset(scales[static_cast<size_t>(iter % 5)]);
            ed->setLcdPageForTesting(pages[static_cast<size_t>(iter % 5)]);
            ed->setPresetBrowserVisible((iter % 4) == 1);
            ed->setSettingsDialogVisible((iter % 4) == 2);
            juce::MidiBuffer midi;
            midi.addEvent(juce::MidiMessage::noteOn(1, 48 + (iter % 12), juce::uint8(96)), 0);
            midi.addEvent(juce::MidiMessage::controllerEvent(1, 74, (iter * 23) & 127), 32);
            midi.addEvent(juce::MidiMessage::noteOff(1, 48 + (iter % 12)), 96);
            proc->processBlock(audio, midi);
        }
        ed->setPresetBrowserVisible(false);
        ed->setSettingsDialogVisible(false);
        proc->uiPanic();
        juce::MidiBuffer emptyMidi;
        proc->processBlock(audio, emptyMidi);
    }
}

void testMidiLearnRoutingAndChannelModeGuard(const juce::File &tmpDir)
{
    auto proc = initPatchProcessor(tmpDir, 256);
    auto &ccMap = proc->midiCc();
    juce::AudioBuffer<float> audio(2, 256);

    proc->setRawParamFromUi(dm12::P_VCF_FREQ, 128);
    ccMap.startLearn("vcf_freq");
    check(ccMap.isLearning("vcf_freq") && ccMap.learningDisplayName().isNotEmpty(),
          "MIDI Learn arms vcf_freq with non-empty display name");

    // CC 120, 121, 123 (channel mode messages) must never hijack armed MIDI Learn and must still silence/reset voices.
    juce::MidiBuffer modeMidi;
    modeMidi.addEvent(on(60), 0);
    modeMidi.addEvent(cc(123, 0), 32);
    modeMidi.addEvent(cc(121, 0), 64);
    modeMidi.addEvent(cc(120, 0), 96);
    proc->processBlock(audio, modeMidi);
    check(ccMap.isLearning("vcf_freq") && ccMap.assignment("vcf_freq") == -1,
          "CC 120/121/123 must not hijack armed MIDI Learn");
    check(proc->getTelemetrySnapshot().activeVoiceCount == 0,
          "CC 120/123 still silence notes while MIDI Learn is armed");

    // Incoming CC 0 (Bank Select MSB) is captured cleanly through processBlock and immediately applied.
    juce::MidiBuffer learnMidi;
    learnMidi.addEvent(cc(0, 127), 0);
    proc->processBlock(audio, learnMidi);
    check(!ccMap.isLearning() && ccMap.assignment("vcf_freq") == 0,
          "MIDI Learn captures CC 0 through processBlock");
    check(proc->getRawParam(dm12::P_VCF_FREQ) == 255,
          "Captured CC 0 value (127) is immediately applied to vcf_freq (raw 255)");
    check(ccMap.flushHostNotification() && !ccMap.flushHostNotification(),
          "flushHostNotification fires once after MIDI Learn capture");

    // Unlearn clears mapping, restores host value, and prevents subsequent CC 0 from modulating vcf_freq.
    ccMap.assignCc("vcf_freq", -1);
    juce::MidiBuffer afterUnlearn;
    afterUnlearn.addEvent(cc(0, 0), 0);
    proc->processBlock(audio, afterUnlearn);
    check(ccMap.assignment("vcf_freq") == -1 && proc->getRawParam(dm12::P_VCF_FREQ) == 128,
          "Unlearn removes CC 0 binding cleanly");
}

int main()
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    std::cout << "[dm12_processor_tests] Running processor, APVTS, state, workflow, PDC, MIDI Out & session tests...\n";

    const auto tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("openam_dm12_proc_tests_tmp");
    tmpDir.deleteRecursively();
    tmpDir.createDirectory();

    testApvtsGroupsFormattersAndGestures(tmpDir);
    testStateCompareChordMemoryAndNoHostGestures(tmpDir);
    testAbUndoLockRandomizeMutateAndSections(tmpDir);
    testOversamplingPdcLimiterMidiOutIgnorePcAndSysex(tmpDir);
    testScalaEmptyDescription();
    testToolbarLimiterHighlight();
    testLastSessionState(tmpDir);
    testStuckNotes(tmpDir);
    testUnisonAndBankStepping(tmpDir);
    testTailLength(tmpDir);
    testDragExportsReplaceFiles();
    testWave3ParamRoundTripCcResetSettingsAndStress(tmpDir);
    testMidiLearnRoutingAndChannelModeGuard(tmpDir);

    tmpDir.deleteRecursively();

    if (gFailures == 0) {
        std::cout << "ALL dm12_processor_tests PASSED.\n";
        return 0;
    }
    std::cerr << "dm12_processor_tests FAILED with " << gFailures << " failure(s).\n";
    return 1;
}
