/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "PluginEditor.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr float kMinScale = 0.50f;
constexpr float kMaxScale = 2.00f;
constexpr float kDefaultScale = 0.85f;
constexpr int kMacroStripHeight = 28;
constexpr double kTapHoldLongPressMs = 450.0;

struct QwertyKeyDef {
    int keyChar;
    int midiNote;
};

constexpr std::array<QwertyKeyDef, 27> kQwertyKeys = {{
    {'z', 48}, {'s', 49}, {'x', 50}, {'d', 51}, {'c', 52}, {'v', 53},
    {'g', 54}, {'b', 55}, {'h', 56}, {'n', 57}, {'j', 58}, {'m', 59},
    {',', 60},
    {'q', 60}, {'2', 61}, {'w', 62}, {'3', 63}, {'e', 64}, {'r', 65},
    {'5', 66}, {'t', 67}, {'6', 68}, {'y', 69}, {'7', 70}, {'u', 71},
    {'i', 72}, {'9', 73}
}};

int findQwertyKeyIndex(int textChar) noexcept
{
    const int low = (textChar >= 'A' && textChar <= 'Z') ? (textChar + 32) : textChar;
    for (size_t i = 0; i < kQwertyKeys.size(); ++i) {
        if (kQwertyKeys[i].keyChar == low) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool isQwertyPhysicalKeyDown(int lowChar) noexcept
{
    if (juce::KeyPress::isKeyCurrentlyDown(lowChar)) {
        return true;
    }
    if (lowChar >= 'a' && lowChar <= 'z') {
        return juce::KeyPress::isKeyCurrentlyDown(lowChar - 32);
    }
    return false;
}

bool isTextEditorFocused() noexcept
{
    auto *focused = juce::Component::getCurrentlyFocusedComponent();
    return dynamic_cast<juce::TextEditor *>(focused) != nullptr;
}

float masterDbToNorm(float db) noexcept
{
    return std::clamp((db + 36.0f) / 42.0f, 0.0f, 1.0f);
}

float masterNormToDb(float norm01) noexcept
{
    return std::clamp(norm01, 0.0f, 1.0f) * 42.0f - 36.0f;
}

juce::Colour dm12BrandAccent(suite::UiTheme theme) noexcept
{
    if (theme == suite::UiTheme::HighContrast) {
        return juce::Colour(0xFFFFDD00);
    }
    return juce::Colour(0xFF4BE4FF);
}

} // namespace

// ============================================================================
// Inner PanelCanvas (logical 1600 x 620 or 1600 x 336)
// ============================================================================
class OpenAmDm12Editor::PanelCanvas final : public juce::Component,
                                            public juce::SettableTooltipClient {
public:
    explicit PanelCanvas(OpenAmDm12Editor &owner) : owner_(owner)
    {
        setOpaque(true);
        setTitle("OpenAM-DM12 Front Panel");
        setDescription("DeepMind 12 hardware-style 26-fader synthesizer control deck, monochrome LCD, and 49-key keybed");
    }

    void paint(juce::Graphics &g) override { owner_.paintPanelCanvas(g); }
    void mouseMove(const juce::MouseEvent &e) override { owner_.panelMouseMove(e); }
    void mouseExit(const juce::MouseEvent &e) override { owner_.panelMouseExit(e); }
    void mouseDown(const juce::MouseEvent &e) override { owner_.panelMouseDown(e); }
    void mouseDrag(const juce::MouseEvent &e) override { owner_.panelMouseDrag(e); }
    void mouseUp(const juce::MouseEvent &e) override { owner_.panelMouseUp(e); }
    void mouseDoubleClick(const juce::MouseEvent &e) override { owner_.panelMouseDoubleClick(e); }
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &w) override
    {
        owner_.panelMouseWheelMove(e, w);
    }

private:
    OpenAmDm12Editor &owner_;
};

// ============================================================================
// Collapsible 8-Macro Horizontal Strip (28px tall when visible)
// ============================================================================
class OpenAmDm12Editor::MacroStripComponent final : public juce::Component,
                                                    public juce::SettableTooltipClient {
public:
    MacroStripComponent(OpenAmDm12Processor &proc, OpenAmDm12Editor &owner)
        : proc_(proc), owner_(owner)
    {
        setTitle("8 Assignable Macros");
        setDescription("Drag macros to modulate up to 4 targets each; right-click or Alt-click for Lock and MIDI CC Learn");
    }

    ~MacroStripComponent() override
    {
        if (dragging_ >= 0) {
            if (auto *p = proc_.apvts().getParameter(OpenAmDm12Processor::macroIdForIndex(dragging_))) {
                p->endChangeGesture();
            }
            dragging_ = -1;
        }
    }

    void setTheme(const suite::ToolbarTheme &t)
    {
        theme_ = t;
        repaint();
    }

    void paint(juce::Graphics &g) override
    {
        const auto b = getLocalBounds();
        g.fillAll(theme_.bg);
        g.setColour(theme_.border);
        g.fillRect(0, b.getBottom() - 1, b.getWidth(), 1);

        const auto ext = proc_.getExtendedSettings();
        const int n = suite::ExtendedSettings::kNumMacros;
        const float pad = 6.0f;
        const float gap = 6.0f;
        const float cellW = (static_cast<float>(b.getWidth()) - pad * 2.0f - gap * static_cast<float>(n - 1))
                          / static_cast<float>(n);

        for (int i = 0; i < n; ++i) {
            const auto cell = cellBounds(i, cellW, pad, gap);
            const float val = proc_.getMacroValue(i);
            const bool hov = (hovered_ == i);
            const bool act = (dragging_ == i);

            g.setColour(theme_.surface);
            g.fillRoundedRectangle(cell, 3.0f);

            const auto fillR = cell.reduced(1.0f);
            g.setColour(theme_.accent.withAlpha(act ? 0.45f : (hov ? 0.34f : 0.24f)));
            g.fillRoundedRectangle(fillR.withWidth(fillR.getWidth() * std::clamp(val, 0.0f, 1.0f)), 2.0f);

            g.setColour(act ? theme_.accent : (hov ? theme_.ink.withAlpha(0.7f) : theme_.border));
            g.drawRoundedRectangle(cell, 3.0f, 1.0f);

            int targetCount = 0;
            for (const auto &t : ext.macros[static_cast<size_t>(i)].targets) {
                if (t.paramId.isNotEmpty() && std::abs(t.depth) > 1e-4f) {
                    ++targetCount;
                }
            }

            const juce::String name = ext.macros[static_cast<size_t>(i)].name.isNotEmpty()
                ? ext.macros[static_cast<size_t>(i)].name
                : ("M" + juce::String(i + 1));
            const juce::String label = (targetCount > 0)
                ? (name + " (" + juce::String(targetCount) + ")")
                : name;

            g.setFont(juce::FontOptions(10.5f));
            g.setColour(theme_.ink);
            g.drawText(label, cell.reduced(5.0f, 0.0f), juce::Justification::centredLeft, true);

            g.setColour(theme_.muted);
            g.drawText(juce::String(static_cast<int>(std::lround(val * 100.0f))) + "%",
                       cell.reduced(5.0f, 0.0f), juce::Justification::centredRight, false);

            if (owner_.ccBadgesEnabled_) {
                const int cc = proc_.midiCc().assignment(OpenAmDm12Processor::macroIdForIndex(i));
                if (cc >= 0) {
                    dm12ui::drawCcBadge(g, cell, cc);
                }
            }
        }
    }

    void mouseMove(const juce::MouseEvent &e) override
    {
        const int idx = hitIndex(e.position);
        if (idx != hovered_) {
            hovered_ = idx;
            repaint();
        }
        if (idx >= 0) {
            const auto pid = OpenAmDm12Processor::macroIdForIndex(idx);
            const auto ext = proc_.getExtendedSettings();
            const juce::String name = ext.macros[static_cast<size_t>(idx)].name;
            const int pct = static_cast<int>(std::lround(proc_.getMacroValue(idx) * 100.0f));
            owner_.hoverBar_.setInfo(name, juce::String(pct) + "%",
                                     proc_.midiCc().assignment(pid),
                                     proc_.midiCc().isLocked(pid),
                                     proc_.midiCc().isLearning(pid),
                                     "Drag macro slider (Shift = fine, double-click = reset, right-click = Lock/CC)");
            setTooltip(owner_.tooltipsEnabled_ ? (name + ": " + juce::String(pct) + "%") : juce::String{});
            return;
        }
        setTooltip({});
    }

    void mouseExit(const juce::MouseEvent &) override
    {
        setTooltip({});
        if (hovered_ >= 0) {
            hovered_ = -1;
            repaint();
        }
    }

    void mouseDown(const juce::MouseEvent &e) override
    {
        const int idx = hitIndex(e.position);
        if (idx < 0) {
            return;
        }
        const auto pid = OpenAmDm12Processor::macroIdForIndex(idx);
        if (e.mods.isPopupMenu() || e.mods.isAltDown()) {
            owner_.showParamContextMenu(pid, e.getScreenPosition());
            return;
        }
        if (!e.mods.isLeftButtonDown()) {
            return;
        }
        dragging_ = idx;
        dragStartX_ = e.position.x;
        dragStartVal_ = proc_.getMacroValue(idx);
        lastShift_ = e.mods.isShiftDown();
        if (auto *p = proc_.apvts().getParameter(pid)) {
            p->beginChangeGesture();
        }
        if (!e.mods.isShiftDown()) {
            const float norm = normFromX(idx, e.position.x);
            proc_.setMacroValueFromUi(idx, norm, true);
            dragStartVal_ = norm;
            dragStartX_ = e.position.x;
        }
        repaint();
    }

    void mouseDrag(const juce::MouseEvent &e) override
    {
        if (dragging_ < 0) {
            return;
        }
        const bool shift = e.mods.isShiftDown();
        if (shift != lastShift_) {
            dragStartX_ = e.position.x;
            dragStartVal_ = proc_.getMacroValue(dragging_);
            lastShift_ = shift;
        }
        const float dx = e.position.x - dragStartX_;
        const float span = std::max(40.0f, static_cast<float>(getWidth()) / 8.0f);
        const float scale = shift ? 0.20f : 1.0f;
        const float next = std::clamp(dragStartVal_ + (dx / span) * scale, 0.0f, 1.0f);
        proc_.setMacroValueFromUi(dragging_, next, true);
        repaint();
    }

    void mouseUp(const juce::MouseEvent &e) override
    {
        if (dragging_ >= 0 && e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()) {
            return;
        }
        if (dragging_ >= 0) {
            if (auto *p = proc_.apvts().getParameter(OpenAmDm12Processor::macroIdForIndex(dragging_))) {
                p->endChangeGesture();
            }
            dragging_ = -1;
            repaint();
        }
    }

    void mouseDoubleClick(const juce::MouseEvent &e) override
    {
        if (e.mods.isPopupMenu() || e.mods.isAltDown()) {
            return;
        }
        const int idx = hitIndex(e.position);
        if (idx >= 0) {
            proc_.setMacroValueFromUi(idx, 0.0f, dragging_ == idx);
            repaint();
        }
    }

    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &wheel) override
    {
        if (!owner_.scrollWheelEnabled_ || std::abs(wheel.deltaY) < 0.0001f) {
            return;
        }
        const int idx = hitIndex(e.position);
        if (idx < 0) {
            return;
        }
        const float dir = (wheel.deltaY > 0.0f) ? 1.0f : -1.0f;
        const float step = e.mods.isShiftDown() ? 0.01f : 0.04f;
        proc_.setMacroValueFromUi(idx, std::clamp(proc_.getMacroValue(idx) + dir * step, 0.0f, 1.0f));
        repaint();
    }

private:
    juce::Rectangle<float> cellBounds(int i, float cellW, float pad, float gap) const noexcept
    {
        return {pad + static_cast<float>(i) * (cellW + gap), 4.0f, cellW, static_cast<float>(getHeight()) - 8.0f};
    }

    int hitIndex(juce::Point<float> pos) const noexcept
    {
        const int n = suite::ExtendedSettings::kNumMacros;
        const float pad = 6.0f;
        const float gap = 6.0f;
        const float cellW = (static_cast<float>(getWidth()) - pad * 2.0f - gap * static_cast<float>(n - 1))
                          / static_cast<float>(n);
        for (int i = 0; i < n; ++i) {
            if (cellBounds(i, cellW, pad, gap).contains(pos)) {
                return i;
            }
        }
        return -1;
    }

    float normFromX(int i, float x) const noexcept
    {
        const int n = suite::ExtendedSettings::kNumMacros;
        const float pad = 6.0f;
        const float gap = 6.0f;
        const float cellW = (static_cast<float>(getWidth()) - pad * 2.0f - gap * static_cast<float>(n - 1))
                          / static_cast<float>(n);
        const auto r = cellBounds(i, cellW, pad, gap);
        return std::clamp((x - r.getX()) / std::max(1.0f, r.getWidth()), 0.0f, 1.0f);
    }

    OpenAmDm12Processor &proc_;
    OpenAmDm12Editor &owner_;
    suite::ToolbarTheme theme_;
    int hovered_ = -1;
    int dragging_ = -1;
    float dragStartX_ = 0.0f;
    float dragStartVal_ = 0.0f;
    bool lastShift_ = false;
};

// ============================================================================
// OpenAmDm12Editor
// ============================================================================
OpenAmDm12Editor::OpenAmDm12Editor(OpenAmDm12Processor &processor)
    : AudioProcessorEditor(&processor), processor_(processor)
{
    setTitle("OpenAM-DM12 Synthesizer");
    setDescription("OpenAM-DM12 36-voice analog-modeled synthesizer with DeepMind 12 SysEx support");
    setOpaque(true);
    setWantsKeyboardFocus(true);

    const auto initExt = processor_.getExtendedSettings();
    uiTheme_ = initExt.theme;
    keyboardVisible_ = initExt.keyboardVisible;
    macroStripVisible_ = initExt.macroStripVisible;
    hoverBarVisible_ = initExt.hoverBarEnabled;
    qwertyCaptureEnabled_ = initExt.qwertyCaptureEnabled;
    scrollWheelEnabled_ = initExt.scrollWheelEnabled;
    tooltipsEnabled_ = initExt.tooltipsEnabled;
    ccBadgesEnabled_ = initExt.ccBadgesEnabled;
    reducedMotion_ = initExt.reducedMotion;
    uiScale_ = std::clamp(initExt.uiScale > 0.05f ? initExt.uiScale : kDefaultScale, kMinScale, kMaxScale);

    if (tooltipsEnabled_) {
        tooltipWindow_ = std::make_unique<juce::TooltipWindow>(this, 450);
    }

    buildControls();
    chassisBg_ = dm12ui::buildChassisBackground(uiTheme_, !keyboardVisible_);

    // 1. Top SuiteToolbar (showPostFx = false for dry 36-voice path; showMacrosToggle = true)
    suite::SuiteToolbar::Callbacks tbCb;
    tbCb.onOpenBrowser = [this]() { setPresetBrowserVisible(!isPresetBrowserVisible()); };
    tbCb.onImportFiles = [this]() { launchImportFileChooser(); };
    tbCb.onPrevPatch = [this]() {
        processor_.stepProgram(-1);
        panelCanvas_->repaint();
    };
    tbCb.onNextPatch = [this]() {
        processor_.stepProgram(1);
        panelCanvas_->repaint();
    };
    tbCb.onUndo = [this]() {
        if (processor_.performUndo()) {
            lcdState_.showBanner("UNDO");
            panelCanvas_->repaint();
        }
    };
    tbCb.onRedo = [this]() {
        if (processor_.performRedo()) {
            lcdState_.showBanner("REDO");
            panelCanvas_->repaint();
        }
    };
    tbCb.onSelectAb = [this](int slot) {
        processor_.selectAbSlot(slot);
        lcdState_.showBanner(slot == 0 ? "COMPARE SLOT A" : "COMPARE SLOT B");
        panelCanvas_->repaint();
    };
    tbCb.onCopyAb = [this]() {
        const int active = processor_.abActiveSlot();
        processor_.copyActiveAbSlot();
        lcdState_.showBanner(active == 0 ? "COPIED A -> B" : "COPIED B -> A");
        panelCanvas_->repaint();
    };
    tbCb.onPanic = [this]() {
        processor_.uiPanic();
        releaseAllPerformanceInputs();
        lcdState_.showBanner("MIDI PANIC (ALL NOTES OFF)");
        panelCanvas_->repaint();
    };
    tbCb.onMasterVolumeChanged = [this](float db) {
        processor_.setMasterVolumeFromUi(masterDbToNorm(db));
        panelCanvas_->repaint();
    };
    tbCb.onLimiterModeChanged = [this](int mode) {
        auto s = processor_.getExtendedSettings();
        s.rt.limiterMode = std::clamp(mode, 0, 3);
        processor_.applyExtendedSettings(s);
        if (settingsOverlay_ != nullptr && settingsOverlay_->isVisible())
            settingsOverlay_->setSettings(s);
    };
    tbCb.onMasterLockToggled = [this](bool locked) {
        processor_.midiCc().setLocked(OpenAmDm12Processor::kMasterVolId, locked);
        auto s = processor_.getExtendedSettings();
        s.rt.lockMasterSection = locked;
        processor_.applyExtendedSettings(s);
        if (settingsOverlay_ != nullptr && settingsOverlay_->isVisible())
            settingsOverlay_->setSettings(s);
    };
    tbCb.onToggleMacros = [this]() {
        auto s = processor_.getExtendedSettings();
        s.macroStripVisible = !s.macroStripVisible;
        processor_.applyExtendedSettings(s);
        applyUiSettings(s, true);
        if (settingsOverlay_ != nullptr && settingsOverlay_->isVisible())
            settingsOverlay_->setSettings(s);
    };
    tbCb.onZoomSelected = [this](float sc) { applyZoomScalePreset(sc); };
    tbCb.onToggleKeyboard = [this]() {
        auto s = processor_.getExtendedSettings();
        s.keyboardVisible = !s.keyboardVisible;
        processor_.applyExtendedSettings(s);
        applyUiSettings(s, true);
        if (settingsOverlay_ != nullptr && settingsOverlay_->isVisible())
            settingsOverlay_->setSettings(s);
    };
    tbCb.onOpenSettings = [this]() { setSettingsDialogVisible(!isSettingsDialogVisible()); };
    tbCb.onRenderWav = [this]() { return processor_.renderPreviewWavFile(); };
    tbCb.onRenderMidi = [this]() { return processor_.renderPatternMidiFile(); };

    toolbar_ = std::make_unique<suite::SuiteToolbar>(std::move(tbCb), true, false, true, true);
    addAndMakeVisible(*toolbar_);

    macroStrip_ = std::make_unique<MacroStripComponent>(processor_, *this);
    addChildComponent(*macroStrip_);
    macroStrip_->setVisible(macroStripVisible_);

    // 2. Clipped panel viewport hosting logical PanelCanvas
    panelViewport_.setInterceptsMouseClicks(false, true);
    addAndMakeVisible(panelViewport_);

    panelCanvas_ = std::make_unique<PanelCanvas>(*this);
    panelCanvas_->setBounds(0, 0, dm12ui::PANEL_W, activePanelLogicalHeight());
    panelViewport_.addAndMakeVisible(*panelCanvas_);

    // 3. Bottom HoverInfoBar
    addChildComponent(hoverBar_);
    hoverBar_.setVisible(hoverBarVisible_);
    hoverBar_.clearInfo();

    const auto th = suite::ToolbarTheme::forTheme(uiTheme_, dm12BrandAccent(uiTheme_));
    toolbar_->setTheme(th);
    macroStrip_->setTheme(th);
    hoverBar_.setTheme(th);
    toolbar_->setKeyboardVisibleState(keyboardVisible_);
    toolbar_->setMacrosVisibleState(macroStripVisible_);
    toolbar_->setMasterState(masterNormToDb(processor_.getMasterVolume()),
                             initExt.rt.limiterMode,
                             initExt.rt.lockMasterSection || processor_.midiCc().isLocked(OpenAmDm12Processor::kMasterVolId));
    toolbar_->setZoomPercent(static_cast<int>(std::lround(uiScale_ * 100.0f)));

    // 4. Resize constraints + initial geometry
    setConstrainer(&constrainer_);
    setResizable(true, true);
    updateWindowGeometryForScale(uiScale_);

    syncToolbarState(processor_.getFullTelemetrySnapshot());
    startTimerHz(30);
}

