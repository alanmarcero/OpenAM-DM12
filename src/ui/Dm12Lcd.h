/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include "PluginProcessor.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <functional>
#include <vector>

namespace dm12ui {

enum class LcdPage {
    Prog = 0,
    ModMatrix,
    CtrlSeq,
    ArpEdit,
    Lfo1Edit,
    Lfo2Edit,
    Osc1Edit,
    Osc2Edit,
    PolyEdit,
    VcfEdit,
    VcaEdit,
    EnvEdit,
    FxBypassed,
    Global,
    Compare,
    Write
};

struct LcdMenuItem {
    juce::String label;
    int paramOffset = -1; // >=0 for Dm12Program byte parameter
    int customAction = 0; // non-zero for global/write/seq/chord actions
};

class Dm12LcdState {
public:
    LcdPage page = LcdPage::Prog;
    int selectedRow = 0;
    int modColumn = 2;          // 0=SRC, 1=DST, 2=DEP
    int ctrlSeqHeaderFocus = -1; // -1=step bars, 0=ON, 1=LEN, 2=CLK, 3=SLEW, 4=SWING, 5=MODE
    int selectedEnv = 0;        // 0=VCA, 1=VCF, 2=MOD
    bool envCurvesMode = false;
    juce::String transientBanner;
    double bannerExpireTime = 0.0;

    void setPage(LcdPage p);
    void showBanner(const juce::String &msg, double seconds = 2.5);
    std::vector<LcdMenuItem> getMenuItemsForCurrentPage() const;
    int getSelectedParamOffset(const OpenAmDm12Processor &proc) const;
};

// Render the monochrome cool-white backlit DeepMind 12 graphic LCD inside `lcdBezelRect`
void drawGraphicLcd(juce::Graphics &g,
                    juce::Rectangle<float> lcdBezelRect,
                    const OpenAmDm12Processor &proc,
                    const Dm12LcdState &state,
                    const dm12::Telemetry &telem,
                    bool reducedMotion = false);

// Hit-test the parameter offset under `pos` inside the LCD (returns -1 if none).
int hitTestLcdParamOffset(juce::Point<float> pos,
                          juce::Rectangle<float> lcdBezelRect,
                          const OpenAmDm12Processor &proc,
                          const Dm12LcdState &state);

// Handle mouse interaction inside the LCD glass area.
// Returns true if handled. `onOpenBrowser` invoked when user clicks top patch title on PROG screen.
bool handleLcdMouseDown(juce::Point<float> pos,
                        juce::Rectangle<float> lcdBezelRect,
                        bool rightClick,
                        OpenAmDm12Processor &proc,
                        Dm12LcdState &state,
                        const std::function<void()> &onOpenBrowser,
                        const std::function<void(int)> &onGlobalAction);

bool handleLcdDoubleClick(juce::Point<float> pos,
                          juce::Rectangle<float> lcdBezelRect,
                          Dm12LcdState &state);

bool handleLcdMouseDrag(juce::Point<float> pos,
                        juce::Rectangle<float> lcdBezelRect,
                        bool rightButtonDown,
                        OpenAmDm12Processor &proc,
                        Dm12LcdState &state);

bool isGlobalTransposeSelected(const Dm12LcdState &state) noexcept;
void adjustSelectedLcdItem(OpenAmDm12Processor &proc, Dm12LcdState &state, int deltaSteps);
void setSelectedLcdItemNorm(OpenAmDm12Processor &proc, Dm12LcdState &state, float norm01);

} // namespace dm12ui
