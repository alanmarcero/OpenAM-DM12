/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "PluginEditor.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace {

constexpr float kMinScale = 0.65f;
constexpr float kMaxScale = 1.50f;
constexpr float kDefaultScale = 0.85f; // 1360 x 527 fits comfortably on laptop displays

// Two-octave QWERTY computer keyboard map (lower row Z..M = C3..B3, upper row Q..U = C4..B4)
int qwertyCharToMidi(int keyChar) noexcept
{
    switch (keyChar) {
        // Lower octave C3..E4
        case 'z': case 'Z': return 48; // C3
        case 's': case 'S': return 49; // C#3
        case 'x': case 'X': return 50; // D3
        case 'd': case 'D': return 51; // D#3
        case 'c': case 'C': return 52; // E3
        case 'v': case 'V': return 53; // F3
        case 'g': case 'G': return 54; // F#3
        case 'b': case 'B': return 55; // G3
        case 'h': case 'H': return 56; // G#3
        case 'n': case 'N': return 57; // A3
        case 'j': case 'J': return 58; // A#3
        case 'm': case 'M': return 59; // B3
        case ',':           return 60; // C4
        // Upper octave C4..E5
        case 'q': case 'Q': return 60; // C4
        case '2':           return 61; // C#4
        case 'w': case 'W': return 62; // D4
        case '3':           return 63; // D#4
        case 'e': case 'E': return 64; // E4
        case 'r': case 'R': return 65; // F4
        case '5':           return 66; // F#4
        case 't': case 'T': return 67; // G4
        case '6':           return 68; // G#4
        case 'y': case 'Y': return 69; // A4
        case '7':           return 70; // A#4
        case 'u': case 'U': return 71; // B4
        case 'i': case 'I': return 72; // C5
        default:            return -1;
    }
}

juce::Rectangle<float> browserCardRect() noexcept
{
    return {150.0f, 52.0f, 1300.0f, 516.0f};
}

} // namespace

OpenAmDm12Editor::OpenAmDm12Editor(OpenAmDm12Processor &processor)
    : AudioProcessorEditor(&processor), processor_(processor)
{
    setWantsKeyboardFocus(true);
    setOpaque(true);
    chassisBg_ = dm12ui::buildChassisBackground();
    buildControls();

    const int initW = static_cast<int>(std::lround(dm12ui::PANEL_W * kDefaultScale));
    const int initH = static_cast<int>(std::lround(dm12ui::PANEL_H * kDefaultScale));
    setResizable(true, false);
    getConstrainer()->setFixedAspectRatio(static_cast<double>(dm12ui::PANEL_W) / static_cast<double>(dm12ui::PANEL_H));
    setResizeLimits(static_cast<int>(dm12ui::PANEL_W * kMinScale),
                    static_cast<int>(dm12ui::PANEL_H * kMinScale),
                    static_cast<int>(dm12ui::PANEL_W * kMaxScale),
                    static_cast<int>(dm12ui::PANEL_H * kMaxScale));
    setSize(initW, initH);

    startTimerHz(30);
}

OpenAmDm12Editor::~OpenAmDm12Editor()
{
    stopTimer();
    activeChooser_.reset();
    // Release any held UI notes/wheels cleanly on teardown
    if (activeMouseKeyMidi_ >= 0) {
        processor_.uiNoteOff(activeMouseKeyMidi_);
        activeMouseKeyMidi_ = -1;
    }
    if (uiPitchWheelPos_ != 0.0f) {
        processor_.uiPitchWheel(0.0f);
    }
    for (int m = 0; m < 128; ++m) {
        if (qwertyNotesDown_[static_cast<size_t>(m)]) {
            processor_.uiNoteOff(m);
            qwertyNotesDown_[static_cast<size_t>(m)] = false;
        }
    }
}

void OpenAmDm12Editor::buildControls()
{
    faders_.clear();
    buttons_.clear();

    auto addFader = [&](float cx, const char *l1, const char *l2, int paramOff,
                        int specialKind = 0, bool bipolar = false, float width = 22.0f,
                        bool leftNums = true, bool rightNums = false, bool compact = false) {
        FaderControl fc;
        fc.id = static_cast<int>(faders_.size());
        fc.label1 = l1;
        fc.label2 = l2;
        fc.trackRect = juce::Rectangle<float>(cx - width * 0.5f, 92.0f, width, 100.0f);
        fc.fixedParamOffset = paramOff;
        fc.specialKind = specialKind;
        fc.bipolarScale = bipolar;
        fc.showLeftNums = leftNums;
        fc.showRightNums = rightNums;
        fc.compactTicks = compact;
        faders_.push_back(fc);
    };

    auto addBtn = [&](BtnAction act, float cx, float cy, float w, float h,
                      dm12ui::LedColor col, const char *lblTop, const char *lblBot = "", int oscGlyph = 0) {
        ButtonControl bc;
        bc.action = act;
        bc.labelTop = lblTop;
        bc.labelBot = lblBot;
        bc.rect = juce::Rectangle<float>(cx - w * 0.5f, cy - h * 0.5f, w, h);
        bc.color = col;
        bc.oscGlyph = oscGlyph;
        buttons_.push_back(bc);
    };

    // 1. ARP / SEQ (x = 104..236)
    addFader(166.0f, "RATE", "",       dm12::P_ARP_RATE, 0, false, 22.0f, true,  false, false);
    addFader(208.0f, "GATE", "TIME",   dm12::P_ARP_GATE, 0, false, 22.0f, false, true,  false);
    addBtn(BtnAction::Chord,     125.0f, 108.0f, 24.0f, 18.0f, dm12ui::LedColor::Cyan,  "CHORD");
    addBtn(BtnAction::PolyChord, 125.0f, 162.0f, 24.0f, 18.0f, dm12ui::LedColor::Cyan,  "POLY CHORD");
    addBtn(BtnAction::ArpOnOff,  125.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "ON/OFF");
    addBtn(BtnAction::TapHold,   166.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Cyan,  "TAP/HOLD");
    addBtn(BtnAction::ArpEdit,   208.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "EDIT");

    // 2. LFO 1 (x = 236..330)
    addFader(262.0f, "RATE",  "",      dm12::P_LFO1_RATE,  0, false, 22.0f, true,  false, false);
    addFader(304.0f, "DELAY", "TIME",  dm12::P_LFO1_DELAY, 0, false, 22.0f, false, true,  false);
    addBtn(BtnAction::Lfo1Edit, 283.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "EDIT");

    // 3. LFO 2 (x = 388..480)
    addFader(412.0f, "RATE",  "",      dm12::P_LFO2_RATE,  0, false, 22.0f, true,  false, false);
    addFader(454.0f, "DELAY", "TIME",  dm12::P_LFO2_DELAY, 0, false, 22.0f, false, true,  false);
    addBtn(BtnAction::Lfo2Edit, 433.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "EDIT");

    // 4. OSC 1 & 2 + NOISE (x = 480..724)
    addFader(506.0f, "PITCH", "MOD",   dm12::P_OSC1_PMOD_DEPTH, 0, false, 20.0f, true,  false, true);
    addFader(542.0f, "PWM",   "",      dm12::P_OSC1_PWM_DEPTH,  0, false, 20.0f, false, false, true);
    addFader(578.0f, "PITCH", "MOD",   dm12::P_OSC2_PMOD_DEPTH, 0, false, 20.0f, false, false, true);
    addFader(610.0f, "TONE",  "MOD",   dm12::P_OSC2_TMOD_DEPTH, 0, false, 20.0f, false, false, true);
    addFader(642.0f, "PITCH", "",      dm12::P_OSC2_PITCH,      0, false, 20.0f, false, false, true);
    addFader(674.0f, "LEVEL", "",      dm12::P_OSC2_LEVEL,      0, false, 20.0f, false, false, true);
    addFader(704.0f, "NOISE", "LEVEL", dm12::P_NOISE_LEVEL,     0, false, 20.0f, false, true,  true);

    addBtn(BtnAction::Osc1Saw,   506.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "", "", 1);
    addBtn(BtnAction::Osc1Pulse, 542.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "", "", 2);
    addBtn(BtnAction::OscSync,   578.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "SYNC");
    addBtn(BtnAction::OscEdit,   642.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "EDIT");

    // 5. Center LCD menu row + D-pad + DATA ENTRY + MOD (x = 724..1040)
    addBtn(BtnAction::Prog,     744.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "PROG");
    addBtn(BtnAction::Fx,       777.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "FX");
    addBtn(BtnAction::Global,   810.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "GLOBAL");
    addBtn(BtnAction::Compare,  843.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "COMPARE");
    addBtn(BtnAction::Write,    876.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "WRITE");

    // 4-way D-pad framing Rotary Encoder at (944, 138)
    addBtn(BtnAction::BankUp,   944.0f,  92.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "BANK/UP");
    addBtn(BtnAction::BankDown, 944.0f, 184.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "", "BANK/DOWN");
    addBtn(BtnAction::MinusNo,  905.0f, 138.0f, 20.0f, 18.0f, dm12ui::LedColor::White, "-/NO");
    addBtn(BtnAction::PlusYes,  983.0f, 138.0f, 20.0f, 18.0f, dm12ui::LedColor::White, "+/YES");

    addFader(1020.0f, "DATA", "ENTRY", -1, 1, false, 20.0f, true, false, true);
    addBtn(BtnAction::Mod, 1020.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Cyan, "MOD");

    // 6. POLY (x = 1040..1088)
    addFader(1067.0f, "UNISON", "DETUNE", dm12::P_UNISON_DETUNE, 0, false, 20.0f, true, false, true);
    addBtn(BtnAction::PolyEdit, 1067.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "EDIT");

    // 7. VCF (x = 1088..1262)
    addFader(1112.0f, "FREQ", "", dm12::P_VCF_FREQ,      0, false, 20.0f, true,  false, true);
    addFader(1144.0f, "RES",  "", dm12::P_VCF_RES,       0, false, 20.0f, false, false, true);
    addFader(1176.0f, "ENV",  "", dm12::P_VCF_ENV_DEPTH, 0, false, 20.0f, false, false, true);
    addFader(1208.0f, "LFO",  "", dm12::P_VCF_LFO_DEPTH, 0, false, 20.0f, false, false, true);
    addFader(1240.0f, "KYBD", "", dm12::P_VCF_KYBD,      0, false, 20.0f, false, true,  true);
    addBtn(BtnAction::Vcf2Pole,  1112.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "2 POLE");
    addBtn(BtnAction::VcfEdit,   1144.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "EDIT");
    addBtn(BtnAction::VcfInvert, 1176.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "INVERT");

    // 8. VCA (x = 1262..1310)
    addFader(1289.0f, "LEVEL", "", dm12::P_VCA_LEVEL, 0, true, 20.0f, true, false, true);
    addBtn(BtnAction::VcaEdit, 1289.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Amber, "EDIT");

    // 9. HPF (x = 1310..1358)
    addFader(1337.0f, "FREQ", "", dm12::P_HPF_FREQ, 0, false, 20.0f, true, false, true);
    addBtn(BtnAction::HpfBoost, 1337.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "BOOST");

    // 10. ENVELOPES (x = 1358..1558)
    addFader(1384.0f, "A", "", -1, 2, false, 22.0f, true,  false, false);
    addFader(1426.0f, "D", "", -1, 3, false, 22.0f, false, false, false);
    addFader(1468.0f, "S", "", -1, 4, false, 22.0f, false, false, false);
    addFader(1510.0f, "R", "", -1, 5, false, 22.0f, false, true,  false);
    addBtn(BtnAction::EnvVca,    1384.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "VCA");
    addBtn(BtnAction::EnvVcf,    1426.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "VCF");
    addBtn(BtnAction::EnvMod,    1468.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::White, "MOD");
    addBtn(BtnAction::EnvCurves, 1528.0f, 220.0f, 24.0f, 18.0f, dm12ui::LedColor::Cyan,  "CURVES");

    // 11. Lower-left performance octave buttons (flanking VOLUME and PORTAMENTO knobs)
    addBtn(BtnAction::OctDown, 61.0f,  347.0f, 20.0f, 17.0f, dm12ui::LedColor::White, "", "OCT v");
    addBtn(BtnAction::OctUp,   217.0f, 347.0f, 20.0f, 17.0f, dm12ui::LedColor::White, "", "OCT ^");
}