OpenAmDm12Editor::~OpenAmDm12Editor()
{
    stopTimer();
    activeChooser_.reset();
    endActiveDragGesture();
    releaseAllPerformanceInputs();
    processor_.triggerAutoAudition(false);
    settingsOverlay_.reset();
    browserOverlay_.reset();
    panelCanvas_.reset();
    macroStrip_.reset();
    toolbar_.reset();
    tooltipWindow_.reset();
}

int OpenAmDm12Editor::topChromeHeight() const noexcept
{
    return suite::SuiteToolbar::kBarHeight + (macroStripVisible_ ? kMacroStripHeight : 0);
}

int OpenAmDm12Editor::bottomChromeHeight() const noexcept
{
    return hoverBarVisible_ ? suite::HoverInfoBar::kBarHeight : 0;
}

int OpenAmDm12Editor::activePanelLogicalHeight() const noexcept
{
    return keyboardVisible_ ? dm12ui::PANEL_H : dm12ui::PANEL_H_COMPACT;
}

void OpenAmDm12Editor::updateWindowGeometryForScale(float scale)
{
    inLayoutUpdate_ = true;
    uiScale_ = std::clamp(scale, kMinScale, kMaxScale);
    const int panelH = activePanelLogicalHeight();
    const int chromeH = topChromeHeight() + bottomChromeHeight();
    const int targetW = static_cast<int>(std::lround(static_cast<float>(dm12ui::PANEL_W) * uiScale_));
    const int targetH = static_cast<int>(std::lround(static_cast<float>(panelH) * uiScale_)) + chromeH;

    constrainer_.setFixedAspectRatio(static_cast<double>(targetW) / static_cast<double>(std::max(1, targetH)));
    const int minW = static_cast<int>(std::lround(static_cast<float>(dm12ui::PANEL_W) * kMinScale));
    const int minH = static_cast<int>(std::lround(static_cast<float>(panelH) * kMinScale)) + chromeH;
    const int maxW = static_cast<int>(std::lround(static_cast<float>(dm12ui::PANEL_W) * kMaxScale));
    const int maxH = static_cast<int>(std::lround(static_cast<float>(panelH) * kMaxScale)) + chromeH;
    constrainer_.setSizeLimits(minW, minH, maxW, maxH);

    if (toolbar_ != nullptr) {
        toolbar_->setZoomPercent(static_cast<int>(std::lround(uiScale_ * 100.0f)));
    }
    setSize(targetW, targetH);
    inLayoutUpdate_ = false;
    resized();
}

void OpenAmDm12Editor::applyZoomScalePreset(float scale)
{
    float chosen = scale;
    if (scale <= 0.0f) {
        const auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()
            ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea
            : juce::Rectangle<int>(0, 0, 1440, 900);
        const int chromeH = topChromeHeight() + bottomChromeHeight();
        const float sx = static_cast<float>(area.getWidth() - 40) / static_cast<float>(dm12ui::PANEL_W);
        const float sy = static_cast<float>(area.getHeight() - chromeH - 80) / static_cast<float>(activePanelLogicalHeight());
        chosen = std::clamp(std::min(sx, sy), kMinScale, kMaxScale);
    }
    auto s = processor_.getExtendedSettings();
    s.uiScale = std::clamp(chosen, kMinScale, kMaxScale);
    processor_.applyExtendedSettings(s, false);
    updateWindowGeometryForScale(s.uiScale);
}

void OpenAmDm12Editor::applyUiSettings(const suite::ExtendedSettings &s, bool updateWindowSize)
{
    const bool themeChanged = (uiTheme_ != s.theme);
    const bool kbChanged = (keyboardVisible_ != s.keyboardVisible);
    const bool macroChanged = (macroStripVisible_ != s.macroStripVisible);
    const bool hoverChanged = (hoverBarVisible_ != s.hoverBarEnabled);

    uiTheme_ = s.theme;
    keyboardVisible_ = s.keyboardVisible;
    macroStripVisible_ = s.macroStripVisible;
    hoverBarVisible_ = s.hoverBarEnabled;
    qwertyCaptureEnabled_ = s.qwertyCaptureEnabled;
    scrollWheelEnabled_ = s.scrollWheelEnabled;
    tooltipsEnabled_ = s.tooltipsEnabled;
    ccBadgesEnabled_ = s.ccBadgesEnabled;
    reducedMotion_ = s.reducedMotion;

    if (kbChanged) {
        if (dragTarget_ == DragTarget::Keybed || dragTarget_ == DragTarget::PitchWheel || dragTarget_ == DragTarget::ModWheel) {
            endActiveDragGesture();
        }
        releaseAllPerformanceInputs();
    }

    if (tooltipsEnabled_ && tooltipWindow_ == nullptr) {
        tooltipWindow_ = std::make_unique<juce::TooltipWindow>(this, 450);
    }
    if (!tooltipsEnabled_) {
        tooltipWindow_.reset();
        if (panelCanvas_ != nullptr) panelCanvas_->setTooltip({});
        if (macroStrip_ != nullptr) macroStrip_->setTooltip({});
    }

    if (themeChanged || kbChanged) {
        chassisBg_ = dm12ui::buildChassisBackground(uiTheme_, !keyboardVisible_);
    }

    const auto th = suite::ToolbarTheme::forTheme(uiTheme_, dm12BrandAccent(uiTheme_));
    if (toolbar_ != nullptr) {
        toolbar_->setTheme(th);
        toolbar_->setKeyboardVisibleState(keyboardVisible_);
        toolbar_->setMacrosVisibleState(macroStripVisible_);
        toolbar_->setMasterState(masterNormToDb(processor_.getMasterVolume()),
                                 s.rt.limiterMode,
                                 s.rt.lockMasterSection || processor_.midiCc().isLocked(OpenAmDm12Processor::kMasterVolId));
    }
    if (macroStrip_ != nullptr) {
        macroStrip_->setTheme(th);
        macroStrip_->setVisible(macroStripVisible_);
    }
    hoverBar_.setTheme(th);
    hoverBar_.setVisible(hoverBarVisible_);
    if (browserOverlay_ != nullptr) {
        browserOverlay_->setTheme(th);
    }
    if (settingsOverlay_ != nullptr) {
        settingsOverlay_->setTheme(th);
    }
    if (kbChanged && panelCanvas_ != nullptr) {
        panelCanvas_->setBounds(0, 0, dm12ui::PANEL_W, activePanelLogicalHeight());
    }

    if (updateWindowSize && (kbChanged || macroChanged || hoverChanged)) {
        updateWindowGeometryForScale(uiScale_);
    } else {
        resized();
    }
    panelCanvas_->repaint();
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
    addFader(642.0f, "PITCH", "",      dm12::P_OSC2_PITCH,      0, true,  20.0f, false, false, true);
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
    addFader(1289.0f, "LEVEL", "", dm12::P_VCA_LEVEL, 0, false, 20.0f, true, false, true);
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

    // 11. Lower-left performance octave & OpenAM-01 style UNISON controls
    addBtn(BtnAction::OctDown,       58.0f, 311.0f, 20.0f, 16.0f, dm12ui::LedColor::White, "", "OCT-");
    addBtn(BtnAction::OctUp,        218.0f, 311.0f, 20.0f, 16.0f, dm12ui::LedColor::White, "", "OCT+");
    addBtn(BtnAction::UnisonOn,      74.0f, 388.0f, 26.0f, 15.0f, dm12ui::LedColor::Cyan,  "ON/OFF");
    addBtn(BtnAction::UnisonPoly,   138.0f, 388.0f, 26.0f, 15.0f, dm12ui::LedColor::Cyan,  "POLY");
    addBtn(BtnAction::UnisonAnalog, 202.0f, 388.0f, 26.0f, 15.0f, dm12ui::LedColor::Cyan,  "ANALOG");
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
        const int seg = f.specialKind - 2;
        return lcdState_.envCurvesMode ? (base + 5 + seg) : (base + seg);
    }
    return -1;
}

int OpenAmDm12Editor::paramOffsetForButton(BtnAction action) const noexcept
{
    switch (action) {
        case BtnAction::ArpOnOff:  return dm12::P_ARP_ON;
        case BtnAction::TapHold:   return dm12::P_ARP_HOLD;
        case BtnAction::Osc1Saw:   return dm12::P_OSC1_SAW_EN;
        case BtnAction::Osc1Pulse: return dm12::P_OSC1_PULSE_EN;
        case BtnAction::OscSync:   return dm12::P_OSC_SYNC_EN;
        case BtnAction::Vcf2Pole:  return dm12::P_VCF_2POLE;
        case BtnAction::VcfInvert: return dm12::P_VCF_ENV_POL;
        case BtnAction::HpfBoost:  return dm12::P_BASS_BOOST;
        default:                   return -1;
    }
}

juce::Rectangle<float> OpenAmDm12Editor::activeButtonRect(const ButtonControl &b) const noexcept
{
    if (keyboardVisible_) {
        return b.rect;
    }
    switch (b.action) {
        case BtnAction::OctDown:      return compactOctDownRect();
        case BtnAction::OctUp:        return compactOctUpRect();
        case BtnAction::UnisonOn:     return compactUniOnRect();
        case BtnAction::UnisonPoly:   return compactUniPolyRect();
        case BtnAction::UnisonAnalog: return compactUniAnalogRect();
        default:                      return b.rect;
    }
}

float OpenAmDm12Editor::getFaderNormValue(const FaderControl &f) const noexcept
{
    const int off = resolveFaderParamOffset(f);
    if (off < 0 || off >= dm12::RAW_PROGRAM_SIZE) {
        if (f.specialKind == 1) {
            switch (dm12ui::selectedLcdCustomAction(lcdState_)) {
                case 7:  return std::clamp(static_cast<float>(processor_.getGlobalTranspose() + 48) / 96.0f, 0.0f, 1.0f);
                case 17: return std::clamp(static_cast<float>(processor_.getUnisonVoices() - 2) / 22.0f, 0.0f, 1.0f);
                case 18: return processor_.isUnisonPoly() ? 1.0f : 0.0f;
                case 19: return std::clamp(static_cast<float>(processor_.getAnalogUnisonModel()) / 2.0f, 0.0f, 1.0f);
                default: break;
            }
        }
        return 0.5f;
    }
    const auto &m = dm12::paramMeta(off);
    const int v = m.isSignedInt8
        ? static_cast<int>(static_cast<int8_t>(processor_.getRawParam(off)))
        : static_cast<int>(processor_.getRawParam(off));
    const int span = std::max(1, m.maxVal - m.minVal);
    return std::clamp(static_cast<float>(v - m.minVal) / static_cast<float>(span), 0.0f, 1.0f);
}

void OpenAmDm12Editor::setFaderNormValue(const FaderControl &f, float norm01, bool duringGesture)
{
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    const int off = resolveFaderParamOffset(f);
    if (off < 0 || off >= dm12::RAW_PROGRAM_SIZE) {
        if (f.specialKind == 1 && dm12ui::selectedLcdCustomAction(lcdState_) != 0) {
            dm12ui::setSelectedLcdItemNorm(processor_, lcdState_, c);
        }
        return;
    }
    const auto &m = dm12::paramMeta(off);
    const int v = static_cast<int>(std::lround(static_cast<float>(m.minVal) + c * static_cast<float>(m.maxVal - m.minVal)));
    const uint8_t rawByte = m.isSignedInt8
        ? static_cast<uint8_t>(static_cast<int8_t>(std::clamp(v, m.minVal, m.maxVal)))
        : static_cast<uint8_t>(std::clamp(v, m.minVal, m.maxVal));
    if (duringGesture) {
        processor_.setParamDuringGesture(off, rawByte);
    } else {
        processor_.setRawParamFromUi(off, rawByte);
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
        case BtnAction::PlusYes:   return true;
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
        case BtnAction::UnisonOn:     return processor_.isUnisonActive();
        case BtnAction::UnisonPoly:   return processor_.isUnisonPoly();
        case BtnAction::UnisonAnalog: return processor_.getAnalogUnisonModel() > 0;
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
            // Handled via dedicated short-click (Tap) vs Shift/Right/Long-press (Hold) logic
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
                setPresetBrowserVisible(!isPresetBrowserVisible());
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
                    lcdState_.ctrlSeqHeaderFocus = -1;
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
                    lcdState_.ctrlSeqHeaderFocus = -1;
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
                const int act = items[static_cast<size_t>(idx)].customAction;
                if (act != 0 && act != 7 && act != 17 && act != 18 && act != 19) {
                    handleGlobalOrWriteAction(act);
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
            if (lcdState_.selectedEnv == 0) {
                lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::EnvEdit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::EnvEdit);
            } else {
                lcdState_.selectedEnv = 0;
            }
            lcdState_.showBanner("ENVELOPES: VCA ENV");
            break;
        case BtnAction::EnvVcf:
            if (lcdState_.selectedEnv == 1) {
                lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::EnvEdit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::EnvEdit);
            } else {
                lcdState_.selectedEnv = 1;
            }
            lcdState_.showBanner("ENVELOPES: VCF ENV");
            break;
        case BtnAction::EnvMod:
            if (lcdState_.selectedEnv == 2) {
                lcdState_.setPage(lcdState_.page == dm12ui::LcdPage::EnvEdit ? dm12ui::LcdPage::Prog : dm12ui::LcdPage::EnvEdit);
            } else {
                lcdState_.selectedEnv = 2;
            }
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
        case BtnAction::UnisonOn: {
            const bool next = !processor_.isUnisonActive();
            processor_.setUnisonActiveFromUi(next);
            const juce::String modeStr = processor_.isUnisonPoly() ? "POLY " : "MONO ";
            lcdState_.showBanner(next ? ("UNISON: " + modeStr + juce::String(processor_.getActiveUnisonVoiceCount()) + " VOICES")
                                      : ("UNISON: OFF (" + juce::String(dm12::polyModeName(processor_.getRawParam(dm12::P_POLY_MODE))) + ")"));
            break;
        }
        case BtnAction::UnisonPoly: {
            const bool next = !processor_.isUnisonPoly();
            processor_.setUnisonPolyFromUi(next);
            lcdState_.showBanner(next ? "UNISON MODE: POLY" : "UNISON MODE: MONO");
            break;
        }
        case BtnAction::UnisonAnalog: {
            processor_.cycleAnalogUnisonModelFromUi();
            const int m = processor_.getAnalogUnisonModel();
            lcdState_.showBanner(m == 1 ? "UNISON: ANALOG (60%)" : (m == 2 ? "UNISON: ANALOG FULL" : "UNISON: CLASSIC"));
            break;
        }
    }
    panelCanvas_->repaint();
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
        case 7: {
            processor_.setGlobalTranspose(processor_.getGlobalTranspose() + 1);
            const int gt = processor_.getGlobalTranspose();
            lcdState_.showBanner("TRANSPOSE: " + juce::String(gt > 0 ? "+" : "") + juce::String(gt) + " st");
            break;
        }
        case 4:
            setPresetBrowserVisible(true);
            break;
        case 8:
            launchImportFileChooser();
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
            launchExportFileChooser(false, false);
            break;
        case 12:
            launchExportFileChooser(true, false);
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
        case 17: {
            const int next = (processor_.getUnisonVoices() >= 24) ? 2 : (processor_.getUnisonVoices() + 1);
            processor_.setUnisonVoicesFromUi(next);
            break;
        }
        case 18:
            processor_.setUnisonPolyFromUi(!processor_.isUnisonPoly());
            break;
        case 19:
            processor_.cycleAnalogUnisonModelFromUi();
            break;
        default:
            break;
    }
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::showParamContextMenu(const juce::String &paramId, juce::Point<int> screenPos)
{
    if (paramId.isEmpty()) {
        return;
    }
    processor_.midiCc().showMenu(paramId, *this, juce::Rectangle<int>(screenPos.x, screenPos.y, 1, 1));
}

