/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Lcd.h"
#include "Dm12Look.h"

#include <algorithm>
#include <cmath>

namespace dm12ui {

namespace {

const juce::Colour kLcdBgTop   (0xFFEAF2F8);
const juce::Colour kLcdBgBot   (0xFFD6E2EC);
const juce::Colour kLcdInk     (0xFF1F2B36);
const juce::Colour kLcdInkMid  (0xFF536373);
const juce::Colour kLcdInkLight(0xFF93A3B3);

inline juce::Rectangle<float> lcdGlassFromBezel(juce::Rectangle<float> bezel)
{
    return bezel.reduced(5.0f, 5.0f);
}

inline float evalCurveNorm(float t, float curveNorm)
{
    const float u = std::clamp(t, 0.0f, 1.0f);
    const float c = std::clamp(curveNorm, -1.0f, 1.0f);
    if (std::abs(c) < 0.01f) {
        return u;
    }
    const float k = c * 3.8f;
    if (k > 0.0f) {
        return (1.0f + k) * u / (1.0f + k * u);
    }
    const float ak = -k;
    return u / (1.0f + ak * (1.0f - u));
}

int ctrlSeqHeaderParamForIndex(int idx) noexcept
{
    switch (idx) {
        case 0: return dm12::P_SEQ_ENABLE;
        case 1: return dm12::P_SEQ_LENGTH;
        case 2: return dm12::P_SEQ_CLOCK;
        case 3: return dm12::P_SEQ_SLEW;
        case 4: return dm12::P_SEQ_SWING;
        case 5: return dm12::P_SEQ_KEY_LOOP;
        default: return -1;
    }
}

void drawMiniEnvGraph(juce::Graphics &g, juce::Rectangle<float> box,
                      const OpenAmDm12Processor &proc, int envIdx,
                      const juce::String &title, bool highlight)
{
    const auto hdr = box.removeFromTop(10.0f);
    g.setColour(highlight ? kLcdInk : kLcdInkMid);
    g.fillRect(hdr);
    g.setFont(Fonts::instance().makeMono(7.5f));
    g.setColour(kLcdBgTop);
    g.drawText(title, hdr, juce::Justification::centred);

    g.setColour(kLcdInk.withAlpha(0.35f));
    g.drawRect(box, 0.7f);

    const int base = dm12::P_ENV1_A + envIdx * 9;
    const float a = std::max(0.06f, static_cast<float>(proc.getRawParam(base + 0)) / 255.0f);
    const float d = std::max(0.08f, static_cast<float>(proc.getRawParam(base + 1)) / 255.0f);
    const float s = static_cast<float>(proc.getRawParam(base + 2)) / 255.0f;
    const float r = std::max(0.08f, static_cast<float>(proc.getRawParam(base + 3)) / 255.0f);
    const float ac = (static_cast<float>(proc.getRawParam(base + 5)) - 128.0f) / 127.0f;
    const float dc = (static_cast<float>(proc.getRawParam(base + 6)) - 128.0f) / 127.0f;
    const float sc = (static_cast<float>(proc.getRawParam(base + 7)) - 128.0f) / 127.0f;
    const float rc = (static_cast<float>(proc.getRawParam(base + 8)) - 128.0f) / 127.0f;

    const auto plot = box.reduced(1.5f, 1.5f);
    const float w = plot.getWidth();
    const float h = plot.getHeight();
    const float tot = a + d + 0.35f + r;
    const float wA = (a / tot) * w;
    const float wD = (d / tot) * w;
    const float wS = (0.35f / tot) * w;
    const float wR = (r / tot) * w;

    juce::Path envPath;
    const float x0 = plot.getX();
    const float yBot = plot.getBottom();
    envPath.startNewSubPath(x0, yBot);

    constexpr int kSegPts = 10;
    for (int i = 1; i <= kSegPts; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSegPts);
        const float y = yBot - evalCurveNorm(t, ac) * h;
        envPath.lineTo(x0 + t * wA, y);
    }
    for (int i = 1; i <= kSegPts; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSegPts);
        const float lvl = 1.0f + (s - 1.0f) * evalCurveNorm(t, dc);
        envPath.lineTo(x0 + wA + t * wD, yBot - lvl * h);
    }

    // Sustain slope driven by SUS_CURVE (base + 7): center 128 = flat, >128 rises toward 1.0, <128 decays toward 0.0
    const float sTarget = (sc >= 0.0f) ? (s + (1.0f - s) * sc * 0.85f)
                                       : (s * (1.0f + sc * 0.85f));
    const float sEnd = std::clamp(sTarget, 0.0f, 1.0f);
    for (int i = 1; i <= kSegPts; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSegPts);
        const float shaped = (std::abs(sc) > 0.05f) ? evalCurveNorm(t, sc * 0.5f) : t;
        const float lvl = s + (sEnd - s) * shaped;
        envPath.lineTo(x0 + wA + wD + t * wS, yBot - lvl * h);
    }

    for (int i = 1; i <= kSegPts; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(kSegPts);
        const float lvl = sEnd * (1.0f - evalCurveNorm(t, rc));
        envPath.lineTo(x0 + wA + wD + wS + t * wR, yBot - lvl * h);
    }

    juce::Path fillPath = envPath;
    fillPath.lineTo(plot.getRight(), yBot);
    fillPath.closeSubPath();

    g.setColour(kLcdInkMid.withAlpha(highlight ? 0.55f : 0.42f));
    g.fillPath(fillPath);
    g.setColour(kLcdInk);
    g.strokePath(envPath, juce::PathStrokeType(1.1f));
}

void drawWaveformPlot(juce::Graphics &g, juce::Rectangle<float> box,
                      const OpenAmDm12Processor &proc, const dm12::Telemetry &telem,
                      bool reducedMotion)
{
    g.setColour(kLcdInk.withAlpha(0.28f));
    g.drawRect(box, 0.7f);

    const auto plot = box.reduced(2.5f, 2.5f);
    const float cx = plot.getX();
    const float cy = plot.getCentreY();
    const float w = plot.getWidth();
    const float amp = plot.getHeight() * 0.42f;

    const int lastOff = proc.getLastEditedParamOffset();
    const int shape = proc.getRawParam(dm12::P_LFO1_SHAPE);
    const float phaseShift = reducedMotion ? 0.0f : telem.lfo1Phase;
    const float detuneNorm = static_cast<float>(proc.getRawParam(dm12::P_UNISON_DETUNE)) / 255.0f;

    const int numLines = (lastOff == dm12::P_UNISON_DETUNE || proc.getRawParam(dm12::P_POLY_MODE) != dm12::POLY_36) ? 7 : 3;
    for (int k = 0; k < numLines; ++k) {
        const float spread = (numLines > 1)
            ? (static_cast<float>(k) / static_cast<float>(numLines - 1) - 0.5f) * (0.26f * std::max(0.32f, detuneNorm))
            : 0.0f;
        juce::Path wave;
        constexpr int kPts = 48;
        for (int i = 0; i <= kPts; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(kPts);
            const float ph = std::fmod(u * 1.15f + phaseShift * 0.35f + spread + 4.0f, 1.0f);
            float yv = 0.0f;
            if (lastOff == dm12::P_OSC2_TMOD_DEPTH) {
                const float nw = (static_cast<float>(proc.getRawParam(dm12::P_OSC2_TMOD_DEPTH)) / 255.0f) * 0.30f;
                const float e1 = 0.25f - 0.5f * nw;
                const float e2 = 0.25f + 0.5f * nw;
                const float e3 = 0.75f - 0.5f * nw;
                const float e4 = 0.75f + 0.5f * nw;
                if (ph < e1) yv = 1.0f;
                else if (ph < e2) yv = -1.0f;
                else if (ph < 0.5f) yv = 1.0f;
                else if (ph < e3) yv = -1.0f;
                else if (ph < e4) yv = 1.0f;
                else yv = -1.0f;
            } else {
                switch (shape) {
                    case dm12::LFO_TRI:     yv = (ph < 0.25f) ? ph * 4.0f : (ph < 0.75f ? 2.0f - ph * 4.0f : ph * 4.0f - 4.0f); break;
                    case dm12::LFO_SQUARE:  yv = (ph < 0.5f) ? 0.92f : -0.92f; break;
                    case dm12::LFO_RAMP_UP: yv = 2.0f * ph - 1.0f; break;
                    case dm12::LFO_RAMP_DN: yv = 1.0f - 2.0f * ph; break;
                    default:                yv = std::sin(ph * 6.283185f); break;
                }
            }
            const float px = cx + u * w;
            const float py = cy - yv * amp;
            if (i == 0) wave.startNewSubPath(px, py);
            else wave.lineTo(px, py);
        }
        g.setColour(k == 0 ? kLcdInk : kLcdInkMid.withAlpha(0.38f));
        g.strokePath(wave, juce::PathStrokeType(k == 0 ? 1.3f : 0.75f));
    }
}

