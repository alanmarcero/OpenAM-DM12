/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
// Headless deterministic UI renderer & automated layout/resize/compact/determinism/drag-drop/teardown verifier.
#include "PluginEditor.h"
#include "PluginProcessor.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <memory>

namespace {

int gFailures = 0;

void check(bool cond, const juce::String &msg)
{
    if (!cond) {
        std::cerr << "FAIL: " << msg.toStdString() << "\n";
        ++gFailures;
    }
}

juce::Image renderComponent(juce::Component &comp, float pixelScale = 1.0f)
{
    const int w = std::max(1, static_cast<int>(std::lround(static_cast<float>(comp.getWidth()) * pixelScale)));
    const int h = std::max(1, static_cast<int>(std::lround(static_cast<float>(comp.getHeight()) * pixelScale)));
    juce::Image img(juce::Image::ARGB, w, h, true, juce::SoftwareImageType());
    {
        juce::Graphics g(img);
        g.addTransform(juce::AffineTransform::scale(pixelScale));
        comp.paintEntireComponent(g, false);
    }
    return img;
}

bool saveImagePng(const juce::Image &img, const juce::File &outFile)
{
    outFile.getParentDirectory().createDirectory();
    outFile.deleteFile();
    juce::FileOutputStream fos(outFile);
    if (!fos.openedOk()) {
        return false;
    }
    juce::PNGImageFormat png;
    return png.writeImageToStream(img, fos);
}

bool imagesBitEqual(const juce::Image &a, const juce::Image &b)
{
    if (a.getWidth() != b.getWidth() || a.getHeight() != b.getHeight()) {
        return false;
    }
    juce::Image::BitmapData da(a, juce::Image::BitmapData::readOnly);
    juce::Image::BitmapData db(b, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < a.getHeight(); ++y) {
        for (int x = 0; x < a.getWidth(); ++x) {
            if (da.getPixelColour(x, y) != db.getPixelColour(x, y)) {
                return false;
            }
        }
    }
    return true;
}

dm12::Telemetry makeDemoTelemetry()
{
    dm12::Telemetry t;
    t.activeVoiceCount = 12;
    t.lfo1Phase = 0.22f;
    t.lfo2Phase = 0.61f;
    t.lfo1Value = 0.72f;
    t.lfo2Value = -0.35f;
    t.env1Level = 0.85f;
    t.env2Level = 0.64f;
    t.env3Level = 0.42f;
    t.seqCurrentStep = 5;
    t.seqValue = 0.52f;
    t.arpCurrentStep = 3;
    t.arpRunning = true;
    t.pitchWheel = 0.0f;
    t.modWheel = 0.35f;
    t.peakL = 0.62f;
    t.peakR = 0.58f;
    t.effectiveBpm = 120;
    t.scopeActive = true;
    for (int i = 0; i < dm12::SCOPE_POINTS; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(dm12::SCOPE_POINTS - 1);
        const float p = std::fmod(u * 2.0f, 1.0f);
        const float saw = 1.0f - std::exp(-p * 18.0f) * std::cos(p * 18.849556f) * 0.22f - 2.0f * p;
        const float sub = (p < 0.5f) ? 0.35f : -0.35f;
        t.scopeWave[static_cast<size_t>(i)] = std::clamp(-(saw * 0.62f + sub), -0.92f, 0.92f);
    }
    for (int i = 0; i < 6; ++i) {
        t.voiceLevels[static_cast<size_t>(i)] = 0.92f - static_cast<float>(i) * 0.08f;
    }
    for (int i = 12; i < 18; ++i) {
        t.voiceLevels[static_cast<size_t>(i)] = 0.76f;
    }
    return t;
}

void runUiVerification(const juce::File &tmpDir, const juce::File &optionalSyxFile)
{
    OpenAmDm12Processor proc;
    proc.setUserBanksFolderForTesting(tmpDir.getChildFile("UserBanks"));
    proc.prepareToPlay(48000.0, 256);

    // 1. Bundled factory banks loaded (5 x 128 = 640 slots)
    check(proc.getNumBanks() == 5, "Expected 5 embedded factory banks");
    for (int b = 0; b < 5; ++b) {
        check(proc.getBankSize(b) == 128, "Factory bank " + juce::String(b) + " must contain 128 patches");
    }

    auto ed = std::make_unique<OpenAmDm12Editor>(proc);
    {
        const auto &children = ed->getChildren();
        const auto hoverIt = std::find_if(children.begin(), children.end(), [](const juce::Component *c) {
            return dynamic_cast<const suite::HoverInfoBar *>(c) != nullptr;
        });
        check(hoverIt != children.end(), "Editor must contain HoverInfoBar");
        if (hoverIt != children.end()) {
            const auto *hoverBar = dynamic_cast<const suite::HoverInfoBar *>(*hoverIt);
            const juce::String expectedVersion = juce::String("v") + JucePlugin_VersionString;
            check(hoverBar->versionText() == expectedVersion,
                  "HoverInfoBar version text mismatch: got '" + hoverBar->versionText()
                      + "', expected '" + expectedVersion + "'");
        }
    }

    // 2. Expanded Mode (1600 x 670) layout + resize invariants across 65%, 100%, 150%
    ed->setKeyboardVisibleForTesting(true);
    for (const float sc : {0.65f, 1.00f, 1.50f}) {
        ed->applyZoomScalePreset(sc);
        juce::String layoutRep;
        check(ed->verifyLayoutInvariants(layoutRep),
              "Expanded layout invariant failure at scale " + juce::String(sc) + ":\n" + layoutRep);
        const auto img = renderComponent(*ed, 1.0f);
        check(img.getWidth() == ed->getWidth() && img.getHeight() == ed->getHeight(),
              "Expanded resize render mismatch at scale " + juce::String(sc));
    }

    // 3. Compact / Collapsed Keyboard Mode (1600 x 386) layout + resize invariants across 65%, 100%, 150%
    ed->setKeyboardVisibleForTesting(false);
    for (const float sc : {0.65f, 1.00f, 1.50f}) {
        ed->applyZoomScalePreset(sc);
        juce::String layoutRep;
        check(ed->verifyLayoutInvariants(layoutRep),
              "Compact layout invariant failure at scale " + juce::String(sc) + ":\n" + layoutRep);
        const auto img = renderComponent(*ed, 1.0f);
        check(img.getWidth() == ed->getWidth() && img.getHeight() == ed->getHeight(),
              "Compact resize render mismatch at scale " + juce::String(sc));
    }

    ed->setKeyboardVisibleForTesting(true);
    ed->applyZoomScalePreset(1.00f);

    // 3b. All UI themes, MacroStrip toggle, and secondary LCD pages render cleanly without layout overlap
    for (const auto theme : {suite::UiTheme::Original, suite::UiTheme::DarkGraphite, suite::UiTheme::HighContrast}) {
        auto s = proc.getExtendedSettings();
        s.theme = theme;
        s.macroStripVisible = true;
        proc.applyExtendedSettings(s, false);
        ed->setKeyboardVisibleForTesting(true);
        juce::String repExp;
        check(ed->verifyLayoutInvariants(repExp), "Theme/MacroStrip expanded layout invariant failed:\n" + repExp);
        (void)renderComponent(*ed, 1.0f);

        ed->setKeyboardVisibleForTesting(false);
        juce::String repCmp;
        check(ed->verifyLayoutInvariants(repCmp), "Theme/MacroStrip compact layout invariant failed:\n" + repCmp);
        (void)renderComponent(*ed, 1.0f);
    }
    {
        auto s = proc.getExtendedSettings();
        s.theme = suite::UiTheme::Original;
        s.macroStripVisible = false;
        proc.applyExtendedSettings(s, false);
        ed->setKeyboardVisibleForTesting(true);
    }
    for (const auto pg : {dm12ui::LcdPage::PolyEdit, dm12ui::LcdPage::EnvEdit, dm12ui::LcdPage::ArpEdit,
                          dm12ui::LcdPage::Global, dm12ui::LcdPage::Compare, dm12ui::LcdPage::Write,
                          dm12ui::LcdPage::FxBypassed}) {
        ed->setLcdPageForTesting(pg);
        (void)renderComponent(*ed, 1.0f);
    }
    ed->setLcdPageForTesting(dm12ui::LcdPage::Prog);

    // 4. Pixel determinism check across two independent full renders
    ed->setSyntheticTelemetryForTesting(makeDemoTelemetry());
    const auto render1 = renderComponent(*ed, 1.0f);
    const auto render2 = renderComponent(*ed, 1.0f);
    check(imagesBitEqual(render1, render2), "Two consecutive renders at identical state must be bit-identical");

    // 5. Drag-and-drop .syx bank + Scala .scl tuning import check
    juce::File dropFile = optionalSyxFile;
    if (!dropFile.existsAsFile()) {
        dropFile = tmpDir.getChildFile("DropTestBank.syx");
        juce::String expMsg;
        check(proc.exportCurrentBankSyx(dropFile, expMsg), "Export bank for drag-drop test failed: " + expMsg);
    }
    const int banksBeforeDrop = proc.getNumBanks();
    check(ed->isInterestedInFileDrag({dropFile.getFullPathName()}), "Editor must accept .syx drag");
    ed->filesDropped({dropFile.getFullPathName()}, 400, 200);
    check(proc.getNumBanks() == banksBeforeDrop + 1, "Dropping .syx file must register imported user bank");

    const auto sclFile = tmpDir.getChildFile("just.scl");
    sclFile.replaceWithText("! just.scl\n5-limit Just\n 12\n!\n 16/15\n 9/8\n 6/5\n 5/4\n 4/3\n 45/32\n 3/2\n 8/5\n 5/3\n 9/5\n 15/8\n 2/1\n");
    check(ed->isInterestedInFileDrag({sclFile.getFullPathName()}), "Editor must accept .scl drag");
    ed->filesDropped({sclFile.getFullPathName()}, 400, 200);

    // 6. Full state round-trip (DAW recall)
    proc.selectBankAndSlot(0, 14);
    proc.setRawParamFromUi(dm12::P_VCF_FREQ, 137);
    proc.setRawParamFromUi(dm12::P_VCF_RES, 188);
    proc.setOctaveShiftFromUi(1);
    juce::MemoryBlock stateBlob;
    proc.getStateInformation(stateBlob);

    OpenAmDm12Processor proc2;
    proc2.setUserBanksFolderForTesting(tmpDir.getChildFile("UserBanks"));
    proc2.setStateInformation(stateBlob.getData(), static_cast<int>(stateBlob.getSize()));
    check(proc2.getRawParam(dm12::P_VCF_FREQ) == 137, "State round-trip VCF Freq failed");
    check(proc2.getRawParam(dm12::P_VCF_RES) == 188, "State round-trip VCF Res failed");
    check(proc2.getOctaveShift() == 1, "State round-trip Octave Shift failed");

    // 7. Interactive teardown & Wave 2 browser/QWERTY/audition/lock safety checks!
    proc.uiPanic();
    proc.setRawParamFromUi(dm12::P_ENV1_R, 0);
    for (int blk = 0; blk < 4; ++blk) {
        juce::AudioBuffer<float> warmBuf(2, 256);
        juce::MidiBuffer warmMidi;
        proc.processBlock(warmBuf, warmMidi);
    }
    ed->setPresetBrowserVisible(true);
    check(ed->isPresetBrowserVisible(), "Browser overlay should open cleanly");
    (void)ed->keyPressed(juce::KeyPress('q'));
    {
        juce::AudioBuffer<float> qwBuf(2, 256);
        juce::MidiBuffer qwMidi;
        proc.processBlock(qwBuf, qwMidi);
    }
    check(proc.getTelemetrySnapshot().activeVoiceCount == 0,
          "QWERTY keyPressed while Patch Browser is visible must trigger zero synth voices");

    proc.triggerAutoAudition(true);
    {
        juce::AudioBuffer<float> audBuf(2, 256);
        juce::MidiBuffer audMidi;
        proc.processBlock(audBuf, audMidi);
    }
    check(proc.getTelemetrySnapshot().activeVoiceCount > 0,
          "Auto-audition should trigger active synth voice(s)");
    ed->setPresetBrowserVisible(false);
    for (int blk = 0; blk < 6; ++blk) {
        juce::AudioBuffer<float> relBuf(2, 256);
        juce::MidiBuffer relMidi;
        proc.processBlock(relBuf, relMidi);
    }
    check(proc.getTelemetrySnapshot().activeVoiceCount == 0,
          "Closing Patch Browser must stop auto-audition notes cleanly");

    // Locked direct unison controls still accept intentional manual UI edits while locking against preset/CC
    proc.midiCc().setLocked(OpenAmDm12Processor::kUnisonVoicesId, true);
    proc.setUnisonVoicesFromUi(8);
    check(proc.getUnisonVoices() == 8, "Locked Unison Voices still accepts intentional direct UI edit");
    proc.midiCc().setLocked(OpenAmDm12Processor::kUnisonVoicesId, false);

    ed->setPresetBrowserVisible(true);
    proc.triggerAutoAudition(true);
    (void)renderComponent(*ed, 1.0f);
    ed->setSettingsDialogVisible(true);
    check(ed->isSettingsDialogVisible(), "Settings modal should open cleanly");
    (void)renderComponent(*ed, 1.0f);
    ed.reset();

    // Verify processor continues processing audio cleanly after editor teardown with zero stuck audition notes
    juce::AudioBuffer<float> audio(2, 256);
    juce::MidiBuffer midi;
    for (int blk = 0; blk < 6; ++blk) {
        proc.processBlock(audio, midi);
    }
    check(proc.getTelemetrySnapshot().activeVoiceCount == 0,
          "Editor teardown mid-audition must release all audition voices");
    check(std::abs(proc.getTelemetrySnapshot().pitchWheel) < 0.05f,
          "Teardown must keep pitch wheel centered safely");

    // The A>B label must fit its toolbar button in Verdana, the Windows default font.
    {
        suite::SuiteToolbar bar(suite::SuiteToolbar::Callbacks{});
        bar.setSize(1600, suite::SuiteToolbar::kBarHeight);
        juce::TextButton *abCopy = nullptr;
        for (auto *child : bar.getChildren()) {
            if (auto *b = dynamic_cast<juce::TextButton *>(child); b != nullptr && b->getTitle() == "Copy A/B") abCopy = b;
        }
        check(abCopy != nullptr, "Toolbar has a Copy A/B button");
        if (abCopy != nullptr) {
            // Same font, indents and 0.7 minimum squash as LookAndFeel_V2::drawButtonText.
            const float fontH = std::min(16.0f, static_cast<float>(abCopy->getHeight()) * 0.6f);
            const int indent = std::min(juce::roundToInt(fontH * 0.6f), 2 + std::min(abCopy->getWidth(), abCopy->getHeight()) / 4);
            const float need = juce::GlyphArrangement::getStringWidth(juce::Font(juce::FontOptions("Verdana", fontH, juce::Font::plain)), "A>B") * 0.7f;
            const int room = abCopy->getWidth() - 2 * indent;
            check(need <= static_cast<float>(room), "Toolbar A>B label needs " + juce::String(need, 1) + " px, button has " + juce::String(room) + " px");
        }
    }
}

void renderScreenshots(const juce::File &outDir, const juce::File &tmpDir)
{
    OpenAmDm12Processor proc;
    proc.setUserBanksFolderForTesting(tmpDir.getChildFile("ShotBanks"));
    proc.prepareToPlay(48000.0, 256);

    OpenAmDm12Editor ed(proc);
    ed.setKeyboardVisibleForTesting(true);
    ed.applyZoomScalePreset(1.00f);
    ed.setSyntheticTelemetryForTesting(makeDemoTelemetry());

    // 1. preview.png: Flagship DeepMind 12 front panel + docked SuiteToolbar + HoverInfoBar
    proc.selectBankAndSlot(0, 0);
    proc.setRawParamFromUi(dm12::P_UNISON_DETUNE, 54);
    ed.setLcdPageForTesting(dm12ui::LcdPage::Prog);
    ed.setPresetBrowserVisible(false);
    ed.setSettingsDialogVisible(false);
    check(saveImagePng(renderComponent(ed, 1.0f), outDir.getChildFile("preview.png")), "Save preview.png");

    // 2. mod-matrix.png: Interactive 8-slot Modulation Matrix in LCD + Modular patch
    proc.selectBankAndSlot(1, 111); // "Meta-Mod Matrix"
    ed.setLcdPageForTesting(dm12ui::LcdPage::ModMatrix);
    ed.setPresetBrowserVisible(false);
    check(saveImagePng(renderComponent(ed, 1.0f), outDir.getChildFile("mod-matrix.png")), "Save mod-matrix.png");

    // 3. arp-seq.png: Interactive 32-step Control Sequencer + Arp/Curves lit
    proc.selectBankAndSlot(1, 83); // "Skip Step Groove"
    ed.setLcdPageForTesting(dm12ui::LcdPage::CtrlSeq);
    ed.setEnvCurvesModeForTesting(true);
    ed.setPresetBrowserVisible(false);
    check(saveImagePng(renderComponent(ed, 1.0f), outDir.getChildFile("arp-seq.png")), "Save arp-seq.png");

    // 4. preset-browser.png: Full 3-pane Patch & .syx Bank Browser overlay
    proc.selectBankAndSlot(0, 0);
    ed.setEnvCurvesModeForTesting(false);
    ed.setLcdPageForTesting(dm12ui::LcdPage::Prog);
    ed.setPresetBrowserVisible(true);
    check(saveImagePng(renderComponent(ed, 1.0f), outDir.getChildFile("preset-browser.png")), "Save preset-browser.png");
    ed.setPresetBrowserVisible(false);

    if (outDir.getFileName() != "screenshots") {
        // 5. fx-page.png: FX LCD page view
        ed.setLcdPageForTesting(dm12ui::LcdPage::FxBypassed);
        check(saveImagePng(renderComponent(ed, 1.0f), outDir.getChildFile("fx-page.png")), "Save fx-page.png");

        // 6. scale-075.png: 0.75x UI scale legibility & layout render
        ed.setLcdPageForTesting(dm12ui::LcdPage::Prog);
        ed.applyZoomScalePreset(0.75f);
        check(saveImagePng(renderComponent(ed, 1.0f), outDir.getChildFile("scale-075.png")), "Save scale-075.png");
        ed.applyZoomScalePreset(1.00f);
    }
}

} // namespace