void OpenAmDm12Editor::showSectionContextMenu(int sectionIdx, juce::Point<int> screenPos)
{
    Dm12SectionKind secKind = Dm12SectionKind::FullPatch;
    Dm12RandomizeScope randScope = Dm12RandomizeScope::Full;
    juce::String secTitle = "Patch";

    switch (sectionIdx) {
        case 0: secKind = Dm12SectionKind::Arp;       randScope = Dm12RandomizeScope::Arp;       secTitle = "Arpeggiator"; break;
        case 1: secKind = Dm12SectionKind::Lfo1;      randScope = Dm12RandomizeScope::EnvsLfos;  secTitle = "LFO 1"; break;
        case 2: secKind = Dm12SectionKind::Lfo2;      randScope = Dm12RandomizeScope::EnvsLfos;  secTitle = "LFO 2"; break;
        case 3: secKind = Dm12SectionKind::Osc12;     randScope = Dm12RandomizeScope::OscFilter; secTitle = "OSC 1 & 2"; break;
        case 4: secKind = Dm12SectionKind::ModMatrix; randScope = Dm12RandomizeScope::ModMatrix; secTitle = "Mod Matrix"; break;
        case 5: secKind = Dm12SectionKind::VcaPoly;   randScope = Dm12RandomizeScope::Full;      secTitle = "VCA & Poly"; break;
        case 6: secKind = Dm12SectionKind::VcfHpf;    randScope = Dm12RandomizeScope::OscFilter; secTitle = "VCF & HPF"; break;
        case 7: secKind = Dm12SectionKind::VcaPoly;   randScope = Dm12RandomizeScope::Full;      secTitle = "VCA & Poly"; break;
        case 8: secKind = Dm12SectionKind::VcfHpf;    randScope = Dm12RandomizeScope::OscFilter; secTitle = "VCF & HPF"; break;
        case 9:
            secKind = (lcdState_.selectedEnv == 0) ? Dm12SectionKind::Env1
                    : (lcdState_.selectedEnv == 1 ? Dm12SectionKind::Env2 : Dm12SectionKind::Env3);
            randScope = Dm12RandomizeScope::EnvsLfos;
            secTitle = (lcdState_.selectedEnv == 0) ? "VCA Env" : (lcdState_.selectedEnv == 1 ? "VCF Env" : "MOD Env");
            break;
        case 10:
            secKind = Dm12SectionKind::VcaPoly;
            randScope = Dm12RandomizeScope::Full;
            secTitle = "Unison & Poly";
            break;
        default: break;
    }

    juce::PopupMenu m;
    m.addSectionHeader(secTitle + " Utilities");
    m.addItem(1, "Copy " + secTitle);
    m.addItem(2, "Paste " + secTitle, processor_.canPasteSection(secKind));
    m.addItem(3, "Reset " + secTitle);
    if (sectionIdx == 0) {
        m.addSeparator();
        m.addItem(4, "Copy 32-Step Ctrl Seq");
        m.addItem(5, "Paste 32-Step Ctrl Seq", processor_.canPasteSection(Dm12SectionKind::CtrlSeq));
        m.addItem(6, "Reset 32-Step Ctrl Seq");
    }
    if (sectionIdx == 4) {
        m.addSeparator();
        const int slot = std::clamp(lcdState_.selectedRow, 0, dm12::NUM_MOD_SLOTS - 1);
        m.addItem(7, "Copy Mod Slot " + juce::String(slot + 1));
        m.addItem(8, "Paste Mod Slot " + juce::String(slot + 1), processor_.canPasteSection(Dm12SectionKind::ModSlot));
    }

    m.addSeparator();
    juce::PopupMenu randSub;
    randSub.addItem(20, "Randomize This Section (" + secTitle + ")");
    randSub.addItem(21, "Randomize Full Patch");
    randSub.addItem(22, "Randomize OSC + Filter");
    randSub.addItem(23, "Randomize Envs + LFOs");
    randSub.addItem(24, "Randomize Mod Matrix");
    randSub.addItem(25, "Randomize Ctrl Sequencer");
    randSub.addItem(26, "Randomize Arpeggiator");
    m.addSubMenu("Randomize", randSub);

    juce::PopupMenu mutSub;
    mutSub.addItem(30, "Mutate Subtle (+/-8%)");
    mutSub.addItem(31, "Mutate Medium (+/-20%)");
    mutSub.addItem(32, "Mutate Wild (+/-40%)");
    m.addSubMenu("Mutate", mutSub);

    m.addSeparator();
    m.addItem(40, "Copy SysEx FX Block (Bytes 165..222)");
    m.addItem(41, "Paste SysEx FX Block (Bytes 165..222)", processor_.canPasteSection(Dm12SectionKind::FxBlock));
    m.addSeparator();
    m.addItem(50, "Copy Full Patch (.syx Clipboard)");
    m.addItem(51, "Paste Full Patch (.syx Clipboard)");
    m.addItem(52, "Revert to Stored Patch", processor_.isProgramModified());
    m.addItem(53, "Init Patch");

    juce::Component::SafePointer<OpenAmDm12Editor> safeThis(this);
    const int modSlot = std::clamp(lcdState_.selectedRow, 0, dm12::NUM_MOD_SLOTS - 1);
    m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({screenPos.x, screenPos.y, 1, 1}),
                    [safeThis, secKind, randScope, secTitle, modSlot](int choice) {
        if (safeThis == nullptr || choice == 0) {
            return;
        }
        auto &ed = *safeThis;
        auto &p = ed.processor_;
        switch (choice) {
            case 1: p.copySection(secKind); ed.lcdState_.showBanner("COPIED " + secTitle.toUpperCase()); break;
            case 2: if (p.pasteSection(secKind)) ed.lcdState_.showBanner("PASTED " + secTitle.toUpperCase()); break;
            case 3: p.resetSection(secKind); ed.lcdState_.showBanner("RESET " + secTitle.toUpperCase()); break;
            case 4: p.copySection(Dm12SectionKind::CtrlSeq); ed.lcdState_.showBanner("COPIED CTRL SEQ"); break;
            case 5: if (p.pasteSection(Dm12SectionKind::CtrlSeq)) ed.lcdState_.showBanner("PASTED CTRL SEQ"); break;
            case 6: p.resetSection(Dm12SectionKind::CtrlSeq); ed.lcdState_.showBanner("RESET CTRL SEQ"); break;
            case 7: p.copySection(Dm12SectionKind::ModSlot, modSlot); ed.lcdState_.showBanner("COPIED MOD SLOT"); break;
            case 8: if (p.pasteSection(Dm12SectionKind::ModSlot, modSlot)) ed.lcdState_.showBanner("PASTED MOD SLOT"); break;
            case 20: p.randomizeSection(randScope); ed.lcdState_.showBanner("RANDOMIZED " + secTitle.toUpperCase()); break;
            case 21: p.randomizeSection(Dm12RandomizeScope::Full); ed.lcdState_.showBanner("RANDOMIZED FULL PATCH"); break;
            case 22: p.randomizeSection(Dm12RandomizeScope::OscFilter); ed.lcdState_.showBanner("RANDOMIZED OSC + VCF"); break;
            case 23: p.randomizeSection(Dm12RandomizeScope::EnvsLfos); ed.lcdState_.showBanner("RANDOMIZED ENVS + LFOS"); break;
            case 24: p.randomizeSection(Dm12RandomizeScope::ModMatrix); ed.lcdState_.showBanner("RANDOMIZED MOD MATRIX"); break;
            case 25: p.randomizeSection(Dm12RandomizeScope::CtrlSeq); ed.lcdState_.showBanner("RANDOMIZED CTRL SEQ"); break;
            case 26: p.randomizeSection(Dm12RandomizeScope::Arp); ed.lcdState_.showBanner("RANDOMIZED ARP"); break;
            case 30: p.mutateCurrentPatch(0.08f); ed.lcdState_.showBanner("MUTATED +/-8%"); break;
            case 31: p.mutateCurrentPatch(0.20f); ed.lcdState_.showBanner("MUTATED +/-20%"); break;
            case 32: p.mutateCurrentPatch(0.40f); ed.lcdState_.showBanner("MUTATED +/-40%"); break;
            case 40: p.copySection(Dm12SectionKind::FxBlock); ed.lcdState_.showBanner("COPIED SYX FX BLOCK"); break;
            case 41: if (p.pasteSection(Dm12SectionKind::FxBlock)) ed.lcdState_.showBanner("PASTED SYX FX BLOCK"); break;
            case 50: p.copyPatchToClipboard(); ed.lcdState_.showBanner("COPIED PATCH (.SYX)"); break;
            case 51: ed.lcdState_.showBanner(p.pastePatchFromClipboard() ? "PASTED PATCH (.SYX)" : "CLIPBOARD NOT .SYX"); break;
            case 52: p.revertCurrentPatch(); ed.lcdState_.showBanner("REVERTED TO STORED"); break;
            case 53: p.loadInitPatch(); ed.lcdState_.showBanner("LOADED INIT PATCH"); break;
            default: break;
        }
        ed.panelCanvas_->repaint();
    });
}

void OpenAmDm12Editor::openPatchBrowserOverlay()
{
    if (settingsOverlay_ != nullptr) {
        settingsOverlay_->setVisible(false);
    }
    if (browserOverlay_ == nullptr) {
        suite::PatchBrowserComponent::Callbacks cb;
        cb.onLoadPatch = [this](const suite::PatchRecord &rec) {
            processor_.selectPatchByUri(rec.uri);
            panelCanvas_->repaint();
        };
        cb.onAutoAudition = [this]() { processor_.triggerAutoAudition(true); };
        cb.onStopAudition = [this]() { processor_.triggerAutoAudition(false); };
        cb.onSavePatch = [this](const juce::String &name, const juce::String &cat) {
            juce::String msg;
            processor_.writeCurrentProgram(name, OpenAmDm12Processor::categoryFromName(cat), msg, false);
            lcdState_.showBanner(msg);
            if (browserOverlay_ != nullptr) browserOverlay_->reload();
        };
        cb.onSavePatchAs = [this](const juce::String &name, const juce::String &cat) {
            juce::String msg;
            processor_.writeCurrentProgram(name, OpenAmDm12Processor::categoryFromName(cat), msg, true);
            lcdState_.showBanner(msg);
            if (browserOverlay_ != nullptr) browserOverlay_->reload();
        };
        cb.onRevertPatch = [this]() {
            processor_.revertCurrentPatch();
            lcdState_.showBanner("REVERTED PATCH");
            panelCanvas_->repaint();
        };
        cb.onInitPatch = [this]() {
            processor_.loadInitPatch();
            lcdState_.showBanner("INIT PATCH");
            panelCanvas_->repaint();
        };
        cb.onMutatePatch = [this](float amt) {
            if (amt >= 0.99f) {
                processor_.randomizeSection(Dm12RandomizeScope::Full);
                lcdState_.showBanner("RANDOMIZED PATCH");
            } else {
                processor_.mutateCurrentPatch(amt);
                lcdState_.showBanner("MUTATED " + juce::String(static_cast<int>(std::lround(amt * 100.0f))) + "%");
            }
            panelCanvas_->repaint();
        };
        cb.onCopyPatch = [this]() {
            processor_.copyPatchToClipboard();
            lcdState_.showBanner("PATCH COPIED");
        };
        cb.onPastePatch = [this]() {
            lcdState_.showBanner(processor_.pastePatchFromClipboard() ? "PATCH PASTED" : "CLIPBOARD NOT .SYX");
            panelCanvas_->repaint();
        };
        cb.onImportFiles = [this]() { launchImportFileChooser(); };
        cb.onExportSyx = [this]() { launchExportFileChooser(false, false); };
        cb.onExportZip = [this]() { launchExportFileChooser(true, true); };
        cb.onCreateUserBank = [this](const juce::String &bankName) {
            juce::String msg;
            processor_.createUserBank(bankName, msg);
            lcdState_.showBanner(msg);
            if (browserOverlay_ != nullptr) browserOverlay_->reload();
        };
        cb.onRenameUserBank = [this](const juce::String &bankId, const juce::String &newName) {
            juce::String msg;
            processor_.renameUserBank(bankId, newName, msg);
            lcdState_.showBanner(msg);
            if (browserOverlay_ != nullptr) browserOverlay_->reload();
        };
        cb.onDeleteUserBank = [this](const juce::String &bankId) {
            juce::String msg;
            processor_.deleteUserBank(bankId, msg);
            lcdState_.showBanner(msg);
            if (browserOverlay_ != nullptr) browserOverlay_->reload();
        };
        cb.onRescan = [this]() { processor_.rescanUserBanks(); };
        cb.onClose = [this]() {
            processor_.triggerAutoAudition(false);
            panelCanvas_->repaint();
        };

        browserOverlay_ = std::make_unique<suite::PatchBrowserComponent>(processor_.patchBankManager(), std::move(cb));
        browserOverlay_->setNativeCategories(
            {"NONE", "BASS", "PAD", "LEAD", "MONO", "POLY", "STAB", "SFX",
             "ARP", "SEQ", "PERC", "AMBIENT", "MODULAR", "USER-1", "USER-2", "USER-3", "USER-4"},
            5);
        browserOverlay_->setImportBankCtaText(
            "Import Bank (.syx/.zip)",
            "Import DeepMind 12 .syx bank, .zip archive, or .scl/.kbm/.tun file (or drag & drop anywhere)");
        addChildComponent(*browserOverlay_);
    }

    const auto th = suite::ToolbarTheme::forTheme(uiTheme_, dm12BrandAccent(uiTheme_));
    browserOverlay_->setTheme(th);
    browserOverlay_->setCurrentPatchUri(processor_.currentPatchUri(), processor_.isProgramModified());
    browserOverlay_->reload();
    browserOverlay_->setBounds(getLocalBounds().withTrimmedTop(suite::SuiteToolbar::kBarHeight));
    browserOverlay_->setVisible(true);
    browserOverlay_->toFront(true);
}

void OpenAmDm12Editor::openSettingsOverlay()
{
    if (browserOverlay_ != nullptr) {
        processor_.triggerAutoAudition(false);
        browserOverlay_->setVisible(false);
    }
    const bool wasExisting = (settingsOverlay_ != nullptr);
    if (settingsOverlay_ == nullptr) {
        suite::ExtendedSettingsDialog::Callbacks cb;
        cb.onSettingsChanged = [this](const suite::ExtendedSettings &s) {
            processor_.applyExtendedSettings(s);
            applyUiSettings(s, true);
        };
        cb.onSaveDefaults = [this]() {
            const bool ok = processor_.saveDefaultPreferences();
            lcdState_.showBanner(ok ? "SAVED DEFAULT PREFERENCES" : "SAVE PREFS FAILED");
        };
        cb.onLoadScala = [this](const juce::File &f) {
            lcdState_.showBanner(processor_.loadScalaFile(f) ? "LOADED SCALA .SCL" : "INVALID .SCL FILE");
        };
        cb.onLoadKbm = [this](const juce::File &f) {
            lcdState_.showBanner(processor_.loadKbmFile(f) ? "LOADED SCALA .KBM" : "INVALID .KBM FILE");
        };
        cb.onLoadTun = [this](const juce::File &f) {
            lcdState_.showBanner(processor_.loadTunFile(f) ? "LOADED ANAMARK .TUN" : "INVALID .TUN FILE");
        };
        cb.onResetTuning = [this]() {
            processor_.resetMicrotuning();
            lcdState_.showBanner("RESET TO 12-TET");
        };
        cb.onSaveCcProfile = [this](const juce::File &f) {
            const bool ok = processor_.midiCc().saveProfile(f);
            lcdState_.showBanner(ok ? "SAVED CC PROFILE" : "SAVE CC PROFILE FAILED");
        };
        cb.onLoadCcProfile = [this](const juce::File &f) {
            const bool ok = processor_.midiCc().loadProfile(f);
            lcdState_.showBanner(ok ? "LOADED CC PROFILE" : "INVALID CC PROFILE");
            if (settingsOverlay_ != nullptr) settingsOverlay_->refreshLiveStatus();
        };
        cb.onApplyBuiltinProfile = [this](const juce::String &key) {
            processor_.applyBuiltinCcProfile(key);
            lcdState_.showBanner("APPLIED CC PROFILE: " + key.toUpperCase());
            if (settingsOverlay_ != nullptr) settingsOverlay_->refreshLiveStatus();
        };
        cb.onZoomPresetSelected = [this](float sc) { applyZoomScalePreset(sc); };
        cb.onOpenUserBanksFolder = [this]() {
            processor_.getUserBanksFolder().createDirectory();
            processor_.getUserBanksFolder().revealToUser();
        };
        cb.onRescanUserBanks = [this]() {
            processor_.rescanUserBanks();
            if (browserOverlay_ != nullptr) browserOverlay_->reload();
            lcdState_.showBanner("RESCANNED USER BANKS");
        };
        cb.getLivePdcSamples = [this]() { return processor_.currentReportedLatencySamples(); };
        cb.onClose = [this]() { panelCanvas_->repaint(); };

        settingsOverlay_ = std::make_unique<suite::ExtendedSettingsDialog>(
            processor_.getExtendedSettings(),
            &processor_.midiCc(),
            &processor_.mtsClient(),
            processor_.getSynthParamChoices(),
            std::move(cb),
            "OpenAM-DM12");
        addChildComponent(*settingsOverlay_);
    }

    if (wasExisting) {
        settingsOverlay_->setSettings(processor_.getExtendedSettings());
    }
    const auto th = suite::ToolbarTheme::forTheme(uiTheme_, dm12BrandAccent(uiTheme_));
    settingsOverlay_->setTheme(th);
    settingsOverlay_->refreshLiveStatus();
    settingsOverlay_->setBounds(getLocalBounds().withTrimmedTop(suite::SuiteToolbar::kBarHeight));
    settingsOverlay_->setVisible(true);
    settingsOverlay_->toFront(true);
}

void OpenAmDm12Editor::launchImportFileChooser()
{
    activeChooser_ = std::make_unique<juce::FileChooser>(
        "Import DeepMind 12 .syx Bank, .zip Archive, or Microtuning (.scl/.kbm/.tun)",
        processor_.getUserBanksFolder(),
        "*.syx;*.zip;*.scl;*.kbm;*.tun");
    const int flags = juce::FileBrowserComponent::openMode
                    | juce::FileBrowserComponent::canSelectFiles
                    | juce::FileBrowserComponent::canSelectMultipleItems;
    juce::Component::SafePointer<OpenAmDm12Editor> safeThis(this);
    activeChooser_->launchAsync(flags, [safeThis](const juce::FileChooser &fc) {
        if (safeThis == nullptr) {
            return;
        }
        juce::StringArray paths;
        for (const auto &f : fc.getResults()) {
            paths.add(f.getFullPathName());
        }
        if (paths.isEmpty()) {
            return;
        }
        safeThis->filesDropped(paths, 0, 0);
    });
}

