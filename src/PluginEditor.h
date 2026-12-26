/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include "PluginProcessor.h"
#include "suite/ExtendedSettingsDialog.h"
#include "suite/PatchBrowserComponent.h"
#include "suite/SectionZoom.h"
#include "suite/SuiteToolbar.h"
#include "ui/Dm12Lcd.h"
#include "ui/Dm12Look.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <array>
#include <memory>
#include <vector>

class OpenAmDm12Editor : public juce::AudioProcessorEditor,
                         public juce::FileDragAndDropTarget,
                         private juce::Timer {
public:
    explicit OpenAmDm12Editor(OpenAmDm12Processor &processor);
    ~OpenAmDm12Editor() override;

    void paint(juce::Graphics &g) override;
    void resized() override;

    bool keyPressed(const juce::KeyPress &key) override;
    bool keyStateChanged(bool isKeyDown) override;
    void focusLost(FocusChangeType cause) override;

    bool isInterestedInFileDrag(const juce::StringArray &files) override;
    void fileDragEnter(const juce::StringArray &files, int x, int y) override;
    void fileDragExit(const juce::StringArray &files) override;
    void filesDropped(const juce::StringArray &files, int x, int y) override;

    // Deterministic API hooks for OpenAMDM12Shot & automated UI verification
    void setLcdPageForTesting(dm12ui::LcdPage page);
    void setPresetBrowserVisible(bool visible);
    bool isPresetBrowserVisible() const noexcept;
    void setSettingsDialogVisible(bool visible);
    bool isSettingsDialogVisible() const noexcept;
    suite::PatchBrowserComponent *browserForTesting() noexcept { return browserOverlay_.get(); }
    suite::ExtendedSettingsDialog *settingsForTesting() noexcept { return settingsOverlay_.get(); }
    void setKeyboardVisibleForTesting(bool visible);
    bool isKeyboardVisible() const noexcept { return keyboardVisible_; }
    void setEnvCurvesModeForTesting(bool curves);
    void setSyntheticTelemetryForTesting(const dm12::Telemetry &t);
    void applyZoomScalePreset(float scale);
    bool verifyLayoutInvariants(juce::String &reportOut) const;

    static juce::Rectangle<float> lcdBezelLogicalRect() noexcept { return {730.0f, 64.0f, 160.0f, 128.0f}; }
    static juce::Rectangle<float> pitchWheelLogicalRect() noexcept { return {92.0f, 479.0f, 28.0f, 104.0f}; }
    static juce::Rectangle<float> modWheelLogicalRect() noexcept { return {156.0f, 479.0f, 28.0f, 104.0f}; }

    // Compact Rack Mode performance strip logical coordinates (y = 288..326)
    static juce::Point<float> compactVolCenter() noexcept { return {68.0f, 307.0f}; }
    static juce::Point<float> compactPortaCenter() noexcept { return {138.0f, 307.0f}; }
    static constexpr float kCompactKnobRadius = 11.5f;
    static constexpr float kCompactUniKnobRadius = 11.0f;
    static juce::Rectangle<float> compactOctDownRect() noexcept { return {202.0f, 298.0f, 38.0f, 18.0f}; }
    static juce::Rectangle<float> compactOctUpRect() noexcept { return {246.0f, 298.0f, 38.0f, 18.0f}; }
    static juce::Rectangle<float> compactPitchRect() noexcept { return {312.0f, 295.0f, 198.0f, 24.0f}; }
    static juce::Rectangle<float> compactModRect() noexcept { return {526.0f, 295.0f, 198.0f, 24.0f}; }
    static juce::Rectangle<float> compactUniOnRect() noexcept { return {802.0f, 298.0f, 36.0f, 18.0f}; }
    static juce::Rectangle<float> compactUniPolyRect() noexcept { return {844.0f, 298.0f, 42.0f, 18.0f}; }
    static juce::Rectangle<float> compactUniAnalogRect() noexcept { return {892.0f, 298.0f, 52.0f, 18.0f}; }
    static juce::Point<float> compactUniVoicesCenter() noexcept { return {972.0f, 307.0f}; }
    static juce::Point<float> compactUniDetuneCenter() noexcept { return {1044.0f, 307.0f}; }
    static juce::Point<float> compactUniSpreadCenter() noexcept { return {1116.0f, 307.0f}; }

private:
    class PanelCanvas;
    class MacroStripComponent;

    struct FaderControl {
        int id = 0;
        juce::String label1;
        juce::String label2;
        juce::Rectangle<float> trackRect;
        int fixedParamOffset = -1; // >=0 for direct param; -1 for Data Entry or Env A/D/S/R
        int specialKind = 0;       // 1=DataEntry, 2=EnvA, 3=EnvD, 4=EnvS, 5=EnvR
        bool bipolarScale = false;
        bool showLeftNums = true;
        bool showRightNums = false;
        bool compactTicks = false;
    };

    enum class BtnAction : int {
        Chord, PolyChord, ArpOnOff, TapHold, ArpEdit,
        Lfo1Edit, Lfo2Edit,
        Osc1Saw, Osc1Pulse, OscSync, OscEdit,
        Prog, Fx, Global, Compare, Write,
        BankUp, BankDown, MinusNo, PlusYes, Mod,
        PolyEdit,
        Vcf2Pole, VcfEdit, VcfInvert,
        VcaEdit, HpfBoost,
        EnvVca, EnvVcf, EnvMod, EnvCurves,
        OctDown, OctUp,
        UnisonOn, UnisonPoly, UnisonAnalog
    };

    static bool isLowerDeckButton(BtnAction action) noexcept
    {
        return action == BtnAction::OctDown || action == BtnAction::OctUp
            || action == BtnAction::UnisonOn || action == BtnAction::UnisonPoly
            || action == BtnAction::UnisonAnalog;
    }

    struct ButtonControl {
        BtnAction action;
        juce::String labelTop;
        juce::String labelBot;
        juce::Rectangle<float> rect;
        dm12ui::LedColor color;
        int oscGlyph = 0; // 1=Saw, 2=Pulse
    };

    enum class DragTarget {
        None, Fader, RotaryDial, VolKnob, PortaKnob,
        UniVoicesKnob, UniDetuneKnob, UniSpreadKnob,
        PitchWheel, ModWheel, Keybed, Lcd
    };

    void timerCallback() override;
    void buildControls();
    void configureSectionZoom();
    void applyUiSettings(const suite::ExtendedSettings &s, bool updateWindowSize);
    void updateWindowGeometryForScale(float scale);
    int topChromeHeight() const noexcept;
    int bottomChromeHeight() const noexcept;
    int activePanelLogicalHeight() const noexcept;
    void releaseAllPerformanceInputs();
    void endActiveDragGesture();

    // PanelCanvas event handlers (coordinates already in logical 1600 x activePanelH space!)
    void paintPanelCanvas(juce::Graphics &g);
    void panelMouseMove(const juce::MouseEvent &e);
    void panelMouseExit(const juce::MouseEvent &e);
    void panelMouseDown(const juce::MouseEvent &e);
    void panelMouseDrag(const juce::MouseEvent &e);
    void panelMouseUp(const juce::MouseEvent &e);
    void panelMouseDoubleClick(const juce::MouseEvent &e);
    void panelMouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &wheel);

    int resolveFaderParamOffset(const FaderControl &f) const noexcept;
    int paramOffsetForButton(BtnAction action) const noexcept;
    juce::Rectangle<float> activeButtonRect(const ButtonControl &b) const noexcept;
    float getFaderNormValue(const FaderControl &f) const noexcept;
    void setFaderNormValue(const FaderControl &f, float norm01, bool duringGesture);
    bool isButtonLit(const ButtonControl &b) const noexcept;
    void handleButtonClick(BtnAction action);
    void handleGlobalOrWriteAction(int actionId);
    void showParamContextMenu(const juce::String &paramId, juce::Point<int> screenPos);
    void showSectionContextMenu(int sectionIdx, juce::Point<int> screenPos);
    void updateHoverInfoAt(juce::Point<float> p);
    void syncToolbarState(const Dm12UiTelemetry &fullTelem);

    void drawControlLabelsAndWidgets(juce::Graphics &g, const dm12::Telemetry &telem);
    void drawVoiceAndOctaveLeds(juce::Graphics &g, const dm12::Telemetry &telem);
    void drawLfoWaveformMatrix(juce::Graphics &g, const dm12::Telemetry &telem);
    void drawCompactPerformanceStrip(juce::Graphics &g, const dm12::Telemetry &telem);

    void openPatchBrowserOverlay();
    void openSettingsOverlay();
    void launchImportFileChooser();
    void launchExportFileChooser(bool fullBank, bool asZip = false);

    OpenAmDm12Processor &processor_;
    juce::Image chassisBg_;
    dm12ui::Dm12LcdState lcdState_;

    // Docked studio chrome + zoomed panel viewport
    std::unique_ptr<suite::SuiteToolbar> toolbar_;
    std::unique_ptr<MacroStripComponent> macroStrip_;
    juce::Component panelViewport_;
    std::unique_ptr<PanelCanvas> panelCanvas_;
    std::unique_ptr<szoom::Driver> sectionZoom_;
    suite::HoverInfoBar hoverBar_;
    std::unique_ptr<suite::PatchBrowserComponent> browserOverlay_;
    std::unique_ptr<suite::ExtendedSettingsDialog> settingsOverlay_;
    std::unique_ptr<juce::TooltipWindow> tooltipWindow_;
    juce::ComponentBoundsConstrainer constrainer_;

    // UI Preferences synced from ExtendedSettings
    suite::UiTheme uiTheme_ = suite::UiTheme::Original;
    bool keyboardVisible_ = true;
    bool macroStripVisible_ = false;
    bool hoverBarVisible_ = true;
    bool qwertyCaptureEnabled_ = false;
    bool scrollWheelEnabled_ = true;
    bool tooltipsEnabled_ = true;
    bool ccBadgesEnabled_ = false;
    bool reducedMotion_ = false;
    float uiScale_ = 0.85f;
    bool inLayoutUpdate_ = false;

    std::vector<FaderControl> faders_;
    std::vector<ButtonControl> buttons_;
    juce::Point<float> rotaryCenter_{944.0f, 138.0f};
    float rotaryRadius_ = 22.0f;
    float rotaryAngle_ = -0.8f;
    juce::Point<float> volKnobCenter_{105.0f, 311.0f};
    juce::Point<float> portaKnobCenter_{171.0f, 311.0f};
    float perfKnobRadius_ = 14.5f;
    juce::Point<float> uniVoicesCenter_{74.0f, 424.0f};
    juce::Point<float> uniDetuneCenter_{138.0f, 424.0f};
    juce::Point<float> uniSpreadCenter_{202.0f, 424.0f};
    float uniKnobRadius_ = 12.0f;

    // Interactive state
    DragTarget dragTarget_ = DragTarget::None;
    int dragIndex_ = -1;
    int hoveredFader_ = -1;
    int hoveredButton_ = -1;
    int pressedButton_ = -1;
    bool hoveredRotary_ = false;
    bool hoveredVol_ = false;
    bool hoveredPorta_ = false;
    bool hoveredUniVoices_ = false;
    bool hoveredUniDetune_ = false;
    bool hoveredUniSpread_ = false;
    bool hoveredPitch_ = false;
    bool hoveredMod_ = false;
    int hoveredKeyMidi_ = -1;
    int activeMouseKeyMidi_ = -1;
    juce::Point<float> dragStartLogical_{};
    float dragStartVal_ = 0.0f;
    bool dragLastShiftDown_ = false;
    float uiPitchWheelPos_ = 0.0f;
    float uiModWheelPos_ = 0.0f;
    bool fileDragHover_ = false;

    // TAP/HOLD press tracking (short click = Tap Tempo; long-press >= 450ms / Shift / Right-click = Hold)
    double tapHoldDownTimeMs_ = 0.0;
    bool tapHoldLongPressFired_ = false;

    // Physical-key QWERTY tracking + per-MIDI-note refcount (eliminates ','/'q' MIDI-60 collision!)
    static constexpr size_t kNumQwertyKeys = 27;
    std::array<bool, kNumQwertyKeys> qwertyPhysDown_{};
    std::array<uint8_t, 128> qwertyMidiRefCount_{};

    // Idle repaint gating fingerprint
    uint32_t lastUiChangeCounter_ = 0;
    uint32_t lastMidiCcRevision_ = 0;
    int lastActiveVoices_ = -1;
    int lastSeqStep_ = -1;
    float lastLfo1Phase_ = -1.0f;
    float lastTelemModWheel_ = -1.0f;
    float lastTelemPitchWheel_ = -2.0f;
    bool lastBannerVisible_ = false;
    bool toolbarSyncedOnce_ = false;

    std::unique_ptr<juce::FileChooser> activeChooser_;

    // Optional deterministic telemetry override for snapshots
    bool useSyntheticTelem_ = false;
    dm12::Telemetry syntheticTelem_{};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAmDm12Editor)
};
