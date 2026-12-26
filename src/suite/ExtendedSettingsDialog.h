/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include "ExtendedSettings.h"
#include "MidiCcMapping.h"
#include "StandaloneAudioBridge.h"
#include "SuiteToolbar.h"
#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <functional>
#include <vector>

namespace suite
{

// Unified Commercial Extended Settings Overlay/Modal for dry analog synth path (no Post-FX):
// Tab 0: Audio / MIDI (Standalone device/driver/buffers 32..1024/RT latency/ASIO/Test/WAV Rec/Metro + MIDI In/Out/NRPN)
// Tab 1: Engine / Quality (Zero Latency, RT/Offline 1x/2x/4x, Live PDC readout, Limiter + Ceiling dB, Poly 1..36, Steal, Priority, Dispersion)
// Tab 2: Expression / Tuning (Velocity/AT curves, MPE zone/channels/PB, MTS-ESP, Scala/KBM/TUN, A4 Hz/Cents, Scale Lock Root+Type)
// Tab 3: MIDI Learn & Macros (Editable CC Mapping Table, Wiggle Learn, CC Badges, Built-in/XML Profiles, 8-Macro 4-target editor)
// Tab 4: Interface / Accessibility (Zoom presets, Collapsible KB, QWERTY, Theme, Scroll Wheel, Tooltips/Hover, Reduced Motion, User Banks)
// Tab 5: Guide (Quick-Start & Shortcuts)
class ExtendedSettingsDialog final : public juce::Component
{
public:
    struct Callbacks
    {
        std::function<void(const ExtendedSettings &)> onSettingsChanged;
        std::function<void()> onSaveDefaults;
        std::function<void(const juce::File &)> onLoadScala;
        std::function<void(const juce::File &)> onLoadKbm;
        std::function<void(const juce::File &)> onLoadTun;
        std::function<void()> onResetTuning;
        std::function<void(const juce::File &)> onSaveCcProfile;
        std::function<void(const juce::File &)> onLoadCcProfile;
        std::function<void(const juce::String &profileKey)> onApplyBuiltinProfile;
        std::function<void(float scale)> onZoomPresetSelected;
        std::function<void()> onOpenUserBanksFolder;
        std::function<void()> onRescanUserBanks;
        std::function<int()> getLivePdcSamples;
        std::function<void()> onClose;
    };

    ExtendedSettingsDialog(ExtendedSettings initial,
                           MidiCcMapping *midiCc,
                           const MtsEspClient *mts,
                           std::vector<ParamChoiceItem> paramChoices,
                           Callbacks cb,
                           const juce::String &pluginName = "OpenAM-DM12")
        : settings_(std::move(initial)),
          midiCc_(midiCc),
          mts_(mts),
          paramChoices_(std::move(paramChoices)),
          cb_(std::move(cb)),
          pluginName_(pluginName)
    {
        setTitle("Extended Settings");
        setDescription("Audio, MIDI, Engine Quality, MPE, Microtuning, MIDI Learn, Macros, and Interface Settings");
        setWantsKeyboardFocus(true);

        closeBtn_.setButtonText("Close");
        closeBtn_.setTitle("Close Settings");
        closeBtn_.onClick = [this]() {
            setVisible(false);
            if (cb_.onClose)
                cb_.onClose();
        };
        addAndMakeVisible(closeBtn_);

        tabs_.setTabBarDepth(28);
        rebuildTabs();
        addAndMakeVisible(tabs_);
    }

    const ExtendedSettings &currentSettings() const noexcept { return settings_; }

    void setSettings(const ExtendedSettings &s)
    {
        const int curTab = std::max(0, tabs_.getCurrentTabIndex());
        settings_ = s;
        pdcReadoutLabel_ = nullptr;
        ccTableList_ = nullptr;
        ccMinSlider_ = nullptr;
        ccMaxSlider_ = nullptr;
        ccCurveSlider_ = nullptr;
        ccInvertBtn_ = nullptr;
        tabs_.clearTabs();
        rebuildTabs();
        tabs_.setCurrentTabIndex(std::min(curTab, tabs_.getNumTabs() - 1), false);
        refreshLiveStatus();
        repaint();
    }

    void setTheme(const ToolbarTheme &t)
    {
        theme_ = t;
        repaint();
    }

    void refreshLiveStatus()
    {
        if (pdcReadoutLabel_ != nullptr && cb_.getLivePdcSamples) {
            const int smp = cb_.getLivePdcSamples();
            pdcReadoutLabel_->setText("Active DAW PDC Latency: " + juce::String(smp) + " samples",
                                      juce::dontSendNotification);
        }
        if (ccTableList_ != nullptr) {
            rebuildCcRows();
        }
    }

    bool keyPressed(const juce::KeyPress &key) override
    {
        if (key == juce::KeyPress::escapeKey) {
            setVisible(false);
            if (cb_.onClose)
                cb_.onClose();
            return true;
        }
        return false;
    }

    void paint(juce::Graphics &g) override
    {
        g.fillAll(theme_.bg.withAlpha(0.98f));
        g.setColour(theme_.border);
        g.drawRect(getLocalBounds().toFloat(), 1.5f);
        g.setColour(theme_.ink);
        g.setFont(juce::FontOptions(14.0f, juce::Font::bold));
        g.drawText(pluginName_.toUpperCase() + " - EXTENDED SETTINGS", 12, 8, 420, 24, juce::Justification::centredLeft);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(10);
        auto top = r.removeFromTop(28);
        closeBtn_.setBounds(top.removeFromRight(68));
        r.removeFromTop(6);
        tabs_.setBounds(r);
    }

private:
    template <typename Base>
    class NoMenuButton final : public Base
    {
    public:
        using Base::Base;
        void mouseDown(const juce::MouseEvent &e) override
        {
            menuGesture_ = e.mods.isPopupMenu() || e.mods.isAltDown();
            if (menuGesture_)
                return;
            Base::mouseDown(e);
        }
        void mouseDrag(const juce::MouseEvent &e) override
        {
            if (menuGesture_)
                return;
            Base::mouseDrag(e);
        }
        void mouseUp(const juce::MouseEvent &e) override
        {
            const bool ignore = menuGesture_ || e.mods.isPopupMenu() || e.mods.isAltDown();
            menuGesture_ = false;
            if (ignore)
                return;
            Base::mouseUp(e);
        }
    private:
        bool menuGesture_ = false;
    };