void OpenAmDm12Editor::launchExportFileChooser(bool fullBank, bool asZip)
{
    const auto prog = processor_.getCurrentProgramCopy();
    const juce::String ext = asZip ? ".zip" : ".syx";
    const juce::String stem = fullBank
        ? suite::WavDragButton::sanitizeStem(processor_.getBankName(processor_.getCurrentBankIndex()), "DM12_Bank")
        : suite::WavDragButton::sanitizeStem(juce::String(prog.name()), "DM12_Patch");
    const juce::String defaultName = stem + ext;

    activeChooser_ = std::make_unique<juce::FileChooser>(
        asZip ? "Export DeepMind 12 Bank (.zip)"
              : (fullBank ? "Export DeepMind 12 Bank (.syx)" : "Export DeepMind 12 Patch (.syx)"),
        processor_.getUserBanksFolder().getChildFile(defaultName),
        "*" + ext);
    const int flags = juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::warnAboutOverwriting;
    juce::Component::SafePointer<OpenAmDm12Editor> safeThis(this);
    activeChooser_->launchAsync(flags, [safeThis, fullBank, asZip](const juce::FileChooser &fc) {
        if (safeThis == nullptr) {
            return;
        }
        const auto dest = fc.getResult();
        if (dest == juce::File()) {
            return;
        }
        juce::String msg;
        if (asZip) {
            safeThis->processor_.exportCurrentBankZip(dest, msg);
        } else if (fullBank) {
            safeThis->processor_.exportCurrentBankSyx(dest, msg);
        } else {
            safeThis->processor_.exportCurrentProgramSyx(dest, msg);
        }
        safeThis->lcdState_.showBanner(msg, 3.0);
        safeThis->panelCanvas_->repaint();
    });
}

void OpenAmDm12Editor::drawLfoWaveformMatrix(juce::Graphics &g, const dm12::Telemetry &telem)
{
    const int shape1 = processor_.getRawParam(dm12::P_LFO1_SHAPE);
    const int shape2 = processor_.getRawParam(dm12::P_LFO2_SHAPE);
    // Manual 8.2.3: the lit shape LED glows with its LFO. The 0.35 floor keeps the selected shape visible.
    auto glow = [this](float lfo) { return reducedMotion_ ? 1.0f : std::clamp(0.5f + 0.5f * lfo, 0.35f, 1.0f); };
    for (int i = 0; i < dm12::NUM_LFO_SHAPES; ++i) {
        const float cy = 94.0f + static_cast<float>(i) * 15.8f;
        dm12ui::drawSmallAmberLed(g, {339.0f, cy}, 3.1f, (shape1 == i) ? glow(telem.lfo1Value) : 0.0f);
        dm12ui::drawLfoShapeGlyph(g, {347.0f, cy - 6.0f, 24.0f, 12.0f}, i,
                                  (shape1 == i || shape2 == i) ? juce::Colour(0xFFEAF0F7) : juce::Colour(0xFF9EA6B2));
        dm12ui::drawSmallAmberLed(g, {379.0f, cy}, 3.1f, (shape2 == i) ? glow(telem.lfo2Value) : 0.0f);
    }
    if (ccBadgesEnabled_) {
        const int cc1 = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_LFO1_SHAPE));
        const int cc2 = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_LFO2_SHAPE));
        if (cc1 >= 0) dm12ui::drawCcBadge(g, {330.0f, 84.0f, 28.0f, 14.0f}, cc1);
        if (cc2 >= 0) dm12ui::drawCcBadge(g, {360.0f, 84.0f, 28.0f, 14.0f}, cc2);
    }
}

void OpenAmDm12Editor::drawVoiceAndOctaveLeds(juce::Graphics &g, const dm12::Telemetry &telem)
{
    const int oct = processor_.getOctaveShift();
    for (int i = 0; i < 5; ++i) {
        const float lx = 104.0f + static_cast<float>(i) * 23.0f;
        dm12ui::drawSmallAmberLed(g, {lx, 260.0f}, 3.2f, ((i - 2) == oct) ? 1.0f : 0.0f);
    }

    for (int led = 0; led < 12; ++led) {
        const float lx = 1266.0f + static_cast<float>(led) * 21.0f;
        const float lvl0 = telem.voiceLevels[static_cast<size_t>(led)];
        const float lvl1 = telem.voiceLevels[static_cast<size_t>(led + 12)];
        const float lvl2 = telem.voiceLevels[static_cast<size_t>(led + 24)];
        const float intensity = std::max({lvl0, lvl1, lvl2});
        int tier = 0;
        if (lvl2 > 0.05f) tier = 2;
        else if (lvl1 > 0.05f) tier = 1;
        dm12ui::drawSmallAmberLed(g, {lx, 260.0f}, 3.2f, intensity, tier);
    }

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

void OpenAmDm12Editor::drawCompactPerformanceStrip(juce::Graphics &g, const dm12::Telemetry &telem)
{
    dm12ui::drawPerformanceKnob(g, compactVolCenter(), kCompactKnobRadius, processor_.getMasterVolume(), hoveredVol_, "", "", "");
    dm12ui::drawPerformanceKnob(g, compactPortaCenter(), kCompactKnobRadius,
                                static_cast<float>(processor_.getRawParam(dm12::P_PORTA_TIME)) / 255.0f,
                                hoveredPorta_, "", "", "");
    g.setFont(dm12ui::Fonts::instance().makeCond(9.0f));
    g.setColour(juce::Colour(0xFFCDD4DC));
    g.drawText("VOL",   juce::Rectangle<float>(88.0f,  300.0f, 26.0f, 14.0f), juce::Justification::centredLeft);
    g.drawText("PORTA", juce::Rectangle<float>(158.0f, 300.0f, 34.0f, 14.0f), juce::Justification::centredLeft);

    auto drawCompactSwitch = [&](BtnAction act, juce::Rectangle<float> r, dm12ui::LedColor col,
                                 bool lit, const juce::String &txt) {
        int idx = -1;
        for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
            if (buttons_[static_cast<size_t>(i)].action == act) {
                idx = i;
                break;
            }
        }
        dm12ui::drawBacklitButton(g, r, col, lit, pressedButton_ == idx, hoveredButton_ == idx, txt);
    };

    drawCompactSwitch(BtnAction::OctDown, compactOctDownRect(), dm12ui::LedColor::White,
                      processor_.getOctaveShift() < 0, "OCT-");
    drawCompactSwitch(BtnAction::OctUp, compactOctUpRect(), dm12ui::LedColor::White,
                      processor_.getOctaveShift() > 0, "OCT+");

    const float pitchVis = (dragTarget_ == DragTarget::PitchWheel) ? uiPitchWheelPos_ : telem.pitchWheel;
    const float modVis = (dragTarget_ == DragTarget::ModWheel) ? uiModWheelPos_ : telem.modWheel;
    dm12ui::drawCompactWheelBar(g, compactPitchRect(), pitchVis, true, hoveredPitch_, "PITCH");
    dm12ui::drawCompactWheelBar(g, compactModRect(), modVis * 2.0f - 1.0f, false, hoveredMod_, "MOD");

    const int uniModel = processor_.getAnalogUnisonModel();
    const auto anlgColor = (uniModel == 2) ? dm12ui::LedColor::Amber : dm12ui::LedColor::Cyan;
    drawCompactSwitch(BtnAction::UnisonOn, compactUniOnRect(), dm12ui::LedColor::Cyan,
                      processor_.isUnisonActive(), "ON");
    drawCompactSwitch(BtnAction::UnisonPoly, compactUniPolyRect(), dm12ui::LedColor::Cyan,
                      processor_.isUnisonPoly(), "POLY");
    drawCompactSwitch(BtnAction::UnisonAnalog, compactUniAnalogRect(), anlgColor,
                      uniModel > 0, uniModel == 2 ? "FULL" : "ANALOG");

    const float voicesNorm = static_cast<float>(processor_.getUnisonVoices() - 2) / 22.0f;
    const float detuneNorm = static_cast<float>(processor_.getRawParam(dm12::P_UNISON_DETUNE)) / 255.0f;
    const float spreadNorm = std::abs(static_cast<float>(processor_.getRawParam(dm12::P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f;
    dm12ui::drawPerformanceKnob(g, compactUniVoicesCenter(), kCompactUniKnobRadius, voicesNorm, hoveredUniVoices_, "", "", "");
    dm12ui::drawPerformanceKnob(g, compactUniDetuneCenter(), kCompactUniKnobRadius, detuneNorm, hoveredUniDetune_, "", "", "");
    dm12ui::drawPerformanceKnob(g, compactUniSpreadCenter(), kCompactUniKnobRadius, spreadNorm, hoveredUniSpread_, "", "", "");
    g.setFont(dm12ui::Fonts::instance().makeCond(8.8f));
    g.setColour(juce::Colour(0xFFCDD4DC));
    g.drawText("VOX",  juce::Rectangle<float>(990.0f, 300.0f, 26.0f, 14.0f), juce::Justification::centredLeft);
    g.drawText("DET",  juce::Rectangle<float>(1062.0f, 300.0f, 26.0f, 14.0f), juce::Justification::centredLeft);
    g.drawText("SPRD", juce::Rectangle<float>(1134.0f, 300.0f, 32.0f, 14.0f), juce::Justification::centredLeft);
    if (ccBadgesEnabled_) {
        const int volCc = processor_.midiCc().assignment(OpenAmDm12Processor::kMasterVolId);
        const int porCc = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_PORTA_TIME));
        const int voxCc = processor_.midiCc().assignment(OpenAmDm12Processor::kUnisonVoicesId);
        const int detCc = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_UNISON_DETUNE));
        const int sprCc = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_VCA_PAN_SPREAD));
        if (volCc >= 0) dm12ui::drawCcBadge(g, {compactVolCenter().x - 14.0f, compactVolCenter().y - 16.0f, 30.0f, 13.0f}, volCc);
        if (porCc >= 0) dm12ui::drawCcBadge(g, {compactPortaCenter().x - 14.0f, compactPortaCenter().y - 16.0f, 30.0f, 13.0f}, porCc);
        if (voxCc >= 0) dm12ui::drawCcBadge(g, {compactUniVoicesCenter().x - 14.0f, compactUniVoicesCenter().y - 16.0f, 30.0f, 13.0f}, voxCc);
        if (detCc >= 0) dm12ui::drawCcBadge(g, {compactUniDetuneCenter().x - 14.0f, compactUniDetuneCenter().y - 16.0f, 30.0f, 13.0f}, detCc);
        if (sprCc >= 0) dm12ui::drawCcBadge(g, {compactUniSpreadCenter().x - 14.0f, compactUniSpreadCenter().y - 16.0f, 30.0f, 13.0f}, sprCc);
    }
}

void OpenAmDm12Editor::drawControlLabelsAndWidgets(juce::Graphics &g, const dm12::Telemetry &telem)
{
    const auto &fonts = dm12ui::Fonts::instance();

    const auto clip = g.getClipBounds().toFloat();

    // 1. All 26 Hardware Faders
    for (int i = 0; i < static_cast<int>(faders_.size()); ++i) {
        const auto &f = faders_[static_cast<size_t>(i)];
        if (!clip.intersects(f.trackRect.expanded(26.0f, 32.0f)))
            continue;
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

        if (ccBadgesEnabled_) {
            const int off = resolveFaderParamOffset(f);
            if (off >= 0 && off < dm12::RAW_PROGRAM_SIZE) {
                const int cc = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(off));
                if (cc >= 0) {
                    dm12ui::drawCcBadge(g, f.trackRect, cc);
                }
            }
        }
    }

    if (clip.intersects(juce::Rectangle<float>(1528.0f, 90.0f, 26.0f, 104.0f)))
        dm12ui::drawEnvCurveGlyphs(g, {1532.0f, 94.0f, 18.0f, 96.0f}, lcdState_.envCurvesMode);
    if (clip.intersects(juce::Rectangle<float>(328.0f, 80.0f, 62.0f, 128.0f)))
        drawLfoWaveformMatrix(g, telem);
    const auto lcdRect = lcdBezelLogicalRect();
    if (clip.intersects(lcdRect.expanded(6.0f)))
        dm12ui::drawGraphicLcd(g, lcdRect, processor_, lcdState_, telem, reducedMotion_);
    if (clip.intersects(juce::Rectangle<float>(rotaryRadius_ * 2.6f, rotaryRadius_ * 2.6f).withCentre(rotaryCenter_)))
        dm12ui::drawRotaryDial(g, rotaryCenter_, rotaryRadius_, rotaryAngle_, hoveredRotary_);

    // 5. Hardware Backlit Buttons (skip lower-deck switches when collapsed)
    for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
        const auto &b = buttons_[static_cast<size_t>(i)];
        if (!keyboardVisible_ && isLowerDeckButton(b.action)) {
            continue;
        }
        if (!clip.intersects(b.rect.expanded(26.0f, 18.0f)))
            continue;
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
        const auto btnColor = (b.action == BtnAction::UnisonAnalog && processor_.getAnalogUnisonModel() == 2)
            ? dm12ui::LedColor::Amber
            : b.color;
        dm12ui::drawBacklitButton(g, b.rect, btnColor, isButtonLit(b),
                                  pressedButton_ == i, hoveredButton_ == i);
    }

    if (clip.getBottom() > 244.0f && clip.getY() < 272.0f)
        drawVoiceAndOctaveLeds(g, telem);

    if (!keyboardVisible_) {
        if (clip.getBottom() > 280.0f)
            drawCompactPerformanceStrip(g, telem);
        return;
    }

    if (clip.getBottom() <= 290.0f)
        return;

    // Full Expanded Mode: Lower-left Performance Bay, UNISON Module + 49-key keybed
    dm12ui::drawPerformanceKnob(g, volKnobCenter_, perfKnobRadius_, processor_.getMasterVolume(), hoveredVol_, "VOLUME");
    dm12ui::drawPerformanceKnob(g, portaKnobCenter_, perfKnobRadius_,
                                static_cast<float>(processor_.getRawParam(dm12::P_PORTA_TIME)) / 255.0f,
                                hoveredPorta_, "PORTAMENTO");
    const float voicesNorm = static_cast<float>(processor_.getUnisonVoices() - 2) / 22.0f;
    const float detuneNorm = static_cast<float>(processor_.getRawParam(dm12::P_UNISON_DETUNE)) / 255.0f;
    const float spreadNorm = std::abs(static_cast<float>(processor_.getRawParam(dm12::P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f;
    dm12ui::drawPerformanceKnob(g, uniVoicesCenter_, uniKnobRadius_, voicesNorm, hoveredUniVoices_, "VOICES", "2", "24");
    dm12ui::drawPerformanceKnob(g, uniDetuneCenter_, uniKnobRadius_, detuneNorm, hoveredUniDetune_, "DETUNE", "0", "50");
    dm12ui::drawPerformanceKnob(g, uniSpreadCenter_, uniKnobRadius_, spreadNorm, hoveredUniSpread_, "SPREAD", "0", "100");
    if (ccBadgesEnabled_) {
        const int volCc = processor_.midiCc().assignment(OpenAmDm12Processor::kMasterVolId);
        const int porCc = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_PORTA_TIME));
        const int voxCc = processor_.midiCc().assignment(OpenAmDm12Processor::kUnisonVoicesId);
        const int detCc = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_UNISON_DETUNE));
        const int sprCc = processor_.midiCc().assignment(OpenAmDm12Processor::paramIdForOffset(dm12::P_VCA_PAN_SPREAD));
        if (volCc >= 0) dm12ui::drawCcBadge(g, {volKnobCenter_.x - 16.0f, volKnobCenter_.y - 22.0f, 36.0f, 16.0f}, volCc);
        if (porCc >= 0) dm12ui::drawCcBadge(g, {portaKnobCenter_.x - 16.0f, portaKnobCenter_.y - 22.0f, 36.0f, 16.0f}, porCc);
        if (voxCc >= 0) dm12ui::drawCcBadge(g, {uniVoicesCenter_.x - 14.0f, uniVoicesCenter_.y - 18.0f, 32.0f, 14.0f}, voxCc);
        if (detCc >= 0) dm12ui::drawCcBadge(g, {uniDetuneCenter_.x - 14.0f, uniDetuneCenter_.y - 18.0f, 32.0f, 14.0f}, detCc);
        if (sprCc >= 0) dm12ui::drawCcBadge(g, {uniSpreadCenter_.x - 14.0f, uniSpreadCenter_.y - 18.0f, 32.0f, 14.0f}, sprCc);
    }

    // Mod wheel reflects external CC 1 bidirectionally (no sticky std::max!)
    const float pitchVis = (dragTarget_ == DragTarget::PitchWheel) ? uiPitchWheelPos_ : telem.pitchWheel;
    const float modVis = (dragTarget_ == DragTarget::ModWheel) ? uiModWheelPos_ : telem.modWheel;
    dm12ui::drawModPitchWheel(g, pitchWheelLogicalRect(), pitchVis, true, hoveredPitch_);
    dm12ui::drawModPitchWheel(g, modWheelLogicalRect(), modVis * 2.0f - 1.0f, false, hoveredMod_);

    // 49-key keybed highlight in unified raw MIDI coordinate space (consistent when octaveShift != 0)
    if (clip.getRight() > 220.0f) {
        std::array<bool, 128> pressed{};
        for (int midi = 36; midi <= 84; ++midi) {
            pressed[static_cast<size_t>(midi)] = processor_.isKeyDownUi(midi)
                                              || (qwertyMidiRefCount_[static_cast<size_t>(midi)] > 0)
                                              || (activeMouseKeyMidi_ == midi);
        }
        dm12ui::drawKeybed(g, pressed, hoveredKeyMidi_);
    }
}

void OpenAmDm12Editor::paint(juce::Graphics &g)
{
    g.fillAll(juce::Colour(0xFF0E1014));
}