float OpenAmDm12Editor::currentScale() const noexcept
{
    return static_cast<float>(getWidth()) / static_cast<float>(dm12ui::PANEL_W);
}

juce::Point<float> OpenAmDm12Editor::toLogical(juce::Point<float> viewPos) const noexcept
{
    const float inv = 1.0f / std::max(0.01f, currentScale());
    return {viewPos.x * inv, viewPos.y * inv};
}

int OpenAmDm12Editor::resolveFaderParamOffset(const FaderControl &f) const noexcept
{
    if (f.fixedParamOffset >= 0) {
        return f.fixedParamOffset;
    }
    if (f.specialKind == 1) {
        return lcdState_.getSelectedParamOffset(processor_);
    }
    if (f.specialKind >= 2 && f.specialKind <= 5) {
        const int base = dm12::P_ENV1_A + lcdState_.selectedEnv * 9;
        const int seg = f.specialKind - 2; // 0=A,1=D,2=S,3=R
        return lcdState_.envCurvesMode ? (base + 5 + seg) : (base + seg);
    }
    return -1;
}

float OpenAmDm12Editor::getFaderNormValue(const FaderControl &f) const noexcept
{
    const int off = resolveFaderParamOffset(f);
    if (off < 0 || off >= dm12::RAW_PROGRAM_SIZE) {
        return 0.5f;
    }
    const auto &m = dm12::paramMeta(off);
    const int v = m.isSignedInt8
        ? static_cast<int>(static_cast<int8_t>(processor_.getRawParam(off)))
        : static_cast<int>(processor_.getRawParam(off));
    const int span = std::max(1, m.maxVal - m.minVal);
    return std::clamp(static_cast<float>(v - m.minVal) / static_cast<float>(span), 0.0f, 1.0f);
}

void OpenAmDm12Editor::setFaderNormValue(const FaderControl &f, float norm01)
{
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    if (f.specialKind == 1) {
        dm12ui::setSelectedLcdItemNorm(processor_, lcdState_, c);
        return;
    }
    const int off = resolveFaderParamOffset(f);
    if (off < 0 || off >= dm12::RAW_PROGRAM_SIZE) {
        return;
    }
    const auto &m = dm12::paramMeta(off);
    const int v = static_cast<int>(std::lround(static_cast<float>(m.minVal) + c * static_cast<float>(m.maxVal - m.minVal)));
    if (m.isSignedInt8) {
        processor_.setRawParamFromUi(off, static_cast<uint8_t>(static_cast<int8_t>(std::clamp(v, m.minVal, m.maxVal))));
    } else {
        processor_.setRawParamFromUi(off, static_cast<uint8_t>(std::clamp(v, m.minVal, m.maxVal)));
    }
}

bool OpenAmDm12Editor::isButtonLit(const ButtonControl &b) const noexcept
{
    switch (b.action) {
        case BtnAction::Chord:     return processor_.isChordEnabled();
        case BtnAction::PolyChord: return processor_.isPolyChordEnabled();
        case BtnAction::ArpOnOff:  return processor_.getRawParam(dm12::P_ARP_ON) != 0;
        case BtnAction::TapHold:   return processor_.getRawParam(dm12::P_ARP_HOLD) != 0;
        case BtnAction::ArpEdit:   return lcdState_.page == dm12ui::LcdPage::ArpEdit || lcdState_.page == dm12ui::LcdPage::CtrlSeq;
        case BtnAction::Lfo1Edit:  return lcdState_.page == dm12ui::LcdPage::Lfo1Edit;
        case BtnAction::Lfo2Edit:  return lcdState_.page == dm12ui::LcdPage::Lfo2Edit;
        case BtnAction::Osc1Saw:   return processor_.getRawParam(dm12::P_OSC1_SAW_EN) != 0;
        case BtnAction::Osc1Pulse: return processor_.getRawParam(dm12::P_OSC1_PULSE_EN) != 0;
        case BtnAction::OscSync:   return processor_.getRawParam(dm12::P_OSC_SYNC_EN) != 0;
        case BtnAction::OscEdit:   return lcdState_.page == dm12ui::LcdPage::Osc1Edit || lcdState_.page == dm12ui::LcdPage::Osc2Edit;
        case BtnAction::Prog:      return lcdState_.page == dm12ui::LcdPage::Prog;
        case BtnAction::Fx:        return lcdState_.page == dm12ui::LcdPage::FxBypassed;
        case BtnAction::Global:    return lcdState_.page == dm12ui::LcdPage::Global;
        case BtnAction::Compare:   return processor_.isCompareActive() || lcdState_.page == dm12ui::LcdPage::Compare;
        case BtnAction::Write:     return lcdState_.page == dm12ui::LcdPage::Write;
        case BtnAction::BankUp:
        case BtnAction::BankDown:
        case BtnAction::MinusNo:
        case BtnAction::PlusYes:   return true; // Hardware white backlit navigation D-pad
        case BtnAction::Mod:       return lcdState_.page == dm12ui::LcdPage::ModMatrix;
        case BtnAction::PolyEdit:  return lcdState_.page == dm12ui::LcdPage::PolyEdit;
        case BtnAction::Vcf2Pole:  return processor_.getRawParam(dm12::P_VCF_2POLE) != 0;
        case BtnAction::VcfEdit:   return lcdState_.page == dm12ui::LcdPage::VcfEdit;
        case BtnAction::VcfInvert: return processor_.getRawParam(dm12::P_VCF_ENV_POL) == 0;
        case BtnAction::VcaEdit:   return lcdState_.page == dm12ui::LcdPage::VcaEdit;
        case BtnAction::HpfBoost:  return processor_.getRawParam(dm12::P_BASS_BOOST) != 0;
        case BtnAction::EnvVca:    return lcdState_.selectedEnv == 0;
        case BtnAction::EnvVcf:    return lcdState_.selectedEnv == 1;
        case BtnAction::EnvMod:    return lcdState_.selectedEnv == 2;
        case BtnAction::EnvCurves: return lcdState_.envCurvesMode;
        case BtnAction::OctDown:   return processor_.getOctaveShift() < 0;
        case BtnAction::OctUp:     return processor_.getOctaveShift() > 0;
        default:                   return false;
    }
}

