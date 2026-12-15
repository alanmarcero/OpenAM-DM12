/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include "PluginProcessor.h"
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

    void mouseMove(const juce::MouseEvent &e) override;
    void mouseDown(const juce::MouseEvent &e) override;
    void mouseDrag(const juce::MouseEvent &e) override;
    void mouseUp(const juce::MouseEvent &e) override;
    void mouseDoubleClick(const juce::MouseEvent &e) override;
    void mouseWheelMove(const juce::MouseEvent &e, const juce::MouseWheelDetails &wheel) override;
    void mouseExit(const juce::MouseEvent &e) override;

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
    bool isPresetBrowserVisible() const noexcept { return browserVisible_; }
    void setEnvCurvesModeForTesting(bool curves);
    void setSyntheticTelemetryForTesting(const dm12::Telemetry &t);
    bool verifyLayoutInvariants(juce::String &reportOut) const;

    static juce::Rectangle<float> lcdBezelLogicalRect() noexcept { return {730.0f, 64.0f, 160.0f, 128.0f}; }
    static juce::Rectangle<float> pitchWheelLogicalRect() noexcept { return {92.0f, 408.0f, 28.0f, 144.0f}; }
    static juce::Rectangle<float> modWheelLogicalRect() noexcept { return {156.0f, 408.0f, 28.0f, 144.0f}; }

private:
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
        OctDown, OctUp
    };

    struct ButtonControl {
        BtnAction action;
        juce::String labelTop;
        juce::String labelBot;
        juce::Rectangle<float> rect;
        dm12ui::LedColor color;
        int oscGlyph = 0; // 1=Saw, 2=Pulse
    };

    enum class DragTarget {
        None, Fader, RotaryDial, VolKnob, PortaKnob, PitchWheel, ModWheel, Keybed, Lcd
    };

    void timerCallback() override;
    void buildControls();
    juce::Point<float> toLogical(juce::Point<float> viewPos) const noexcept;
    float currentScale() const noexcept;

    int resolveFaderParamOffset(const FaderControl &f) const noexcept;
    float getFaderNormValue(const FaderControl &f) const noexcept;
    void setFaderNormValue(const FaderControl &f, float norm01);
    bool isButtonLit(const ButtonControl &b) const noexcept;
    void handleButtonClick(BtnAction action);
    void handleGlobalOrWriteAction(int actionId);

    void drawControlLabelsAndWidgets(juce::Graphics &g, const dm12::Telemetry &telem);
    void drawVoiceAndOctaveLeds(juce::Graphics &g, const dm12::Telemetry &telem);
    void drawLfoWaveformMatrix(juce::Graphics &g);
    void drawPresetBrowserOverlay(juce::Graphics &g);
    bool handleBrowserMouseDown(juce::Point<float> pos);
    bool handleBrowserWheel(float deltaY);
    std::vector<int> filteredBrowserSlots() const;

    void launchImportFileChooser();
    void launchExportFileChooser(bool fullBank);

    OpenAmDm12Processor &processor_;
    juce::Image chassisBg_;
    dm12ui::Dm12LcdState lcdState_;

    std::vector<FaderControl> faders_;
    std::vector<ButtonControl> buttons_;
    juce::Point<float> rotaryCenter_{944.0f, 138.0f};
    float rotaryRadius_ = 22.0f;
    float rotaryAngle_ = -0.8f;
    juce::Point<float> volKnobCenter_{110.0f, 336.0f};
    juce::Point<float> portaKnobCenter_{172.0f, 336.0f};
    float perfKnobRadius_ = 21.0f;

    // Interactive state
    DragTarget dragTarget_ = DragTarget::None;
    int dragIndex_ = -1;
    int hoveredFader_ = -1;
    int hoveredButton_ = -1;
    int pressedButton_ = -1;
    bool hoveredRotary_ = false;
    bool hoveredVol_ = false;
    bool hoveredPorta_ = false;
    bool hoveredPitch_ = false;
    bool hoveredMod_ = false;
    int hoveredKeyMidi_ = -1;
    int activeMouseKeyMidi_ = -1;
    juce::Point<float> dragStartLogical_{};
    float dragStartVal_ = 0.0f;
    float uiPitchWheelPos_ = 0.0f;
    float uiModWheelPos_ = 0.0f;
    bool fileDragHover_ = false;

    // QWERTY computer keyboard tracking
    std::array<bool, 128> qwertyNotesDown_{};

    // Preset & .syx Bank Browser overlay state
    bool browserVisible_ = false;
    int browserBankIdx_ = 0;
    int browserCategoryFilter_ = -1; // -1 = ALL
    int browserScrollRow_ = 0;
    juce::String browserSearch_;
    std::unique_ptr<juce::FileChooser> activeChooser_;

    // Optional deterministic telemetry override for snapshots
    bool useSyntheticTelem_ = false;
    dm12::Telemetry syntheticTelem_{};

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(OpenAmDm12Editor)
};