int main(int argc, char **argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;

    bool doVerify = false;
    bool doShots = false;
    juce::File outDir = juce::File::getCurrentWorkingDirectory().getChildFile("docs/screenshots");
    juce::File syxArg;

    for (int i = 1; i < argc; ++i) {
        const juce::String arg(argv[i]);
        if (arg == "--verify-ui") {
            doVerify = true;
        } else if (arg == "--render-screenshots") {
            doShots = true;
        } else if (arg == "--out-dir" && i + 1 < argc) {
            outDir = juce::File(argv[++i]);
        } else if (arg == "--syx" && i + 1 < argc) {
            syxArg = juce::File(argv[++i]);
        }
    }
    if (!doVerify && !doShots) {
        doVerify = true;
        doShots = true;
    }

    const juce::File tmpDir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                  .getChildFile("openam_dm12_shot_tmp");
    tmpDir.deleteRecursively();
    tmpDir.createDirectory();

    if (doVerify) {
        std::cout << "[OpenAMDM12Shot] Running UI/layout/compact/resize/determinism/drop/teardown verification...\n";
        runUiVerification(tmpDir, syxArg);
    }
    if (doShots) {
        std::cout << "[OpenAMDM12Shot] Rendering deterministic PNG screenshots to "
                  << outDir.getFullPathName() << "...\n";
        renderScreenshots(outDir, tmpDir);
    }

    tmpDir.deleteRecursively();

    if (gFailures == 0) {
        std::cout << "ALL OpenAMDM12Shot checks PASSED.\n";
        return 0;
    }
    std::cerr << "OpenAMDM12Shot FAILED with " << gFailures << " failure(s).\n";
    return 1;
}