void drawProgScreen(juce::Graphics &g, juce::Rectangle<float> glass,
                    const OpenAmDm12Processor &proc, const Dm12LcdState &state,
                    const dm12::Telemetry &telem, bool reducedMotion)
{
    const auto prog = proc.getCurrentProgramCopy();
    const auto stored = proc.getStoredProgramCopy();
    const int bankIdx = proc.getCurrentBankIndex();
    const int slotIdx = proc.getCurrentSlotIndex();
    const int safeBank = std::max(0, bankIdx);
    const juce::String bankPrefix = (safeBank < 26)
        ? juce::String::charToString(static_cast<juce::juce_wchar>('A' + safeBank))
        : ("B" + juce::String(safeBank + 1));

    const auto topBar = glass.removeFromTop(14.0f);
    g.setColour(kLcdInk);
    g.fillRect(topBar);
    g.setFont(Fonts::instance().makeMono(9.2f));
    g.setColour(kLcdBgTop);

    const juce::String star = proc.isProgramModified() ? "*" : " ";
    // Avoid juce::String::formatted("%s", const char*): Windows _vsnwprintf reads %s as UTF-16LE.
    const juce::String slotStr = bankPrefix + "-" + juce::String(slotIdx + 1).paddedLeft('0', 2)
                               + star + juce::String(prog.name());
    g.drawText(slotStr, topBar.reduced(3.0f, 0.0f), juce::Justification::centredLeft, true);

    g.setFont(Fonts::instance().makeMono(7.5f));
    g.setColour(kLcdBgBot.withAlpha(0.85f));
    g.drawText("[LIST]", topBar.reduced(2.0f, 0.0f), juce::Justification::centredRight);

    const auto metaBar = glass.removeFromTop(11.0f);
    g.setColour(kLcdInk);
    g.setFont(Fonts::instance().makeMono(7.6f));
    const juce::String catStr = dm12::categoryName(prog.category());
    const juce::String seqStr = (prog.get(dm12::P_SEQ_ENABLE) != 0) ? "SEQ ON"
                              : (prog.get(dm12::P_ARP_ON) != 0 ? "ARP ON" : "SEQ OFF");
    const juce::String bpmStr = juce::String::formatted("BPM:%d", 20 + static_cast<int>(prog.get(dm12::P_ARP_RATE)));
    g.drawText(catStr, metaBar.withTrimmedLeft(3.0f), juce::Justification::centredLeft);
    g.drawText(seqStr, metaBar, juce::Justification::centred);
    g.drawText(bpmStr, metaBar.withTrimmedRight(3.0f), juce::Justification::centredRight);
    g.setColour(kLcdInk.withAlpha(0.35f));
    g.drawHorizontalLine(static_cast<int>(metaBar.getBottom()), glass.getX(), glass.getRight());

    const auto botBar = glass.removeFromBottom(14.0f);
    g.setColour(kLcdInk);
    g.fillRect(botBar);
    g.setColour(kLcdBgTop);
    g.setFont(Fonts::instance().makeMono(8.3f));

    const double nowSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const int lastOff = proc.getLastEditedParamOffset();
    if (state.transientBanner.isNotEmpty() && nowSec < state.bannerExpireTime) {
        g.drawText(state.transientBanner, botBar.reduced(3.0f, 0.0f), juce::Justification::centredLeft, true);
    } else if (proc.isCompareActive()) {
        g.drawText("COMPARE: STORED PATCH", botBar.reduced(3.0f, 0.0f), juce::Justification::centred);
    } else {
        const auto &meta = dm12::paramMeta(lastOff);
        const uint8_t curVal = proc.getRawParam(lastOff);
        const juce::String valStr = juce::String(meta.name) + ": " + dm12::formatParamValue(lastOff, curVal);
        g.drawText(valStr, botBar.reduced(3.0f, 0.0f), juce::Justification::centredLeft, true);
    }

    const auto envArea = glass.removeFromBottom(36.0f).reduced(2.0f, 1.5f);
    const float envW = envArea.getWidth() / 3.0f;
    drawMiniEnvGraph(g, juce::Rectangle<float>(envArea.getX(), envArea.getY(), envW - 1.0f, envArea.getHeight()),
                     proc, 0, "VCA ENV", state.selectedEnv == 0);
    drawMiniEnvGraph(g, juce::Rectangle<float>(envArea.getX() + envW + 0.5f, envArea.getY(), envW - 1.0f, envArea.getHeight()),
                     proc, 1, "VCF ENV", state.selectedEnv == 1);
    drawMiniEnvGraph(g, juce::Rectangle<float>(envArea.getX() + envW * 2.0f + 1.0f, envArea.getY(), envW - 1.0f, envArea.getHeight()),
                     proc, 2, "MOD ENV", state.selectedEnv == 2);

    const auto midArea = glass.reduced(2.0f, 2.0f);
    const auto leftCol = midArea.withWidth(38.0f);
    const auto rightPlot = midArea.withTrimmedLeft(40.0f);

    g.setColour(kLcdInk.withAlpha(0.4f));
    g.drawRect(leftCol.withHeight(19.0f), 0.7f);
    g.setFont(Fonts::instance().makeMono(7.5f));
    g.setColour(kLcdInk);
    const juce::String modeTxt = proc.isUnisonActive()
        ? ((proc.isUnisonPoly() ? "UNI-" : "MON-") + juce::String(proc.getActiveUnisonVoiceCount()))
        : juce::String(dm12::polyModeName(prog.get(dm12::P_POLY_MODE)));
    const int uniModel = proc.getAnalogUnisonModel();
    const juce::String subModeTxt = state.envCurvesMode ? "CURVES"
        : (proc.isUnisonActive() && uniModel > 0 ? (uniModel == 2 ? "ANLG-F" : "ANALOG") : "36-VOX");
    g.drawText(modeTxt, leftCol.withHeight(10.0f), juce::Justification::centred);
    g.drawText(subModeTxt, leftCol.withTop(leftCol.getY() + 9.0f).withHeight(10.0f), juce::Justification::centred);

    const uint8_t curByte = proc.getRawParam(lastOff);
    const uint8_t stoByte = stored.get(lastOff);
    g.setFont(Fonts::instance().makeMono(7.8f));
    g.drawText(juce::String::formatted("%3d", static_cast<int>(curByte)),
               leftCol.withTop(leftCol.getBottom() - 18.0f).withHeight(9.0f), juce::Justification::centred);
    g.setColour(kLcdInkMid);
    g.drawText(juce::String::formatted("%3d", static_cast<int>(stoByte)),
               leftCol.withTop(leftCol.getBottom() - 9.0f).withHeight(9.0f), juce::Justification::centred);

    drawWaveformPlot(g, rightPlot, proc, telem, reducedMotion);
}