void OpenAmDm12Editor::handleButtonClick(BtnAction action)
{
    auto toggleRaw = [&](int offset) {
        processor_.setRawParamFromUi(offset, processor_.getRawParam(offset) ? 0 : 1);
    };

    switch (action) {
        case BtnAction::Chord:
            processor_.setChordEnabled(!processor_.isChordEnabled());
            lcdState_.showBanner(processor_.isChordEnabled() ? "CHORD MEMORY: ON" : "CHORD MEMORY: OFF");
            break;
        case BtnAction::PolyChord:
            processor_.setPolyChordEnabled(!processor_.isPolyChordEnabled());
            lcdState_.showBanner(processor_.isPolyChordEnabled() ? "POLY CHORD: ON" : "POLY CHORD: OFF");
            break;
        case BtnAction::ArpOnOff:
            toggleRaw(dm12::P_ARP_ON);
            break;
        case BtnAction::TapHold:
            processor_.uiTapTempo();
            toggleRaw(dm12::P_ARP_HOLD);
            break;
        case BtnAction::ArpEdit:
            if (lcdState_.page == dm12ui::LcdPage::ArpEdit) lcdState_.setPage(dm12ui::LcdPage::CtrlSeq);
            else if (lcdState_.page == dm12ui::LcdPage::CtrlSeq) lcdState_.setPage(dm12ui::LcdPage::Prog);
            else lcdState_.setPage(dm12ui::LcdPage::ArpEdit);
            break;
        case BtnAction::Lfo1Edit:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::Lfo1Edit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::Lfo1Edit);
            break;
        case BtnAction::Lfo2Edit:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::Lfo2Edit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::Lfo2Edit);
            break;
        case BtnAction::Osc1Saw:
            toggleRaw(dm12::P_OSC1_SAW_EN);
            break;
        case BtnAction::Osc1Pulse:
            toggleRaw(dm12::P_OSC1_PULSE_EN);
            break;
        case BtnAction::OscSync:
            toggleRaw(dm12::P_OSC_SYNC_EN);
            break;
        case BtnAction::OscEdit:
            if (lcdState_.page == dm12ui::LcdPage::Osc1Edit) lcdState_.setPage(dm12ui::LcdPage::Osc2Edit);
            else if (lcdState_.page == dm12ui::LcdPage::Osc2Edit) lcdState_.setPage(dm12ui::LcdPage::Prog);
            else lcdState_.setPage(dm12ui::LcdPage::Osc1Edit);
            break;
        case BtnAction::Prog:
            if (lcdState_.page == dm12ui::LcdPage::Prog) {
                setPresetBrowserVisible(!browserVisible_);
            } else {
                lcdState_.setPage(dm12ui::LcdPage::Prog);
            }
            break;
        case BtnAction::Fx:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::FxBypassed ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::FxBypassed);
            break;
        case BtnAction::Global:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::Global ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::Global);
            break;
        case BtnAction::Compare:
            processor_.toggleCompare();
            lcdState_.showBanner(processor_.isCompareActive() ? "COMPARE: STORED" : "COMPARE: EDITED");
            break;
        case BtnAction::Write:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::Write ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::Write);
            break;
        case BtnAction::BankUp:
            if (lcdState_.page == dm12ui::LcdPage::Prog) {
                processor_.stepBank(1);
            } else {
                const int maxRows = (lcdState_.page == dm12ui::LcdPage::ModMatrix) ? 8
                                  : (lcdState_.page == dm12ui::LcdPage::CtrlSeq ? 32
                                     : static_cast<int>(lcdState_.getMenuItemsForCurrentPage().size()));
                if (maxRows > 0) {
                    lcdState_.selectedRow = (lcdState_.selectedRow - 1 + maxRows) % maxRows;
                }
            }
            break;
        case BtnAction::BankDown:
            if (lcdState_.page == dm12ui::LcdPage::Prog) {
                processor_.stepBank(-1);
            } else {
                const int maxRows = (lcdState_.page == dm12ui::LcdPage::ModMatrix) ? 8
                                  : (lcdState_.page == dm12ui::LcdPage::CtrlSeq ? 32
                                     : static_cast<int>(lcdState_.getMenuItemsForCurrentPage().size()));
                if (maxRows > 0) {
                    lcdState_.selectedRow = (lcdState_.selectedRow + 1) % maxRows;
                }
            }
            break;
        case BtnAction::MinusNo:
            dm12ui::adjustSelectedLcdItem(processor_, lcdState_, -1);
            break;
        case BtnAction::PlusYes: {
            const auto items = lcdState_.getMenuItemsForCurrentPage();
            if (!items.empty()) {
                const int idx = std::clamp(lcdState_.selectedRow, 0, static_cast<int>(items.size()) - 1);
                if (items[static_cast<size_t>(idx)].customAction != 0) {
                    handleGlobalOrWriteAction(items[static_cast<size_t>(idx)].customAction);
                    break;
                }
            }
            dm12ui::adjustSelectedLcdItem(processor_, lcdState_, +1);
            break;
        }
        case BtnAction::Mod:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::ModMatrix ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::ModMatrix);
            break;
        case BtnAction::PolyEdit:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::PolyEdit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::PolyEdit);
            break;
        case BtnAction::Vcf2Pole:
            toggleRaw(dm12::P_VCF_2POLE);
            break;
        case BtnAction::VcfEdit:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::VcfEdit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::VcfEdit);
            break;
        case BtnAction::VcfInvert:
            toggleRaw(dm12::P_VCF_ENV_POL);
            break;
        case BtnAction::VcaEdit:
            lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::VcaEdit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::VcaEdit);
            break;
        case BtnAction::HpfBoost:
            toggleRaw(dm12::P_BASS_BOOST);
            break;
        case BtnAction::EnvVca:
            lcdState_.selectedEnv = 0;
            lcdState_.showBanner("ENVELOPES: VCA ENV");
            break;
        case BtnAction::EnvVcf:
            lcdState_.selectedEnv = 1;
            lcdState_.showBanner("ENVELOPES: VCF ENV");
            break;
        case BtnAction::EnvMod:
            lcdState_.selectedEnv = 2;
            lcdState_.showBanner("ENVELOPES: MOD ENV");
            break;
        case BtnAction::EnvCurves:
            lcdState_.envCurvesMode = !lcdState_.envCurvesMode;
            lcdState_.showBanner(lcdState_.envCurvesMode ? "ENV FADERS: CURVES" : "ENV FADERS: ADSR");
            break;
        case BtnAction::OctDown:
            processor_.setOctaveShiftFromUi(processor_.getOctaveShift() - 1);
            lcdState_.showBanner("OCTAVE: " + juce::String(processor_.getOctaveShift()));
            break;
        case BtnAction::OctUp:
            processor_.setOctaveShiftFromUi(processor_.getOctaveShift() + 1);
            lcdState_.showBanner("OCTAVE: " + juce::String(processor_.getOctaveShift()));
            break;
    }
    repaint();
}

void OpenAmDm12Editor::handleGlobalOrWriteAction(int actionId)
{
    juce::String msg;
    switch (actionId) {
        case 1:
            processor_.setPitchBendHeldOnly(!processor_.isPitchBendHeldOnly());
            lcdState_.showBanner(processor_.isPitchBendHeldOnly() ? "PBEND: HELD ONLY" : "PBEND: ALL VOICES");
            break;
        case 2:
            processor_.learnChordFromHeld();
            lcdState_.showBanner("CHORD LEARNED!");
            break;
        case 3:
            processor_.setOctaveShiftFromUi(processor_.getOctaveShift() >= 2 ? -2 : processor_.getOctaveShift() + 1);
            break;
        case 4:
            setPresetBrowserVisible(true);
            break;
        case 5:
            processor_.rescanUserBanks();
            lcdState_.showBanner("BANKS: " + juce::String(processor_.getNumBanks()));
            break;
        case 6:
            processor_.uiPanic();
            lcdState_.showBanner("ALL NOTES OFF");
            break;
        case 10: {
            const auto prog = processor_.getCurrentProgramCopy();
            processor_.writeCurrentProgram(juce::String(prog.name()), prog.category(), msg);
            lcdState_.setPage(dm12ui::LcdPage::Prog);
            lcdState_.showBanner(msg);
            break;
        }
        case 11:
            launchExportFileChooser(false);
            break;
        case 12:
            launchExportFileChooser(true);
            break;
        case 13:
            processor_.loadInitPatch();
            lcdState_.setPage(dm12ui::LcdPage::Prog);
            lcdState_.showBanner("LOADED INIT PATCH");
            break;
        case 14:
            lcdState_.setPage(dm12ui::LcdPage::CtrlSeq);
            break;
        case 15:
            processor_.toggleCompare();
            break;
        default:
            break;
    }
    repaint();
}

void OpenAmDm12Editor::launchImportFileChooser()
{
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Import DeepMind 12 .syx Bank or .zip Archive",
        processor_.getUserBanksFolder(),
        "*.syx;*.zip");
    const int flags = juce::FileBrowserComponent::openMode
                    | juce::FileBrowserComponent::canSelectFiles
                    | juce::FileBrowserComponent::canSelectMultipleItems;
    activeChooser_->launchAsync(flags, [this](const juce::FileChooser &fc) {
        juce::StringArray paths;
        for (const auto &f : fc.getResults()) {
            paths.add(f.getFullPathName());
        }
        if (!paths.isEmpty()) {
            juce::String msg;
            processor_.importSyxOrZipFiles(paths, msg);
            browserBankIdx_ = processor_.getCurrentBankIndex();
            browserScrollRow_ = 0;
            lcdState_.showBanner(msg, 3.0);
            repaint();
        }
    });
}