void OpenAmDm12Editor::paintPanelCanvas(juce::Graphics &g)
{
    g.drawImageAt(chassisBg_, 0, 0);

    const dm12::Telemetry telem = useSyntheticTelem_ ? syntheticTelem_ : processor_.getTelemetrySnapshot();
    drawControlLabelsAndWidgets(g, telem);

    if (fileDragHover_) {
        const float ph = static_cast<float>(activePanelLogicalHeight());
        g.setColour(juce::Colour(0xFF4BE4FF).withAlpha(0.18f));
        g.fillRect(0.0f, 0.0f, static_cast<float>(dm12ui::PANEL_W), ph);
        g.setColour(juce::Colour(0xFF5CEBFF));
        g.drawRect(6.0f, 6.0f, static_cast<float>(dm12ui::PANEL_W - 12), ph - 12.0f, 3.0f);
        g.setFont(dm12ui::Fonts::instance().makeDisplay(22.0f));
        g.drawText("DROP .SYX / .ZIP BANK OR .SCL / .KBM / .TUN TUNING FILE",
                   juce::Rectangle<float>(0.0f, ph * 0.42f, static_cast<float>(dm12ui::PANEL_W), 48.0f),
                   juce::Justification::centred);
    }
}

void OpenAmDm12Editor::resized()
{
    if (inLayoutUpdate_) {
        return;
    }
    auto area = getLocalBounds();
    if (toolbar_ != nullptr) {
        toolbar_->setBounds(area.removeFromTop(suite::SuiteToolbar::kBarHeight));
    }
    if (macroStrip_ != nullptr && macroStripVisible_) {
        macroStrip_->setBounds(area.removeFromTop(kMacroStripHeight));
    }
    if (hoverBarVisible_) {
        hoverBar_.setBounds(area.removeFromBottom(suite::HoverInfoBar::kBarHeight));
    }
    panelViewport_.setBounds(area);
    if (panelCanvas_ != nullptr) {
        const float panelScale = static_cast<float>(panelViewport_.getWidth()) / static_cast<float>(dm12ui::PANEL_W);
        panelCanvas_->setTransform(juce::AffineTransform::scale(panelScale));
    }
    const auto overlayBounds = getLocalBounds().withTrimmedTop(suite::SuiteToolbar::kBarHeight);
    if (browserOverlay_ != nullptr && browserOverlay_->isVisible()) {
        browserOverlay_->setBounds(overlayBounds);
    }
    if (settingsOverlay_ != nullptr && settingsOverlay_->isVisible()) {
        settingsOverlay_->setBounds(overlayBounds);
    }
}

void OpenAmDm12Editor::syncToolbarState(const Dm12UiTelemetry &fullTelem)
{
    if (toolbar_ == nullptr) {
        return;
    }
    const auto prog = processor_.getCurrentProgramCopy();
    toolbar_->setPatchDisplay(juce::String(prog.name()), processor_.isProgramModified());
    toolbar_->setUndoState(processor_.canUndo(), processor_.canRedo());
    toolbar_->setAbState(processor_.abActiveSlot());
    const auto ext = processor_.getExtendedSettings();
    toolbar_->setMasterState(masterNormToDb(processor_.getMasterVolume()),
                             ext.rt.limiterMode,
                             ext.rt.lockMasterSection || processor_.midiCc().isLocked(OpenAmDm12Processor::kMasterVolId));
    const auto &dspTelem = useSyntheticTelem_ ? syntheticTelem_ : fullTelem.dsp;
    toolbar_->updateTelemetry(dspTelem.peakL, dspTelem.peakR,
                              fullTelem.limiterGrDb, fullTelem.clipped,
                              dspTelem.activeVoiceCount, fullTelem.cpuLoadPct);
}

void OpenAmDm12Editor::timerCallback()
{
    const auto fullTelem = processor_.getFullTelemetrySnapshot();
    const dm12::Telemetry &telem = useSyntheticTelem_ ? syntheticTelem_ : fullTelem.dsp;

    // TAP/HOLD 450 ms long-press detection
    if (pressedButton_ >= 0 && pressedButton_ < static_cast<int>(buttons_.size())
        && buttons_[static_cast<size_t>(pressedButton_)].action == BtnAction::TapHold
        && !tapHoldLongPressFired_) {
        const double elapsed = juce::Time::getMillisecondCounterHiRes() - tapHoldDownTimeMs_;
        if (elapsed >= kTapHoldLongPressMs) {
            tapHoldLongPressFired_ = true;
            const uint8_t next = processor_.getRawParam(dm12::P_ARP_HOLD) ? 0 : 1;
            processor_.setRawParamFromUi(dm12::P_ARP_HOLD, next);
            lcdState_.showBanner(next ? "ARP HOLD: ON" : "ARP HOLD: OFF");
            panelCanvas_->repaint();
        }
    }

    const uint32_t uiGen = processor_.getUiChangeCounter();
    const uint32_t ccRev = processor_.midiCc().revision();
    const bool controlsChanged = !toolbarSyncedOnce_ || (uiGen != lastUiChangeCounter_) || (ccRev != lastMidiCcRevision_);
    if (controlsChanged) {
        syncToolbarState(fullTelem);
        toolbarSyncedOnce_ = true;
    } else if (toolbar_ != nullptr) {
        const auto &dspTelem = useSyntheticTelem_ ? syntheticTelem_ : fullTelem.dsp;
        toolbar_->updateTelemetry(dspTelem.peakL, dspTelem.peakR,
                                  fullTelem.limiterGrDb, fullTelem.clipped,
                                  dspTelem.activeVoiceCount, fullTelem.cpuLoadPct);
    }
    if (settingsOverlay_ != nullptr && settingsOverlay_->isVisible()) {
        settingsOverlay_->refreshLiveStatus();
    }

    if (hoverBarVisible_) {
        const bool isLearning = processor_.midiCc().isLearning();
        if (isLearning) {
            hoverBar_.setInfo(processor_.midiCc().learningDisplayName(), {}, -1, false, true,
                              "Listening for incoming MIDI CC (Esc or click banner to cancel)");
            wasLearningHover_ = true;
        }
        if (!isLearning && wasLearningHover_) {
            wasLearningHover_ = false;
            hoverBar_.clearInfo();
        }
    }

    // Idle repaint gating: zero repaints at idle; steady refresh only when voices, controls, or banners change.
    const double nowSec = juce::Time::getMillisecondCounterHiRes() * 0.001;
    const bool bannerVis = lcdState_.transientBanner.isNotEmpty() && nowSec < lcdState_.bannerExpireTime;

    const bool fullDirty = controlsChanged
                        || (telem.activeVoiceCount != lastActiveVoices_)
                        || (telem.seqCurrentStep != lastSeqStep_)
                        || (std::abs(telem.modWheel - lastTelemModWheel_) > 0.003f)
                        || (std::abs(telem.pitchWheel - lastTelemPitchWheel_) > 0.003f)
                        || (bannerVis != lastBannerVisible_)
                        || (!reducedMotion_ && (telem.activeVoiceCount > 0 || telem.scopeActive));

    if (fullDirty) {
        lastUiChangeCounter_ = uiGen;
        lastMidiCcRevision_ = ccRev;
        lastActiveVoices_ = telem.activeVoiceCount;
        lastSeqStep_ = telem.seqCurrentStep;
        lastLfo1Phase_ = telem.lfo1Phase;
        lastTelemModWheel_ = telem.modWheel;
        lastTelemPitchWheel_ = telem.pitchWheel;
        lastBannerVisible_ = bannerVis;

        panelCanvas_->repaint();
        if (macroStrip_ != nullptr && macroStripVisible_) {
            macroStrip_->repaint();
        }
    }
}