void drawModMatrixScreen(juce::Graphics &g, juce::Rectangle<float> glass,
                         const OpenAmDm12Processor &proc, const Dm12LcdState &state)
{
    const auto hdr = glass.removeFromTop(13.0f);
    g.setColour(kLcdInk);
    g.fillRect(hdr);
    g.setFont(Fonts::instance().makeMono(8.5f));
    g.setColour(kLcdBgTop);
    g.drawText("MOD MATRIX (8 SLOTS)", hdr.reduced(3.0f, 0.0f), juce::Justification::centredLeft);

    const auto colHdr = glass.removeFromTop(10.0f);
    g.setFont(Fonts::instance().makeMono(7.2f));
    g.setColour(kLcdInkMid);
    g.drawText("# SOURCE   DEST     DEP", colHdr.reduced(2.0f, 0.0f), juce::Justification::centredLeft);
    g.setColour(kLcdInk.withAlpha(0.3f));
    g.drawHorizontalLine(static_cast<int>(colHdr.getBottom()), glass.getX(), glass.getRight());

    const auto bot = glass.removeFromBottom(11.0f);
    const float rowH = glass.getHeight() / 8.0f;

    for (int s = 0; s < dm12::NUM_MOD_SLOTS; ++s) {
        const auto row = juce::Rectangle<float>(glass.getX(), glass.getY() + static_cast<float>(s) * rowH,
                                                glass.getWidth(), rowH);
        const bool sel = (state.selectedRow == s);
        const int src = proc.getRawParam(dm12::P_MOD1_SRC + s * 3);
        const int dst = proc.getRawParam(dm12::P_MOD1_DST + s * 3);
        const int dep = static_cast<int>(proc.getRawParam(dm12::P_MOD1_DEP + s * 3)) - 128;

        if (sel) {
            g.setColour(kLcdInk.withAlpha(0.14f));
            g.fillRect(row);
        }

        const auto rNum = row.withWidth(12.0f);
        const auto rSrc = juce::Rectangle<float>(row.getX() + 12.0f, row.getY(), 46.0f, rowH);
        const auto rDst = juce::Rectangle<float>(row.getX() + 58.0f, row.getY(), 48.0f, rowH);
        const auto rDep = juce::Rectangle<float>(row.getX() + 106.0f, row.getY(), row.getWidth() - 107.0f, rowH);

        auto highlightCell = [&](juce::Rectangle<float> cell, int colIdx) {
            if (sel && state.modColumn == colIdx) {
                g.setColour(kLcdInk);
                g.fillRect(cell.reduced(0.5f, 0.5f));
                return true;
            }
            return false;
        };

        g.setFont(Fonts::instance().makeMono(7.2f));
        g.setColour(kLcdInkMid);
        g.drawText(juce::String(s + 1), rNum, juce::Justification::centred);

        const bool invS = highlightCell(rSrc, 0);
        g.setColour(invS ? kLcdBgTop : (src == 0 ? kLcdInkLight : kLcdInk));
        g.drawText(dm12::modSourceName(src), rSrc.reduced(1.0f, 0.0f), juce::Justification::centredLeft, false);

        const bool invD = highlightCell(rDst, 1);
        g.setColour(invD ? kLcdBgTop : (dst == 0 ? kLcdInkLight : kLcdInk));
        g.drawText(dm12::modDestName(dst), rDst.reduced(1.0f, 0.0f), juce::Justification::centredLeft, false);

        const bool invP = highlightCell(rDep, 2);
        const float midX = rDep.getCentreX();
        const float barW = (static_cast<float>(dep) / 128.0f) * (rDep.getWidth() * 0.45f);
        g.setColour(invP ? kLcdBgTop.withAlpha(0.35f) : kLcdInkMid.withAlpha(0.4f));
        if (barW >= 0.0f) {
            g.fillRect(midX, rDep.getY() + 1.5f, barW, rowH - 3.0f);
        } else {
            g.fillRect(midX + barW, rDep.getY() + 1.5f, -barW, rowH - 3.0f);
        }
        g.setColour(invP ? kLcdBgTop : kLcdInk);
        g.drawText(juce::String::formatted("%+d", dep), rDep.reduced(1.0f, 0.0f), juce::Justification::centredRight);
    }

    g.setColour(kLcdInk);
    g.fillRect(bot);
    g.setFont(Fonts::instance().makeMono(7.2f));
    g.setColour(kLcdBgTop);
    g.drawText("CLICK CELL | R-CLK MENU", bot.reduced(2.0f, 0.0f), juce::Justification::centred);
}

