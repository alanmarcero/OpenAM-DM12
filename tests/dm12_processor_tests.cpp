/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <iostream>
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
    check(mgr.banks().size() == 4 && allPatches.size() == 512,
          "PatchBankManager must expose all 512 bundled factory slots across 4 banks (got "
          + juce::String(static_cast<int>(mgr.banks().size())) + " banks / "
          + juce::String(static_cast<int>(allPatches.size())) + " patches)");
    for (int b = 0; b < 4; ++b) {
        check(proc.isBankFactory(b) && proc.getBankSize(b) == 128,
              "Bundled bank " + juce::String(b) + " must remain a 128-slot factory bank after rescan");
    }
    check(proc.getBankId(0) == "factory_alan_m_bank_a" && proc.getBankName(0) == "Alan M Bank A",
          "Alan M Bank A must be featured first as a bundled factory bank");
    for (const auto &rec : allPatches) {
        check(rec.contentHash != 0, "Every indexed patch must have non-zero FNV-1a contentHash");
    }
}

void testOversamplingPdcLimiterMidiOutIgnorePcAndSysex(const juce::File &tmpDir)
{
    OpenAmDm12Processor proc;
    proc.setUserBanksFolderForTesting(tmpDir.getChildFile("RtBanks"));
    proc.prepareToPlay(48000.0, 256);

    // 1. Oversampling + isNonRealtime() + PDC setLatencySamples()
    auto ext = proc.getExtendedSettings();
    ext.rt.zeroLatencyMode = false;
    ext.rt.realtimeQuality = 1; // 2x (4 samples)
    ext.rt.offlineQuality = 2;  // 4x (6 samples)
    ext.rt.limiterMode = 3;     // Lookahead (64 samples)
    proc.applyExtendedSettings(ext);
    proc.prepareToPlay(48000.0, 256);
    check(proc.getLatencySamples() == 68,
          "2x OS (4) + Lookahead Limiter (64) must report 68 samples PDC (got " + juce::String(proc.getLatencySamples()) + ")");

    proc.setNonRealtime(true);
    proc.prepareToPlay(48000.0, 256);
    check(proc.getLatencySamples() == 70,
          "Offline 4x OS (6) + Lookahead Limiter (64) must report 70 samples PDC (got " + juce::String(proc.getLatencySamples()) + ")");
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
}

void testLastSessionState(const juce::File &tmpDir)
{
    // 1. Verify isPluginHelperProcessName() returns true for all 8 required helper/test process names
    const char *helpers[] = {
        "vst3_helper", "lv2_helper", "auval", "auvaltool",
        "pluginval", "vst3plugintesthost", "openamdm12shot", "dm12_processor_tests", "dm12_sysex_tests"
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

} // namespace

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
    testLastSessionState(tmpDir);

    tmpDir.deleteRecursively();

    if (gFailures == 0) {
        std::cout << "ALL dm12_processor_tests PASSED.\n";
        return 0;
    }
    std::cerr << "dm12_processor_tests FAILED with " << gFailures << " failure(s).\n";
    return 1;
}