void OpenAmDm12Editor::launchExportFileChooser(bool fullBank)
{
    const auto prog = processor_.getCurrentProgramCopy();
    const juce::String defaultName = fullBank
        ? (processor_.getBankName(processor_.getCurrentBankIndex()) + ".syx")
        : (juce::String(prog.name()).replaceCharacters("/\\:*?\"<>|", "_________") + ".syx");

    activeChooser_ = std::make_unique<juce::FileChooser>(
        fullBank ? "Export DeepMind 12 Bank (.syx)" : "Export DeepMind 12 Patch (.syx)",
        processor_.getUserBanksFolder().getChildFile(defaultName),
        "*.syx");
    const int flags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting;
    activeChooser_->launchAsync(flags, [this, fullBank](const juce::FileChooser &fc) {
        const auto dest = fc.getResult();
        if (dest != juce::File()) {
            juce::String msg;
            if (fullBank) processor_.exportCurrentBankSyx(dest, msg);
            else processor_.exportCurrentProgramSyx(dest, msg);
            lcdState_.showBanner(msg, 3.0);
            repaint();
        }
    });
}

void OpenAmDm12Editor::drawLfoWaveformMatrix(juce::Graphics &g)
{
    const int shape1 = processor_.getRawParam(dm12::P_LFO1_SHAPE);
    const int shape2 = processor_.getRawParam(dm12::P_LFO2_SHAPE);
    for (int i = 0; i < dm12::NUM_LFO_SHAPES; ++i) {
        const float cy = 94.0f + static_cast<float>(i) * 15.8f;
        dm12ui::drawSmallAmberLed(g, {339.0f, cy}, 3.1f, (shape1 == i) ? 1.0f : 0.0f);
        dm12ui::drawLfoShapeGlyph(g, {347.0f, cy - 6.0f, 24.0f, 12.0f}, i,
                                  (shape1 == i || shape2 == i) ? juce::Colour(0xFFEAF0F7) : juce::Colour(0xFF9EA6B2));
        dm12ui::drawSmallAmberLed(g, {379.0f, cy}, 3.1f, (shape2 == i) ? 1.0f : 0.0f);
    }
}

void OpenAmDm12Editor::drawVoiceAndOctaveLeds(juce::Graphics &g, const dm12::Telemetry &telem)
{
    // Octave 5 amber LEDs (-2, -1, 0, +1, +2)
    const int oct = processor_.getOctaveShift();
    for (int i = 0; i < 5; ++i) {
        const float lx = 104.0f + static_cast<float>(i) * 23.0f;
        dm12ui::drawSmallAmberLed(g, {lx, 260.0f}, 3.2f, ((i - 2) == oct) ? 1.0f : 0.0f);
    }

    // 12 Hardware-style Voice LEDs showing activity across all 36 voices with 3-tier intensity!
    // Tier 0 (voices 0..11): warm amber; Tier 1 (12..23): bright gold; Tier 2 (24..35): incandescent peak!
    for (int led = 0; led < 12; ++led) {
        const float lx = 1266.0f + static_cast<float>(led) * 21.0f;
        const float lvl0 = telem.voiceLevels[static_cast<size_t>(led)];
        const float lvl1 = telem.voiceLevels[static_cast<size_t>(led + 12)];
        const float lvl2 = telem.voiceLevels[static_cast<size_t>(led + 24)];
        float intensity = std::max({lvl0, lvl1, lvl2});
        int tier = 0;
        if (lvl2 > 0.05f) tier = 2;
        else if (lvl1 > 0.05f) tier = 1;
        dm12ui::drawSmallAmberLed(g, {lx, 260.0f}, 3.2f, intensity, tier);
    }

    // Crisp 36-Voice counter pill at bottom-right chassis lip
    const auto pill = juce::Rectangle<float>(1512.0f, 250.0f, 42.0f, 16.0f);
    g.setColour(juce::Colour(0xFF101317));
    g.fillRoundedRectangle(pill, 3.0f);
    g.setColour(telem.activeVoiceCount > 0 ? juce::Colour(0xFFFFB84C).withAlpha(0.75f)
                                           : juce::Colour(0xFF565E69).withAlpha(0.6f));
    g.drawRoundedRectangle(pill, 3.0f, 0.8f);
    g.setFont(dm12ui::Fonts::instance().makeMono(8.5f));
    g.setColour(telem.activeVoiceCount > 0 ? juce::Colour(0xFFFFDF94) : juce::Colour(0xFFB4BCC7));
    g.drawText(juce::String::formatted("%02d/36", telem.activeVoiceCount), pill, juce::Justification::centred);
}

void OpenAmDm12Editor::drawControlLabelsAndWidgets(juce::Graphics &g, const dm12::Telemetry &telem)
{
    const auto &fonts = dm12ui::Fonts::instance();

    // 1. All 26 Hardware Faders + crisp silkscreen labels above
    for (int i = 0; i < static_cast<int>(faders_.size()); ++i) {
        const auto &f = faders_[static_cast<size_t>(i)];
        const float cx = f.trackRect.getCentreX();
        const bool isActive = (dragTarget_ == DragTarget::Fader && dragIndex_ == i);
        const bool isHover = (hoveredFader_ == i);

        g.setFont(fonts.makeCond(8.3f));
        g.setColour((f.specialKind >= 2 && lcdState_.envCurvesMode)
                        ? juce::Colour(0xFF7CF2FF)
                        : juce::Colour(0xFFCFD5DE).withAlpha(0.88f));
        if (f.label2.isEmpty()) {
            g.drawText(f.label1, juce::Rectangle<float>(cx - 21.0f, 79.0f, 42.0f, 11.0f), juce::Justification::centred);
        } else {
            g.drawText(f.label1, juce::Rectangle<float>(cx - 22.0f, 71.0f, 44.0f, 10.0f), juce::Justification::centred);
            g.drawText(f.label2, juce::Rectangle<float>(cx - 22.0f, 80.0f, 44.0f, 10.0f), juce::Justification::centred);
        }

        dm12ui::drawHardwareFader(g, f.trackRect, getFaderNormValue(f), f.bipolarScale,
                                  isHover, isActive, f.showLeftNums, f.showRightNums, f.compactTicks);
    }

    // Envelope right-side curve glyphs
    dm12ui::drawEnvCurveGlyphs(g, {1532.0f, 94.0f, 18.0f, 96.0f}, lcdState_.envCurvesMode);

    // 2. Dual 7-LED LFO waveform column
    drawLfoWaveformMatrix(g);

    // 3. Center monochrome graphic LCD
    dm12ui::drawGraphicLcd(g, lcdBezelLogicalRect(), processor_, lcdState_, telem);

    // 4. Machined metallic Rotary Encoder Dial
    dm12ui::drawRotaryDial(g, rotaryCenter_, rotaryRadius_, rotaryAngle_, hoveredRotary_);

    // 5. All backlit silicone buttons + silkscreen labels
    for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
        const auto &b = buttons_[static_cast<size_t>(i)];
        const float cx = b.rect.getCentreX();
        if (b.oscGlyph != 0) {
            dm12ui::drawOscWaveGlyph(g, {cx - 9.0f, b.rect.getY() - 13.0f, 18.0f, 9.0f},
                                     b.oscGlyph == 2, juce::Colour(0xFFD5DCE4).withAlpha(0.9f));
        } else if (b.labelTop.isNotEmpty()) {
            g.setFont(fonts.makeCond(8.2f));
            g.setColour(juce::Colour(0xFFD0D6DF).withAlpha(0.88f));
            g.drawText(b.labelTop, juce::Rectangle<float>(cx - 24.0f, b.rect.getY() - 12.5f, 48.0f, 11.0f),
                       juce::Justification::centred);
        }
        if (b.labelBot.isNotEmpty()) {
            g.setFont(fonts.makeCond(8.2f));
            g.setColour(juce::Colour(0xFFD0D6DF).withAlpha(0.88f));
            g.drawText(b.labelBot, juce::Rectangle<float>(cx - 26.0f, b.rect.getBottom() + 2.5f, 52.0f, 11.0f),
                       juce::Justification::centred);
        }
        dm12ui::drawBacklitButton(g, b.rect, b.color, isButtonLit(b),
                                  pressedButton_ == i, hoveredButton_ == i);
    }

    // 6. Octave & 36-Voice Activity LED Strip
    drawVoiceAndOctaveLeds(g, telem);

    // 7. Lower-left Performance Bay: VOLUME & PORTAMENTO knobs + PITCH & MOD glowing wheels
    dm12ui::drawPerformanceKnob(g, volKnobCenter_, perfKnobRadius_, processor_.getMasterVolume(), hoveredVol_, "VOLUME");
    dm12ui::drawPerformanceKnob(g, portaKnobCenter_, perfKnobRadius_,
                                static_cast<float>(processor_.getRawParam(dm12::P_PORTA_TIME)) / 255.0f,
                                hoveredPorta_, "PORTAMENTO");

    const float pitchVis = (dragTarget_ == DragTarget::PitchWheel) ? uiPitchWheelPos_ : telem.pitchWheel;
    const float modVis = (dragTarget_ == DragTarget::ModWheel) ? uiModWheelPos_ : std::max(uiModWheelPos_, telem.modWheel);
    dm12ui::drawModPitchWheel(g, pitchWheelLogicalRect(), pitchVis, true, hoveredPitch_);
    dm12ui::drawModPitchWheel(g, modWheelLogicalRect(), modVis * 2.0f - 1.0f, false, hoveredMod_);

    // 8. Full 49-key semi-weighted keyboard (C2..C6)
    std::array<bool, 128> pressed{};
    const int octOff = processor_.getOctaveShift() * 12;
    for (int midi = 36; midi <= 84; ++midi) {
        const int shifted = std::clamp(midi + octOff, 0, 127);
        pressed[static_cast<size_t>(midi)] = processor_.isKeyDownUi(shifted)
                                          || qwertyNotesDown_[static_cast<size_t>(midi)]
                                          || (activeMouseKeyMidi_ == midi);
    }
    dm12ui::drawKeybed(g, pressed, hoveredKeyMidi_);
}