void drawCtrlSeqScreen(juce::Graphics &g, juce::Rectangle<float> glass,
                       const OpenAmDm12Processor &proc, const Dm12LcdState &state,
                       const dm12::Telemetry &telem)
{
    const auto hdr = glass.removeFromTop(13.0f);
    g.setColour(kLcdInk);
    g.fillRect(hdr);

    const bool seqOn = proc.getRawParam(dm12::P_SEQ_ENABLE) != 0;
    const int len = static_cast<int>(proc.getRawParam(dm12::P_SEQ_LENGTH)) + 1;
    const juce::String clk = dm12::seqClockName(proc.getRawParam(dm12::P_SEQ_CLOCK));

    // Three clickable header chips: [ON/OFF] | [LEN] | [CLK]
    const float thirdW = hdr.getWidth() / 3.0f;
    const juce::String hdrTxts[3] = {
        seqOn ? "SEQ:ON" : "SEQ:OFF",
        juce::String::formatted("LEN:%02d", len),
        "CLK:" + clk
    };
    g.setFont(Fonts::instance().makeMono(7.5f));
    for (int i = 0; i < 3; ++i) {
        const auto cell = juce::Rectangle<float>(hdr.getX() + static_cast<float>(i) * thirdW, hdr.getY(), thirdW, hdr.getHeight());
        const bool foc = (state.ctrlSeqHeaderFocus == i);
        if (foc) {
            g.setColour(kLcdBgTop);
            g.fillRect(cell.reduced(1.0f, 1.0f));
        }
        g.setColour(foc ? kLcdInk : kLcdBgTop);
        g.drawText(hdrTxts[i], cell.reduced(1.0f, 0.0f), juce::Justification::centred, false);
    }

    // Three clickable sub-bar chips: [SLW] | [SWG] | [MODE]
    const auto subBar = glass.removeFromTop(12.0f);
    const int slew = proc.getRawParam(dm12::P_SEQ_SLEW);
    const int swing = 50 + std::min<int>(proc.getRawParam(dm12::P_SEQ_SWING), 25);
    const juce::String modeStr = dm12::seqKeyLoopName(proc.getRawParam(dm12::P_SEQ_KEY_LOOP));
    const juce::String subTxts[3] = {
        juce::String::formatted("SLW:%d", slew),
        juce::String::formatted("SWG:%d%%", swing),
        modeStr
    };
    g.setFont(Fonts::instance().makeMono(7.2f));
    for (int i = 0; i < 3; ++i) {
        const auto cell = juce::Rectangle<float>(subBar.getX() + static_cast<float>(i) * thirdW, subBar.getY(), thirdW, subBar.getHeight());
        const bool foc = (state.ctrlSeqHeaderFocus == (i + 3));
        if (foc) {
            g.setColour(kLcdInk);
            g.fillRect(cell.reduced(0.5f, 0.5f));
        }
        g.setColour(foc ? kLcdBgTop : kLcdInk);
        g.drawText(subTxts[i], cell.reduced(1.0f, 0.0f), juce::Justification::centred, false);
    }
    g.setColour(kLcdInk.withAlpha(0.35f));
    g.drawHorizontalLine(static_cast<int>(subBar.getBottom()), glass.getX(), glass.getRight());

    const auto bot = glass.removeFromBottom(12.0f);

    const auto chart = glass.reduced(3.0f, 4.0f);
    const float midY = chart.getCentreY();
    g.setColour(kLcdInk.withAlpha(0.35f));
    g.drawHorizontalLine(static_cast<int>(midY), chart.getX(), chart.getRight());

    const float stepW = chart.getWidth() / 32.0f;
    for (int s = 0; s < dm12::NUM_SEQ_STEPS; ++s) {
        const float sx = chart.getX() + static_cast<float>(s) * stepW;
        const bool inRange = (s < len);
        const bool isPlayhead = seqOn && (telem.seqCurrentStep == s);
        const bool isSelected = (state.ctrlSeqHeaderFocus < 0 && state.selectedRow == s);
        const uint8_t raw = proc.getRawParam(dm12::P_SEQ_STEP1 + s);

        if (isPlayhead) {
            g.setColour(kLcdInk.withAlpha(0.18f));
            g.fillRect(sx, chart.getY(), stepW, chart.getHeight());
        }

        if (raw == 0) {
            g.setColour(inRange ? kLcdInkMid : kLcdInkLight);
            g.drawLine(sx + 0.8f, midY - 2.0f, sx + stepW - 0.8f, midY + 2.0f, 0.8f);
            g.drawLine(sx + 0.8f, midY + 2.0f, sx + stepW - 0.8f, midY - 2.0f, 0.8f);
        } else {
            const float norm = (static_cast<float>(raw) - 128.0f) / 127.0f;
            const float bh = std::abs(norm) * (chart.getHeight() * 0.46f);
            const float by = (norm >= 0.0f) ? (midY - bh) : midY;
            g.setColour(inRange ? (isSelected ? kLcdInk : kLcdInk.withAlpha(0.82f))
                                : kLcdInkLight.withAlpha(0.45f));
            g.fillRect(sx + 0.6f, by, std::max(1.5f, stepW - 1.2f), std::max(1.5f, bh));
        }
    }

    g.setColour(kLcdInk);
    g.fillRect(bot);
    g.setFont(Fonts::instance().makeMono(7.2f));
    g.setColour(kLcdBgTop);
    if (state.ctrlSeqHeaderFocus >= 0) {
        const int off = ctrlSeqHeaderParamForIndex(state.ctrlSeqHeaderFocus);
        const auto &meta = dm12::paramMeta(off);
        g.drawText(juce::String(meta.name) + ": " + dm12::formatParamValue(off, proc.getRawParam(off)) + " (DIAL/+/-)",
                   bot.reduced(2.0f, 0.0f), juce::Justification::centredLeft, true);
    } else {
        const int selStep = std::clamp(state.selectedRow, 0, 31);
        const juce::String stepTxt = "STEP " + juce::String(selStep + 1).paddedLeft('0', 2) + ": "
            + dm12::formatParamValue(dm12::P_SEQ_STEP1 + selStep, proc.getRawParam(dm12::P_SEQ_STEP1 + selStep))
            + "  (R-CLK SKIP)";
        g.drawText(stepTxt, bot.reduced(2.0f, 0.0f), juce::Justification::centredLeft, true);
    }
}

void drawFxBypassedScreen(juce::Graphics &g, juce::Rectangle<float> glass, const OpenAmDm12Processor &proc)
{
    const auto hdr = glass.removeFromTop(14.0f);
    g.setColour(kLcdInk);
    g.fillRect(hdr);
    g.setFont(Fonts::instance().makeMono(8.5f));
    g.setColour(kLcdBgTop);
    g.drawText("FX BYPASSED (DRY SYNTH)", hdr.reduced(3.0f, 0.0f), juce::Justification::centred);

    const auto prog = proc.getCurrentProgramCopy();
    g.setColour(kLcdInk);
    g.setFont(Fonts::instance().makeMono(8.0f));
    g.drawText("CLEAN-ROOM 36-VOICE PATH", glass.removeFromTop(16.0f).reduced(4.0f, 0.0f), juce::Justification::centred);

    g.setFont(Fonts::instance().makeMono(7.4f));
    g.setColour(kLcdInkMid);
    g.drawText("Hardware FX DSP skipped.", glass.removeFromTop(12.0f).reduced(4.0f, 0.0f), juce::Justification::centred);
    g.drawText("SysEx FX bytes 165..222", glass.removeFromTop(11.0f).reduced(4.0f, 0.0f), juce::Justification::centred);
    g.drawText("preserved 100% bit-exact.", glass.removeFromTop(11.0f).reduced(4.0f, 0.0f), juce::Justification::centred);

    const auto box = glass.reduced(5.0f, 4.0f).withHeight(34.0f);
    g.setColour(kLcdInk.withAlpha(0.35f));
    g.drawRect(box, 0.7f);
    g.setFont(Fonts::instance().makeMono(7.3f));
    g.setColour(kLcdInk);
    const juce::String slots = juce::String::formatted("SYX FX: R=%d S1=%d S2=%d",
        static_cast<int>(prog.get(165)), static_cast<int>(prog.get(166)), static_cast<int>(prog.get(179)));
    const juce::String slots2 = juce::String::formatted("        S3=%d S4=%d M=%d",
        static_cast<int>(prog.get(192)), static_cast<int>(prog.get(205)), static_cast<int>(prog.get(222)));
    g.drawText(slots, box.withHeight(16.0f).reduced(3.0f, 0.0f), juce::Justification::centredLeft);
    g.drawText(slots2, box.withTrimmedTop(15.0f).reduced(3.0f, 0.0f), juce::Justification::centredLeft);
}