    void emitChange()
    {
        if (cb_.onSettingsChanged)
            cb_.onSettingsChanged(settings_);
        refreshLiveStatus();
    }

    void rebuildTabs()
    {
        tabs_.addTab("Audio / MIDI", juce::Colour(0xff1e222a), buildAudioMidiTab(), true);
        tabs_.addTab("Engine / Quality", juce::Colour(0xff1e222a), buildEngineQualityTab(), true);
        tabs_.addTab("Expression / Tuning", juce::Colour(0xff1e222a), buildExpressionTuningTab(), true);
        tabs_.addTab("MIDI Learn & Macros", juce::Colour(0xff1e222a), buildLearnMacrosTab(), true);
        tabs_.addTab("Interface", juce::Colour(0xff1e222a), buildInterfaceTab(), true);
        tabs_.addTab("Guide", juce::Colour(0xff1e222a), buildGuideTab(), true);
    }

    struct CcTableModel final : public juce::ListBoxModel
    {
        ExtendedSettingsDialog *owner = nullptr;

        int getNumRows() override
        {
            return owner != nullptr ? static_cast<int>(owner->ccRows_.size()) : 0;
        }

        void paintListBoxItem(int row, juce::Graphics &g, int w, int h, bool selected) override
        {
            if (owner == nullptr || row < 0 || row >= static_cast<int>(owner->ccRows_.size()))
                return;
            const auto &m = owner->ccRows_[static_cast<size_t>(row)];
            g.fillAll(selected ? owner->theme_.accent.withAlpha(0.32f)
                               : (row % 2 == 0 ? owner->theme_.surface : owner->theme_.bg));
            g.setColour(owner->theme_.ink);
            g.setFont(juce::FontOptions(11.0f));
            const juce::String inv = m.invert ? " INV" : "";
            const juce::String line = "CC " + juce::String(m.cc) + "  ->  " + m.paramName
                + "  [" + juce::String(static_cast<int>(std::lround(m.minNorm * 100.0f)))
                + "%.." + juce::String(static_cast<int>(std::lround(m.maxNorm * 100.0f))) + "%" + inv + "]";
            g.drawText(line, 6, 0, w - 12, h, juce::Justification::centredLeft, true);
        }

        void selectedRowsChanged(int lastRow) override
        {
            if (owner != nullptr)
                owner->onCcRowSelected(lastRow);
        }
    };

    void rebuildCcRows()
    {
        if (midiCc_ == nullptr || ccTableList_ == nullptr)
            return;
        ccRows_ = midiCc_->allMappings(true);
        ccTableList_->updateContent();
        ccTableList_->repaint();
    }

    void onCcRowSelected(int row)
    {
        if (row < 0 || row >= static_cast<int>(ccRows_.size()))
            return;
        const auto &m = ccRows_[static_cast<size_t>(row)];
        if (ccMinSlider_ != nullptr) ccMinSlider_->setValue(m.minNorm, juce::dontSendNotification);
        if (ccMaxSlider_ != nullptr) ccMaxSlider_->setValue(m.maxNorm, juce::dontSendNotification);
        if (ccCurveSlider_ != nullptr) ccCurveSlider_->setValue(m.curve, juce::dontSendNotification);
        if (ccInvertBtn_ != nullptr) ccInvertBtn_->setToggleState(m.invert, juce::dontSendNotification);
    }