std::vector<int> OpenAmDm12Editor::filteredBrowserSlots() const
{
    std::vector<int> out;
    const int n = processor_.getBankSize(browserBankIdx_);
    const auto query = browserSearch_.trim().toLowerCase();
    for (int s = 0; s < n; ++s) {
        const auto p = processor_.getBankProgram(browserBankIdx_, s);
        if (browserCategoryFilter_ >= 0 && static_cast<int>(p.category()) != browserCategoryFilter_) {
            continue;
        }
        if (query.isNotEmpty() && !juce::String(p.name()).toLowerCase().contains(query)) {
            continue;
        }
        out.push_back(s);
    }
    return out;
}

void OpenAmDm12Editor::drawPresetBrowserOverlay(juce::Graphics &g)
{
    const auto &fonts = dm12ui::Fonts::instance();
    // Dim backdrop over synth chassis
    g.setColour(juce::Colours::black.withAlpha(0.72f));
    g.fillRect(0.0f, 0.0f, static_cast<float>(dm12ui::PANEL_W), static_cast<float>(dm12ui::PANEL_H));

    const auto card = browserCardRect();
    // Drop shadow
    g.setColour(juce::Colours::black.withAlpha(0.7f));
    g.fillRoundedRectangle(card.translated(0.0f, 6.0f).expanded(3.0f), 10.0f);

    // Anodized dark slate card body
    juce::ColourGradient bg(juce::Colour(0xFF23272D), card.getCentreX(), card.getY(),
                            juce::Colour(0xFF171A1F), card.getCentreX(), card.getBottom(), false);
    g.setGradientFill(bg);
    g.fillRoundedRectangle(card, 8.0f);
    g.setColour(juce::Colour(0xFF5CEBFF).withAlpha(0.42f));
    g.drawRoundedRectangle(card, 8.0f, 1.3f);

    // Header bar
    const auto hdr = juce::Rectangle<float>(card.getX() + 18.0f, card.getY() + 14.0f, card.getWidth() - 36.0f, 34.0f);
    g.setFont(fonts.makeDisplay(16.0f));
    g.setColour(juce::Colour(0xFFF0F4F8));
    g.drawText("OPENAM-DM12 PRESET & .SYX BANK BROWSER", hdr.withWidth(560.0f), juce::Justification::centredLeft);

    // Top-right action buttons: Import .syx/.zip | Export Patch | Export Bank | Init | Close
    struct ActionBtn { float x, w; const char *txt; juce::Colour accent; };
    const ActionBtn actions[5] = {
        {card.getRight() - 522.0f, 128.0f, "IMPORT .SYX / .ZIP", juce::Colour(0xFF4BE4FF)},
        {card.getRight() - 386.0f, 108.0f, "EXPORT PATCH",       juce::Colour(0xFFFFC15A)},
        {card.getRight() - 270.0f, 100.0f, "EXPORT BANK",        juce::Colour(0xFFFFC15A)},
        {card.getRight() - 162.0f,  74.0f, "INIT",               juce::Colour(0xFFB8C2CE)},
        {card.getRight() -  80.0f,  62.0f, "CLOSE",              juce::Colour(0xFFE5EEF8)},
    };
    for (const auto &a : actions) {
        const auto r = juce::Rectangle<float>(a.x, card.getY() + 17.0f, a.w, 28.0f);
        g.setColour(a.accent.withAlpha(0.14f));
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour(a.accent.withAlpha(0.75f));
        g.drawRoundedRectangle(r, 4.0f, 1.0f);
        g.setFont(fonts.makeSemi(10.5f));
        g.setColour(juce::Colour(0xFFF2F6FA));
        g.drawText(a.txt, r, juce::Justification::centred);
    }

    // Bank Tabs Row (y = card.y + 56, h = 28)
    const int numBanks = processor_.getNumBanks();
    float bx = card.getX() + 18.0f;
    for (int b = 0; b < std::min(numBanks, 6); ++b) {
        const bool sel = (b == browserBankIdx_);
        const float bw = 196.0f;
        const auto tab = juce::Rectangle<float>(bx, card.getY() + 56.0f, bw, 26.0f);
        g.setColour(sel ? juce::Colour(0xFFEAF2F8) : juce::Colour(0xFF2B3038));
        g.fillRoundedRectangle(tab, 4.0f);
        g.setColour(sel ? juce::Colour(0xFF5CEBFF) : juce::Colour(0xFF4A525E));
        g.drawRoundedRectangle(tab, 4.0f, 1.0f);
        g.setFont(fonts.makeSemi(10.5f));
        g.setColour(sel ? juce::Colour(0xFF19222C) : juce::Colour(0xFFD2DAE4));
        const juce::String tabTxt = processor_.getBankName(b) + " (" + juce::String(processor_.getBankSize(b)) + ")";
        g.drawText(tabTxt, tab.reduced(6.0f, 0.0f), juce::Justification::centredLeft, true);
        bx += bw + 8.0f;
    }

    // Category filter pills row (y = card.y + 92, h = 24)
    const std::pair<int, const char *> catPills[] = {
        {-1, "ALL"}, {2, "PAD"}, {5, "POLY"}, {1, "BASS"}, {3, "LEAD"},
        {8, "ARP"}, {9, "SEQ"}, {6, "STAB"}, {11, "AMBIENT"}, {12, "MODULAR"},
        {10, "PERC"}, {7, "SFX"}
    };
    float cx = card.getX() + 18.0f;
    for (const auto &[catId, catTxt] : catPills) {
        const bool sel = (browserCategoryFilter_ == catId);
        const float pw = (catId == 11 || catId == 12) ? 74.0f : 56.0f;
        const auto pill = juce::Rectangle<float>(cx, card.getY() + 92.0f, pw, 22.0f);
        g.setColour(sel ? juce::Colour(0xFFFFC15A) : juce::Colour(0xFF272C33));
        g.fillRoundedRectangle(pill, 11.0f);
        g.setColour(sel ? juce::Colour(0xFFFFE4A8) : juce::Colour(0xFF454D58));
        g.drawRoundedRectangle(pill, 11.0f, 0.8f);
        g.setFont(fonts.makeCond(9.5f));
        g.setColour(sel ? juce::Colour(0xFF1A1508) : juce::Colour(0xFFCBD3DD));
        g.drawText(catTxt, pill, juce::Justification::centred);
        cx += pw + 6.0f;
    }

    // Patch Grid (4 columns x 10 visible rows, scrollable)
    const auto slots = filteredBrowserSlots();
    const auto grid = juce::Rectangle<float>(card.getX() + 18.0f, card.getY() + 124.0f, card.getWidth() - 36.0f, 352.0f);
    g.setColour(juce::Colour(0xFF121519));
    g.fillRoundedRectangle(grid, 5.0f);
    g.setColour(juce::Colour(0xFF39404A));
    g.drawRoundedRectangle(grid, 5.0f, 1.0f);

    constexpr int kCols = 4;
    constexpr int kVisRows = 11;
    const int totalRows = (static_cast<int>(slots.size()) + kCols - 1) / kCols;
    const int maxScroll = std::max(0, totalRows - kVisRows);
    const int scroll = std::clamp(browserScrollRow_, 0, maxScroll);
    const float cellW = (grid.getWidth() - 16.0f) / static_cast<float>(kCols);
    const float cellH = (grid.getHeight() - 12.0f) / static_cast<float>(kVisRows);
    const char bankLetter = static_cast<char>('A' + (browserBankIdx_ % 8));

    for (int r = 0; r < kVisRows; ++r) {
        for (int c = 0; c < kCols; ++c) {
            const int listIdx = (scroll + r) * kCols + c;
            if (listIdx >= static_cast<int>(slots.size())) continue;
            const int slot = slots[static_cast<size_t>(listIdx)];
            const auto prog = processor_.getBankProgram(browserBankIdx_, slot);
            const bool isCurrent = (browserBankIdx_ == processor_.getCurrentBankIndex()
                                    && slot == processor_.getCurrentSlotIndex());
            const auto cell = juce::Rectangle<float>(
                grid.getX() + 8.0f + static_cast<float>(c) * cellW,
                grid.getY() + 6.0f + static_cast<float>(r) * cellH,
                cellW - 6.0f, cellH - 3.0f);

            g.setColour(isCurrent ? juce::Colour(0xFFEAF2F8) : juce::Colour(0xFF1D2229));
            g.fillRoundedRectangle(cell, 3.0f);
            g.setColour(isCurrent ? juce::Colour(0xFF5CEBFF) : juce::Colour(0xFF313842));
            g.drawRoundedRectangle(cell, 3.0f, isCurrent ? 1.2f : 0.7f);

            g.setFont(fonts.makeMono(10.0f));
            g.setColour(isCurrent ? juce::Colour(0xFF1C2733) : juce::Colour(0xFF9EA8B4));
            g.drawText(juce::String::formatted("%c-%03d", bankLetter, slot + 1),
                       cell.reduced(6.0f, 0.0f).withWidth(44.0f), juce::Justification::centredLeft);

            g.setFont(fonts.makeSans(11.5f));
            g.setColour(isCurrent ? juce::Colour(0xFF0E141C) : juce::Colour(0xFFE7EDF4));
            g.drawText(juce::String(prog.name()),
                       cell.withTrimmedLeft(52.0f).withTrimmedRight(66.0f), juce::Justification::centredLeft, true);

            g.setFont(fonts.makeCond(8.8f));
            g.setColour(isCurrent ? juce::Colour(0xFF3B4B5C) : juce::Colour(0xFF7B8796));
            g.drawText(dm12::categoryName(prog.category()),
                       cell.reduced(6.0f, 0.0f), juce::Justification::centredRight);
        }
    }

    // Footer tip (drag-and-drop + clean display path)
    const auto foot = juce::Rectangle<float>(card.getX() + 18.0f, card.getBottom() - 32.0f, card.getWidth() - 36.0f, 22.0f);
    g.setFont(fonts.makeMono(9.8f));
    g.setColour(juce::Colour(0xFFA0AAB6));
    g.drawText("Drag & drop Behringer DeepMind 12 .syx / .zip banks anywhere onto the plugin  |  User Banks: ~/Documents/OpenAM-DM12/Banks",
               foot, juce::Justification::centredLeft, true);
    g.drawText(juce::String(static_cast<int>(slots.size())) + " patches", foot, juce::Justification::centredRight);
}