void drawMenuListScreen(juce::Graphics &g, juce::Rectangle<float> glass,
                        const OpenAmDm12Processor &proc, const Dm12LcdState &state)
{
    juce::String title;
    switch (state.page) {
        case LcdPage::ArpEdit:  title = "ARP / SEQ EDIT"; break;
        case LcdPage::Lfo1Edit: title = "LFO 1 PARAMETERS"; break;
        case LcdPage::Lfo2Edit: title = "LFO 2 PARAMETERS"; break;
        case LcdPage::Osc1Edit: title = "OSC 1 PARAMETERS"; break;
        case LcdPage::Osc2Edit: title = "OSC 2 PARAMETERS"; break;
        case LcdPage::PolyEdit: title = "POLY / VOICE EDIT"; break;
        case LcdPage::VcfEdit:  title = "VCF PARAMETERS"; break;
        case LcdPage::VcaEdit:  title = "VCA PARAMETERS"; break;
        case LcdPage::EnvEdit:
            title = (state.selectedEnv == 0 ? "VCA ENV" : (state.selectedEnv == 1 ? "VCF ENV" : "MOD ENV"));
            title += state.envCurvesMode ? " CURVES" : " EDIT";
            break;
        case LcdPage::Global:   title = "GLOBAL SETTINGS"; break;
        case LcdPage::Compare:  title = "COMPARE PATCH"; break;
        case LcdPage::Write:    title = "WRITE / EXPORT .SYX"; break;
        default:                title = "EDIT"; break;
    }

    const auto hdr = glass.removeFromTop(14.0f);
    g.setColour(kLcdInk);
    g.fillRect(hdr);
    g.setFont(Fonts::instance().makeMono(8.3f));
    g.setColour(kLcdBgTop);
    g.drawText(title, hdr.reduced(3.0f, 0.0f), juce::Justification::centredLeft);

    const auto items = state.getMenuItemsForCurrentPage();
    if (items.empty()) {
        return;
    }

    const auto bot = glass.removeFromBottom(12.0f);
    constexpr int kMaxVis = 7;
    const int sel = std::clamp(state.selectedRow, 0, static_cast<int>(items.size()) - 1);
    const int startIdx = std::clamp(sel - kMaxVis / 2, 0, std::max(0, static_cast<int>(items.size()) - kMaxVis));
    const float rowH = glass.getHeight() / static_cast<float>(kMaxVis);

    for (int r = 0; r < kMaxVis && (startIdx + r) < static_cast<int>(items.size()); ++r) {
        const int idx = startIdx + r;
        const auto &item = items[static_cast<size_t>(idx)];
        const bool isSel = (idx == sel);
        const auto rowRect = juce::Rectangle<float>(glass.getX(), glass.getY() + static_cast<float>(r) * rowH,
                                                    glass.getWidth(), rowH);
        if (isSel) {
            g.setColour(kLcdInk);
            g.fillRect(rowRect);
        }

        juce::String valStr;
        if (item.paramOffset >= 0) {
            valStr = dm12::formatParamValue(item.paramOffset, proc.getRawParam(item.paramOffset));
        } else {
            switch (item.customAction) {
                case 1: valStr = proc.isPitchBendHeldOnly() ? "HELD" : "ALL"; break;
                case 2: valStr = "PRESS +/YES"; break;
                case 3: valStr = juce::String(proc.getOctaveShift()); break;
                case 7: {
                    const int gt = proc.getGlobalTranspose();
                    valStr = (gt > 0 ? "+" : "") + juce::String(gt) + " st";
                    break;
                }
                case 4: valStr = "OPEN LIST"; break;
                case 8: valStr = ".SYX/.ZIP"; break;
                case 5: valStr = "RESCAN"; break;
                case 6: valStr = "ALL OFF"; break;
                case 10: valStr = "SAVE USER"; break;
                case 11: valStr = ".SYX (291B)"; break;
                case 12: valStr = ".SYX BANK"; break;
                case 13: valStr = "RESET INIT"; break;
                case 14: valStr = "SEQ GRID >"; break;
                case 15: valStr = proc.isCompareActive() ? "STORED" : "EDITED"; break;
                case 16: {
                    const auto cur = proc.getCurrentProgramCopy();
                    const auto sto = proc.getStoredProgramCopy();
                    int diffs = 0;
                    for (int k = 0; k < dm12::RAW_PROGRAM_SIZE; ++k) {
                        if (dm12::isSynthParam(k) && cur.raw[static_cast<size_t>(k)] != sto.raw[static_cast<size_t>(k)]) {
                            ++diffs;
                        }
                    }
                    valStr = juce::String(diffs) + " DIFFS";
                    break;
                }
                default: break;
            }
        }

        g.setFont(Fonts::instance().makeMono(7.6f));
        g.setColour(isSel ? kLcdBgTop : kLcdInk);
        g.drawText((isSel ? ">" : " ") + item.label, rowRect.reduced(2.0f, 0.0f), juce::Justification::centredLeft, false);
        g.drawText(valStr, rowRect.reduced(3.0f, 0.0f), juce::Justification::centredRight, false);
    }

    g.setColour(kLcdInk);
    g.fillRect(bot);
    g.setFont(Fonts::instance().makeMono(7.2f));
    g.setColour(kLcdBgTop);
    g.drawText("UP/DN SELECT | +/- OR DIAL", bot.reduced(2.0f, 0.0f), juce::Justification::centred);
}

} // namespace

void Dm12LcdState::setPage(LcdPage p)
{
    if (page != p) {
        page = p;
        selectedRow = 0;
        ctrlSeqHeaderFocus = -1;
    }
}

void Dm12LcdState::showBanner(const juce::String &msg, double seconds)
{
    transientBanner = msg;
    bannerExpireTime = juce::Time::getMillisecondCounterHiRes() * 0.001 + seconds;
}