    juce::Component *buildAudioMidiTab()
    {
        auto *page = new juce::Component();
        int y = 10;

        auto *chLbl = new juce::Label({}, "MIDI Input Channel:");
        chLbl->setBounds(12, y, 145, 22);
        page->addAndMakeVisible(chLbl);
        auto *chBox = new juce::ComboBox();
        chBox->addItem("Omni (All 1-16)", 1);
        for (int ch = 1; ch <= 16; ++ch)
            chBox->addItem("Channel " + juce::String(ch), ch + 1);
        chBox->setSelectedId(settings_.rt.midiChannelFilter + 1, juce::dontSendNotification);
        chBox->setBounds(162, y, 165, 22);
        chBox->onChange = [this, chBox]() { settings_.rt.midiChannelFilter = chBox->getSelectedId() - 1; emitChange(); };
        page->addAndMakeVisible(chBox);
        y += 28;

        auto addToggle = [&](const juce::String &label, bool val, std::function<void(bool)> fn) {
            auto *tb = new NoMenuButton<juce::ToggleButton>(label);
            tb->setToggleState(val, juce::dontSendNotification);
            tb->setBounds(12, y, 334, 22);
            tb->onClick = [tb, fn = std::move(fn)]() { fn(tb->getToggleState()); };
            page->addAndMakeVisible(tb);
            y += 26;
        };

        addToggle("Ignore Incoming MIDI Program Changes", settings_.rt.ignoreProgramChange,
                  [this](bool v) { settings_.rt.ignoreProgramChange = v; emitChange(); });
        addToggle("Invert Sustain Pedal Polarity (CC 64)", settings_.rt.sustainInverted,
                  [this](bool v) { settings_.rt.sustainInverted = v; emitChange(); });
        addToggle("Enable MIDI Out (Keybed / Arp / Chord / CC)", settings_.rt.midiOutEnabled,
                  [this](bool v) { settings_.rt.midiOutEnabled = v; emitChange(); });
        addToggle("Enable 14-Bit DeepMind NRPN Input", settings_.rt.nrpnEnabled,
                  [this](bool v) { settings_.rt.nrpnEnabled = v; emitChange(); });

        auto *pbLbl = new juce::Label({}, "Pitch Bend Override (0=Patch):");
        pbLbl->setBounds(12, y, 185, 22);
        page->addAndMakeVisible(pbLbl);
        auto *pbSlider = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
        pbSlider->setRange(0.0, 48.0, 1.0);
        pbSlider->setValue(settings_.rt.pitchBendRangeOverride, juce::dontSendNotification);
        pbSlider->setBounds(200, y, 130, 22);
        pbSlider->onValueChange = [this, pbSlider]() {
            settings_.rt.pitchBendRangeOverride = static_cast<int>(pbSlider->getValue());
            emitChange();
        };
        page->addAndMakeVisible(pbSlider);

        // Right column: Standalone Audio & Multi-port MIDI Device Setup
        auto &bridge = StandaloneAudioBridge::instance();
        const int rightX = 352;
        if (auto *dm = bridge.getDeviceManager()) {
            auto *hdr = new juce::Label({}, "Standalone Audio / MIDI (RT Latency: "
                                                + juce::String(bridge.currentRoundTripLatencyMs(), 1) + " ms)");
            hdr->setBounds(rightX, 8, 390, 22);
            page->addAndMakeVisible(hdr);

            static constexpr int kBufs[6] = {32, 64, 128, 256, 512, 1024};
            for (int i = 0; i < 6; ++i) {
                auto *b = new NoMenuButton<juce::TextButton>(juce::String(kBufs[i]));
                b->setBounds(rightX + i * 48, 34, 44, 22);
                b->onClick = [sz = kBufs[i], hdr]() {
                    const auto err = StandaloneAudioBridge::instance().setBufferSizeSafe(sz);
                    hdr->setText(err.isEmpty()
                                     ? ("Standalone Audio (RT Latency: "
                                        + juce::String(StandaloneAudioBridge::instance().currentRoundTripLatencyMs(), 1) + " ms)")
                                     : ("Rolled back: " + err),
                                 juce::dontSendNotification);
                };
                page->addAndMakeVisible(b);
            }

            auto *testBtn = new NoMenuButton<juce::TextButton>("Test Sound");
            testBtn->setBounds(rightX + 294, 34, 90, 22);
            testBtn->onClick = []() { StandaloneAudioBridge::instance().triggerTestOutput(); };
            page->addAndMakeVisible(testBtn);

            auto *asioBtn = new NoMenuButton<juce::TextButton>("ASIO Control Panel");
            asioBtn->setBounds(rightX, 62, 136, 22);
            asioBtn->setEnabled(bridge.hasAsioControlPanel());
            asioBtn->onClick = []() { StandaloneAudioBridge::instance().openAsioControlPanel(); };
            page->addAndMakeVisible(asioBtn);

            auto *metroBtn = new NoMenuButton<juce::ToggleButton>("Metronome");
            metroBtn->setToggleState(bridge.isMetronomeEnabled(), juce::dontSendNotification);
            metroBtn->setBounds(rightX + 144, 62, 100, 22);
            metroBtn->onClick = [metroBtn]() {
                StandaloneAudioBridge::instance().setMetronomeEnabled(metroBtn->getToggleState());
            };
            page->addAndMakeVisible(metroBtn);

            auto *recBtn = new NoMenuButton<juce::TextButton>(bridge.isRecordingWav() ? "Stop WAV Rec" : "Rec WAV");
            recBtn->setBounds(rightX + 250, 62, 134, 22);
            recBtn->onClick = [recBtn, pname = pluginName_]() {
                auto &br = StandaloneAudioBridge::instance();
                if (br.isRecordingWav()) {
                    br.stopRecordingWav();
                    recBtn->setButtonText("Rec WAV");
                    return;
                }
                const auto out = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                     .getChildFile(pname)
                                     .getChildFile("Recordings")
                                     .getChildFile(pname + "_" + juce::Time::getCurrentTime().formatted("%Y%m%d_%H%M%S") + ".wav");
                double sr = 48000.0;
                if (auto *dev = br.getDeviceManager()->getCurrentAudioDevice())
                    sr = dev->getCurrentSampleRate();
                if (br.startRecordingWav(out, sr, 2))
                    recBtn->setButtonText("Stop WAV Rec");
            };
            page->addAndMakeVisible(recBtn);

            auto *selector = new juce::AudioDeviceSelectorComponent(*dm, 0, 2, 1, 2, true, true, true, false);
            selector->setBounds(rightX, 90, 390, 250);
            page->addAndMakeVisible(selector);
        } else {
            auto *info = new juce::Label({}, "Audio device & buffer size are managed by your host DAW.\n"
                                             "Run OpenAM-DM12 Standalone for direct ASIO / WASAPI Exclusive / CoreAudio / JACK setup,\n"
                                             "multi-port MIDI I/O, built-in WAV recorder, and metronome.");
            info->setBounds(rightX, 14, 370, 90);
            page->addAndMakeVisible(info);
        }
        return page;
    }