bool OpenAmDm12Editor::handleBrowserMouseDown(juce::Point<float> pos)
{
    const auto card = browserCardRect();
    if (!card.contains(pos)) {
        setPresetBrowserVisible(false);
        return true;
    }

    // Top-right action buttons
    const float btnY = card.getY() + 17.0f;
    if (pos.y >= btnY && pos.y <= btnY + 28.0f) {
        if (pos.x >= card.getRight() - 522.0f && pos.x <= card.getRight() - 394.0f) { launchImportFileChooser(); return true; }
        if (pos.x >= card.getRight() - 386.0f && pos.x <= card.getRight() - 278.0f) { launchExportFileChooser(false); return true; }
        if (pos.x >= card.getRight() - 270.0f && pos.x <= card.getRight() - 170.0f) { launchExportFileChooser(true); return true; }
        if (pos.x >= card.getRight() - 162.0f && pos.x <= card.getRight() - 88.0f) {
            processor_.loadInitPatch();
            setPresetBrowserVisible(false);
            return true;
        }
        if (pos.x >= card.getRight() - 80.0f && pos.x <= card.getRight() - 18.0f) {
            setPresetBrowserVisible(false);
            return true;
        }
    }

    // Bank tabs
    if (pos.y >= card.getY() + 56.0f && pos.y <= card.getY() + 82.0f) {
        const int numBanks = std::min(processor_.getNumBanks(), 6);
        float bx = card.getX() + 18.0f;
        for (int b = 0; b < numBanks; ++b) {
            if (pos.x >= bx && pos.x <= bx + 196.0f) {
                browserBankIdx_ = b;
                browserScrollRow_ = 0;
                repaint();
                return true;
            }
            bx += 204.0f;
        }
    }

    // Category filter pills
    if (pos.y >= card.getY() + 92.0f && pos.y <= card.getY() + 114.0f) {
        const std::pair<int, const char *> catPills[] = {
            {-1, "ALL"}, {2, "PAD"}, {5, "POLY"}, {1, "BASS"}, {3, "LEAD"},
            {8, "ARP"}, {9, "SEQ"}, {6, "STAB"}, {11, "AMBIENT"}, {12, "MODULAR"},
            {10, "PERC"}, {7, "SFX"}
        };
        float cx = card.getX() + 18.0f;
        for (const auto &[catId, _] : catPills) {
            const float pw = (catId == 11 || catId == 12) ? 74.0f : 56.0f;
            if (pos.x >= cx && pos.x <= cx + pw) {
                browserCategoryFilter_ = catId;
                browserScrollRow_ = 0;
                repaint();
                return true;
            }
            cx += pw + 6.0f;
        }
    }

    // Patch grid cells
    const auto grid = juce::Rectangle<float>(card.getX() + 18.0f, card.getY() + 124.0f, card.getWidth() - 36.0f, 352.0f);
    if (grid.contains(pos)) {
        const auto slots = filteredBrowserSlots();
        constexpr int kCols = 4;
        constexpr int kVisRows = 11;
        const int totalRows = (static_cast<int>(slots.size()) + kCols - 1) / kCols;
        const int maxScroll = std::max(0, totalRows - kVisRows);
        const int scroll = std::clamp(browserScrollRow_, 0, maxScroll);
        const float cellW = (grid.getWidth() - 16.0f) / static_cast<float>(kCols);
        const float cellH = (grid.getHeight() - 12.0f) / static_cast<float>(kVisRows);
        const int c = std::clamp(static_cast<int>((pos.x - (grid.getX() + 8.0f)) / cellW), 0, kCols - 1);
        const int r = std::clamp(static_cast<int>((pos.y - (grid.getY() + 6.0f)) / cellH), 0, kVisRows - 1);
        const int listIdx = (scroll + r) * kCols + c;
        if (listIdx >= 0 && listIdx < static_cast<int>(slots.size())) {
            processor_.selectBankAndSlot(browserBankIdx_, slots[static_cast<size_t>(listIdx)]);
            repaint();
        }
        return true;
    }

    return true;
}

bool OpenAmDm12Editor::handleBrowserWheel(float deltaY)
{
    const auto slots = filteredBrowserSlots();
    const int totalRows = (static_cast<int>(slots.size()) + 3) / 4;
    const int maxScroll = std::max(0, totalRows - 11);
    browserScrollRow_ = std::clamp(browserScrollRow_ + (deltaY > 0.0f ? -2 : 2), 0, maxScroll);
    repaint();
    return true;
}

void OpenAmDm12Editor::paint(juce::Graphics &g)
{
    const float sc = currentScale();
    g.saveState();
    g.addTransform(juce::AffineTransform::scale(sc));

    g.drawImageAt(chassisBg_, 0, 0);

    const dm12::Telemetry telem = useSyntheticTelem_ ? syntheticTelem_ : processor_.getTelemetrySnapshot();
    drawControlLabelsAndWidgets(g, telem);

    if (browserVisible_) {
        drawPresetBrowserOverlay(g);
    }

    if (fileDragHover_) {
        g.setColour(juce::Colour(0xFF4BE4FF).withAlpha(0.18f));
        g.fillRect(0.0f, 0.0f, static_cast<float>(dm12ui::PANEL_W), static_cast<float>(dm12ui::PANEL_H));
        g.setColour(juce::Colour(0xFF5CEBFF));
        g.drawRect(6.0f, 6.0f, static_cast<float>(dm12ui::PANEL_W - 12), static_cast<float>(dm12ui::PANEL_H - 12), 3.0f);
        g.setFont(dm12ui::Fonts::instance().makeDisplay(24.0f));
        g.drawText("DROP DEEPMIND 12 .SYX OR .ZIP BANK TO LOAD",
                   juce::Rectangle<float>(0.0f, 260.0f, static_cast<float>(dm12ui::PANEL_W), 60.0f),
                   juce::Justification::centred);
    }

    g.restoreState();
}

void OpenAmDm12Editor::resized()
{
    repaint();
}

void OpenAmDm12Editor::timerCallback()
{
    repaint();
}

void OpenAmDm12Editor::mouseMove(const juce::MouseEvent &e)
{
    const auto p = toLogical(e.position);
    if (browserVisible_) {
        return;
    }

    hoveredFader_ = -1;
    hoveredButton_ = -1;
    hoveredRotary_ = p.getDistanceFrom(rotaryCenter_) <= rotaryRadius_ + 4.0f;
    hoveredVol_ = p.getDistanceFrom(volKnobCenter_) <= perfKnobRadius_ + 4.0f;
    hoveredPorta_ = p.getDistanceFrom(portaKnobCenter_) <= perfKnobRadius_ + 4.0f;
    hoveredPitch_ = pitchWheelLogicalRect().expanded(4.0f).contains(p);
    hoveredMod_ = modWheelLogicalRect().expanded(4.0f).contains(p);
    hoveredKeyMidi_ = dm12ui::hitTestKeybed(p);

    for (int i = 0; i < static_cast<int>(faders_.size()); ++i) {
        if (faders_[static_cast<size_t>(i)].trackRect.expanded(4.0f, 4.0f).contains(p)) {
            hoveredFader_ = i;
            break;
        }
    }
    for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
        if (buttons_[static_cast<size_t>(i)].rect.expanded(2.0f).contains(p)) {
            hoveredButton_ = i;
            break;
        }
    }
}

void OpenAmDm12Editor::mouseExit(const juce::MouseEvent &)
{
    hoveredFader_ = -1;
    hoveredButton_ = -1;
    hoveredRotary_ = hoveredVol_ = hoveredPorta_ = hoveredPitch_ = hoveredMod_ = false;
    hoveredKeyMidi_ = -1;
    repaint();
}