std::vector<LcdMenuItem> Dm12LcdState::getMenuItemsForCurrentPage() const
{
    switch (page) {
        case LcdPage::ArpEdit:
            return {
                {"ARP ON/OFF",  dm12::P_ARP_ON, 0},
                {"ARP MODE",    dm12::P_ARP_MODE, 0},
                {"ARP BPM",     dm12::P_ARP_RATE, 0},
                {"ARP CLOCK",   dm12::P_ARP_CLOCK, 0},
                {"OCTAVES",     dm12::P_ARP_OCTAVES, 0},
                {"GATE TIME",   dm12::P_ARP_GATE, 0},
                {"PATTERN",     dm12::P_ARP_PATTERN, 0},
                {"SWING",       dm12::P_ARP_SWING, 0},
                {"HOLD",        dm12::P_ARP_HOLD, 0},
                {"KEY SYNC",    dm12::P_ARP_KEY_SYNC, 0},
                {"SEQ ON/OFF",  dm12::P_SEQ_ENABLE, 0},
                {"SEQ LENGTH",  dm12::P_SEQ_LENGTH, 0},
                {"SEQ CLOCK",   dm12::P_SEQ_CLOCK, 0},
                {"SEQ SLEW",    dm12::P_SEQ_SLEW, 0},
                {"SEQ SWING",   dm12::P_SEQ_SWING, 0},
                {"SEQ MODE",    dm12::P_SEQ_KEY_LOOP, 0},
                {"CTRL SEQ",    -1, 14},
            };
        case LcdPage::Lfo1Edit:
            return {
                {"SHAPE",       dm12::P_LFO1_SHAPE, 0},
                {"RATE",        dm12::P_LFO1_RATE, 0},
                {"DELAY/FADE",  dm12::P_LFO1_DELAY, 0},
                {"SLEW RATE",   dm12::P_LFO1_SLEW, 0},
                {"KEY SYNC",    dm12::P_LFO1_KEY_SYNC, 0},
                {"ARP SYNC",    dm12::P_LFO1_ARP_SYNC, 0},
                {"PHASE/MONO",  dm12::P_LFO1_MONO_MODE, 0},
            };
        case LcdPage::Lfo2Edit:
            return {
                {"SHAPE",       dm12::P_LFO2_SHAPE, 0},
                {"RATE",        dm12::P_LFO2_RATE, 0},
                {"DELAY/FADE",  dm12::P_LFO2_DELAY, 0},
                {"SLEW RATE",   dm12::P_LFO2_SLEW, 0},
                {"KEY SYNC",    dm12::P_LFO2_KEY_SYNC, 0},
                {"ARP SYNC",    dm12::P_LFO2_ARP_SYNC, 0},
                {"PHASE/MONO",  dm12::P_LFO2_MONO_MODE, 0},
            };
        case LcdPage::Osc1Edit:
            return {
                {"OSC1 RANGE",  dm12::P_OSC1_RANGE, 0},
                {"PWM SOURCE",  dm12::P_OSC1_PWM_SRC, 0},
                {"PMOD SRC",    dm12::P_OSC1_PMOD_SEL, 0},
                {"PMOD MODE",   dm12::P_OSC1_PMOD_MODE, 0},
                {"AFT>PITCH",   dm12::P_OSC1_AFT_PITCH, 0},
                {"MW>PITCH",    dm12::P_OSC1_MW_PITCH, 0},
                {"KEY RESET",   dm12::P_OSC_KEY_RESET, 0},
            };
        case LcdPage::Osc2Edit:
            return {
                {"OSC2 RANGE",  dm12::P_OSC2_RANGE, 0},
                {"TMOD SRC",    dm12::P_OSC2_TMOD_SRC, 0},
                {"PMOD SRC",    dm12::P_OSC2_PMOD_SEL, 0},
                {"AFT>PITCH",   dm12::P_OSC2_AFT_PITCH, 0},
                {"MW>PITCH",    dm12::P_OSC2_MW_PITCH, 0},
                {"PBEND UP",    dm12::P_PBEND_UP, 0},
                {"PBEND DN",    dm12::P_PBEND_DOWN, 0},
            };
        case LcdPage::PolyEdit:
            return {
                {"POLYPHONY",   dm12::P_POLY_MODE, 0},
                {"PRIORITY",    dm12::P_VOICE_PRIORITY, 0},
                {"ENV TRIG",    dm12::P_ENV_TRIG_MODE, 0},
                {"UNI DETUNE",  dm12::P_UNISON_DETUNE, 0},
                {"PAN SPREAD",  dm12::P_VCA_PAN_SPREAD, 0},
                {"KEY RESET",   dm12::P_OSC_KEY_RESET, 0},
                {"VOICE DRFT",  dm12::P_VOICE_DRIFT, 0},
                {"PARAM DRFT",  dm12::P_PARAM_DRIFT, 0},
                {"DRIFT RATE",  dm12::P_DRIFT_RATE, 0},
                {"PORTA MODE",  dm12::P_PORTA_MODE, 0},
                {"PORTA BAL",   dm12::P_PORTA_BALANCE, 0},
                {"TRANSPOSE",   dm12::P_TRANSPOSE, 0},
            };
        case LcdPage::VcfEdit:
            return {
                {"VCF FREQ",    dm12::P_VCF_FREQ, 0},
                {"VCF RES",     dm12::P_VCF_RES, 0},
                {"ENV VEL",     dm12::P_VCF_ENV_VEL, 0},
                {"PB>FREQ",     dm12::P_VCF_PBEND_FREQ, 0},
                {"LFO SELECT",  dm12::P_VCF_LFO_SEL, 0},
                {"AFT>LFO",     dm12::P_VCF_AFT_LFO, 0},
                {"MW>LFO",      dm12::P_VCF_MW_LFO, 0},
            };
        case LcdPage::VcaEdit:
            return {
                {"VCA LEVEL",   dm12::P_VCA_LEVEL, 0},
                {"ENV DEPTH",   dm12::P_VCA_ENV_DEPTH, 0},
                {"VEL SENS",    dm12::P_VCA_VEL_SENS, 0},
                {"PAN SPREAD",  dm12::P_VCA_PAN_SPREAD, 0},
            };
        case LcdPage::EnvEdit: {
            const int base = dm12::P_ENV1_A + selectedEnv * 9;
            return {
                {"TRIG SRC",    base + 4, 0},
                {"ATTACK",      base + 0, 0},
                {"DECAY",       base + 1, 0},
                {"SUSTAIN",     base + 2, 0},
                {"RELEASE",     base + 3, 0},
                {"ATK CURVE",   base + 5, 0},
                {"DEC CURVE",   base + 6, 0},
                {"SUS CURVE",   base + 7, 0},
                {"REL CURVE",   base + 8, 0},
                {"TRIG MODE",   dm12::P_ENV_TRIG_MODE, 0},
            };
        }
        case LcdPage::Global:
            return {
                {"PBEND MODE",  -1, 1},
                {"LEARN CHRD",  -1, 2},
                {"OCTAVE",      -1, 3},
                {"TRANSPOSE",   -1, 7},
                {"PRESETS",     -1, 4},
                {"IMPORT BANK", -1, 8},
                {"RESCAN SYX",  -1, 5},
                {"MIDI PANIC",  -1, 6},
            };
        case LcdPage::Compare:
            return {
                {"AUDITION",    -1, 15},
                {"MODIFIED",    -1, 16},
            };
        case LcdPage::Write:
            return {
                {"CATEGORY",    dm12::P_CATEGORY, 0},
                {"SAVE USER",   -1, 10},
                {"EXPORT SYX",  -1, 11},
                {"EXPORT BNK",  -1, 12},
                {"INIT PATCH",  -1, 13},
            };
        default:
            return {};
    }
}

int Dm12LcdState::getSelectedParamOffset(const OpenAmDm12Processor &proc) const
{
    if (page == LcdPage::ModMatrix) {
        const int slot = std::clamp(selectedRow, 0, dm12::NUM_MOD_SLOTS - 1);
        return dm12::P_MOD1_SRC + slot * 3 + std::clamp(modColumn, 0, 2);
    }
    if (page == LcdPage::CtrlSeq) {
        if (ctrlSeqHeaderFocus >= 0) {
            const int hdrOff = ctrlSeqHeaderParamForIndex(ctrlSeqHeaderFocus);
            if (hdrOff >= 0) {
                return hdrOff;
            }
        }
        return dm12::P_SEQ_STEP1 + std::clamp(selectedRow, 0, dm12::NUM_SEQ_STEPS - 1);
    }
    const auto items = getMenuItemsForCurrentPage();
    if (!items.empty()) {
        const int idx = std::clamp(selectedRow, 0, static_cast<int>(items.size()) - 1);
        if (items[static_cast<size_t>(idx)].paramOffset >= 0) {
            return items[static_cast<size_t>(idx)].paramOffset;
        }
    }
    return proc.getLastEditedParamOffset();
}