    juce::Component *buildEngineQualityTab()
    {
        auto *page = new juce::Component();
        int y = 10;

        auto *zl = new NoMenuButton<juce::ToggleButton>("Zero-Latency Mode (forces 1x oversampling & 0-sample limiter)");
        zl->setToggleState(settings_.rt.zeroLatencyMode, juce::dontSendNotification);
        zl->setBounds(12, y, 540, 22);
        zl->onClick = [this, zl]() {
            settings_.rt.zeroLatencyMode = zl->getToggleState();
            if (settings_.rt.zeroLatencyMode
                && settings_.rt.limiterMode == static_cast<int>(SafetyLimiter::Mode::Lookahead)) {
                settings_.rt.limiterMode = static_cast<int>(SafetyLimiter::Mode::Brickwall);
            }
            emitChange();
        };
        page->addAndMakeVisible(zl);
        y += 28;

        auto addCombo = [&](int x, int rowY, const juce::String &label, const juce::StringArray &items,
                            int curIdx, std::function<void(int)> fn) {
            auto *lbl = new juce::Label({}, label);
            lbl->setBounds(x, rowY, 160, 22);
            page->addAndMakeVisible(lbl);
            auto *cb = new juce::ComboBox();
            for (int i = 0; i < items.size(); ++i)
                cb->addItem(items[i], i + 1);
            cb->setSelectedId(curIdx + 1, juce::dontSendNotification);
            cb->onChange = [cb, fn = std::move(fn)]() { fn(cb->getSelectedId() - 1); };
            cb->setBounds(x + 164, rowY, 180, 22);
            page->addAndMakeVisible(cb);
        };

        auto addSlider = [&](int x, int rowY, const juce::String &label, double lo, double hi, double step,
                             double val, std::function<void(double)> fn) {
            auto *lbl = new juce::Label({}, label);
            lbl->setBounds(x, rowY, 160, 22);
            page->addAndMakeVisible(lbl);
            auto *s = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
            s->setRange(lo, hi, step);
            s->setValue(val, juce::dontSendNotification);
            s->setBounds(x + 164, rowY, 180, 22);
            s->onValueChange = [s, fn = std::move(fn)]() { fn(s->getValue()); };
            page->addAndMakeVisible(s);
        };

        addCombo(12, y, "Realtime Oversampling:", {"1x (0 smp)", "2x Half-Band", "4x Half-Band"},
                 settings_.rt.realtimeQuality, [this](int idx) { settings_.rt.realtimeQuality = idx; emitChange(); });
        addCombo(376, y, "Offline (isNonRealtime):", {"1x (0 smp)", "2x Half-Band", "4x Half-Band"},
                 settings_.rt.offlineQuality, [this](int idx) { settings_.rt.offlineQuality = idx; emitChange(); });
        y += 30;

        addCombo(12, y, "Safety Limiter Mode:", {"Off (Transparent)", "Soft Clip (0 smp)", "Brickwall (0 smp)", "Lookahead (64 smp)"},
                 settings_.rt.limiterMode, [this](int idx) { settings_.rt.limiterMode = idx; emitChange(); });
        addSlider(376, y, "Limiter Ceiling (dB):", -12.0, 0.0, 0.1, settings_.rt.limiterCeilingDb,
                  [this](double v) { settings_.rt.limiterCeilingDb = static_cast<float>(v); emitChange(); });
        y += 30;

        pdcReadoutLabel_ = new juce::Label({}, "Active DAW PDC Latency: "
                                               + juce::String(cb_.getLivePdcSamples ? cb_.getLivePdcSamples() : 0) + " samples");
        pdcReadoutLabel_->setBounds(12, y, 420, 22);
        page->addAndMakeVisible(pdcReadoutLabel_);
        y += 30;

        addSlider(12, y, "Max Polyphony (0=Patch):", 0.0, 36.0, 1.0, std::min(36, settings_.rt.polyphonyLimit),
                  [this](double v) { settings_.rt.polyphonyLimit = static_cast<int>(v); emitChange(); });
        addCombo(376, y, "Voice Steal Priority:", {"Oldest", "Quietest", "Lowest", "Highest"},
                 settings_.rt.voiceStealPriority, [this](int idx) { settings_.rt.voiceStealPriority = idx; emitChange(); });
        y += 30;

        addCombo(12, y, "Mono Note Priority:", {"Last", "Low", "High"},
                 settings_.rt.notePriority, [this](int idx) { settings_.rt.notePriority = idx; emitChange(); });
        addCombo(376, y, "Unison Model:", {"Classic", "Analog (60% detune)", "Analog (full detune)"}, settings_.rt.unisonModel,
                 [this](int idx) { settings_.rt.unisonModel = idx; emitChange(); });

        y += 30;
        addSlider(12, y, "Analog Voice Dispersion:", 0.0, 1.0, 0.01, settings_.rt.vintageDrift,
                  [this](double v) { settings_.rt.vintageDrift = static_cast<float>(v); emitChange(); });
        addSlider(376, y, "Stereo Voice Spread:", 0.0, 1.0, 0.01, settings_.rt.voiceSpread,
                  [this](double v) { settings_.rt.voiceSpread = static_cast<float>(v); emitChange(); });

        y += 30;
        addSlider(12, y, "Unison Vintage:", 0.0, 1.0, 0.01, settings_.rt.unisonVintage,
                  [this](double v) { settings_.rt.unisonVintage = static_cast<float>(v); emitChange(); });
        addSlider(376, y, "Unison Body:", 0.0, 1.0, 0.01, settings_.rt.unisonBody,
                  [this](double v) { settings_.rt.unisonBody = static_cast<float>(v); emitChange(); });

        return page;
    }