void OpenAmDm12Editor::mouseDown(const juce::MouseEvent &e)
{
    grabKeyboardFocus();
    const auto p = toLogical(e.position);
    dragStartLogical_ = p;

    if (browserVisible_) {
        handleBrowserMouseDown(p);
        return;
    }

    // 1. Check Graphic LCD click
    if (dm12ui::handleLcdMouseDown(p, lcdBezelLogicalRect(), e.mods.isRightButtonDown(),
                                   processor_, lcdState_,
                                   [this]() { setPresetBrowserVisible(true); },
                                   [this](int act) { handleGlobalOrWriteAction(act); })) {
        dragTarget_ = DragTarget::Lcd;
        repaint();
        return;
    }

    // 2. Clickable dual 7-LED LFO 1 & LFO 2 waveform column (x = 330..388, y = 84..204)
    if (p.x >= 330.0f && p.x <= 388.0f && p.y >= 84.0f && p.y <= 204.0f) {
        const int row = std::clamp(static_cast<int>(std::lround((p.y - 94.0f) / 15.8f)), 0, dm12::NUM_LFO_SHAPES - 1);
        if (p.x < 359.0f) {
            processor_.setRawParamFromUi(dm12::P_LFO1_SHAPE, static_cast<uint8_t>(row));
        } else {
            processor_.setRawParamFromUi(dm12::P_LFO2_SHAPE, static_cast<uint8_t>(row));
        }
        repaint();
        return;
    }

    // 3. Hardware Faders
    for (int i = 0; i < static_cast<int>(faders_.size()); ++i) {
        const auto &f = faders_[static_cast<size_t>(i)];
        if (f.trackRect.expanded(4.0f, 5.0f).contains(p)) {
            dragTarget_ = DragTarget::Fader;
            dragIndex_ = i;
            dragStartVal_ = getFaderNormValue(f);
            // Direct click jump when not holding Shift
            if (!e.mods.isShiftDown()) {
                const float top = f.trackRect.getY() + 7.0f;
                const float bot = f.trackRect.getBottom() - 7.0f;
                const float norm = std::clamp((bot - p.y) / std::max(1.0f, bot - top), 0.0f, 1.0f);
                setFaderNormValue(f, norm);
                dragStartVal_ = norm;
            }
            repaint();
            return;
        }
    }

    // 4. Hardware Backlit Buttons
    for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
        if (buttons_[static_cast<size_t>(i)].rect.expanded(2.0f).contains(p)) {
            pressedButton_ = i;
            handleButtonClick(buttons_[static_cast<size_t>(i)].action);
            return;
        }
    }

    // 5. Rotary Encoder Dial
    if (p.getDistanceFrom(rotaryCenter_) <= rotaryRadius_ + 5.0f) {
        dragTarget_ = DragTarget::RotaryDial;
        dragStartVal_ = 0.0f;
        return;
    }

    // 6. Performance Knobs (VOLUME, PORTAMENTO)
    if (p.getDistanceFrom(volKnobCenter_) <= perfKnobRadius_ + 5.0f) {
        dragTarget_ = DragTarget::VolKnob;
        dragStartVal_ = processor_.getMasterVolume();
        return;
    }
    if (p.getDistanceFrom(portaKnobCenter_) <= perfKnobRadius_ + 5.0f) {
        dragTarget_ = DragTarget::PortaKnob;
        dragStartVal_ = static_cast<float>(processor_.getRawParam(dm12::P_PORTA_TIME)) / 255.0f;
        return;
    }

    // 7. Pitch & Mod Wheels
    if (pitchWheelLogicalRect().expanded(5.0f).contains(p)) {
        dragTarget_ = DragTarget::PitchWheel;
        const auto r = pitchWheelLogicalRect();
        uiPitchWheelPos_ = std::clamp((r.getCentreY() - p.y) / (r.getHeight() * 0.45f), -1.0f, 1.0f);
        processor_.uiPitchWheel(uiPitchWheelPos_);
        repaint();
        return;
    }
    if (modWheelLogicalRect().expanded(5.0f).contains(p)) {
        dragTarget_ = DragTarget::ModWheel;
        const auto r = modWheelLogicalRect();
        uiModWheelPos_ = std::clamp((r.getBottom() - p.y) / r.getHeight(), 0.0f, 1.0f);
        processor_.uiModWheel(uiModWheelPos_);
        repaint();
        return;
    }

    // 8. 49-key playable keyboard
    float vel = 0.85f;
    const int midi = dm12ui::hitTestKeybed(p, &vel);
    if (midi >= 0) {
        dragTarget_ = DragTarget::Keybed;
        activeMouseKeyMidi_ = midi;
        processor_.uiNoteOn(midi, vel);
        repaint();
    }
}

void OpenAmDm12Editor::mouseDrag(const juce::MouseEvent &e)
{
    const auto p = toLogical(e.position);
    const float dy = dragStartLogical_.y - p.y;
    const float fineScale = e.mods.isShiftDown() ? 0.25f : 1.0f;

    switch (dragTarget_) {
        case DragTarget::Fader:
            if (dragIndex_ >= 0 && dragIndex_ < static_cast<int>(faders_.size())) {
                const auto &f = faders_[static_cast<size_t>(dragIndex_)];
                const float span = std::max(10.0f, f.trackRect.getHeight() - 14.0f);
                const float norm = std::clamp(dragStartVal_ + (dy / span) * fineScale, 0.0f, 1.0f);
                setFaderNormValue(f, norm);
                repaint();
            }
            break;
        case DragTarget::RotaryDial: {
            const float stepPx = e.mods.isShiftDown() ? 16.0f : 6.0f;
            const int steps = static_cast<int>(std::trunc((dy - dragStartVal_) / stepPx));
            if (steps != 0) {
                dragStartVal_ += static_cast<float>(steps) * stepPx;
                rotaryAngle_ += static_cast<float>(steps) * 0.26f;
                dm12ui::adjustSelectedLcdItem(processor_, lcdState_, steps);
                repaint();
            }
            break;
        }
        case DragTarget::VolKnob:
            processor_.setMasterVolumeFromUi(std::clamp(dragStartVal_ + (dy / 130.0f) * fineScale, 0.0f, 1.0f));
            repaint();
            break;
        case DragTarget::PortaKnob: {
            const float n = std::clamp(dragStartVal_ + (dy / 130.0f) * fineScale, 0.0f, 1.0f);
            processor_.setRawParamFromUi(dm12::P_PORTA_TIME, static_cast<uint8_t>(std::lround(n * 255.0f)));
            repaint();
            break;
        }
        case DragTarget::PitchWheel: {
            const auto r = pitchWheelLogicalRect();
            uiPitchWheelPos_ = std::clamp((r.getCentreY() - p.y) / (r.getHeight() * 0.45f), -1.0f, 1.0f);
            processor_.uiPitchWheel(uiPitchWheelPos_);
            repaint();
            break;
        }
        case DragTarget::ModWheel: {
            const auto r = modWheelLogicalRect();
            uiModWheelPos_ = std::clamp((r.getBottom() - p.y) / r.getHeight(), 0.0f, 1.0f);
            processor_.uiModWheel(uiModWheelPos_);
            repaint();
            break;
        }
        case DragTarget::Keybed: {
            float vel = 0.85f;
            const int midi = dm12ui::hitTestKeybed(p, &vel);
            if (midi >= 0 && midi != activeMouseKeyMidi_) {
                if (activeMouseKeyMidi_ >= 0) processor_.uiNoteOff(activeMouseKeyMidi_);
                activeMouseKeyMidi_ = midi;
                processor_.uiNoteOn(midi, vel);
            }
            // Vertical drag on held key sends expressive channel aftertouch!
            const float aft = std::clamp((p.y - dragStartLogical_.y) / 90.0f, 0.0f, 1.0f);
            processor_.uiAftertouch(aft);
            repaint();
            break;
        }
        case DragTarget::Lcd:
            if (dm12ui::handleLcdMouseDrag(p, lcdBezelLogicalRect(), processor_, lcdState_)) {
                repaint();
            }
            break;
        case DragTarget::None:
            break;
    }
}

void OpenAmDm12Editor::mouseUp(const juce::MouseEvent &)
{
    if (dragTarget_ == DragTarget::PitchWheel) {
        uiPitchWheelPos_ = 0.0f;
        processor_.uiPitchWheel(0.0f);
    }
    if (dragTarget_ == DragTarget::Keybed) {
        if (activeMouseKeyMidi_ >= 0) {
            processor_.uiNoteOff(activeMouseKeyMidi_);
            activeMouseKeyMidi_ = -1;
        }
        processor_.uiAftertouch(0.0f);
    }
    dragTarget_ = DragTarget::None;
    dragIndex_ = -1;
    pressedButton_ = -1;
    repaint();
}

void OpenAmDm12Editor::mouseDoubleClick(const juce::MouseEvent &e)
{
    if (browserVisible_) {
        return;
    }
    const auto p = toLogical(e.position);

    for (const auto &f : faders_) {
        if (f.trackRect.expanded(4.0f, 5.0f).contains(p)) {
            const int off = resolveFaderParamOffset(f);
            if (off >= 0 && off < dm12::RAW_PROGRAM_SIZE) {
                const auto &m = dm12::paramMeta(off);
                const uint8_t defByte = m.isSignedInt8
                    ? static_cast<uint8_t>(static_cast<int8_t>(m.defaultVal))
                    : static_cast<uint8_t>(m.defaultVal);
                processor_.setRawParamFromUi(off, defByte);
                repaint();
            }
            return;
        }
    }
    if (p.getDistanceFrom(volKnobCenter_) <= perfKnobRadius_ + 5.0f) {
        processor_.setMasterVolumeFromUi(0.85f);
        repaint();
        return;
    }
    if (p.getDistanceFrom(portaKnobCenter_) <= perfKnobRadius_ + 5.0f) {
        processor_.setRawParamFromUi(dm12::P_PORTA_TIME, 0);
        repaint();
        return;
    }
    if (modWheelLogicalRect().expanded(5.0f).contains(p)) {
        uiModWheelPos_ = 0.0f;
        processor_.uiModWheel(0.0f);
        repaint();
    }
}