void drawGraphicLcd(juce::Graphics &g,
                    juce::Rectangle<float> lcdBezelRect,
                    const OpenAmDm12Processor &proc,
                    const Dm12LcdState &state,
                    const dm12::Telemetry &telem,
                    bool reducedMotion)
{
    g.setColour(juce::Colour(0xFF07080A));
    g.fillRoundedRectangle(lcdBezelRect, 4.0f);
    g.setColour(juce::Colour(0xFF4F555E).withAlpha(0.65f));
    g.drawRoundedRectangle(lcdBezelRect.reduced(0.5f), 4.0f, 1.0f);

    const auto glass = lcdGlassFromBezel(lcdBezelRect);

    g.setColour(juce::Colour(0xFFD6EAFF).withAlpha(0.18f));
    g.fillRoundedRectangle(glass.expanded(1.5f), 2.5f);

    juce::ColourGradient lcdBg(kLcdBgTop, glass.getCentreX(), glass.getY(),
                               kLcdBgBot, glass.getCentreX(), glass.getBottom(), false);
    g.setGradientFill(lcdBg);
    g.fillRoundedRectangle(glass, 2.0f);

    g.saveState();
    g.reduceClipRegion(glass.toNearestInt());

    g.setColour(juce::Colours::black.withAlpha(0.22f));
    g.drawHorizontalLine(static_cast<int>(glass.getY()), glass.getX(), glass.getRight());
    g.drawVerticalLine(static_cast<int>(glass.getX()), glass.getY(), glass.getBottom());

    auto content = glass.reduced(1.0f, 1.0f);
    switch (state.page) {
        case LcdPage::Prog:       drawProgScreen(g, content, proc, state, telem, reducedMotion); break;
        case LcdPage::ModMatrix:  drawModMatrixScreen(g, content, proc, state); break;
        case LcdPage::CtrlSeq:    drawCtrlSeqScreen(g, content, proc, state, telem); break;
        case LcdPage::FxBypassed: drawFxBypassedScreen(g, content, proc); break;
        default:                  drawMenuListScreen(g, content, proc, state); break;
    }

    juce::ColourGradient sheen(juce::Colours::white.withAlpha(0.13f), glass.getX(), glass.getY(),
                               juce::Colours::transparentWhite, glass.getCentreX() + 20.0f, glass.getCentreY() + 10.0f, false);
    g.setGradientFill(sheen);
    g.fillRect(glass);

    g.restoreState();
}

int hitTestLcdParamOffset(juce::Point<float> pos,
                          juce::Rectangle<float> lcdBezelRect,
                          const OpenAmDm12Processor &,
                          const Dm12LcdState &state)
{
    const auto glass = lcdGlassFromBezel(lcdBezelRect);
    if (!glass.contains(pos)) {
        return -1;
    }
    const auto content = glass.reduced(1.0f, 1.0f);

    if (state.page == LcdPage::ModMatrix) {
        const float listTop = content.getY() + 23.0f;
        const float listH = content.getHeight() - 34.0f;
        if (pos.y < listTop || pos.y >= listTop + listH) {
            return -1;
        }
        const int row = std::clamp(static_cast<int>(((pos.y - listTop) / listH) * 8.0f), 0, 7);
        const float dx = pos.x - content.getX();
        const int col = (dx < 58.0f) ? 0 : (dx < 106.0f ? 1 : 2);
        return dm12::P_MOD1_SRC + row * 3 + col;
    }

    if (state.page == LcdPage::CtrlSeq) {
        const float thirdW = content.getWidth() / 3.0f;
        const int col = std::clamp(static_cast<int>((pos.x - content.getX()) / std::max(1.0f, thirdW)), 0, 2);
        if (pos.y < content.getY() + 13.0f) {
            return ctrlSeqHeaderParamForIndex(col);
        }
        if (pos.y < content.getY() + 25.0f) {
            return ctrlSeqHeaderParamForIndex(col + 3);
        }
        const auto chart = content.withTrimmedTop(25.0f).withTrimmedBottom(12.0f).reduced(3.0f, 4.0f);
        if (chart.contains(pos)) {
            const int step = std::clamp(static_cast<int>(((pos.x - chart.getX()) / chart.getWidth()) * 32.0f), 0, 31);
            return dm12::P_SEQ_STEP1 + step;
        }
        return -1;
    }

    const auto items = state.getMenuItemsForCurrentPage();
    if (items.empty()) {
        return -1;
    }
    const float listTop = content.getY() + 14.0f;
    const float listH = content.getHeight() - 26.0f;
    if (pos.y < listTop || pos.y >= listTop + listH) {
        return -1;
    }
    constexpr int kMaxVis = 7;
    const int curSel = std::clamp(state.selectedRow, 0, static_cast<int>(items.size()) - 1);
    const int startIdx = std::clamp(curSel - kMaxVis / 2, 0, std::max(0, static_cast<int>(items.size()) - kMaxVis));
    const int visRow = static_cast<int>(((pos.y - listTop) / listH) * static_cast<float>(kMaxVis));
    const int clicked = startIdx + visRow;
    if (clicked < 0 || clicked >= static_cast<int>(items.size())) {
        return -1;
    }
    return items[static_cast<size_t>(clicked)].paramOffset;
}