    juce::Component *buildExpressionTuningTab()
    {
        auto *page = new juce::Component();
        int y = 10;

        auto addSlider = [&](const juce::String &lblTxt, double lo, double hi, double step, double val,
                             std::function<void(double)> fn) {
            auto *l = new juce::Label({}, lblTxt);
            l->setBounds(12, y, 160, 22);
            page->addAndMakeVisible(l);
            auto *s = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
            s->setRange(lo, hi, step);
            s->setValue(val, juce::dontSendNotification);
            s->setBounds(176, y, 190, 22);
            s->onValueChange = [s, fn = std::move(fn)]() { fn(s->getValue()); };
            page->addAndMakeVisible(s);
            y += 28;
        };

        addSlider("Velocity Curve:", -1.0, 1.0, 0.05, settings_.rt.velocityCurve,
                  [this](double v) { settings_.rt.velocityCurve = static_cast<float>(v); emitChange(); });
        addSlider("Aftertouch Curve:", -1.0, 1.0, 0.05, settings_.rt.aftertouchCurve,
                  [this](double v) { settings_.rt.aftertouchCurve = static_cast<float>(v); emitChange(); });

        auto *mpeOn = new NoMenuButton<juce::ToggleButton>("Enable MPE (Per-Note Bend / Slide CC74 / Pressure)");
        mpeOn->setToggleState(settings_.rt.mpeEnabled, juce::dontSendNotification);
        mpeOn->setBounds(12, y, 376, 22);
        mpeOn->onClick = [this, mpeOn]() { settings_.rt.mpeEnabled = mpeOn->getToggleState(); emitChange(); };
        page->addAndMakeVisible(mpeOn);
        y += 26;

        auto *zoneLbl = new juce::Label({}, "MPE Zone:");
        zoneLbl->setBounds(12, y, 160, 22);
        page->addAndMakeVisible(zoneLbl);
        auto *zoneBox = new juce::ComboBox();
        zoneBox->addItem("Lower Zone (Ch 1 Master)", 1);
        zoneBox->addItem("Upper Zone (Ch 16 Master)", 2);
        zoneBox->setSelectedId(settings_.rt.mpeLowerZone ? 1 : 2, juce::dontSendNotification);
        zoneBox->setBounds(176, y, 190, 22);
        zoneBox->onChange = [this, zoneBox]() {
            settings_.rt.mpeLowerZone = (zoneBox->getSelectedId() == 1);
            emitChange();
        };
        page->addAndMakeVisible(zoneBox);
        y += 28;

        addSlider("MPE Member Channels:", 1.0, 15.0, 1.0, settings_.rt.mpeMemberChannels,
                  [this](double v) { settings_.rt.mpeMemberChannels = static_cast<int>(v); emitChange(); });
        addSlider("MPE Pitch Bend (st):", 1.0, 96.0, 1.0, settings_.rt.mpePitchBendRange,
                  [this](double v) { settings_.rt.mpePitchBendRange = static_cast<int>(v); emitChange(); });

        addSlider("Master A4 (Hz):", 415.0, 466.0, 0.1, settings_.rt.masterTuneA4Hz,
                  [this](double v) { settings_.rt.masterTuneA4Hz = v; emitChange(); });
        addSlider("Fine Tune (cents):", -100.0, 100.0, 0.5, settings_.rt.masterTuneCents,
                  [this](double v) { settings_.rt.masterTuneCents = v; emitChange(); });

        // Right column: Scale Lock + MTS-ESP + Scala / KBM / TUN
        const int rx = 394;
        int ry = 10;

        auto *rootLbl = new juce::Label({}, "Scale Lock Root:");
        rootLbl->setBounds(rx, ry, 120, 22);
        page->addAndMakeVisible(rootLbl);
        auto *rootBox = new juce::ComboBox();
        static constexpr const char *kRoots[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        for (int i = 0; i < 12; ++i)
            rootBox->addItem(kRoots[i], i + 1);
        rootBox->setSelectedId(settings_.rt.scaleLockRoot + 1, juce::dontSendNotification);
        rootBox->setBounds(rx + 124, ry, 195, 22);
        rootBox->onChange = [this, rootBox]() { settings_.rt.scaleLockRoot = rootBox->getSelectedId() - 1; emitChange(); };
        page->addAndMakeVisible(rootBox);
        ry += 28;

        auto *scaleLbl = new juce::Label({}, "Scale Lock Type:");
        scaleLbl->setBounds(rx, ry, 120, 22);
        page->addAndMakeVisible(scaleLbl);
        auto *scaleBox = new juce::ComboBox();
        const juce::StringArray scales = {
            "Off", "Major", "Minor", "Dorian", "Phrygian", "Lydian", "Mixolydian",
            "Pentatonic", "Minor Pent", "Harmonic Min", "Whole Tone", "Blues"
        };
        for (int i = 0; i < scales.size(); ++i)
            scaleBox->addItem(scales[i], i + 1);
        scaleBox->setSelectedId(settings_.rt.scaleLockType + 1, juce::dontSendNotification);
        scaleBox->setBounds(rx + 124, ry, 195, 22);
        scaleBox->onChange = [this, scaleBox]() { settings_.rt.scaleLockType = scaleBox->getSelectedId() - 1; emitChange(); };
        page->addAndMakeVisible(scaleBox);
        ry += 34;

        const juce::String mtsTxt = (mts_ != nullptr && mts_->hasMaster())
                                        ? ("ODDSound MTS-ESP: CONNECTED (" + juce::String(mts_->scaleName()) + ")")
                                        : "ODDSound MTS-ESP: Not active (using local tuning / 12-TET)";
        auto *mtsLbl = new juce::Label({}, mtsTxt);
        mtsLbl->setBounds(rx, ry, 325, 34);
        page->addAndMakeVisible(mtsLbl);
        ry += 40;

        auto addTuneBtn = [&](const juce::String &txt, const juce::String &ext, std::function<void(const juce::File &)> fn) {
            auto *b = new NoMenuButton<juce::TextButton>(txt);
            b->setBounds(rx, ry, 210, 24);
            b->onClick = [this, ext, fn = std::move(fn)]() {
                if (!fn) return;
                fileChooser_ = std::make_unique<juce::FileChooser>("Select Tuning File",
                    juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), ext);
                fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                    [safe = juce::Component::SafePointer<ExtendedSettingsDialog>(this), fn](const juce::FileChooser &fc) {
                        if (safe == nullptr) return;
                        const auto f = fc.getResult();
                        if (f.existsAsFile())
                            fn(f);
                    });
            };
            page->addAndMakeVisible(b);
            ry += 30;
        };
        addTuneBtn("Load Scala Scale (.scl)...", "*.scl", cb_.onLoadScala);
        addTuneBtn("Load Keyboard Map (.kbm)...", "*.kbm", cb_.onLoadKbm);
        addTuneBtn("Load AnaMark (.tun)...", "*.tun", cb_.onLoadTun);

        auto *rstBtn = new NoMenuButton<juce::TextButton>("Reset to 12-TET (A4=440)");
        rstBtn->setBounds(rx, ry, 210, 24);
        rstBtn->onClick = [this]() { if (cb_.onResetTuning) cb_.onResetTuning(); };
        page->addAndMakeVisible(rstBtn);

        return page;
    }