void OpenAmDm12Editor::mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &wheel)
{
    if (std::abs(wheel.deltaY) < 0.0001f) {
        return;
    }
    const auto p = toLogical(e.position);
    if (browserVisible_) {
        handleBrowserWheel(wheel.deltaY);
        return;
    }

    const float dir = (wheel.deltaY > 0.0f) ? 1.0f : -1.0f;
    const float step = e.mods.isShiftDown() ? 0.01f : 0.035f;

    for (const auto &f : faders_) {
        if (f.trackRect.expanded(4.0f, 5.0f).contains(p)) {
            setFaderNormValue(f, getFaderNormValue(f) + dir * step);
            repaint();
            return;
        }
    }
    if (lcdBezelLogicalRect().contains(p) || p.getDistanceFrom(rotaryCenter_) <= rotaryRadius_ + 8.0f) {
        const int delta = (dir > 0.0f) ? 1 : -1;
        rotaryAngle_ += static_cast<float>(delta) * 0.22f;
        dm12ui::adjustSelectedLcdItem(processor_, lcdState_, delta);
        repaint();
        return;
    }
    if (p.getDistanceFrom(volKnobCenter_) <= perfKnobRadius_ + 5.0f) {
        processor_.setMasterVolumeFromUi(processor_.getMasterVolume() + dir * step);
        repaint();
        return;
    }
    if (p.getDistanceFrom(portaKnobCenter_) <= perfKnobRadius_ + 5.0f) {
        const int cur = processor_.getRawParam(dm12::P_PORTA_TIME);
        processor_.setRawParamFromUi(dm12::P_PORTA_TIME, static_cast<uint8_t>(std::clamp(cur + static_cast<int>(dir * 8.0f), 0, 255)));
        repaint();
        return;
    }
    if (modWheelLogicalRect().expanded(5.0f).contains(p)) {
        uiModWheelPos_ = std::clamp(uiModWheelPos_ + dir * 0.06f, 0.0f, 1.0f);
        processor_.uiModWheel(uiModWheelPos_);
        repaint();
    }
}

bool OpenAmDm12Editor::keyPressed(const juce::KeyPress &key)
{
    if (key == juce::KeyPress::escapeKey) {
        if (browserVisible_) {
            setPresetBrowserVisible(false);
            return true;
        }
        processor_.uiPanic();
        qwertyNotesDown_.fill(false);
        lcdState_.showBanner("MIDI PANIC (ALL NOTES OFF)");
        repaint();
        return true;
    }

    if (browserVisible_) {
        return false;
    }

    const int midi = qwertyCharToMidi(static_cast<int>(key.getTextCharacter()));
    if (midi >= 0) {
        if (!qwertyNotesDown_[static_cast<size_t>(midi)]) {
            qwertyNotesDown_[static_cast<size_t>(midi)] = true;
            processor_.uiNoteOn(midi, 0.88f);
            repaint();
        }
        return true;
    }
    return false;
}

bool OpenAmDm12Editor::keyStateChanged(bool /*isKeyDown*/)
{
    static const int kWatchChars[] = {
        'z','s','x','d','c','v','g','b','h','n','j','m',',',
        'q','2','w','3','e','r','5','t','6','y','7','u','i'
    };
    bool changed = false;
    for (int ch : kWatchChars) {
        const int midi = qwertyCharToMidi(ch);
        if (midi < 0) continue;
        const bool down = juce::KeyPress::isKeyCurrentlyDown(ch)
                       || (ch >= 'a' && ch <= 'z' && juce::KeyPress::isKeyCurrentlyDown(ch - 32));
        if (qwertyNotesDown_[static_cast<size_t>(midi)] && !down) {
            qwertyNotesDown_[static_cast<size_t>(midi)] = false;
            processor_.uiNoteOff(midi);
            changed = true;
        }
    }
    if (changed) repaint();
    return changed;
}

void OpenAmDm12Editor::focusLost(FocusChangeType)
{
    if (uiPitchWheelPos_ != 0.0f) {
        uiPitchWheelPos_ = 0.0f;
        processor_.uiPitchWheel(0.0f);
    }
    if (activeMouseKeyMidi_ >= 0) {
        processor_.uiNoteOff(activeMouseKeyMidi_);
        activeMouseKeyMidi_ = -1;
    }
    for (int m = 0; m < 128; ++m) {
        if (qwertyNotesDown_[static_cast<size_t>(m)]) {
            qwertyNotesDown_[static_cast<size_t>(m)] = false;
            processor_.uiNoteOff(m);
        }
    }
    repaint();
}

bool OpenAmDm12Editor::isInterestedInFileDrag(const juce::StringArray &files)
{
    for (const auto &f : files) {
        const auto low = f.toLowerCase();
        if (low.endsWith(".syx") || low.endsWith(".zip") || juce::File(f).isDirectory()) {
            return true;
        }
    }
    return false;
}

void OpenAmDm12Editor::fileDragEnter(const juce::StringArray &, int, int)
{
    fileDragHover_ = true;
    repaint();
}

void OpenAmDm12Editor::fileDragExit(const juce::StringArray &)
{
    fileDragHover_ = false;
    repaint();
}

void OpenAmDm12Editor::filesDropped(const juce::StringArray &files, int, int)
{
    fileDragHover_ = false;
    juce::String msg;
    processor_.importSyxOrZipFiles(files, msg);
    browserBankIdx_ = processor_.getCurrentBankIndex();
    browserScrollRow_ = 0;
    lcdState_.showBanner(msg, 3.5);
    repaint();
}

void OpenAmDm12Editor::setLcdPageForTesting(dm12ui::LcdPage page)
{
    lcdState_.setPage(page);
    repaint();
}

void OpenAmDm12Editor::setPresetBrowserVisible(bool visible)
{
    browserVisible_ = visible;
    if (visible) {
        browserBankIdx_ = std::clamp(processor_.getCurrentBankIndex(), 0, std::max(0, processor_.getNumBanks() - 1));
    }
    repaint();
}

void OpenAmDm12Editor::setEnvCurvesModeForTesting(bool curves)
{
    lcdState_.envCurvesMode = curves;
    repaint();
}

void OpenAmDm12Editor::setSyntheticTelemetryForTesting(const dm12::Telemetry &t)
{
    useSyntheticTelem_ = true;
    syntheticTelem_ = t;
    repaint();
}

bool OpenAmDm12Editor::verifyLayoutInvariants(juce::String &reportOut) const
{
    const juce::Rectangle<float> canvas(0.0f, 0.0f, static_cast<float>(dm12ui::PANEL_W), static_cast<float>(dm12ui::PANEL_H));
    struct Box { juce::String name; juce::Rectangle<float> r; };
    std::vector<Box> boxes;

    for (const auto &f : faders_) {
        boxes.push_back({"Fader:" + f.label1 + " " + f.label2, f.trackRect});
    }
    for (const auto &b : buttons_) {
        boxes.push_back({"Btn:" + (b.labelTop.isNotEmpty() ? b.labelTop : b.labelBot), b.rect});
    }
    boxes.push_back({"LCD", lcdBezelLogicalRect()});
    boxes.push_back({"Rotary", {rotaryCenter_.x - rotaryRadius_, rotaryCenter_.y - rotaryRadius_, rotaryRadius_ * 2.0f, rotaryRadius_ * 2.0f}});
    boxes.push_back({"VolKnob", {volKnobCenter_.x - perfKnobRadius_, volKnobCenter_.y - perfKnobRadius_, perfKnobRadius_ * 2.0f, perfKnobRadius_ * 2.0f}});
    boxes.push_back({"PortaKnob", {portaKnobCenter_.x - perfKnobRadius_, portaKnobCenter_.y - perfKnobRadius_, perfKnobRadius_ * 2.0f, perfKnobRadius_ * 2.0f}});
    boxes.push_back({"PitchWheel", pitchWheelLogicalRect()});
    boxes.push_back({"ModWheel", modWheelLogicalRect()});

    int issues = 0;
    juce::String rep;
    for (size_t i = 0; i < boxes.size(); ++i) {
        if (!canvas.contains(boxes[i].r)) {
            rep += "Out of canvas: " + boxes[i].name + "\n";
            ++issues;
        }
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            if (boxes[i].r.intersects(boxes[j].r)) {
                rep += "Overlap: " + boxes[i].name + " vs " + boxes[j].name + "\n";
                ++issues;
            }
        }
    }

    if (faders_.size() != 26) {
        rep += "Expected 26 hardware faders, got " + juce::String(static_cast<int>(faders_.size())) + "\n";
        ++issues;
    }
    if (buttons_.size() != 33) {
        rep += "Expected 33 hardware switches, got " + juce::String(static_cast<int>(buttons_.size())) + "\n";
        ++issues;
    }
    if (dm12ui::getKeybedLayout().size() != 49) {
        rep += "Expected 49 keys (C2..C6), got " + juce::String(static_cast<int>(dm12ui::getKeybedLayout().size())) + "\n";
        ++issues;
    }

    reportOut = rep;
    return issues == 0;
}
