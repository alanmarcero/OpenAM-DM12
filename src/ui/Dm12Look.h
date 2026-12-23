/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include "../suite/ExtendedSettings.h"
#include <juce_gui_basics/juce_gui_basics.h>

namespace dm12ui {

constexpr int PANEL_W = 1600;
constexpr int PANEL_H = 620;
constexpr int PANEL_H_COMPACT = 336;

enum class LedColor {
    Amber,
    Cyan,
    White
};

struct Fonts {
    juce::Typeface::Ptr display;
    juce::Typeface::Ptr condensed;
    juce::Typeface::Ptr semiCond;
    juce::Typeface::Ptr uiSans;
    juce::Typeface::Ptr mono;

    static const Fonts &instance();

    juce::Font makeDisplay(float size) const;
    juce::Font makeCond(float size) const;
    juce::Font makeSemi(float size) const;
    juce::Font makeSans(float size) const;
    juce::Font makeMono(float size) const;
};

// Cached procedural studio-lit hardware chassis background (1600x620 full or 1600x336 compact)
// Includes sculpted wood cheeks, brushed anodized deck, section headers, divider hairlines,
// silkscreen branding, and either full keybed framing or compact rack performance strip.
juce::Image buildChassisBackground(suite::UiTheme theme = suite::UiTheme::Original,
                                   bool compactMode = false);

// Small crisp MIDI CC badge (never used for Lock Param; Lock Param has no overlay badge)
void drawCcBadge(juce::Graphics &g, juce::Rectangle<float> anchorTopRight, int ccNum);

// Compact horizontal performance wheel bar used when keyboard is collapsed
void drawCompactWheelBar(juce::Graphics &g, juce::Rectangle<float> bounds,
                         float posMinus1To1, bool isPitchWheel, bool hovered,
                         const juce::String &label);

// Tactile hardware drawing primitives
void drawHardwareFader(juce::Graphics &g, juce::Rectangle<float> trackArea,
                       float norm01, bool bipolarScale, bool hovered, bool active,
                       bool showLeftNums = true, bool showRightNums = false, bool compactTicks = false);

void drawBacklitButton(juce::Graphics &g, juce::Rectangle<float> bounds,
                       LedColor color, bool lit, bool pressed, bool hovered,
                       const juce::String &innerGlyph = {});

void drawSmallAmberLed(juce::Graphics &g, juce::Point<float> center,
                       float radius, float intensity, int tier = 0);

void drawRotaryDial(juce::Graphics &g, juce::Point<float> center, float radius,
                    float angleRad, bool hovered);

void drawPerformanceKnob(juce::Graphics &g, juce::Point<float> center, float radius,
                         float norm01, bool hovered, const juce::String &label,
                         const char *minLabel = "0", const char *maxLabel = "10");

void drawModPitchWheel(juce::Graphics &g, juce::Rectangle<float> bounds,
                       float posMinus1To1, bool isPitchWheel, bool hovered);

void drawLfoShapeGlyph(juce::Graphics &g, juce::Rectangle<float> bounds,
                       int shapeIdx, juce::Colour colour);

void drawEnvCurveGlyphs(juce::Graphics &g, juce::Rectangle<float> bounds, bool cyanHighlight);

void drawOscWaveGlyph(juce::Graphics &g, juce::Rectangle<float> bounds, bool isPulse, juce::Colour col);

// 49-key C2..C6 semi-weighted keybed geometry & rendering
struct KeyInfo {
    int midiNote = 36;
    bool isBlack = false;
    juce::Rectangle<float> bounds;
};

const std::vector<KeyInfo> &getKeybedLayout();
int hitTestKeybed(juce::Point<float> pos, float *velOut = nullptr);
void drawKeybed(juce::Graphics &g, const std::array<bool, 128> &pressedKeys, int hoveredMidiNote);

} // namespace dm12ui