    juce::Component *buildLearnMacrosTab()
    {
        auto *page = new juce::Component();

        // Left: Editable CC Mapping Table + Range/Invert/Curve + Profiles + Badges
        auto *ccHdr = new juce::Label({}, "Active MIDI CC Mappings (Right-click control for Learn):");
        ccHdr->setBounds(12, 8, 358, 20);
        page->addAndMakeVisible(ccHdr);

        ccModel_.owner = this;
        ccTableList_ = new juce::ListBox("CcMappings", &ccModel_);
        ccTableList_->setRowHeight(22);
        ccTableList_->setBounds(12, 30, 345, 130);
        page->addAndMakeVisible(ccTableList_);
        rebuildCcRows();

        auto applyRangeEdits = [this]() {
            if (midiCc_ == nullptr || ccTableList_ == nullptr) return;
            const int row = ccTableList_->getSelectedRow();
            if (row < 0 || row >= static_cast<int>(ccRows_.size())) return;
            midiCc_->setMappingRange(ccRows_[static_cast<size_t>(row)].paramId,
                                     static_cast<float>(ccMinSlider_->getValue()),
                                     static_cast<float>(ccMaxSlider_->getValue()),
                                     ccInvertBtn_->getToggleState(),
                                     static_cast<float>(ccCurveSlider_->getValue()));
            rebuildCcRows();
        };

        auto *minLbl = new juce::Label({}, "Min:");
        minLbl->setBounds(12, 166, 36, 20);
        page->addAndMakeVisible(minLbl);
        ccMinSlider_ = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
        ccMinSlider_->setRange(0.0, 1.0, 0.01);
        ccMinSlider_->setValue(0.0, juce::dontSendNotification);
        ccMinSlider_->setBounds(48, 166, 125, 20);
        ccMinSlider_->onValueChange = applyRangeEdits;
        page->addAndMakeVisible(ccMinSlider_);

        auto *maxLbl = new juce::Label({}, "Max:");
        maxLbl->setBounds(180, 166, 36, 20);
        page->addAndMakeVisible(maxLbl);
        ccMaxSlider_ = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
        ccMaxSlider_->setRange(0.0, 1.0, 0.01);
        ccMaxSlider_->setValue(1.0, juce::dontSendNotification);
        ccMaxSlider_->setBounds(216, 166, 140, 20);
        ccMaxSlider_->onValueChange = applyRangeEdits;
        page->addAndMakeVisible(ccMaxSlider_);

        auto *crvLbl = new juce::Label({}, "Crv:");
        crvLbl->setBounds(12, 192, 36, 20);
        page->addAndMakeVisible(crvLbl);
        ccCurveSlider_ = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
        ccCurveSlider_->setRange(-1.0, 1.0, 0.05);
        ccCurveSlider_->setValue(0.0, juce::dontSendNotification);
        ccCurveSlider_->setBounds(48, 192, 125, 20);
        ccCurveSlider_->onValueChange = applyRangeEdits;
        page->addAndMakeVisible(ccCurveSlider_);

        ccInvertBtn_ = new NoMenuButton<juce::ToggleButton>("Invert");
        ccInvertBtn_->setBounds(182, 192, 68, 20);
        ccInvertBtn_->onClick = applyRangeEdits;
        page->addAndMakeVisible(ccInvertBtn_);

        auto *remCcBtn = new NoMenuButton<juce::TextButton>("Unmap");
        remCcBtn->setBounds(254, 192, 54, 20);
        remCcBtn->onClick = [this]() {
            if (midiCc_ == nullptr || ccTableList_ == nullptr) return;
            const int row = ccTableList_->getSelectedRow();
            if (row >= 0 && row < static_cast<int>(ccRows_.size())) {
                midiCc_->assignCc(ccRows_[static_cast<size_t>(row)].paramId, -1);
                rebuildCcRows();
            }
        };
        page->addAndMakeVisible(remCcBtn);

        auto *unlockBtn = new NoMenuButton<juce::TextButton>("Unlock");
        unlockBtn->setTooltip("Unlock all locked parameters");
        unlockBtn->setBounds(310, 192, 48, 20);
        unlockBtn->onClick = [this]() {
            if (midiCc_ != nullptr) {
                midiCc_->unlockAll();
                rebuildCcRows();
            }
        };
        page->addAndMakeVisible(unlockBtn);

        auto *badgeToggle = new NoMenuButton<juce::ToggleButton>("Show CC Badges on Mapped Front-Panel Controls");
        badgeToggle->setToggleState(settings_.ccBadgesEnabled, juce::dontSendNotification);
        badgeToggle->setBounds(12, 220, 358, 22);
        badgeToggle->onClick = [this, badgeToggle]() {
            settings_.ccBadgesEnabled = badgeToggle->getToggleState();
            emitChange();
        };
        page->addAndMakeVisible(badgeToggle);

        auto *saveProf = new NoMenuButton<juce::TextButton>("Save Profile...");
        saveProf->setBounds(12, 250, 108, 24);
        saveProf->onClick = [this]() {
            if (!cb_.onSaveCcProfile) return;
            fileChooser_ = std::make_unique<juce::FileChooser>("Save CC Controller Profile",
                juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.oamcc");
            fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles,
                [safe = juce::Component::SafePointer<ExtendedSettingsDialog>(this)](const juce::FileChooser &fc) {
                    if (safe == nullptr) return;
                    const auto f = fc.getResult();
                    if (f != juce::File() && safe->cb_.onSaveCcProfile)
                        safe->cb_.onSaveCcProfile(f);
                });
        };
        page->addAndMakeVisible(saveProf);

        auto *loadProf = new NoMenuButton<juce::TextButton>("Load Profile...");
        loadProf->setBounds(126, 250, 108, 24);
        loadProf->onClick = [this]() {
            if (!cb_.onLoadCcProfile) return;
            fileChooser_ = std::make_unique<juce::FileChooser>("Load CC Controller Profile",
                juce::File::getSpecialLocation(juce::File::userDocumentsDirectory), "*.oamcc");
            fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                [safe = juce::Component::SafePointer<ExtendedSettingsDialog>(this)](const juce::FileChooser &fc) {
                    if (safe == nullptr) return;
                    const auto f = fc.getResult();
                    if (f.existsAsFile() && safe->cb_.onLoadCcProfile) {
                        safe->cb_.onLoadCcProfile(f);
                        safe->rebuildCcRows();
                    }
                });
        };
        page->addAndMakeVisible(loadProf);

        auto *dm12ProfBtn = new NoMenuButton<juce::TextButton>("DM12 NRPN Preset");
        dm12ProfBtn->setBounds(12, 280, 165, 24);
        dm12ProfBtn->onClick = [this]() {
            if (cb_.onApplyBuiltinProfile) cb_.onApplyBuiltinProfile("dm12_nrpn");
            rebuildCcRows();
        };
        page->addAndMakeVisible(dm12ProfBtn);

        auto *gmProfBtn = new NoMenuButton<juce::TextButton>("GM CC Preset");
        gmProfBtn->setBounds(185, 280, 165, 24);
        gmProfBtn->onClick = [this]() {
            if (cb_.onApplyBuiltinProfile) cb_.onApplyBuiltinProfile("gm_cc");
            rebuildCcRows();
        };
        page->addAndMakeVisible(gmProfBtn);

        // Right column: 8 Macros + 4-target assignment editor
        const int rx = 374;
        auto *mHdr = new juce::Label({}, "8 Assignable Macros (4 Targets Each):");
        mHdr->setBounds(rx, 8, 250, 20);
        page->addAndMakeVisible(mHdr);

        auto *macroSelBox = new juce::ComboBox();
        for (int i = 0; i < ExtendedSettings::kNumMacros; ++i)
            macroSelBox->addItem("Macro " + juce::String(i + 1), i + 1);
        macroSelBox->setSelectedId(1, juce::dontSendNotification);
        macroSelBox->setBounds(rx, 30, 110, 22);
        page->addAndMakeVisible(macroSelBox);