void OpenAmDm12Editor::updateHoverInfoAt(juce::Point<float> p)
{
    if (!hoverBarVisible_ && !tooltipsEnabled_) {
        return;
    }

    if (hoverBarVisible_ && processor_.midiCc().isLearning()) {
        hoverBar_.setInfo(processor_.midiCc().learningDisplayName(), {}, -1, false, true,
                          "Listening for incoming MIDI CC (Esc or click banner to cancel)");
        wasLearningHover_ = true;
        return;
    }

    auto emitHover = [&](const juce::String &title, const juce::String &val, int cc,
                         bool locked, bool learning, const juce::String &help) {
        if (hoverBarVisible_) {
            hoverBar_.setInfo(title, val, cc, locked, learning, help);
        }
        if (panelCanvas_ != nullptr) {
            const juce::String tip = tooltipsEnabled_
                ? (val.isNotEmpty() ? (title + ": " + val) : title)
                : juce::String{};
            panelCanvas_->setTooltip(tip);
        }
    };

    auto setParamInfo = [&](int offset, const juce::String &help) {
        const auto &m = dm12::paramMeta(offset);
        const auto pid = OpenAmDm12Processor::paramIdForOffset(offset);
        const juce::String valTxt = (offset == dm12::P_POLY_MODE && processor_.isUnisonActive())
            ? ((processor_.isUnisonPoly() ? "UNISON-" : "MONO-") + juce::String(processor_.getActiveUnisonVoiceCount()))
            : juce::String(dm12::formatParamValue(offset, processor_.getRawParam(offset)));
        emitHover(juce::String(m.name),
                  valTxt,
                  processor_.midiCc().assignment(pid),
                  processor_.midiCc().isLocked(pid),
                  processor_.midiCc().isLearning(pid),
                  help);
    };

    if (hoveredFader_ >= 0 && hoveredFader_ < static_cast<int>(faders_.size())) {
        const int off = resolveFaderParamOffset(faders_[static_cast<size_t>(hoveredFader_)]);
        if (off >= 0 && off < dm12::RAW_PROGRAM_SIZE) {
            setParamInfo(off, "Drag to edit (Shift = fine 0.2x, double-click = default, right-click = Lock / CC / Macro)");
            return;
        }
    }
    if (hoveredVol_) {
        const auto pid = OpenAmDm12Processor::kMasterVolId;
        emitHover("Master Volume",
                  juce::String(masterNormToDb(processor_.getMasterVolume()), 1) + " dB",
                  processor_.midiCc().assignment(pid),
                  processor_.midiCc().isLocked(pid),
                  processor_.midiCc().isLearning(pid),
                  "Master output level (double-click = 0 dB, right-click = Lock / CC)");
        return;
    }
    if (hoveredPorta_) {
        setParamInfo(dm12::P_PORTA_TIME, "Portamento glide time (Shift = fine, right-click = Lock / CC / Macro)");
        return;
    }
    if (hoveredUniVoices_) {
        const auto pid = OpenAmDm12Processor::kUnisonVoicesId;
        emitHover("Unison Voices",
                  juce::String(processor_.getUnisonVoices()) + " Voices",
                  processor_.midiCc().assignment(pid),
                  processor_.midiCc().isLocked(pid),
                  processor_.midiCc().isLearning(pid),
                  "Unison stack voice count 2..24 (double-click = 4, right-click = Lock / CC)");
        return;
    }
    if (hoveredUniDetune_) {
        setParamInfo(dm12::P_UNISON_DETUNE, "Unison voice detune 0..50 ct (Shift = fine, double-click = 0 ct, right-click = Lock / CC / Macro)");
        return;
    }
    if (hoveredUniSpread_) {
        const int pct = static_cast<int>(std::lround(std::abs(static_cast<float>(processor_.getRawParam(dm12::P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f * 100.0f));
        const auto pid = OpenAmDm12Processor::paramIdForOffset(dm12::P_VCA_PAN_SPREAD);
        emitHover("Unison Spread",
                  juce::String(pct) + "%",
                  processor_.midiCc().assignment(pid),
                  processor_.midiCc().isLocked(pid),
                  processor_.midiCc().isLearning(pid),
                  "Unison stereo spread 0..100% (double-click = 0%, right-click = Lock / CC / Macro)");
        return;
    }
    if (hoveredButton_ >= 0 && hoveredButton_ < static_cast<int>(buttons_.size())) {
        const auto &b = buttons_[static_cast<size_t>(hoveredButton_)];
        if (b.action == BtnAction::UnisonOn) {
            const auto polyPid = OpenAmDm12Processor::paramIdForOffset(dm12::P_POLY_MODE);
            emitHover("Unison On/Off", processor_.isUnisonActive() ? "ON" : "OFF",
                      processor_.midiCc().assignment(polyPid),
                      processor_.midiCc().isLocked(polyPid),
                      processor_.midiCc().isLearning(polyPid),
                      "Toggle Unison stack On/Off (right-click = Poly Mode Lock / CC)");
            return;
        }
        if (b.action == BtnAction::UnisonPoly) {
            emitHover("Unison Mode", processor_.isUnisonPoly() ? "POLY" : "MONO",
                      processor_.midiCc().assignment(OpenAmDm12Processor::kUnisonPolyId),
                      processor_.midiCc().isLocked(OpenAmDm12Processor::kUnisonPolyId),
                      processor_.midiCc().isLearning(OpenAmDm12Processor::kUnisonPolyId),
                      "Toggle Poly Unison vs Mono Unison (right-click = Lock / CC)");
            return;
        }
        if (b.action == BtnAction::UnisonAnalog) {
            const int m = processor_.getAnalogUnisonModel();
            emitHover("Analog Unison Model",
                      m == 1 ? "ANALOG (60%)" : (m == 2 ? "ANALOG FULL" : "CLASSIC"),
                      -1, false, false,
                      "Cycle Analog Unison model: Analog 60% -> Analog Full -> Classic");
            return;
        }
        const int off = paramOffsetForButton(b.action);
        if (off >= 0) {
            setParamInfo(off, b.action == BtnAction::TapHold
                ? "Short click = Tap Tempo | Shift / Right-click / Hold >450ms = Arp Hold | Alt-click = Menu"
                : "Click to toggle (right-click or Alt-click = Lock / CC / Macro)");
            return;
        }
        const juce::String name = b.labelTop.isNotEmpty() ? b.labelTop : b.labelBot;
        emitHover(name, isButtonLit(b) ? "ACTIVE" : "IDLE", -1, false, false,
                  "Hardware panel switch");
        return;
    }
    const int lcdOff = dm12ui::hitTestLcdParamOffset(p, lcdBezelLogicalRect(), processor_, lcdState_);
    if (lcdOff >= 0 && lcdOff < dm12::RAW_PROGRAM_SIZE) {
        setParamInfo(lcdOff, "LCD parameter row (dial/scroll to edit, right-click or Alt-click = Lock / CC / Macro)");
        return;
    }
    if (hoveredRotary_) {
        emitHover("Value Encoder", "DIAL", -1, false, false, "Drag or scroll to adjust selected LCD parameter or step patches");
        return;
    }
    if (hoveredPitch_) {
        emitHover("Pitch Wheel", juce::String(static_cast<int>(std::lround(uiPitchWheelPos_ * 100.0f))) + "%",
                  -1, false, false, "Spring-return pitch bend wheel");
        return;
    }
    if (hoveredMod_) {
        emitHover("Mod Wheel", juce::String(static_cast<int>(std::lround(processor_.getTelemetrySnapshot().modWheel * 100.0f))) + "%",
                  1, false, false, "Modulation wheel (CC 1; double-click = 0%)");
        return;
    }
    if (hoveredKeyMidi_ >= 0) {
        emitHover("Keyboard", "MIDI " + juce::String(hoveredKeyMidi_), -1, false, false,
                  "49-key velocity & aftertouch keyboard");
        return;
    }
    hoverBar_.clearInfo();
    if (panelCanvas_ != nullptr) {
        panelCanvas_->setTooltip({});
    }
}

void OpenAmDm12Editor::panelMouseMove(const juce::MouseEvent &e)
{
    const auto p = e.position;
    const int prevF = hoveredFader_;
    const int prevB = hoveredButton_;
    const bool prevR = hoveredRotary_;
    const bool prevV = hoveredVol_;
    const bool prevP = hoveredPorta_;
    const bool prevUv = hoveredUniVoices_;
    const bool prevUd = hoveredUniDetune_;
    const bool prevUs = hoveredUniSpread_;
    const bool prevPi = hoveredPitch_;
    const bool prevMo = hoveredMod_;
    const int prevK = hoveredKeyMidi_;

    hoveredFader_ = -1;
    hoveredButton_ = -1;
    hoveredRotary_ = p.getDistanceFrom(rotaryCenter_) <= rotaryRadius_ + 4.0f;

    if (keyboardVisible_) {
        hoveredVol_ = p.getDistanceFrom(volKnobCenter_) <= perfKnobRadius_ + 4.0f;
        hoveredPorta_ = p.getDistanceFrom(portaKnobCenter_) <= perfKnobRadius_ + 4.0f;
        hoveredUniVoices_ = p.getDistanceFrom(uniVoicesCenter_) <= uniKnobRadius_ + 4.0f;
        hoveredUniDetune_ = p.getDistanceFrom(uniDetuneCenter_) <= uniKnobRadius_ + 4.0f;
        hoveredUniSpread_ = p.getDistanceFrom(uniSpreadCenter_) <= uniKnobRadius_ + 4.0f;
        hoveredPitch_ = pitchWheelLogicalRect().expanded(4.0f).contains(p);
        hoveredMod_ = modWheelLogicalRect().expanded(4.0f).contains(p);
        hoveredKeyMidi_ = dm12ui::hitTestKeybed(p);
    } else {
        hoveredVol_ = p.getDistanceFrom(compactVolCenter()) <= kCompactKnobRadius + 4.0f;
        hoveredPorta_ = p.getDistanceFrom(compactPortaCenter()) <= kCompactKnobRadius + 4.0f;
        hoveredUniVoices_ = p.getDistanceFrom(compactUniVoicesCenter()) <= kCompactUniKnobRadius + 4.0f;
        hoveredUniDetune_ = p.getDistanceFrom(compactUniDetuneCenter()) <= kCompactUniKnobRadius + 4.0f;
        hoveredUniSpread_ = p.getDistanceFrom(compactUniSpreadCenter()) <= kCompactUniKnobRadius + 4.0f;
        hoveredPitch_ = compactPitchRect().expanded(2.0f).contains(p);
        hoveredMod_ = compactModRect().expanded(2.0f).contains(p);
        hoveredKeyMidi_ = -1;
    }

    for (int i = 0; i < static_cast<int>(faders_.size()); ++i) {
        if (faders_[static_cast<size_t>(i)].trackRect.expanded(4.0f, 4.0f).contains(p)) {
            hoveredFader_ = i;
            break;
        }
    }
    for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
        if (activeButtonRect(buttons_[static_cast<size_t>(i)]).expanded(2.0f).contains(p)) {
            hoveredButton_ = i;
            break;
        }
    }

    updateHoverInfoAt(p);
    if (prevF != hoveredFader_ || prevB != hoveredButton_ || prevR != hoveredRotary_
        || prevV != hoveredVol_ || prevP != hoveredPorta_
        || prevUv != hoveredUniVoices_ || prevUd != hoveredUniDetune_ || prevUs != hoveredUniSpread_
        || prevPi != hoveredPitch_ || prevMo != hoveredMod_ || prevK != hoveredKeyMidi_) {
        panelCanvas_->repaint();
    }
}

void OpenAmDm12Editor::panelMouseExit(const juce::MouseEvent &)
{
    hoveredFader_ = -1;
    hoveredButton_ = -1;
    hoveredRotary_ = hoveredVol_ = hoveredPorta_ = hoveredPitch_ = hoveredMod_ = false;
    hoveredUniVoices_ = hoveredUniDetune_ = hoveredUniSpread_ = false;
    hoveredKeyMidi_ = -1;
    if (!processor_.midiCc().isLearning()) {
        hoverBar_.clearInfo();
    }
    if (panelCanvas_ != nullptr) {
        panelCanvas_->setTooltip({});
    }
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::panelMouseDown(const juce::MouseEvent &e)
{
    if (qwertyCaptureEnabled_) {
        grabKeyboardFocus();
    }
    const auto p = e.position;
    dragStartLogical_ = p;
    dragLastShiftDown_ = e.mods.isShiftDown();
    const bool isPopup = e.mods.isPopupMenu();
    const bool isAlt = e.mods.isAltDown();
    const bool isCtx = isPopup || isAlt;

    // 1. Unified Right-Click / Alt-Click guard (NEVER triggers left-click edits!)
    if (isCtx) {
        // 1a. Hardware Faders
        for (const auto &f : faders_) {
            if (f.trackRect.expanded(4.0f, 5.0f).contains(p)) {
                const int off = resolveFaderParamOffset(f);
                if (off >= 0 && off < dm12::RAW_PROGRAM_SIZE) {
                    showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(off), e.getScreenPosition());
                    return;
                }
                if (f.specialKind == 1) {
                    const int act = dm12ui::selectedLcdCustomAction(lcdState_);
                    if (act == 3) showParamContextMenu(OpenAmDm12Processor::kOctaveShiftId, e.getScreenPosition());
                    if (act == 17) showParamContextMenu(OpenAmDm12Processor::kUnisonVoicesId, e.getScreenPosition());
                    if (act == 18) showParamContextMenu(OpenAmDm12Processor::kUnisonPolyId, e.getScreenPosition());
                }
                return;
            }
        }
        // 1b. Hardware Buttons (TapHold right-click without Alt toggles Hold per Phase 1.3; Alt-click opens menu)
        bool hitUniAnalogMenu = false;
        for (const auto &b : buttons_) {
            if (activeButtonRect(b).expanded(2.0f).contains(p)) {
                if (b.action == BtnAction::TapHold && isPopup && !isAlt) {
                    const uint8_t next = processor_.getRawParam(dm12::P_ARP_HOLD) ? 0 : 1;
                    processor_.setRawParamFromUi(dm12::P_ARP_HOLD, next);
                    lcdState_.showBanner(next ? "ARP HOLD: ON" : "ARP HOLD: OFF");
                    panelCanvas_->repaint();
                    return;
                }
                if (b.action == BtnAction::OctDown || b.action == BtnAction::OctUp) {
                    showParamContextMenu(OpenAmDm12Processor::kOctaveShiftId, e.getScreenPosition());
                    return;
                }
                if (b.action == BtnAction::UnisonOn) {
                    showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(dm12::P_POLY_MODE), e.getScreenPosition());
                    return;
                }
                if (b.action == BtnAction::UnisonPoly) {
                    showParamContextMenu(OpenAmDm12Processor::kUnisonPolyId, e.getScreenPosition());
                    return;
                }
                if (b.action == BtnAction::UnisonAnalog) {
                    hitUniAnalogMenu = true;
                    break;
                }
                const int off = paramOffsetForButton(b.action);
                if (off >= 0) {
                    showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(off), e.getScreenPosition());
                }
                return;
            }
        }
        if (hitUniAnalogMenu) {
            const auto ext = processor_.getExtendedSettings();
            juce::PopupMenu m;
            m.addSectionHeader("Analog Unison Model");
            m.addItem(1, "Analog (60% detune - Default)", true, ext.rt.unisonModel == 1);
            m.addItem(2, "Analog (100% full detune)", true, ext.rt.unisonModel == 2);
            m.addItem(3, "Classic (digital)", true, ext.rt.unisonModel == 0);
            m.addSeparator();
            m.addSectionHeader("Fundamental Body Anchor");
            m.addItem(10, "100% (Full bass lock)", true, ext.rt.unisonBody >= 0.90f);
            m.addItem(11, "75%", true, ext.rt.unisonBody >= 0.65f && ext.rt.unisonBody < 0.90f);
            m.addItem(12, "50%", true, ext.rt.unisonBody >= 0.40f && ext.rt.unisonBody < 0.65f);
            m.addItem(13, "25%", true, ext.rt.unisonBody > 0.05f && ext.rt.unisonBody < 0.40f);
            m.addItem(14, "0% (Off)", true, ext.rt.unisonBody <= 0.05f);
            m.addSeparator();
            m.addSectionHeader("Analog Card Trim & Drift");
            m.addItem(20, "100% (Calibrated vintage)", true, ext.rt.unisonVintage >= 0.75f);
            m.addItem(21, "50%", true, ext.rt.unisonVintage > 0.15f && ext.rt.unisonVintage < 0.75f);
            m.addItem(22, "0% (Clean)", true, ext.rt.unisonVintage <= 0.15f);
            const auto sp = e.getScreenPosition();
            juce::Component::SafePointer<OpenAmDm12Editor> safeThis(this);
            m.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({sp.x, sp.y, 1, 1}),
                            [safeThis](int choice) {
                if (safeThis == nullptr || choice == 0) {
                    return;
                }
                auto &ed = *safeThis;
                auto cur = ed.processor_.getExtendedSettings();
                switch (choice) {
                    case 1:  cur.rt.unisonModel = 1; break;
                    case 2:  cur.rt.unisonModel = 2; break;
                    case 3:  cur.rt.unisonModel = 0; break;
                    case 10: cur.rt.unisonBody = 1.0f; break;
                    case 11: cur.rt.unisonBody = 0.75f; break;
                    case 12: cur.rt.unisonBody = 0.50f; break;
                    case 13: cur.rt.unisonBody = 0.25f; break;
                    case 14: cur.rt.unisonBody = 0.0f; break;
                    case 20: cur.rt.unisonVintage = 1.0f; break;
                    case 21: cur.rt.unisonVintage = 0.5f; break;
                    case 22: cur.rt.unisonVintage = 0.0f; break;
                    default: break;
                }
                ed.processor_.applyExtendedSettings(cur, true);
                if (cur.rt.unisonModel > 0 && ed.processor_.isUnisonActive()
                    && ed.processor_.getRawParam(dm12::P_OSC_KEY_RESET) != 0
                    && !ed.processor_.midiCc().isLocked(dm12::paramMeta(dm12::P_OSC_KEY_RESET).id)) {
                    ed.processor_.setRawParamFromUi(dm12::P_OSC_KEY_RESET, 0, true);
                }
                ed.panelCanvas_->repaint();
            });
            return;
        }
        // 1c. LFO 1/2 Waveform LED matrix
        if (p.x >= 330.0f && p.x <= 388.0f && p.y >= 84.0f && p.y <= 204.0f) {
            const int off = (p.x < 359.0f) ? dm12::P_LFO1_SHAPE : dm12::P_LFO2_SHAPE;
            showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(off), e.getScreenPosition());
            return;
        }
        // 1d. Volume, Portamento & Unison knobs (Full or Compact)
        const auto volC = keyboardVisible_ ? volKnobCenter_ : compactVolCenter();
        const auto porC = keyboardVisible_ ? portaKnobCenter_ : compactPortaCenter();
        const auto uVxC = keyboardVisible_ ? uniVoicesCenter_ : compactUniVoicesCenter();
        const auto uDtC = keyboardVisible_ ? uniDetuneCenter_ : compactUniDetuneCenter();
        const auto uSpC = keyboardVisible_ ? uniSpreadCenter_ : compactUniSpreadCenter();
        const float kRad = keyboardVisible_ ? perfKnobRadius_ : kCompactKnobRadius;
        const float uRad = keyboardVisible_ ? uniKnobRadius_ : kCompactUniKnobRadius;
        if (p.getDistanceFrom(volC) <= kRad + 5.0f) {
            showParamContextMenu(OpenAmDm12Processor::kMasterVolId, e.getScreenPosition());
            return;
        }
        if (p.getDistanceFrom(porC) <= kRad + 5.0f) {
            showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(dm12::P_PORTA_TIME), e.getScreenPosition());
            return;
        }
        if (p.getDistanceFrom(uVxC) <= uRad + 5.0f) {
            showParamContextMenu(OpenAmDm12Processor::kUnisonVoicesId, e.getScreenPosition());
            return;
        }
        if (p.getDistanceFrom(uDtC) <= uRad + 5.0f) {
            showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(dm12::P_UNISON_DETUNE), e.getScreenPosition());
            return;
        }
        if (p.getDistanceFrom(uSpC) <= uRad + 5.0f) {
            showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(dm12::P_VCA_PAN_SPREAD), e.getScreenPosition());
            return;
        }
        // 1e. LCD Parameter Row (CtrlSeq step bar right-click without Alt toggles Skip cleanly; all other LCD params open menu)
        const int lcdOff = dm12ui::hitTestLcdParamOffset(p, lcdBezelLogicalRect(), processor_, lcdState_);
        if (lcdOff >= 0 && lcdOff < dm12::RAW_PROGRAM_SIZE) {
            if (lcdState_.page == dm12ui::LcdPage::CtrlSeq && lcdOff >= dm12::P_SEQ_STEP1
                && lcdOff <= dm12::P_SEQ_STEP32 && isPopup && !isAlt) {
                dm12ui::handleLcdMouseDown(p, lcdBezelLogicalRect(), true, processor_, lcdState_, nullptr, nullptr);
                panelCanvas_->repaint();
                return;
            }
            showParamContextMenu(OpenAmDm12Processor::paramIdForOffset(lcdOff), e.getScreenPosition());
            return;
        }
        const juce::Rectangle<float> unisonTab = keyboardVisible_
            ? juce::Rectangle<float>{114.0f, 349.0f, 48.0f, 16.0f}
            : juce::Rectangle<float>{748.0f, 297.0f, 50.0f, 18.0f};
        const std::array<juce::Rectangle<float>, 11> sectionTabs{{
            {122.0f, 41.0f, 96.0f, 19.0f},
            {254.0f, 41.0f, 58.0f, 19.0f},
            {406.0f, 41.0f, 58.0f, 19.0f},
            {554.0f, 41.0f, 96.0f, 19.0f},
            {728.0f, 42.0f, 164.0f, 18.0f},
            {1041.0f, 41.0f, 46.0f, 19.0f},
            {1146.0f, 41.0f, 58.0f, 19.0f},
            {1263.0f, 41.0f, 46.0f, 19.0f},
            {1311.0f, 41.0f, 46.0f, 19.0f},
            {1410.0f, 41.0f, 96.0f, 19.0f},
            unisonTab,
        }};
        const auto tabIt = std::find_if(sectionTabs.begin(), sectionTabs.end(),
                                        [p](const juce::Rectangle<float> &r) { return r.contains(p); });
        if (tabIt != sectionTabs.end()) {
            showSectionContextMenu(static_cast<int>(std::distance(sectionTabs.begin(), tabIt)), e.getScreenPosition());
            return;
        }
        return; // Strictly ignore any other right/Alt clicks
    }

    // 2. Left-click Graphic LCD
    if (dm12ui::handleLcdMouseDown(p, lcdBezelLogicalRect(), false,
                                   processor_, lcdState_,
                                   [this]() { openPatchBrowserOverlay(); },
                                   [this](int act) { handleGlobalOrWriteAction(act); })) {
        dragTarget_ = DragTarget::Lcd;
        panelCanvas_->repaint();
        return;
    }

    // 3. Clickable dual 7-LED LFO 1 & LFO 2 waveform column
    if (p.x >= 330.0f && p.x <= 388.0f && p.y >= 84.0f && p.y <= 204.0f) {
        const int row = std::clamp(static_cast<int>(std::lround((p.y - 94.0f) / 15.8f)), 0, dm12::NUM_LFO_SHAPES - 1);
        const int off = (p.x < 359.0f) ? dm12::P_LFO1_SHAPE : dm12::P_LFO2_SHAPE;
        processor_.setRawParamFromUi(off, static_cast<uint8_t>(row));
        panelCanvas_->repaint();
        return;
    }

    // 4. Hardware Faders (proper single gesture begin -> drag -> end!)
    for (int i = 0; i < static_cast<int>(faders_.size()); ++i) {
        const auto &f = faders_[static_cast<size_t>(i)];
        if (f.trackRect.expanded(4.0f, 5.0f).contains(p)) {
            dragTarget_ = DragTarget::Fader;
            dragIndex_ = i;
            dragStartVal_ = getFaderNormValue(f);
            const int off = resolveFaderParamOffset(f);
            if (off >= 0 && off < dm12::RAW_PROGRAM_SIZE) {
                processor_.beginParamGesture(off);
            }
            if (!e.mods.isShiftDown()) {
                const float top = f.trackRect.getY() + 7.0f;
                const float bot = f.trackRect.getBottom() - 7.0f;
                const float norm = std::clamp((bot - p.y) / std::max(1.0f, bot - top), 0.0f, 1.0f);
                setFaderNormValue(f, norm, true);
                dragStartVal_ = norm;
            }
            updateHoverInfoAt(p);
            panelCanvas_->repaint();
            return;
        }
    }

    // 5. Hardware Backlit Buttons (including Compact Rack switches via activeButtonRect)
    for (int i = 0; i < static_cast<int>(buttons_.size()); ++i) {
        const auto &b = buttons_[static_cast<size_t>(i)];
        if (activeButtonRect(b).expanded(2.0f).contains(p)) {
            pressedButton_ = i;
            if (b.action == BtnAction::TapHold) {
                tapHoldDownTimeMs_ = juce::Time::getMillisecondCounterHiRes();
                tapHoldLongPressFired_ = false;
                if (e.mods.isShiftDown()) {
                    tapHoldLongPressFired_ = true;
                    const uint8_t next = processor_.getRawParam(dm12::P_ARP_HOLD) ? 0 : 1;
                    processor_.setRawParamFromUi(dm12::P_ARP_HOLD, next);
                    lcdState_.showBanner(next ? "ARP HOLD: ON" : "ARP HOLD: OFF");
                }
                panelCanvas_->repaint();
                return;
            }
            handleButtonClick(b.action);
            return;
        }
    }

    // 6. Rotary Encoder Dial
    if (p.getDistanceFrom(rotaryCenter_) <= rotaryRadius_ + 5.0f) {
        dragTarget_ = DragTarget::RotaryDial;
        dragStartVal_ = 0.0f;
        return;
    }

    // 7. Performance & Unison Knobs (Full or Compact)
    const auto volC = keyboardVisible_ ? volKnobCenter_ : compactVolCenter();
    const auto porC = keyboardVisible_ ? portaKnobCenter_ : compactPortaCenter();
    const auto uVxC = keyboardVisible_ ? uniVoicesCenter_ : compactUniVoicesCenter();
    const auto uDtC = keyboardVisible_ ? uniDetuneCenter_ : compactUniDetuneCenter();
    const auto uSpC = keyboardVisible_ ? uniSpreadCenter_ : compactUniSpreadCenter();
    const float kRad = keyboardVisible_ ? perfKnobRadius_ : kCompactKnobRadius;
    const float uRad = keyboardVisible_ ? uniKnobRadius_ : kCompactUniKnobRadius;
    if (p.getDistanceFrom(volC) <= kRad + 5.0f) {
        dragTarget_ = DragTarget::VolKnob;
        dragStartVal_ = processor_.getMasterVolume();
        processor_.beginMasterVolGesture();
        return;
    }
    if (p.getDistanceFrom(porC) <= kRad + 5.0f) {
        dragTarget_ = DragTarget::PortaKnob;
        dragStartVal_ = static_cast<float>(processor_.getRawParam(dm12::P_PORTA_TIME)) / 255.0f;
        processor_.beginParamGesture(dm12::P_PORTA_TIME);
        return;
    }
    if (p.getDistanceFrom(uVxC) <= uRad + 5.0f) {
        dragTarget_ = DragTarget::UniVoicesKnob;
        dragStartVal_ = static_cast<float>(processor_.getUnisonVoices() - 2) / 22.0f;
        processor_.beginUnisonVoicesGesture();
        return;
    }
    if (p.getDistanceFrom(uDtC) <= uRad + 5.0f) {
        dragTarget_ = DragTarget::UniDetuneKnob;
        dragStartVal_ = static_cast<float>(processor_.getRawParam(dm12::P_UNISON_DETUNE)) / 255.0f;
        processor_.beginParamGesture(dm12::P_UNISON_DETUNE);
        return;
    }
    if (p.getDistanceFrom(uSpC) <= uRad + 5.0f) {
        dragTarget_ = DragTarget::UniSpreadKnob;
        dragStartVal_ = std::abs(static_cast<float>(processor_.getRawParam(dm12::P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f;
        processor_.beginParamGesture(dm12::P_VCA_PAN_SPREAD);
        return;
    }

    // 8. Pitch & Mod Wheels (vertical in Expanded mode, horizontal in Compact mode)
    if (keyboardVisible_) {
        if (pitchWheelLogicalRect().expanded(5.0f).contains(p)) {
            dragTarget_ = DragTarget::PitchWheel;
            const auto r = pitchWheelLogicalRect();
            uiPitchWheelPos_ = std::clamp((r.getCentreY() - p.y) / (r.getHeight() * 0.45f), -1.0f, 1.0f);
            processor_.uiPitchWheel(uiPitchWheelPos_);
            panelCanvas_->repaint();
            return;
        }
        if (modWheelLogicalRect().expanded(5.0f).contains(p)) {
            dragTarget_ = DragTarget::ModWheel;
            const auto r = modWheelLogicalRect();
            uiModWheelPos_ = std::clamp((r.getBottom() - p.y) / r.getHeight(), 0.0f, 1.0f);
            processor_.uiModWheel(uiModWheelPos_);
            panelCanvas_->repaint();
            return;
        }
    } else {
        if (compactPitchRect().contains(p)) {
            dragTarget_ = DragTarget::PitchWheel;
            const auto r = compactPitchRect().withTrimmedLeft(40.0f);
            uiPitchWheelPos_ = std::clamp(((p.x - r.getX()) / std::max(1.0f, r.getWidth())) * 2.0f - 1.0f, -1.0f, 1.0f);
            processor_.uiPitchWheel(uiPitchWheelPos_);
            panelCanvas_->repaint();
            return;
        }
        if (compactModRect().contains(p)) {
            dragTarget_ = DragTarget::ModWheel;
            const auto r = compactModRect().withTrimmedLeft(40.0f);
            uiModWheelPos_ = std::clamp((p.x - r.getX()) / std::max(1.0f, r.getWidth()), 0.0f, 1.0f);
            processor_.uiModWheel(uiModWheelPos_);
            panelCanvas_->repaint();
            return;
        }
    }

    // 9. 49-key playable keyboard (Expanded mode only)
    if (keyboardVisible_) {
        float vel = 0.85f;
        const int midi = dm12ui::hitTestKeybed(p, &vel);
        if (midi >= 0) {
            dragTarget_ = DragTarget::Keybed;
            activeMouseKeyMidi_ = midi;
            processor_.uiNoteOn(midi, vel);
            panelCanvas_->repaint();
        }
    }
}

void OpenAmDm12Editor::panelMouseDrag(const juce::MouseEvent &e)
{
    if (dragTarget_ == DragTarget::None) {
        return;
    }
    const auto p = e.position;
    const bool shift = e.mods.isShiftDown();

    // Re-anchor smoothly whenever Shift toggles mid-drag (zero jump!)
    if (shift != dragLastShiftDown_) {
        dragLastShiftDown_ = shift;
        dragStartLogical_ = p;
        if (dragTarget_ == DragTarget::Fader && dragIndex_ >= 0 && dragIndex_ < static_cast<int>(faders_.size())) {
            dragStartVal_ = getFaderNormValue(faders_[static_cast<size_t>(dragIndex_)]);
        } else if (dragTarget_ == DragTarget::VolKnob) {
            dragStartVal_ = processor_.getMasterVolume();
        } else if (dragTarget_ == DragTarget::PortaKnob) {
            dragStartVal_ = static_cast<float>(processor_.getRawParam(dm12::P_PORTA_TIME)) / 255.0f;
        } else if (dragTarget_ == DragTarget::UniVoicesKnob) {
            dragStartVal_ = static_cast<float>(processor_.getUnisonVoices() - 2) / 22.0f;
        } else if (dragTarget_ == DragTarget::UniDetuneKnob) {
            dragStartVal_ = static_cast<float>(processor_.getRawParam(dm12::P_UNISON_DETUNE)) / 255.0f;
        } else if (dragTarget_ == DragTarget::UniSpreadKnob) {
            dragStartVal_ = std::abs(static_cast<float>(processor_.getRawParam(dm12::P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f;
        } else if (dragTarget_ == DragTarget::RotaryDial) {
            dragStartVal_ = 0.0f;
        }
    }

    const float dy = dragStartLogical_.y - p.y;
    const float fineScale = shift ? 0.20f : 1.0f;

    switch (dragTarget_) {
        case DragTarget::Fader:
            if (dragIndex_ >= 0 && dragIndex_ < static_cast<int>(faders_.size())) {
                const auto &f = faders_[static_cast<size_t>(dragIndex_)];
                const float span = std::max(10.0f, f.trackRect.getHeight() - 14.0f);
                const float norm = std::clamp(dragStartVal_ + (dy / span) * fineScale, 0.0f, 1.0f);
                setFaderNormValue(f, norm, true);
                updateHoverInfoAt(p);
                panelCanvas_->repaint();
            }
            break;
        case DragTarget::RotaryDial: {
            const float stepPx = shift ? 18.0f : 6.0f;
            const int steps = static_cast<int>(std::trunc((dy - dragStartVal_) / stepPx));
            if (steps != 0) {
                dragStartVal_ += static_cast<float>(steps) * stepPx;
                rotaryAngle_ += static_cast<float>(steps) * 0.26f;
                dm12ui::adjustSelectedLcdItem(processor_, lcdState_, steps);
                panelCanvas_->repaint();
            }
            break;
        }
        case DragTarget::VolKnob:
            processor_.setMasterVolDuringGesture(std::clamp(dragStartVal_ + (dy / 130.0f) * fineScale, 0.0f, 1.0f));
            lcdState_.showBanner("MASTER VOL: " + juce::String(masterNormToDb(processor_.getMasterVolume()), 1) + " dB");
            updateHoverInfoAt(p);
            panelCanvas_->repaint();
            break;
        case DragTarget::PortaKnob: {
            const float n = std::clamp(dragStartVal_ + (dy / 130.0f) * fineScale, 0.0f, 1.0f);
            processor_.setParamDuringGesture(dm12::P_PORTA_TIME, static_cast<uint8_t>(std::lround(n * 255.0f)));
            updateHoverInfoAt(p);
            panelCanvas_->repaint();
            break;
        }
        case DragTarget::UniVoicesKnob: {
            const float n = std::clamp(dragStartVal_ + (dy / 120.0f) * fineScale, 0.0f, 1.0f);
            const int v = std::clamp(2 + static_cast<int>(std::lround(n * 22.0f)), 2, 24);
            if (v != processor_.getUnisonVoices()) {
                processor_.setUnisonVoicesDuringGesture(v);
                lcdState_.showBanner("UNISON VOICES: " + juce::String(v));
            }
            updateHoverInfoAt(p);
            panelCanvas_->repaint();
            break;
        }
        case DragTarget::UniDetuneKnob: {
            const float n = std::clamp(dragStartVal_ + (dy / 130.0f) * fineScale, 0.0f, 1.0f);
            processor_.setParamDuringGesture(dm12::P_UNISON_DETUNE, static_cast<uint8_t>(std::lround(n * 255.0f)));
            updateHoverInfoAt(p);
            panelCanvas_->repaint();
            break;
        }
        case DragTarget::UniSpreadKnob: {
            const float n = std::clamp(dragStartVal_ + (dy / 130.0f) * fineScale, 0.0f, 1.0f);
            const uint8_t raw = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(128.0f + n * 127.0f)), 128, 255));
            processor_.setParamDuringGesture(dm12::P_VCA_PAN_SPREAD, raw);
            updateHoverInfoAt(p);
            panelCanvas_->repaint();
            break;
        }
        case DragTarget::PitchWheel:
            if (keyboardVisible_) {
                const auto r = pitchWheelLogicalRect();
                uiPitchWheelPos_ = std::clamp((r.getCentreY() - p.y) / (r.getHeight() * 0.45f), -1.0f, 1.0f);
            } else {
                const auto r = compactPitchRect().withTrimmedLeft(40.0f);
                uiPitchWheelPos_ = std::clamp(((p.x - r.getX()) / std::max(1.0f, r.getWidth())) * 2.0f - 1.0f, -1.0f, 1.0f);
            }
            processor_.uiPitchWheel(uiPitchWheelPos_);
            panelCanvas_->repaint();
            break;
        case DragTarget::ModWheel:
            if (keyboardVisible_) {
                const auto r = modWheelLogicalRect();
                uiModWheelPos_ = std::clamp((r.getBottom() - p.y) / r.getHeight(), 0.0f, 1.0f);
            } else {
                const auto r = compactModRect().withTrimmedLeft(40.0f);
                uiModWheelPos_ = std::clamp((p.x - r.getX()) / std::max(1.0f, r.getWidth()), 0.0f, 1.0f);
            }
            processor_.uiModWheel(uiModWheelPos_);
            panelCanvas_->repaint();
            break;
        case DragTarget::Keybed: {
            float vel = 0.85f;
            const int midi = dm12ui::hitTestKeybed(p, &vel);
            if (midi != activeMouseKeyMidi_) {
                if (activeMouseKeyMidi_ >= 0) processor_.uiNoteOff(activeMouseKeyMidi_);
                activeMouseKeyMidi_ = midi;
                if (midi >= 0) processor_.uiNoteOn(midi, vel);
            }
            const float aft = midi >= 0 ? std::clamp((p.y - dragStartLogical_.y) / 90.0f, 0.0f, 1.0f) : 0.0f;
            processor_.uiAftertouch(aft);
            panelCanvas_->repaint();
            break;
        }
        case DragTarget::Lcd:
            if (dm12ui::handleLcdMouseDrag(p, lcdBezelLogicalRect(), e.mods.isRightButtonDown() || e.mods.isPopupMenu(),
                                           processor_, lcdState_)) {
                panelCanvas_->repaint();
            }
            break;
        case DragTarget::None:
            break;
    }
}

void OpenAmDm12Editor::endActiveDragGesture()
{
    processor_.endParamGesture();
    processor_.endMasterVolGesture();
    processor_.endUnisonVoicesGesture();
    dragTarget_ = DragTarget::None;
    dragIndex_ = -1;
}

void OpenAmDm12Editor::panelMouseUp(const juce::MouseEvent &e)
{
    if (dragTarget_ != DragTarget::None && e.mods.isRightButtonDown() && !e.mods.isLeftButtonDown()) {
        return;
    }
    if (pressedButton_ >= 0 && pressedButton_ < static_cast<int>(buttons_.size())
        && buttons_[static_cast<size_t>(pressedButton_)].action == BtnAction::TapHold
        && !tapHoldLongPressFired_) {
        processor_.uiTapTempo();
        lcdState_.showBanner("TAP TEMPO: " + juce::String(20 + static_cast<int>(processor_.getRawParam(dm12::P_ARP_RATE))) + " BPM");
    }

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
    endActiveDragGesture();
    pressedButton_ = -1;
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::panelMouseDoubleClick(const juce::MouseEvent &e)
{
    if (e.mods.isPopupMenu() || e.mods.isAltDown()) {
        return;
    }
    const auto p = e.position;

    if (dm12ui::handleLcdDoubleClick(p, lcdBezelLogicalRect(), lcdState_)) {
        panelCanvas_->repaint();
        return;
    }

    for (const auto &f : faders_) {
        if (f.trackRect.expanded(4.0f, 5.0f).contains(p)) {
            const int off = resolveFaderParamOffset(f);
            if (off >= 0 && off < dm12::RAW_PROGRAM_SIZE) {
                const auto &m = dm12::paramMeta(off);
                const uint8_t defByte = m.isSignedInt8
                    ? static_cast<uint8_t>(static_cast<int8_t>(m.defaultVal))
                    : static_cast<uint8_t>(m.defaultVal);
                processor_.setRawParamFromUi(off, defByte);
                panelCanvas_->repaint();
            } else if (f.specialKind == 1 && dm12ui::selectedLcdCustomAction(lcdState_) == 7) {
                processor_.setGlobalTranspose(0);
                panelCanvas_->repaint();
            } else if (f.specialKind == 1 && dm12ui::selectedLcdCustomAction(lcdState_) == 17) {
                processor_.setUnisonVoicesFromUi(4);
                panelCanvas_->repaint();
            }
            return;
        }
    }
    const auto volC = keyboardVisible_ ? volKnobCenter_ : compactVolCenter();
    const auto porC = keyboardVisible_ ? portaKnobCenter_ : compactPortaCenter();
    const float kRad = keyboardVisible_ ? perfKnobRadius_ : kCompactKnobRadius;
    if (p.getDistanceFrom(volC) <= kRad + 5.0f) {
        processor_.setMasterVolumeFromUi(0.85f);
        lcdState_.showBanner("MASTER VOL: " + juce::String(masterNormToDb(0.85f), 1) + " dB");
        panelCanvas_->repaint();
        return;
    }
    if (p.getDistanceFrom(porC) <= kRad + 5.0f) {
        processor_.setRawParamFromUi(dm12::P_PORTA_TIME, 0);
        panelCanvas_->repaint();
        return;
    }
    const auto uVxC = keyboardVisible_ ? uniVoicesCenter_ : compactUniVoicesCenter();
    const auto uDtC = keyboardVisible_ ? uniDetuneCenter_ : compactUniDetuneCenter();
    const auto uSpC = keyboardVisible_ ? uniSpreadCenter_ : compactUniSpreadCenter();
    const float uRad = keyboardVisible_ ? uniKnobRadius_ : kCompactUniKnobRadius;
    if (p.getDistanceFrom(uVxC) <= uRad + 5.0f) {
        processor_.setUnisonVoicesFromUi(4);
        lcdState_.showBanner("UNISON VOICES: 4");
        panelCanvas_->repaint();
        return;
    }
    if (p.getDistanceFrom(uDtC) <= uRad + 5.0f) {
        processor_.setRawParamFromUi(dm12::P_UNISON_DETUNE, 0);
        panelCanvas_->repaint();
        return;
    }
    if (p.getDistanceFrom(uSpC) <= uRad + 5.0f) {
        processor_.setRawParamFromUi(dm12::P_VCA_PAN_SPREAD, 128);
        panelCanvas_->repaint();
        return;
    }
    const auto modR = keyboardVisible_ ? modWheelLogicalRect().expanded(5.0f) : compactModRect();
    if (modR.contains(p)) {
        uiModWheelPos_ = 0.0f;
        processor_.uiModWheel(0.0f);
        panelCanvas_->repaint();
    }
}

void OpenAmDm12Editor::panelMouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &wheel)
{
    if (!scrollWheelEnabled_ || std::abs(wheel.deltaY) < 0.0001f) {
        return;
    }
    const auto p = e.position;
    const float dir = (wheel.deltaY > 0.0f) ? 1.0f : -1.0f;
    const float step = e.mods.isShiftDown() ? 0.01f : 0.035f;

    for (const auto &f : faders_) {
        if (f.trackRect.expanded(4.0f, 5.0f).contains(p)) {
            setFaderNormValue(f, getFaderNormValue(f) + dir * step, false);
            updateHoverInfoAt(p);
            panelCanvas_->repaint();
            return;
        }
    }
    if (lcdBezelLogicalRect().contains(p) || p.getDistanceFrom(rotaryCenter_) <= rotaryRadius_ + 8.0f) {
        const int delta = (dir > 0.0f) ? 1 : -1;
        rotaryAngle_ += static_cast<float>(delta) * 0.22f;
        dm12ui::adjustSelectedLcdItem(processor_, lcdState_, delta);
        panelCanvas_->repaint();
        return;
    }
    const auto volC = keyboardVisible_ ? volKnobCenter_ : compactVolCenter();
    const auto porC = keyboardVisible_ ? portaKnobCenter_ : compactPortaCenter();
    const float kRad = keyboardVisible_ ? perfKnobRadius_ : kCompactKnobRadius;
    if (p.getDistanceFrom(volC) <= kRad + 5.0f) {
        processor_.setMasterVolumeFromUi(processor_.getMasterVolume() + dir * step);
        lcdState_.showBanner("MASTER VOL: " + juce::String(masterNormToDb(processor_.getMasterVolume()), 1) + " dB");
        updateHoverInfoAt(p);
        panelCanvas_->repaint();
        return;
    }
    if (p.getDistanceFrom(porC) <= kRad + 5.0f) {
        const int cur = processor_.getRawParam(dm12::P_PORTA_TIME);
        const int portaStep = e.mods.isShiftDown() ? 1 : 8;
        processor_.setRawParamFromUi(dm12::P_PORTA_TIME, static_cast<uint8_t>(std::clamp(cur + static_cast<int>(dir) * portaStep, 0, 255)));
        panelCanvas_->repaint();
        return;
    }
    const auto uVxC = keyboardVisible_ ? uniVoicesCenter_ : compactUniVoicesCenter();
    const auto uDtC = keyboardVisible_ ? uniDetuneCenter_ : compactUniDetuneCenter();
    const auto uSpC = keyboardVisible_ ? uniSpreadCenter_ : compactUniSpreadCenter();
    const float uRad = keyboardVisible_ ? uniKnobRadius_ : kCompactUniKnobRadius;
    if (p.getDistanceFrom(uVxC) <= uRad + 5.0f) {
        const int next = std::clamp(processor_.getUnisonVoices() + (dir > 0.0f ? 1 : -1), 2, 24);
        processor_.setUnisonVoicesFromUi(next);
        lcdState_.showBanner("UNISON VOICES: " + juce::String(next));
        updateHoverInfoAt(p);
        panelCanvas_->repaint();
        return;
    }
    if (p.getDistanceFrom(uDtC) <= uRad + 5.0f) {
        const int cur = processor_.getRawParam(dm12::P_UNISON_DETUNE);
        const int dStep = e.mods.isShiftDown() ? 1 : 8;
        processor_.setRawParamFromUi(dm12::P_UNISON_DETUNE, static_cast<uint8_t>(std::clamp(cur + static_cast<int>(dir) * dStep, 0, 255)));
        updateHoverInfoAt(p);
        panelCanvas_->repaint();
        return;
    }
    if (p.getDistanceFrom(uSpC) <= uRad + 5.0f) {
        const float curNorm = std::abs(static_cast<float>(processor_.getRawParam(dm12::P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f;
        const float nextNorm = std::clamp(curNorm + dir * step, 0.0f, 1.0f);
        processor_.setRawParamFromUi(dm12::P_VCA_PAN_SPREAD, static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(128.0f + nextNorm * 127.0f)), 128, 255)));
        updateHoverInfoAt(p);
        panelCanvas_->repaint();
        return;
    }
    const auto modR = keyboardVisible_ ? modWheelLogicalRect().expanded(5.0f) : compactModRect();
    if (modR.contains(p)) {
        const float cur = processor_.getTelemetrySnapshot().modWheel;
        uiModWheelPos_ = std::clamp(cur + dir * (e.mods.isShiftDown() ? 0.015f : 0.06f), 0.0f, 1.0f);
        processor_.uiModWheel(uiModWheelPos_);
        panelCanvas_->repaint();
    }
}

void OpenAmDm12Editor::releaseAllPerformanceInputs()
{
    if (uiPitchWheelPos_ != 0.0f) {
        uiPitchWheelPos_ = 0.0f;
        processor_.uiPitchWheel(0.0f);
    }
    if (activeMouseKeyMidi_ >= 0) {
        processor_.uiNoteOff(activeMouseKeyMidi_);
        activeMouseKeyMidi_ = -1;
    }
    qwertyPhysDown_.fill(false);
    for (int m = 0; m < 128; ++m) {
        if (qwertyMidiRefCount_[static_cast<size_t>(m)] > 0) {
            qwertyMidiRefCount_[static_cast<size_t>(m)] = 0;
            processor_.uiNoteOff(m);
        }
    }
}

bool OpenAmDm12Editor::keyPressed(const juce::KeyPress &key)
{
    if (key == juce::KeyPress::escapeKey) {
        if (processor_.midiCc().isLearning()) {
            processor_.midiCc().cancelLearn();
            return true;
        }
        if (settingsOverlay_ != nullptr && settingsOverlay_->isVisible()) {
            settingsOverlay_->setVisible(false);
            return true;
        }
        if (browserOverlay_ != nullptr && browserOverlay_->isVisible()) {
            if (browserOverlay_->searchText().isNotEmpty()) {
                browserOverlay_->setSearchText({});
                return true;
            }
            processor_.triggerAutoAudition(false);
            browserOverlay_->setVisible(false);
            return true;
        }
        processor_.uiPanic();
        releaseAllPerformanceInputs();
        lcdState_.showBanner("MIDI PANIC (ALL NOTES OFF)");
        panelCanvas_->repaint();
        return true;
    }

    // Never steal typing or Undo/Redo from focused TextEditors (e.g. Browser Search, Settings inputs)
    if (isTextEditorFocused()) {
        return false;
    }

    const auto mods = key.getModifiers();
    const bool cmdOrCtrl = mods.isCommandDown() || mods.isCtrlDown();
    if (cmdOrCtrl) {
        const int kc = key.getKeyCode();
        if (kc == 'z' || kc == 'Z') {
            if (mods.isShiftDown()) {
                if (processor_.performRedo()) {
                    lcdState_.showBanner("REDO");
                    panelCanvas_->repaint();
                }
            } else {
                if (processor_.performUndo()) {
                    lcdState_.showBanner("UNDO");
                    panelCanvas_->repaint();
                }
            }
            return true;
        }
        if (kc == 'y' || kc == 'Y') {
            if (processor_.performRedo()) {
                lcdState_.showBanner("REDO");
                panelCanvas_->repaint();
            }
            return true;
        }
        return false; // Never trigger QWERTY notes while Cmd/Ctrl is held
    }

    if (mods.isAltDown()) {
        return false;
    }
    if ((browserOverlay_ != nullptr && browserOverlay_->isVisible())
        || (settingsOverlay_ != nullptr && settingsOverlay_->isVisible())
        || juce::ModalComponentManager::getInstance()->getNumModalComponents() > 0) {
        return false;
    }
    if (!qwertyCaptureEnabled_) {
        return false;
    }

    const int idx = findQwertyKeyIndex(static_cast<int>(key.getTextCharacter()));
    if (idx >= 0) {
        if (!qwertyPhysDown_[static_cast<size_t>(idx)]) {
            qwertyPhysDown_[static_cast<size_t>(idx)] = true;
            const int midi = kQwertyKeys[static_cast<size_t>(idx)].midiNote;
            if (qwertyMidiRefCount_[static_cast<size_t>(midi)]++ == 0) {
                processor_.uiNoteOn(midi, 0.88f);
                panelCanvas_->repaint();
            }
        }
        return true;
    }
    return false;
}

bool OpenAmDm12Editor::keyStateChanged(bool /*isKeyDown*/)
{
    bool changed = false;
    for (size_t i = 0; i < kQwertyKeys.size(); ++i) {
        if (!qwertyPhysDown_[i]) {
            continue;
        }
        if (!isQwertyPhysicalKeyDown(kQwertyKeys[i].keyChar)) {
            qwertyPhysDown_[i] = false;
            const int midi = kQwertyKeys[i].midiNote;
            auto &rc = qwertyMidiRefCount_[static_cast<size_t>(midi)];
            if (rc > 0 && --rc == 0) {
                processor_.uiNoteOff(midi);
                changed = true;
            }
        }
    }
    if (changed) {
        panelCanvas_->repaint();
    }
    return changed;
}

void OpenAmDm12Editor::focusLost(FocusChangeType)
{
    endActiveDragGesture();
    releaseAllPerformanceInputs();
    panelCanvas_->repaint();
}

bool OpenAmDm12Editor::isInterestedInFileDrag(const juce::StringArray &files)
{
    for (const auto &f : files) {
        const auto low = f.toLowerCase();
        if (low.endsWith(".syx") || low.endsWith(".zip") || low.endsWith(".scl")
            || low.endsWith(".kbm") || low.endsWith(".tun") || juce::File(f).isDirectory()) {
            return true;
        }
    }
    return false;
}

void OpenAmDm12Editor::fileDragEnter(const juce::StringArray &, int, int)
{
    fileDragHover_ = true;
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::fileDragExit(const juce::StringArray &)
{
    fileDragHover_ = false;
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::filesDropped(const juce::StringArray &files, int, int)
{
    fileDragHover_ = false;
    juce::StringArray bankPaths;
    juce::String tuningBanner;
    for (const auto &p : files) {
        const auto low = p.toLowerCase();
        const juce::File f(p);
        if (low.endsWith(".scl")) {
            tuningBanner = processor_.loadScalaFile(f) ? ("LOADED " + f.getFileName()) : "INVALID .SCL";
        } else if (low.endsWith(".kbm")) {
            tuningBanner = processor_.loadKbmFile(f) ? ("LOADED " + f.getFileName()) : "INVALID .KBM";
        } else if (low.endsWith(".tun")) {
            tuningBanner = processor_.loadTunFile(f) ? ("LOADED " + f.getFileName()) : "INVALID .TUN";
        } else {
            bankPaths.add(p);
        }
    }
    if (!bankPaths.isEmpty()) {
        juce::String msg;
        const int imported = processor_.importSyxOrZipFiles(bankPaths, msg);
        lcdState_.showBanner(msg, 3.5);
        if (browserOverlay_ != nullptr) {
            browserOverlay_->reload();
            if (imported > 0) {
                browserOverlay_->selectBankById(processor_.getBankId(processor_.getCurrentBankIndex()));
            }
            browserOverlay_->setCurrentPatchUri(processor_.currentPatchUri(), processor_.isProgramModified());
        }
    } else if (tuningBanner.isNotEmpty()) {
        lcdState_.showBanner(tuningBanner, 3.5);
    }
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::setLcdPageForTesting(dm12ui::LcdPage page)
{
    lcdState_.setPage(page);
    syncToolbarState(processor_.getFullTelemetrySnapshot());
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::setPresetBrowserVisible(bool visible)
{
    if (visible) {
        openPatchBrowserOverlay();
        return;
    }
    processor_.triggerAutoAudition(false);
    if (browserOverlay_ != nullptr) {
        browserOverlay_->setVisible(false);
    }
    panelCanvas_->repaint();
}

bool OpenAmDm12Editor::isPresetBrowserVisible() const noexcept
{
    return browserOverlay_ != nullptr && browserOverlay_->isVisible();
}

void OpenAmDm12Editor::setSettingsDialogVisible(bool visible)
{
    if (visible) {
        openSettingsOverlay();
        return;
    }
    if (settingsOverlay_ != nullptr) {
        settingsOverlay_->setVisible(false);
    }
    panelCanvas_->repaint();
}

bool OpenAmDm12Editor::isSettingsDialogVisible() const noexcept
{
    return settingsOverlay_ != nullptr && settingsOverlay_->isVisible();
}

void OpenAmDm12Editor::setKeyboardVisibleForTesting(bool visible)
{
    auto s = processor_.getExtendedSettings();
    s.keyboardVisible = visible;
    processor_.applyExtendedSettings(s, false);
    applyUiSettings(s, true);
}

void OpenAmDm12Editor::setEnvCurvesModeForTesting(bool curves)
{
    lcdState_.envCurvesMode = curves;
    panelCanvas_->repaint();
}

void OpenAmDm12Editor::setSyntheticTelemetryForTesting(const dm12::Telemetry &t)
{
    useSyntheticTelem_ = true;
    syntheticTelem_ = t;
    syncToolbarState(processor_.getFullTelemetrySnapshot());
    panelCanvas_->repaint();
}

bool OpenAmDm12Editor::verifyLayoutInvariants(juce::String &reportOut) const
{
    int issues = 0;
    juce::String rep;

    // 1. Verify docked chrome layout (Toolbar, optional Macro strip, PanelViewport, optional HoverInfoBar)
    const auto edBounds = getLocalBounds();
    if (toolbar_ == nullptr || !edBounds.contains(toolbar_->getBounds()) || toolbar_->getHeight() != suite::SuiteToolbar::kBarHeight) {
        rep += "Toolbar bounds invalid\n";
        ++issues;
    }
    if (!edBounds.contains(panelViewport_.getBounds()) || panelViewport_.getWidth() <= 0 || panelViewport_.getHeight() <= 0) {
        rep += "PanelViewport bounds invalid\n";
        ++issues;
    }
    if (toolbar_ != nullptr && toolbar_->getBounds().intersects(panelViewport_.getBounds())) {
        rep += "Toolbar overlaps PanelViewport\n";
        ++issues;
    }
    if (hoverBarVisible_) {
        if (!edBounds.contains(hoverBar_.getBounds()) || hoverBar_.getHeight() != suite::HoverInfoBar::kBarHeight) {
            rep += "HoverInfoBar bounds invalid\n";
            ++issues;
        }
        if (hoverBar_.getBounds().intersects(panelViewport_.getBounds())) {
            rep += "HoverInfoBar overlaps PanelViewport\n";
            ++issues;
        }
    }
    if (macroStrip_ != nullptr && macroStripVisible_) {
        if (!edBounds.contains(macroStrip_->getBounds()) || macroStrip_->getBounds().intersects(panelViewport_.getBounds())) {
            rep += "MacroStrip bounds invalid or overlapping\n";
            ++issues;
        }
    }

    // 2. Verify hardware front-panel geometry (Expanded 1600x620 or Compact 1600x336)
    const juce::Rectangle<float> canvas(0.0f, 0.0f, static_cast<float>(dm12ui::PANEL_W),
                                        static_cast<float>(activePanelLogicalHeight()));
    struct Box { juce::String name; juce::Rectangle<float> r; };
    std::vector<Box> boxes;

    for (const auto &f : faders_) {
        boxes.push_back({"Fader:" + f.label1 + " " + f.label2, f.trackRect});
    }
    for (const auto &b : buttons_) {
        if (!keyboardVisible_ && isLowerDeckButton(b.action)) {
            continue;
        }
        boxes.push_back({"Btn:" + (b.labelTop.isNotEmpty() ? b.labelTop : b.labelBot), b.rect});
    }
    boxes.push_back({"LCD", lcdBezelLogicalRect()});
    boxes.push_back({"Rotary", {rotaryCenter_.x - rotaryRadius_, rotaryCenter_.y - rotaryRadius_, rotaryRadius_ * 2.0f, rotaryRadius_ * 2.0f}});

    if (keyboardVisible_) {
        boxes.push_back({"VolKnob", {volKnobCenter_.x - perfKnobRadius_, volKnobCenter_.y - perfKnobRadius_, perfKnobRadius_ * 2.0f, perfKnobRadius_ * 2.0f}});
        boxes.push_back({"PortaKnob", {portaKnobCenter_.x - perfKnobRadius_, portaKnobCenter_.y - perfKnobRadius_, perfKnobRadius_ * 2.0f, perfKnobRadius_ * 2.0f}});
        boxes.push_back({"VolLabel", {volKnobCenter_.x - 24.0f, volKnobCenter_.y + perfKnobRadius_ + 8.0f, 48.0f, 11.0f}});
        boxes.push_back({"PortaLabel", {portaKnobCenter_.x - 29.0f, portaKnobCenter_.y + perfKnobRadius_ + 8.0f, 58.0f, 11.0f}});
        boxes.push_back({"UnisonHeader", {120.0f, 351.0f, 36.0f, 12.0f}});
        boxes.push_back({"UniVoicesKnob", {uniVoicesCenter_.x - uniKnobRadius_, uniVoicesCenter_.y - uniKnobRadius_, uniKnobRadius_ * 2.0f, uniKnobRadius_ * 2.0f}});
        boxes.push_back({"UniDetuneKnob", {uniDetuneCenter_.x - uniKnobRadius_, uniDetuneCenter_.y - uniKnobRadius_, uniKnobRadius_ * 2.0f, uniKnobRadius_ * 2.0f}});
        boxes.push_back({"UniSpreadKnob", {uniSpreadCenter_.x - uniKnobRadius_, uniSpreadCenter_.y - uniKnobRadius_, uniKnobRadius_ * 2.0f, uniKnobRadius_ * 2.0f}});
        boxes.push_back({"UniVoicesLabel", {uniVoicesCenter_.x - 22.0f, uniVoicesCenter_.y + uniKnobRadius_ + 8.5f, 44.0f, 11.0f}});
        boxes.push_back({"UniDetuneLabel", {uniDetuneCenter_.x - 22.0f, uniDetuneCenter_.y + uniKnobRadius_ + 8.5f, 44.0f, 11.0f}});
        boxes.push_back({"UniSpreadLabel", {uniSpreadCenter_.x - 22.0f, uniSpreadCenter_.y + uniKnobRadius_ + 8.5f, 44.0f, 11.0f}});
        boxes.push_back({"WheelDivider", {50.0f, 463.5f, 176.0f, 1.5f}});
        boxes.push_back({"PitchPlusLabel", {76.0f, 467.0f, 16.0f, 11.0f}});
        boxes.push_back({"ModMaxLabel", {186.0f, 467.0f, 24.0f, 11.0f}});
        boxes.push_back({"PitchWheel", pitchWheelLogicalRect()});
        boxes.push_back({"ModWheel", modWheelLogicalRect()});
        boxes.push_back({"PitchLabel", {82.0f, 590.0f, 48.0f, 12.0f}});
        boxes.push_back({"ModLabel", {146.0f, 590.0f, 48.0f, 12.0f}});
        for (const auto &b : buttons_) {
            if (!isLowerDeckButton(b.action)) continue;
            if (b.labelTop.isNotEmpty()) {
                boxes.push_back({"BtnTopLbl:" + b.labelTop, {b.rect.getCentreX() - 20.0f, b.rect.getY() - 12.0f, 40.0f, 10.5f}});
            }
            if (b.labelBot.isNotEmpty()) {
                boxes.push_back({"BtnBotLbl:" + b.labelBot, {b.rect.getCentreX() - 18.0f, b.rect.getBottom() + 2.5f, 36.0f, 10.5f}});
            }
        }
    } else {
        const auto vc = compactVolCenter();
        const auto pc = compactPortaCenter();
        const auto uvc = compactUniVoicesCenter();
        const auto udc = compactUniDetuneCenter();
        const auto usc = compactUniSpreadCenter();
        boxes.push_back({"CompactVol", {vc.x - kCompactKnobRadius, vc.y - kCompactKnobRadius, kCompactKnobRadius * 2.0f, kCompactKnobRadius * 2.0f}});
        boxes.push_back({"CompactVolLbl", {88.0f, 300.0f, 24.0f, 14.0f}});
        boxes.push_back({"CompactPorta", {pc.x - kCompactKnobRadius, pc.y - kCompactKnobRadius, kCompactKnobRadius * 2.0f, kCompactKnobRadius * 2.0f}});
        boxes.push_back({"CompactPortaLbl", {158.0f, 300.0f, 34.0f, 14.0f}});
        boxes.push_back({"CompactOctDown", compactOctDownRect()});
        boxes.push_back({"CompactOctUp", compactOctUpRect()});
        boxes.push_back({"CompactPitch", compactPitchRect()});
        boxes.push_back({"CompactMod", compactModRect()});
        boxes.push_back({"CompactUniHdr", {750.0f, 299.0f, 46.0f, 16.0f}});
        boxes.push_back({"CompactUniOn", compactUniOnRect()});
        boxes.push_back({"CompactUniPoly", compactUniPolyRect()});
        boxes.push_back({"CompactUniAnalog", compactUniAnalogRect()});
        boxes.push_back({"CompactUniVoices", {uvc.x - kCompactUniKnobRadius, uvc.y - kCompactUniKnobRadius, kCompactUniKnobRadius * 2.0f, kCompactUniKnobRadius * 2.0f}});
        boxes.push_back({"CompactUniVoxLbl", {990.0f, 300.0f, 24.0f, 14.0f}});
        boxes.push_back({"CompactUniDetune", {udc.x - kCompactUniKnobRadius, udc.y - kCompactUniKnobRadius, kCompactUniKnobRadius * 2.0f, kCompactUniKnobRadius * 2.0f}});
        boxes.push_back({"CompactUniDetLbl", {1062.0f, 300.0f, 24.0f, 14.0f}});
        boxes.push_back({"CompactUniSpread", {usc.x - kCompactUniKnobRadius, usc.y - kCompactUniKnobRadius, kCompactUniKnobRadius * 2.0f, kCompactUniKnobRadius * 2.0f}});
        boxes.push_back({"CompactUniSprdLbl", {1134.0f, 300.0f, 32.0f, 14.0f}});
    }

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
    if (buttons_.size() != 36) {
        rep += "Expected 36 hardware switches, got " + juce::String(static_cast<int>(buttons_.size())) + "\n";
        ++issues;
    }
    if (dm12ui::getKeybedLayout().size() != 49) {
        rep += "Expected 49 keys (C2..C6), got " + juce::String(static_cast<int>(dm12ui::getKeybedLayout().size())) + "\n";
        ++issues;
    }

    reportOut = rep;
    return issues == 0;
}