bool handleLcdMouseDown(juce::Point<float> pos,
                        juce::Rectangle<float> lcdBezelRect,
                        bool rightClick,
                        OpenAmDm12Processor &proc,
                        Dm12LcdState &state,
                        const std::function<void()> &onOpenBrowser,
                        const std::function<void(int)> &onGlobalAction)
{
    const auto glass = lcdGlassFromBezel(lcdBezelRect);
    if (!glass.contains(pos)) {
        return false;
    }

    const auto content = glass.reduced(1.0f, 1.0f);

    if (state.page == LcdPage::Prog) {
        if (pos.y < content.getY() + 26.0f) {
            if (!rightClick && onOpenBrowser) {
                onOpenBrowser();
            }
            return true;
        }
        if (pos.y > content.getBottom() - 52.0f && pos.y < content.getBottom() - 14.0f) {
            const float rel = (pos.x - content.getX()) / std::max(1.0f, content.getWidth());
            state.selectedEnv = std::clamp(static_cast<int>(rel * 3.0f), 0, 2);
            return true;
        }
        return true;
    }

    if (state.page == LcdPage::ModMatrix) {
        const float listTop = content.getY() + 23.0f;
        const float listH = content.getHeight() - 34.0f;
        if (pos.y >= listTop && pos.y < listTop + listH) {
            const int row = std::clamp(static_cast<int>(((pos.y - listTop) / listH) * 8.0f), 0, 7);
            state.selectedRow = row;
            const float dx = pos.x - content.getX();
            if (dx < 58.0f) state.modColumn = 0;
            else if (dx < 106.0f) state.modColumn = 1;
            else state.modColumn = 2;
        }
        return true;
    }

    if (state.page == LcdPage::CtrlSeq) {
        const float thirdW = content.getWidth() / 3.0f;
        const int col = std::clamp(static_cast<int>((pos.x - content.getX()) / std::max(1.0f, thirdW)), 0, 2);
        if (pos.y < content.getY() + 13.0f) {
            state.ctrlSeqHeaderFocus = col;
            if (!rightClick && col == 0) {
                proc.setRawParamFromUi(dm12::P_SEQ_ENABLE, proc.getRawParam(dm12::P_SEQ_ENABLE) ? 0 : 1);
            }
            return true;
        }
        if (pos.y < content.getY() + 25.0f) {
            state.ctrlSeqHeaderFocus = col + 3;
            if (!rightClick && col == 2) {
                const uint8_t cur = proc.getRawParam(dm12::P_SEQ_KEY_LOOP);
                proc.setRawParamFromUi(dm12::P_SEQ_KEY_LOOP, static_cast<uint8_t>((cur + 1) % 3));
            }
            return true;
        }

        const auto chart = content.withTrimmedTop(25.0f).withTrimmedBottom(12.0f).reduced(3.0f, 4.0f);
        if (chart.contains(pos)) {
            state.ctrlSeqHeaderFocus = -1;
            const int step = std::clamp(static_cast<int>(((pos.x - chart.getX()) / chart.getWidth()) * 32.0f), 0, 31);
            state.selectedRow = step;
            if (rightClick) {
                const uint8_t cur = proc.getRawParam(dm12::P_SEQ_STEP1 + step);
                proc.setRawParamFromUi(dm12::P_SEQ_STEP1 + step, cur == 0 ? 128 : 0);
            } else {
                const float norm = std::clamp(1.0f - (pos.y - chart.getY()) / chart.getHeight(), 0.0f, 1.0f);
                const uint8_t val = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(1.0f + norm * 254.0f)), 1, 255));
                proc.setRawParamFromUi(dm12::P_SEQ_STEP1 + step, val);
            }
        }
        return true;
    }

    const auto items = state.getMenuItemsForCurrentPage();
    if (!items.empty()) {
        const float listTop = content.getY() + 14.0f;
        const float listH = content.getHeight() - 26.0f;
        if (pos.y >= listTop && pos.y < listTop + listH) {
            constexpr int kMaxVis = 7;
            const int curSel = std::clamp(state.selectedRow, 0, static_cast<int>(items.size()) - 1);
            const int startIdx = std::clamp(curSel - kMaxVis / 2, 0, std::max(0, static_cast<int>(items.size()) - kMaxVis));
            const int visRow = static_cast<int>(((pos.y - listTop) / listH) * static_cast<float>(kMaxVis));
            const int clicked = startIdx + visRow;
            if (clicked >= 0 && clicked < static_cast<int>(items.size())) {
                const bool alreadySelected = (clicked == state.selectedRow);
                state.selectedRow = clicked;
                const auto &item = items[static_cast<size_t>(clicked)];
                if (!rightClick && item.customAction != 0) {
                    if (onGlobalAction) onGlobalAction(item.customAction);
                } else if (!rightClick && alreadySelected && item.paramOffset >= 0) {
                    const auto &m = dm12::paramMeta(item.paramOffset);
                    if (m.maxVal - m.minVal <= 16 && !m.isSignedInt8) {
                        const int cur = proc.getRawParam(item.paramOffset);
                        const int next = (cur + 1 > m.maxVal) ? m.minVal : (cur + 1);
                        proc.setRawParamFromUi(item.paramOffset, static_cast<uint8_t>(next));
                    }
                }
            }
        }
    }
    return true;
}

bool handleLcdDoubleClick(juce::Point<float> pos,
                          juce::Rectangle<float> lcdBezelRect,
                          Dm12LcdState &state)
{
    const auto glass = lcdGlassFromBezel(lcdBezelRect);
    if (!glass.contains(pos) || state.page != LcdPage::Prog) {
        return false;
    }
    const auto content = glass.reduced(1.0f, 1.0f);
    if (pos.y > content.getBottom() - 52.0f && pos.y < content.getBottom() - 14.0f) {
        const float rel = (pos.x - content.getX()) / std::max(1.0f, content.getWidth());
        state.selectedEnv = std::clamp(static_cast<int>(rel * 3.0f), 0, 2);
        state.setPage(LcdPage::EnvEdit);
        return true;
    }
    return false;
}

bool handleLcdMouseDrag(juce::Point<float> pos,
                        juce::Rectangle<float> lcdBezelRect,
                        bool rightButtonDown,
                        OpenAmDm12Processor &proc,
                        Dm12LcdState &state)
{
    if (rightButtonDown || state.page != LcdPage::CtrlSeq || state.ctrlSeqHeaderFocus >= 0) {
        return false;
    }
    const auto glass = lcdGlassFromBezel(lcdBezelRect);
    const auto content = glass.reduced(1.0f, 1.0f);
    const auto chart = content.withTrimmedTop(25.0f).withTrimmedBottom(12.0f).reduced(3.0f, 4.0f);
    if (!glass.contains(pos)) {
        return false;
    }
    const int step = std::clamp(static_cast<int>(((pos.x - chart.getX()) / chart.getWidth()) * 32.0f), 0, 31);
    state.selectedRow = step;
    const float norm = std::clamp(1.0f - (pos.y - chart.getY()) / chart.getHeight(), 0.0f, 1.0f);
    const uint8_t val = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(1.0f + norm * 254.0f)), 1, 255));
    proc.setRawParamFromUi(dm12::P_SEQ_STEP1 + step, val);
    return true;
}

bool isGlobalTransposeSelected(const Dm12LcdState &state) noexcept
{
    const auto items = state.getMenuItemsForCurrentPage();
    if (items.empty()) {
        return false;
    }
    const size_t idx = static_cast<size_t>(std::clamp(state.selectedRow, 0, static_cast<int>(items.size()) - 1));
    return items[idx].customAction == 7;
}

void adjustSelectedLcdItem(OpenAmDm12Processor &proc, Dm12LcdState &state, int deltaSteps)
{
    if (deltaSteps == 0) {
        return;
    }
    if (state.page == LcdPage::Prog) {
        proc.stepProgram(deltaSteps > 0 ? 1 : -1);
        return;
    }
    const int off = state.getSelectedParamOffset(proc);
    if (off < 0) {
        if (isGlobalTransposeSelected(state)) {
            proc.setGlobalTranspose(proc.getGlobalTranspose() + deltaSteps);
        }
        return;
    }
    if (off >= dm12::RAW_PROGRAM_SIZE) {
        return;
    }
    const auto &m = dm12::paramMeta(off);
    if (m.isSignedInt8) {
        const int cur = static_cast<int>(static_cast<int8_t>(proc.getRawParam(off)));
        const int next = std::clamp(cur + deltaSteps, m.minVal, m.maxVal);
        proc.setRawParamFromUi(off, static_cast<uint8_t>(static_cast<int8_t>(next)));
        return;
    }
    const int cur = static_cast<int>(proc.getRawParam(off));
    const int next = std::clamp(cur + deltaSteps, m.minVal, m.maxVal);
    proc.setRawParamFromUi(off, static_cast<uint8_t>(next));
}

void setSelectedLcdItemNorm(OpenAmDm12Processor &proc, Dm12LcdState &state, float norm01)
{
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    const int off = state.getSelectedParamOffset(proc);
    if (off < 0) {
        if (isGlobalTransposeSelected(state)) {
            proc.setGlobalTranspose(static_cast<int>(std::lround(-48.0f + c * 96.0f)));
        }
        return;
    }
    if (off >= dm12::RAW_PROGRAM_SIZE) {
        return;
    }
    const auto &m = dm12::paramMeta(off);
    const int v = static_cast<int>(std::lround(static_cast<float>(m.minVal) + c * static_cast<float>(m.maxVal - m.minVal)));
    if (m.isSignedInt8) {
        proc.setRawParamFromUi(off, static_cast<uint8_t>(static_cast<int8_t>(std::clamp(v, m.minVal, m.maxVal))));
    } else {
        proc.setRawParamFromUi(off, static_cast<uint8_t>(std::clamp(v, m.minVal, m.maxVal)));
    }
}

} // namespace dm12ui