        auto *macroValSlider = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
        macroValSlider->setRange(0.0, 1.0, 0.01);
        macroValSlider->setValue(settings_.macros[0].value, juce::dontSendNotification);
        macroValSlider->setBounds(rx + 116, 30, 240, 22);
        page->addAndMakeVisible(macroValSlider);

        struct TargetRowUi {
            juce::ComboBox *paramBox = nullptr;
            juce::Slider *depthSlider = nullptr;
            juce::ToggleButton *bipBtn = nullptr;
        };
        auto targetRows = std::make_shared<std::array<TargetRowUi, MacroSlot::kMaxTargets>>();

        auto loadMacroIntoUi = [this, macroSelBox, macroValSlider, targetRows]() {
            const int mi = std::clamp(macroSelBox->getSelectedId() - 1, 0, ExtendedSettings::kNumMacros - 1);
            const auto &m = settings_.macros[static_cast<size_t>(mi)];
            macroValSlider->setValue(m.value, juce::dontSendNotification);
            for (int t = 0; t < MacroSlot::kMaxTargets; ++t) {
                const auto &tgt = m.targets[static_cast<size_t>(t)];
                int selId = 1; // None
                for (size_t pi = 0; pi < paramChoices_.size(); ++pi) {
                    if (paramChoices_[pi].id == tgt.paramId) {
                        selId = static_cast<int>(pi) + 2;
                        break;
                    }
                }
                (*targetRows)[static_cast<size_t>(t)].paramBox->setSelectedId(selId, juce::dontSendNotification);
                (*targetRows)[static_cast<size_t>(t)].depthSlider->setValue(tgt.depth, juce::dontSendNotification);
                (*targetRows)[static_cast<size_t>(t)].bipBtn->setToggleState(tgt.bipolar, juce::dontSendNotification);
            }
        };

        macroValSlider->onValueChange = [this, macroSelBox, macroValSlider]() {
            const int mi = std::clamp(macroSelBox->getSelectedId() - 1, 0, ExtendedSettings::kNumMacros - 1);
            settings_.macros[static_cast<size_t>(mi)].value = static_cast<float>(macroValSlider->getValue());
            emitChange();
        };

        for (int t = 0; t < MacroSlot::kMaxTargets; ++t) {
            const int ty = 64 + t * 58;
            auto *tl = new juce::Label({}, "Target " + juce::String(t + 1) + ":");
            tl->setBounds(rx, ty, 64, 22);
            page->addAndMakeVisible(tl);

            auto *pBox = new juce::ComboBox();
            pBox->addItem("(None)", 1);
            for (size_t pi = 0; pi < paramChoices_.size(); ++pi)
                pBox->addItem(paramChoices_[pi].name, static_cast<int>(pi) + 2);
            pBox->setBounds(rx + 66, ty, 200, 22);
            pBox->onChange = [this, macroSelBox, pBox, t]() {
                const int mi = std::clamp(macroSelBox->getSelectedId() - 1, 0, ExtendedSettings::kNumMacros - 1);
                const int idx = pBox->getSelectedId() - 2;
                settings_.macros[static_cast<size_t>(mi)].targets[static_cast<size_t>(t)].paramId =
                    (idx >= 0 && idx < static_cast<int>(paramChoices_.size()))
                        ? paramChoices_[static_cast<size_t>(idx)].id
                        : juce::String{};
                emitChange();
            };
            page->addAndMakeVisible(pBox);

            auto *bip = new NoMenuButton<juce::ToggleButton>("Bip");
            bip->setBounds(rx + 272, ty, 58, 22);
            bip->onClick = [this, macroSelBox, bip, t]() {
                const int mi = std::clamp(macroSelBox->getSelectedId() - 1, 0, ExtendedSettings::kNumMacros - 1);
                settings_.macros[static_cast<size_t>(mi)].targets[static_cast<size_t>(t)].bipolar = bip->getToggleState();
                emitChange();
            };
            page->addAndMakeVisible(bip);

            auto *dep = new juce::Slider(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
            dep->setRange(-1.0, 1.0, 0.01);
            dep->setBounds(rx + 66, ty + 26, 260, 22);
            dep->onValueChange = [this, macroSelBox, dep, t]() {
                const int mi = std::clamp(macroSelBox->getSelectedId() - 1, 0, ExtendedSettings::kNumMacros - 1);
                settings_.macros[static_cast<size_t>(mi)].targets[static_cast<size_t>(t)].depth = static_cast<float>(dep->getValue());
                emitChange();
            };
            page->addAndMakeVisible(dep);

            (*targetRows)[static_cast<size_t>(t)] = {pBox, dep, bip};
        }

        macroSelBox->onChange = loadMacroIntoUi;
        loadMacroIntoUi();

        return page;
    }

    juce::Component *buildInterfaceTab()
    {
        auto *page = new juce::Component();
        int y = 10;

        auto addToggle = [&](const juce::String &txt, bool val, std::function<void(bool)> fn) {
            auto *tb = new NoMenuButton<juce::ToggleButton>(txt);
            tb->setToggleState(val, juce::dontSendNotification);
            tb->setBounds(12, y, 520, 22);
            tb->onClick = [tb, fn = std::move(fn)]() { fn(tb->getToggleState()); };
            page->addAndMakeVisible(tb);
            y += 26;
        };

        addToggle("Capture QWERTY Computer Keyboard (default OFF in plugins)", settings_.qwertyCaptureEnabled,
                  [this](bool v) { settings_.qwertyCaptureEnabled = v; emitChange(); });
        addToggle("Enable Mouse Scroll-Wheel on Controls", settings_.scrollWheelEnabled,
                  [this](bool v) { settings_.scrollWheelEnabled = v; emitChange(); });
        addToggle("Show Control Tooltips", settings_.tooltipsEnabled,
                  [this](bool v) { settings_.tooltipsEnabled = v; emitChange(); });
        addToggle("Show Docked Bottom Hover Parameter Bar", settings_.hoverBarEnabled,
                  [this](bool v) { settings_.hoverBarEnabled = v; emitChange(); });
        addToggle("Show 49-Key On-Screen Keyboard (uncheck for Compact Rack)", settings_.keyboardVisible,
                  [this](bool v) { settings_.keyboardVisible = v; emitChange(); });
        addToggle("Show Collapsible 8-Macro Strip", settings_.macroStripVisible,
                  [this](bool v) { settings_.macroStripVisible = v; emitChange(); });
        addToggle("Reduced Motion (disable zoom & LCD crawl animations)", settings_.reducedMotion,
                  [this](bool v) { settings_.reducedMotion = v; emitChange(); });

        auto *thLbl = new juce::Label({}, "UI Theme:");
        thLbl->setBounds(12, y, 120, 22);
        page->addAndMakeVisible(thLbl);
        auto *thBox = new juce::ComboBox();
        thBox->addItem("Original (Obsidian & Mahogany)", 1);
        thBox->addItem("Dark Graphite", 2);
        thBox->addItem("High Contrast", 3);
        thBox->setSelectedId(static_cast<int>(settings_.theme) + 1, juce::dontSendNotification);
        thBox->setBounds(136, y, 220, 22);
        thBox->onChange = [this, thBox]() {
            settings_.theme = static_cast<UiTheme>(thBox->getSelectedId() - 1);
            emitChange();
        };
        page->addAndMakeVisible(thBox);
        y += 32;

        auto *zoomLbl = new juce::Label({}, "UI Zoom Preset:");
        zoomLbl->setBounds(12, y, 120, 22);
        page->addAndMakeVisible(zoomLbl);
        const std::pair<const char *, float> zooms[] = {
            {"50%", 0.50f}, {"75%", 0.75f}, {"100%", 1.00f}, {"125%", 1.25f}, {"150%", 1.50f}, {"200%", 2.00f}, {"Fit", -1.0f}
        };
        int zx = 136;
        for (const auto &z : zooms) {
            const float sc = z.second;
            auto *zb = new NoMenuButton<juce::TextButton>(z.first);
            zb->setBounds(zx, y, 48, 22);
            zb->onClick = [this, sc]() {
                if (cb_.onZoomPresetSelected)
                    cb_.onZoomPresetSelected(sc);
            };
            page->addAndMakeVisible(zb);
            zx += 52;
        }
        y += 34;

        auto *saveDefBtn = new NoMenuButton<juce::TextButton>("Save as Default Preferences");
        saveDefBtn->setBounds(12, y, 200, 26);
        saveDefBtn->onClick = [this]() { if (cb_.onSaveDefaults) cb_.onSaveDefaults(); };
        page->addAndMakeVisible(saveDefBtn);

        auto *openBanksBtn = new NoMenuButton<juce::TextButton>("Open User Banks Folder");
        openBanksBtn->setBounds(222, y, 170, 26);
        openBanksBtn->onClick = [this]() { if (cb_.onOpenUserBanksFolder) cb_.onOpenUserBanksFolder(); };
        page->addAndMakeVisible(openBanksBtn);

        auto *rescanBtn = new NoMenuButton<juce::TextButton>("Rescan .syx Banks");
        rescanBtn->setBounds(400, y, 140, 26);
        rescanBtn->onClick = [this]() { if (cb_.onRescanUserBanks) cb_.onRescanUserBanks(); };
        page->addAndMakeVisible(rescanBtn);

        return page;
    }

    juce::Component *buildGuideTab()
    {
        auto *page = new juce::Component();
        auto *te = new juce::TextEditor();
        te->setMultiLine(true);
        te->setReadOnly(true);
        te->setText(
            "OPENAM-DM12 QUICK-START & SHORTCUTS GUIDE\n\n"
            "- Double-click any fader, knob, or mod wheel to reset to its default value.\n"
            "- Hold Shift while dragging or scrolling for fine 0.2x high-precision adjustment.\n"
            "- Right-click or Alt-click any fader, knob, switch, or LCD row for Lock Param, Wiggle MIDI Learn, CC Assignment, Assign Macro, Value stops, Reset, Direct Entry, and Copy/Paste Value.\n"
            "- Right-click any hardware section header (ARP/SEQ, LFO 1/2, OSC 1&2, POLY, VCF, VCA, HPF, ENVELOPES) to Copy / Paste / Reset / Randomize that section.\n"
            "- Left-click any section header to smoothly Section-Zoom into that deck (Esc or click outside to exit).\n"
            "- TAP/HOLD button: short click = Tap Tempo; Shift-click, right-click, or long-press (>450 ms) = toggle Arp Hold.\n"
            "- Cmd/Ctrl+Z and Cmd/Ctrl+Shift+Z (or Ctrl+Y): Coalesced Undo / Redo across all edits.\n"
            "- A / B / A>B in the top toolbar: Dual-slot A/B comparison (alongside hardware COMPARE Edited vs Stored).\n"
            "- Drag & Drop DeepMind 12 .syx / .zip banks or Scala .scl / .kbm / .tun microtuning files onto the window.\n"
            "- Drag WAV or MID in the top toolbar straight onto your DAW timeline.\n"
            "- Esc or PANIC button: Close modal or silence all sounding notes immediately.\n"
            "- OpenAM-DM12 models the dry 36-voice analog synth path; SysEx FX bytes 165..222 are preserved losslessly.\n",
            false);
        te->setBounds(10, 10, 720, 320);
        page->addAndMakeVisible(te);
        return page;
    }

    ExtendedSettings settings_;
    MidiCcMapping *midiCc_ = nullptr;
    const MtsEspClient *mts_ = nullptr;
    std::vector<ParamChoiceItem> paramChoices_;
    Callbacks cb_;
    juce::String pluginName_;
    ToolbarTheme theme_;

    NoMenuButton<juce::TextButton> closeBtn_;
    juce::TabbedComponent tabs_{juce::TabbedButtonBar::TabsAtTop};
    std::unique_ptr<juce::FileChooser> fileChooser_;

    // Live-updated widgets (owned by tab pages)
    juce::Label *pdcReadoutLabel_ = nullptr;
    CcTableModel ccModel_;
    std::vector<MidiCcMapping::MappingInfo> ccRows_;
    juce::ListBox *ccTableList_ = nullptr;
    juce::Slider *ccMinSlider_ = nullptr;
    juce::Slider *ccMaxSlider_ = nullptr;
    juce::Slider *ccCurveSlider_ = nullptr;
    juce::ToggleButton *ccInvertBtn_ = nullptr;
};

} // namespace suite
