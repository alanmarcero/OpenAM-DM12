/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

// MIDI changes the runtime value. The host parameter retains its value and automation.
// Supports per-CC Min/Max/Invert/Curve, Wiggle-to-Learn interactive MIDI learn,
// global CC controller profiles, checked "Lock Param" (no padlock icons), Value submenu,
// Reset to Default, direct numeric keyboard entry, and Copy/Paste Value.
class MidiCcMapping
{
public:
    struct MappingInfo
    {
        juce::String paramId;
        juce::String paramName;
        int cc = -1;
        float minNorm = 0.0f;
        float maxNorm = 1.0f;
        bool invert = false;
        float curve = 0.0f; // -1..+1
        bool locked = false;
    };

    explicit MidiCcMapping(juce::AudioProcessorValueTreeState &state) : processor_(state.processor)
    {
        for (auto *parameter : processor_.getParameters()) {
            auto *ranged = dynamic_cast<juce::RangedAudioParameter *>(parameter);
            if (ranged == nullptr)
                continue;
            auto *raw = state.getRawParameterValue(ranged->paramID);
            if (raw == nullptr)
                continue;
            auto entry = std::make_unique<Entry>(*ranged, *raw, this);
            byId_.emplace(ranged->paramID, entry.get());
            byRaw_.emplace(raw, entry.get());
            entries_.push_back(std::move(entry));
        }
    }

    float valueFor(const std::atomic<float> *raw) const noexcept
    {
        if (raw == nullptr)
            return 0.0f;
        const auto found = byRaw_.find(raw);
        if (found != byRaw_.end())
            return found->second->effectiveValue();
        return raw->load();
    }

    float valueFor(juce::StringRef id) const noexcept
    {
        if (const auto *entry = find(id))
            return entry->effectiveValue();
        return 0.0f;
    }

    void assignCc(juce::StringRef id, int cc)
    {
        if (auto *entry = find(id)) {
            const auto prev = entry->binding.exchange({std::clamp(cc, -1, 127), kUnsetValue});
            rebuildMappedMask();
            revision_.fetch_add(1, std::memory_order_relaxed);
            if (std::isfinite(prev.value) && onParamApplied)
                onParamApplied(entry->parameter.paramID, entry->raw.load(std::memory_order_relaxed));
        }
    }

    void setMappingRange(juce::StringRef id, float minNorm, float maxNorm, bool invert, float curve) noexcept
    {
        if (auto *entry = find(id)) {
            entry->range.store({
                std::clamp(minNorm, 0.0f, 1.0f),
                std::clamp(maxNorm, 0.0f, 1.0f),
                std::clamp(curve, -1.0f, 1.0f),
                invert
            });
            revision_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    int assignment(juce::StringRef id) const noexcept
    {
        if (const auto *entry = find(id))
            return entry->binding.load().cc;
        return -1;
    }

    bool hasMapping(int cc) const noexcept
    {
        if (cc < 0 || cc > 127)
            return false;
        const auto mask = cc < 64
            ? mappedCcLo_.load(std::memory_order_relaxed)
            : mappedCcHi_.load(std::memory_order_relaxed);
        return ((mask >> (cc & 63)) & 1ULL) != 0ULL;
    }

    ~MidiCcMapping() { learnBanner_.reset(); }

    // Interactive MIDI Learn: arms one parameter to bind the next incoming CC (0..119).
    void startLearn(juce::StringRef id, juce::Component *anchor = nullptr)
    {
        lastLearnedIndex_.store(-1, std::memory_order_relaxed);
        lastLearnedCc_.store(-1, std::memory_order_relaxed);
        learnHostDirty_.store(false, std::memory_order_relaxed);
        for (size_t i = 0; i < entries_.size(); ++i) {
            if (entries_[i]->parameter.paramID == id) {
                learnIndex_.store(static_cast<int>(i), std::memory_order_release);
                revision_.fetch_add(1, std::memory_order_relaxed);
                ensureLearnBanner(anchor);
                return;
            }
        }
        cancelLearn();
    }

    void cancelLearn()
    {
        learnIndex_.store(-1, std::memory_order_release);
        revision_.fetch_add(1, std::memory_order_relaxed);
        if (learnBanner_ != nullptr && juce::MessageManager::existsAndIsCurrentThread())
            learnBanner_->dismiss();
    }

    bool isLearning() const noexcept { return learnIndex_.load(std::memory_order_acquire) >= 0; }

    bool isLearning(juce::StringRef id) const noexcept
    {
        const int idx = learnIndex_.load(std::memory_order_acquire);
        if (idx < 0 || idx >= static_cast<int>(entries_.size()))
            return false;
        return entries_[static_cast<size_t>(idx)]->parameter.paramID == id;
    }

    juce::String learningParamId() const
    {
        const int idx = learnIndex_.load(std::memory_order_acquire);
        if (idx < 0 || idx >= static_cast<int>(entries_.size()))
            return {};
        return entries_[static_cast<size_t>(idx)]->parameter.paramID;
    }

    juce::String learningDisplayName() const
    {
        const int idx = learnIndex_.load(std::memory_order_acquire);
        if (idx < 0 || idx >= static_cast<int>(entries_.size()))
            return {};
        return entries_[static_cast<size_t>(idx)]->parameter.getName(64);
    }

    bool consumeLearned(juce::String &outName, int &outCc)
    {
        if (!learnHostDirty_.exchange(false, std::memory_order_acq_rel))
            return false;
        outCc = lastLearnedCc_.load(std::memory_order_relaxed);
        const int idx = lastLearnedIndex_.exchange(-1, std::memory_order_relaxed);
        if (idx >= 0 && idx < static_cast<int>(entries_.size()))
            outName = entries_[static_cast<size_t>(idx)]->parameter.getName(64);
        rebuildMappedMask();
        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        return true;
    }

    bool flushHostNotification()
    {
        juce::String ignoredName;
        int ignoredCc = -1;
        return consumeLearned(ignoredName, ignoredCc);
    }

    bool applyCc(int cc, int value) noexcept
    {
        if (cc < 0 || cc > 127)
            return false;

        bool learnedNow = false;
        // Channel mode messages (CC 120-127) are sent by DAWs on transport stop, so MIDI Learn ignores them.
        if (cc < 120 && learnIndex_.load(std::memory_order_relaxed) >= 0) {
            const int learnIdx = learnIndex_.exchange(-1, std::memory_order_acq_rel);
            if (learnIdx >= 0 && learnIdx < static_cast<int>(entries_.size())) {
                entries_[static_cast<size_t>(learnIdx)]->binding.store({cc, kUnsetValue});
                markMappedBit(cc);
                lastLearnedIndex_.store(learnIdx, std::memory_order_relaxed);
                lastLearnedCc_.store(cc, std::memory_order_relaxed);
                learnHostDirty_.store(true, std::memory_order_release);
                revision_.fetch_add(1, std::memory_order_relaxed);
                learnedNow = true;
            }
        }

        const float rawNorm = static_cast<float>(std::clamp(value, 0, 127)) / 127.0f;
        bool applied = false;
        for (const auto &entry : entries_) {
            auto binding = entry->binding.load();
            if (binding.cc != cc)
                continue;
            if (entry->locked.load(std::memory_order_relaxed))
                continue;
            const auto rng = entry->range.load();
            float shaped = rawNorm;
            if (rng.invert)
                shaped = 1.0f - shaped;
            if (std::abs(rng.curve) > 1e-4f)
                shaped = std::pow(std::clamp(shaped, 0.0f, 1.0f), std::pow(2.5f, -rng.curve));
            const float norm = std::clamp(rng.minNorm + shaped * (rng.maxNorm - rng.minNorm), 0.0f, 1.0f);
            const float mapped = entry->parameter.convertFrom0to1(norm);
            if (entry->binding.compare_exchange_strong(binding, {cc, mapped})) {
                entry->overrideDirty.store(true, std::memory_order_release);
                applied = true;
            }
        }
        if (applied)
            revision_.fetch_add(1, std::memory_order_relaxed);
        return applied || learnedNow;
    }

    std::uint32_t revision() const noexcept { return revision_.load(std::memory_order_relaxed); }

    // Audio-thread lock-free drain of CC-overridden parameters since last drain.
    template <typename CallbackFn>
    void drainDirtyOverrides(CallbackFn &&fn) noexcept
    {
        for (const auto &entry : entries_) {
            if (!entry->overrideDirty.exchange(false, std::memory_order_acq_rel))
                continue;
            const float v = entry->binding.load().value;
            if (std::isfinite(v))
                fn(entry->parameter.paramID, v);
        }
    }

    // Optional Macro assignment hook surfaced in the unified right-click / Alt-click menu.
    std::function<int(const juce::String &paramId)> getAssignedMacroIndex;
    std::function<void(const juce::String &paramId, int macroIndex)> onAssignMacro;
    std::function<void(const juce::String &paramId, float rawValue)> onParamApplied;

    void clearOverride(juce::StringRef id) noexcept
    {
        if (auto *entry = find(id))
            entry->clearOverride();
    }

    void clearPerformance() noexcept
    {
        for (const auto &entry : entries_)
            entry->clearOverride();
        revision_.fetch_add(1, std::memory_order_relaxed);
    }

    bool isLocked(juce::StringRef id) const noexcept
    {
        if (const auto *entry = find(id))
            return entry->locked.load(std::memory_order_relaxed);
        return false;
    }

    void setLocked(juce::StringRef id, bool locked) noexcept
    {
        if (auto *entry = find(id)) {
            entry->locked.store(locked, std::memory_order_relaxed);
            revision_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void unlockAll() noexcept
    {
        for (const auto &entry : entries_)
            entry->locked.store(false, std::memory_order_relaxed);
        revision_.fetch_add(1, std::memory_order_relaxed);
    }

    std::vector<MappingInfo> allMappings(bool assignedOnly = false) const
    {
        std::vector<MappingInfo> out;
        out.reserve(entries_.size());
        for (const auto &e : entries_) {
            const int cc = e->binding.load().cc;
            if (assignedOnly && cc < 0)
                continue;
            const auto r = e->range.load();
            out.push_back({
                e->parameter.paramID,
                e->parameter.getName(96),
                cc,
                r.minNorm,
                r.maxNorm,
                r.invert,
                r.curve,
                e->locked.load(std::memory_order_relaxed)
            });
        }
        return out;
    }

    void writeState(juce::ValueTree &state) const
    {
        if (auto previous = state.getChildWithName("MidiCcMappings"); previous.isValid())
            state.removeChild(previous, nullptr);
        if (auto previousLocks = state.getChildWithName("LockedParams"); previousLocks.isValid())
            state.removeChild(previousLocks, nullptr);

        juce::ValueTree mappings("MidiCcMappings");
        juce::ValueTree lockedParams("LockedParams");
        for (const auto &entry : entries_) {
            const int cc = entry->binding.load().cc;
            if (cc >= 0) {
                const auto r = entry->range.load();
                juce::ValueTree mapping("Mapping");
                mapping.setProperty("id", entry->parameter.paramID, nullptr);
                mapping.setProperty("cc", cc, nullptr);
                if (std::abs(r.minNorm) > 1e-4f)
                    mapping.setProperty("min", static_cast<double>(r.minNorm), nullptr);
                if (std::abs(r.maxNorm - 1.0f) > 1e-4f)
                    mapping.setProperty("max", static_cast<double>(r.maxNorm), nullptr);
                if (r.invert)
                    mapping.setProperty("invert", true, nullptr);
                if (std::abs(r.curve) > 1e-4f)
                    mapping.setProperty("curve", static_cast<double>(r.curve), nullptr);
                mappings.appendChild(mapping, nullptr);
            }
            if (entry->locked.load(std::memory_order_relaxed)) {
                juce::ValueTree lockedEntry("Param");
                lockedEntry.setProperty("id", entry->parameter.paramID, nullptr);
                lockedParams.appendChild(lockedEntry, nullptr);
            }
        }
        if (mappings.getNumChildren() != 0)
            state.appendChild(mappings, nullptr);
        if (lockedParams.getNumChildren() != 0)
            state.appendChild(lockedParams, nullptr);
    }

    void restoreState(const juce::ValueTree &state)
    {
        for (const auto &entry : entries_) {
            entry->binding.store({-1, kUnsetValue});
            entry->range.store({0.0f, 1.0f, 0.0f, false});
            entry->locked.store(false, std::memory_order_relaxed);
        }
        rebuildMappedMask();
        for (const auto &mapping : state.getChildWithName("MidiCcMappings")) {
            if (!mapping.hasType("Mapping"))
                continue;
            const int cc = mapping.getProperty("cc", -1);
            if (cc < 0 || cc > 127)
                continue;
            const auto id = mapping.getProperty("id").toString();
            assignCc(id, cc);
            const float mn = static_cast<float>(static_cast<double>(mapping.getProperty("min", 0.0)));
            const float mx = static_cast<float>(static_cast<double>(mapping.getProperty("max", 1.0)));
            const bool inv = static_cast<bool>(mapping.getProperty("invert", false));
            const float crv = static_cast<float>(static_cast<double>(mapping.getProperty("curve", 0.0)));
            setMappingRange(id, mn, mx, inv, crv);
        }
        for (const auto &lockedEntry : state.getChildWithName("LockedParams")) {
            if (!lockedEntry.hasType("Param"))
                continue;
            setLocked(lockedEntry.getProperty("id").toString(), true);
        }
        revision_.fetch_add(1, std::memory_order_relaxed);
    }

    bool saveProfile(const juce::File &file) const
    {
        juce::ValueTree root("OpenAMCcProfile");
        writeState(root);
        auto xml = root.createXml();
        if (xml == nullptr)
            return false;
        file.getParentDirectory().createDirectory();
        return xml->writeTo(file);
    }

    bool loadProfile(const juce::File &file)
    {
        auto xml = juce::XmlDocument::parse(file);
        if (xml == nullptr)
            return false;
        const auto tree = juce::ValueTree::fromXml(*xml);
        if (!tree.isValid())
            return false;
        for (const auto &entry : entries_) {
            entry->binding.store({-1, kUnsetValue});
            entry->range.store({0.0f, 1.0f, 0.0f, false});
        }
        rebuildMappedMask();
        for (const auto &mapping : tree.getChildWithName("MidiCcMappings")) {
            if (!mapping.hasType("Mapping"))
                continue;
            const int cc = mapping.getProperty("cc", -1);
            if (cc < 0 || cc > 127)
                continue;
            const auto id = mapping.getProperty("id").toString();
            assignCc(id, cc);
            setMappingRange(id,
                            static_cast<float>(static_cast<double>(mapping.getProperty("min", 0.0))),
                            static_cast<float>(static_cast<double>(mapping.getProperty("max", 1.0))),
                            static_cast<bool>(mapping.getProperty("invert", false)),
                            static_cast<float>(static_cast<double>(mapping.getProperty("curve", 0.0))));
        }
        revision_.fetch_add(1, std::memory_order_relaxed);
        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        return true;
    }

    void addMenuItems(juce::PopupMenu &menu, juce::StringRef id, int firstId = 10000) const
    {
        const int selected = assignment(id);
        menu.addItem(firstId - 1, isLearning(id) ? "Cancel MIDI Learn" : "MIDI Learn", true, isLearning(id));
        menu.addItem(firstId, "Unassigned", true, selected == -1);
        menu.addSeparator();
        for (int cc = 0; cc <= 127; ++cc)
            menu.addItem(firstId + cc + 1, "CC " + juce::String(cc), true, selected == cc);
    }

    bool applyMenuItem(juce::StringRef id, int selection, int firstId = 10000, juce::Component *anchor = nullptr)
    {
        if (selection == firstId - 1) {
            if (isLearning(id)) {
                cancelLearn();
                return true;
            }
            startLearn(id, anchor);
            return true;
        }
        if (selection < firstId || selection > firstId + 128)
            return false;
        const auto *entry = find(id);
        if (entry == nullptr)
            return false;
        const int cc = selection - firstId - 1;
        if (entry->binding.load().cc != cc) {
            assignCc(id, cc);
            processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        }
        return true;
    }

    void addValueMenuItems(juce::PopupMenu &menu, juce::StringRef id, std::vector<float> &values,
                           int firstId = 20000) const
    {
        values.clear();
        const auto *entry = find(id);
        if (entry == nullptr)
            return;
        auto &parameter = entry->parameter;
        const auto range = parameter.getNormalisableRange();
        const float currentNorm = parameter.convertTo0to1(entry->effectiveValue());

        auto addValue = [&](float norm) {
            const int itemId = firstId + static_cast<int>(values.size());
            values.push_back(norm);
            menu.addItem(itemId, parameter.getText(norm, 64), true, std::fabs(currentNorm - norm) < 1e-4f);
        };

        auto isZeroDisplayText = [](const juce::String &s) {
            const auto t = s.trim();
            if (t.isEmpty())
                return false;
            const auto body = (t[0] == '+' || t[0] == '-') ? t.substring(1) : t;
            if (!body.startsWithChar('0'))
                return false;
            int idx = 0;
            while (idx < body.length() && (body[idx] == '0' || body[idx] == '.'))
                ++idx;
            return idx > 0 && (idx == body.length() || !juce::CharacterFunctions::isDigit(body[idx]));
        };

        const bool isInt = dynamic_cast<juce::AudioParameterInt *>(&parameter) != nullptr
                           || dynamic_cast<juce::AudioParameterChoice *>(&parameter) != nullptr
                           || dynamic_cast<juce::AudioParameterBool *>(&parameter) != nullptr;
        const bool discreteFloat = !isInt && range.interval >= 1.0f && range.skew == 1.0f
                                   && (range.end - range.start) <= 32.0f * range.interval;
        if (isInt || discreteFloat) {
            const int lo = juce::roundToInt(range.start);
            const int hi = juce::roundToInt(range.end);
            const int count = hi - lo + 1;
            if (discreteFloat) {
                const int step = std::max(1, juce::roundToInt(range.interval));
                for (int v = lo; v <= hi; v += step)
                    addValue(parameter.convertTo0to1(static_cast<float>(v)));
                return;
            }
            if (count <= 32) {
                for (int v = lo; v <= hi; ++v)
                    addValue(parameter.convertTo0to1(static_cast<float>(v)));
                return;
            }
            if (count <= 260) {
                const int step = count <= 130 ? 5 : 10;
                const auto resolveAnchor = [&]() {
                    if (lo < 0 && hi > 0)
                        return 0;
                    const int defVal = juce::roundToInt(parameter.convertFrom0to1(parameter.getDefaultValue()));
                    const int cands[3] = { (lo + hi + 1) / 2, (lo + hi) / 2, defVal };
                    for (int cand : cands) {
                        if (cand > lo && cand < hi
                            && isZeroDisplayText(parameter.getText(parameter.convertTo0to1(static_cast<float>(cand)), 32))) {
                            return cand;
                        }
                    }
                    return (lo == 0 && hi == 254) ? 127 : 0;
                };
                const int anchor = resolveAnchor();
                int prev = lo - 1;
                auto pushInt = [&](int v) {
                    v = juce::jlimit(lo, hi, v);
                    if (v <= prev)
                        return;
                    addValue(parameter.convertTo0to1(static_cast<float>(v)));
                    prev = v;
                };
                pushInt(lo);
                const int firstDisp = static_cast<int>(std::ceil(static_cast<double>(lo - anchor) / static_cast<double>(step))) * step;
                for (int d = firstDisp; anchor + d < hi; d += step)
                    pushInt(anchor + d);
                pushInt(hi);
                return;
            }
        }
        const float zeroNorm = std::clamp(parameter.getValueForText("0"), 0.0f, 1.0f);
        const bool hasInteriorZero = std::isfinite(zeroNorm) && zeroNorm > 0.001f && zeroNorm < 0.999f
                                     && isZeroDisplayText(parameter.getText(zeroNorm, 32));
        for (int i = 0; i <= 20; ++i) {
            const float norm = static_cast<float>(i) / 20.0f;
            if (hasInteriorZero && i > 0) {
                const float prevNorm = static_cast<float>(i - 1) / 20.0f;
                if (prevNorm + 1e-3f < zeroNorm && zeroNorm < norm - 1e-3f)
                    addValue(zeroNorm);
            }
            addValue(norm);
        }
    }

    bool applyValueMenuItem(juce::StringRef id, int selection, const std::vector<float> &values,
                            int firstId = 20000)
    {
        const int index = selection - firstId;
        if (index < 0 || index >= static_cast<int>(values.size()))
            return false;
        auto *entry = find(id);
        if (entry == nullptr)
            return false;
        setNormalizedParam(*entry, values[static_cast<size_t>(index)]);
        return true;
    }

    void addLockMenuItem(juce::PopupMenu &menu, juce::StringRef id, int itemId = 1) const
    {
        menu.addItem(itemId, "Lock Param", true, isLocked(id));
    }

    bool applyLockMenuItem(juce::StringRef id, int selection, int itemId = 1)
    {
        if (selection != itemId)
            return false;
        if (find(id) == nullptr)
            return false;
        setLocked(id, !isLocked(id));
        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
        return true;
    }

    bool resetParamToDefault(juce::StringRef id)
    {
        auto *entry = find(id);
        if (entry == nullptr)
            return false;
        setNormalizedParam(*entry, entry->parameter.getDefaultValue());
        return true;
    }

    bool copyParamValue(juce::StringRef id)
    {
        auto *entry = find(id);
        if (entry == nullptr)
            return false;
        copiedNorm_ = entry->parameter.convertTo0to1(entry->effectiveValue());
        hasCopiedNorm_ = true;
        return true;
    }

    bool pasteParamValue(juce::StringRef id)
    {
        if (!hasCopiedNorm_)
            return false;
        auto *entry = find(id);
        if (entry == nullptr)
            return false;
        setNormalizedParam(*entry, copiedNorm_);
        return true;
    }

    juce::String formattedValueText(juce::StringRef id) const
    {
        const auto *entry = find(id);
        if (entry == nullptr)
            return {};
        const float norm = entry->parameter.convertTo0to1(entry->effectiveValue());
        return entry->parameter.getText(norm, 64);
    }

    bool applyTextValue(juce::StringRef id, const juce::String &rawText)
    {
        auto *e = find(id);
        if (e == nullptr)
            return false;
        const auto txt = rawText.trim();
        if (txt.isEmpty())
            return false;
        const float norm = e->parameter.getValueForText(txt);
        if (!std::isfinite(norm))
            return false;
        setNormalizedParam(*e, std::clamp(norm, 0.0f, 1.0f));
        return true;
    }

    void promptDirectValueEntry(juce::String id, juce::Component &anchor)
    {
        auto *entry = find(id);
        if (entry == nullptr)
            return;
        const auto curText = formattedValueText(id);
        auto *aw = new juce::AlertWindow("Enter Value: " + entry->parameter.getName(64),
                                         "Current: " + curText,
                                         juce::MessageBoxIconType::NoIcon, &anchor);
        aw->addTextEditor("val", curText, "Value:");
        aw->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
        aw->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        aw->enterModalState(true,
            juce::ModalCallbackFunction::create([this, paramId = std::move(id),
                                                 safeAw = juce::Component::SafePointer<juce::AlertWindow>(aw),
                                                 safe = juce::Component::SafePointer<juce::Component>(&anchor)](int res) {
                if (res != 1 || safe == nullptr || safeAw == nullptr)
                    return;
                applyTextValue(paramId, safeAw->getTextEditorContents("val"));
            }),
            true);
    }

    void showMenu(juce::String id, juce::Component &anchor,
                  juce::Rectangle<int> targetScreenArea = {})
    {
        juce::PopupMenu menu;
        addLockMenuItem(menu, id, 1);

        const bool learning = isLearning(id);
        const int assigned = assignment(id);
        menu.addItem(6, learning ? "Cancel MIDI Learn" : "MIDI Learn", true, learning);
        if (assigned >= 0)
            menu.addItem(7, "MIDI Unlearn (CC " + juce::String(assigned) + ")");

        juce::PopupMenu ccSub;
        addMenuItems(ccSub, id, 10000);
        menu.addSubMenu("CC Assignment", ccSub);

        juce::PopupMenu valSub;
        std::vector<float> vals;
        addValueMenuItems(valSub, id, vals, 20000);
        menu.addSubMenu("Value", valSub);

        if (onAssignMacro) {
            const int curMacro = getAssignedMacroIndex ? getAssignedMacroIndex(id) : -1;
            juce::PopupMenu macSub;
            macSub.addItem(30000, "Unassigned", true, curMacro < 0);
            macSub.addSeparator();
            for (int m = 0; m < 8; ++m)
                macSub.addItem(30001 + m, "Macro " + juce::String(m + 1), true, curMacro == m);
            menu.addSubMenu("Assign Macro", macSub);
        }

        menu.addSeparator();
        menu.addItem(2, "Reset to Default");
        menu.addItem(3, "Enter Value...");
        menu.addItem(4, "Copy Value");
        menu.addItem(5, "Paste Value", hasCopiedNorm_);

        auto opts = juce::PopupMenu::Options().withTargetComponent(&anchor);
        if (!targetScreenArea.isEmpty())
            opts = opts.withTargetScreenArea(targetScreenArea);

        menu.showMenuAsync(opts,
            [this, parameterId = std::move(id), values = std::move(vals),
             safe = juce::Component::SafePointer<juce::Component>(&anchor)](int selection) {
                if (safe == nullptr || selection == 0)
                    return;
                if (applyLockMenuItem(parameterId, selection, 1))
                    return;
                if (selection == 6) {
                    if (isLearning(parameterId)) { cancelLearn(); return; }
                    startLearn(parameterId, safe.getComponent());
                    return;
                }
                if (selection == 7) {
                    if (assignment(parameterId) != -1) {
                        assignCc(parameterId, -1);
                        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
                    }
                    return;
                }
                if (selection == 2) { resetParamToDefault(parameterId); return; }
                if (selection == 3) { promptDirectValueEntry(parameterId, *safe); return; }
                if (selection == 4) { copyParamValue(parameterId); return; }
                if (selection == 5) { pasteParamValue(parameterId); return; }
                if (selection >= 30000 && selection <= 30008 && onAssignMacro) {
                    onAssignMacro(parameterId, selection - 30001);
                    return;
                }
                if (!applyMenuItem(parameterId, selection, 10000, safe.getComponent()))
                    applyValueMenuItem(parameterId, selection, values, 20000);
            });
    }

    void showMenu(std::vector<juce::String> ids, juce::Component &anchor)
    {
        if (ids.empty())
            return;
        if (ids.size() == 1) {
            showMenu(std::move(ids.front()), anchor);
            return;
        }
        juce::PopupMenu menu;
        juce::PopupMenu lockSub;
        juce::PopupMenu learnSub;
        juce::PopupMenu unlearnSub;
        juce::PopupMenu ccSub;
        juce::PopupMenu valSub;
        std::vector<std::vector<float>> valueItems(ids.size());
        for (size_t i = 0; i < ids.size(); ++i) {
            const auto *entry = find(ids[i]);
            if (entry == nullptr)
                continue;
            const auto name = entry->parameter.getName(64);
            lockSub.addItem(static_cast<int>(i) + 1, name, true, isLocked(ids[i]));
            learnSub.addItem(1000 + static_cast<int>(i), name, true, isLearning(ids[i]));
            if (const int cc = assignment(ids[i]); cc >= 0)
                unlearnSub.addItem(2000 + static_cast<int>(i), name + " (CC " + juce::String(cc) + ")");
            juce::PopupMenu ccParam;
            addMenuItems(ccParam, ids[i], 10001 + static_cast<int>(i) * 130);
            ccSub.addSubMenu(name, ccParam);
            juce::PopupMenu valParam;
            addValueMenuItems(valParam, ids[i], valueItems[i], 20000 + static_cast<int>(i) * 100);
            valSub.addSubMenu(name, valParam);
        }
        menu.addSubMenu("Lock Param", lockSub);
        menu.addSubMenu("MIDI Learn", learnSub);
        if (unlearnSub.getNumItems() > 0)
            menu.addSubMenu("MIDI Unlearn", unlearnSub);
        menu.addSubMenu("CC Assignment", ccSub);
        menu.addSubMenu("Value", valSub);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
            [this, paramIds = std::move(ids), values = std::move(valueItems),
             safe = juce::Component::SafePointer<juce::Component>(&anchor)](int selection) {
                if (safe == nullptr || selection <= 0)
                    return;
                if (selection >= 20000) {
                    const auto idx = static_cast<size_t>((selection - 20000) / 100);
                    if (idx < paramIds.size())
                        applyValueMenuItem(paramIds[idx], selection, values[idx], 20000 + static_cast<int>(idx) * 100);
                    return;
                }
                if (selection >= 10000) {
                    const auto idx = static_cast<size_t>((selection - 10000) / 130);
                    if (idx < paramIds.size())
                        applyMenuItem(paramIds[idx], selection, 10001 + static_cast<int>(idx) * 130, safe.getComponent());
                    return;
                }
                if (selection >= 2000) {
                    const auto idx = static_cast<size_t>(selection - 2000);
                    if (idx < paramIds.size() && assignment(paramIds[idx]) != -1) {
                        assignCc(paramIds[idx], -1);
                        processor_.updateHostDisplay(juce::AudioProcessor::ChangeDetails{}.withNonParameterStateChanged(true));
                    }
                    return;
                }
                if (selection >= 1000) {
                    const auto idx = static_cast<size_t>(selection - 1000);
                    if (idx < paramIds.size()) {
                        if (isLearning(paramIds[idx])) { cancelLearn(); return; }
                        startLearn(paramIds[idx], safe.getComponent());
                    }
                    return;
                }
                const auto idx = static_cast<size_t>(selection - 1);
                if (idx < paramIds.size())
                    applyLockMenuItem(paramIds[idx], 1, 1);
            });
    }

    void showAllParametersMenu(juce::Component &anchor)
    {
        juce::PopupMenu menu;
        int option = 1;
        for (const auto &entry : entries_) {
            auto label = entry->parameter.getName(128);
            if (isLearning(entry->parameter.paramID))
                label += " (LEARNING...)";
            else if (const int cc = entry->binding.load().cc; cc >= 0)
                label += " (CC " + juce::String(cc) + ")";
            menu.addItem(option++, label);
        }
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&anchor),
            [this, safe = juce::Component::SafePointer<juce::Component>(&anchor)](int selection) {
                if (safe != nullptr && selection > 0 && selection <= static_cast<int>(entries_.size()))
                    showMenu(entries_[static_cast<size_t>(selection - 1)]->parameter.paramID, *safe);
            });
    }

private:
    static constexpr float kUnsetValue = std::numeric_limits<float>::quiet_NaN();

    struct Binding
    {
        int cc = -1;
        float value = kUnsetValue;
    };

    struct CcRange
    {
        float minNorm = 0.0f;
        float maxNorm = 1.0f;
        float curve = 0.0f;
        bool invert = false;
    };

    static_assert(std::atomic<Binding>::is_always_lock_free);

    struct Entry final : juce::AudioProcessorParameter::Listener
    {
        Entry(juce::RangedAudioParameter &param, const std::atomic<float> &host, MidiCcMapping *parent = nullptr)
            : parameter(param), raw(host), owner(parent)
        {
            parameter.addListener(this);
        }
        ~Entry() override { parameter.removeListener(this); }

        void parameterValueChanged(int, float) override { clearOverride(); }
        void parameterGestureChanged(int, bool starting) override
        {
            if (starting && clearOverride() && owner != nullptr && owner->onParamApplied)
                owner->onParamApplied(parameter.paramID, raw.load(std::memory_order_relaxed));
        }

        bool clearOverride() noexcept
        {
            auto previous = binding.load();
            bool hadOverride = false;
            while (std::isfinite(previous.value)) {
                hadOverride = true;
                if (binding.compare_exchange_weak(previous, {previous.cc, kUnsetValue}))
                    return true;
            }
            return hadOverride;
        }

        float effectiveValue() const noexcept
        {
            const float value = binding.load().value;
            return std::isfinite(value) ? value : raw.load();
        }

        juce::RangedAudioParameter &parameter;
        const std::atomic<float> &raw;
        MidiCcMapping *owner = nullptr;
        std::atomic<Binding> binding{Binding{}};
        std::atomic<CcRange> range{CcRange{}};
        std::atomic<bool> locked{false};
        std::atomic<bool> overrideDirty{false};
    };

    void setNormalizedParam(Entry &entry, float norm01)
    {
        const float clamped = std::clamp(norm01, 0.0f, 1.0f);
        entry.clearOverride();
        entry.parameter.beginChangeGesture();
        entry.parameter.setValueNotifyingHost(clamped);
        entry.parameter.endChangeGesture();
        if (onParamApplied)
            onParamApplied(entry.parameter.paramID, entry.parameter.convertFrom0to1(clamped));
    }

    void rebuildMappedMask() noexcept
    {
        std::uint64_t lo = 0;
        std::uint64_t hi = 0;
        for (const auto &entry : entries_) {
            const int cc = entry->binding.load(std::memory_order_relaxed).cc;
            if (cc >= 0 && cc < 64) {
                lo |= (1ULL << cc);
                continue;
            }
            if (cc >= 64 && cc < 128)
                hi |= (1ULL << (cc - 64));
        }
        mappedCcLo_.store(lo, std::memory_order_relaxed);
        mappedCcHi_.store(hi, std::memory_order_relaxed);
    }

    void markMappedBit(int cc) noexcept
    {
        if (cc >= 0 && cc < 64) {
            mappedCcLo_.fetch_or(1ULL << cc, std::memory_order_release);
            return;
        }
        if (cc >= 64 && cc < 128)
            mappedCcHi_.fetch_or(1ULL << (cc - 64), std::memory_order_release);
    }

    Entry *find(juce::StringRef id) const noexcept
    {
        const auto found = byId_.find(id);
        return found != byId_.end() ? found->second : nullptr;
    }

    class LearnBanner final : public juce::Component,
                              private juce::ComponentListener,
                              private juce::KeyListener,
                              private juce::Timer
    {
    public:
        explicit LearnBanner(MidiCcMapping &owner) : owner_(owner)
        {
            setInterceptsMouseClicks(true, false);
            setWantsKeyboardFocus(false);
            setAlwaysOnTop(true);
        }
        ~LearnBanner() override { stopTimer(); detach(); }

        void attach(juce::Component *anchor)
        {
            if (!juce::MessageManager::existsAndIsCurrentThread()) return;
            auto *editor = resolveEditor(anchor);
            if (editor != nullptr) {
                if (editor_ != editor) {
                    detach();
                    editor_ = editor;
                    editor_->addAndMakeVisible(this);
                    editor_->addComponentListener(this);
                    editor_->addKeyListener(this);
                }
                confirmedTicks_ = 0;
                learnedText_.clear();
                setVisible(true);
                toFront(false);
                updateLayout();
                repaint();
            }
            if (!isTimerRunning()) startTimer(40);
        }

        void dismiss()
        {
            stopTimer();
            confirmedTicks_ = 0;
            learnedText_.clear();
            detach();
        }

        void paint(juce::Graphics &g) override
        {
            const auto bounds = getLocalBounds().toFloat().reduced(1.0f);
            const bool confirmed = confirmedTicks_ > 0;
            const auto bg = confirmed ? juce::Colour(0xe8122b24) : juce::Colour(0xe8241d12);
            const auto border = confirmed ? juce::Colour(0xff3ee09c) : juce::Colour(0xffffb347);
            const auto textCol = confirmed ? juce::Colour(0xffc9ffe8) : juce::Colour(0xfffff0d4);
            g.setColour(bg);
            g.fillRoundedRectangle(bounds, 12.0f);
            g.setColour(border);
            g.drawRoundedRectangle(bounds, 12.0f, 1.5f);
            const float pulse = confirmed ? 1.0f : (0.55f + 0.45f * std::sin(static_cast<float>(pulseTick_) * 0.35f));
            g.setColour(border.withAlpha(pulse));
            g.fillEllipse(10.0f, bounds.getCentreY() - 4.0f, 8.0f, 8.0f);
            g.setColour(textCol);
            g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
            const auto activeName = owner_.learningDisplayName();
            const auto display = activeName.isNotEmpty() ? activeName : juce::String("Parameter");
            const auto label = confirmed
                ? learnedText_
                : ("MIDI LEARN: " + display + " - move any MIDI CC (Esc or click to cancel)");
            g.drawText(label, getLocalBounds().withTrimmedLeft(24).withTrimmedRight(12),
                       juce::Justification::centredLeft, true);
        }

        void mouseDown(const juce::MouseEvent &) override
        {
            if (owner_.isLearning()) { owner_.cancelLearn(); return; }
            dismiss();
        }

    private:
        static juce::Component *resolveEditor(juce::Component *anchor)
        {
            if (anchor == nullptr) return nullptr;
            if (auto *ed = dynamic_cast<juce::AudioProcessorEditor *>(anchor)) return ed;
            return anchor->findParentComponentOfClass<juce::AudioProcessorEditor>();
        }
        void updateLayout()
        {
            if (editor_ == nullptr) return;
            const int maxW = std::max(160, editor_->getWidth() - 24);
            const int w = std::min(maxW, 470);
            const int x = (editor_->getWidth() - w) / 2;
            const int y = editor_->getHeight() > 120 ? 36 : 6;
            setBounds(x, y, w, 26);
        }
        void detach()
        {
            if (editor_ == nullptr) return;
            editor_->removeKeyListener(this);
            editor_->removeComponentListener(this);
            editor_->removeChildComponent(this);
            editor_ = nullptr;
        }
        using juce::Component::keyPressed;
        bool keyPressed(const juce::KeyPress &key, juce::Component *) override
        {
            if (key != juce::KeyPress::escapeKey || !owner_.isLearning()) return false;
            owner_.cancelLearn();
            return true;
        }
        void componentMovedOrResized(juce::Component &, bool, bool wasResized) override
        {
            if (wasResized) updateLayout();
        }
        void componentBeingDeleted(juce::Component &) override
        {
            detach();
            if (!owner_.isLearning()) stopTimer();
        }
        void timerCallback() override
        {
            juce::String learnedName;
            int learnedCc = -1;
            if (owner_.consumeLearned(learnedName, learnedCc)) {
                if (editor_ != nullptr) {
                    const auto display = learnedName.isNotEmpty() ? learnedName : juce::String("Parameter");
                    learnedText_ = "MIDI LEARNED: " + display + " -> CC " + juce::String(learnedCc);
                    confirmedTicks_ = 35;
                    updateLayout();
                    repaint();
                    editor_->repaint();
                    return;
                }
                stopTimer();
                return;
            }
            if (confirmedTicks_ > 0) {
                if (--confirmedTicks_ == 0) dismiss();
                return;
            }
            if (!owner_.isLearning()) { dismiss(); return; }
            ++pulseTick_;
            if (editor_ != nullptr) repaint();
        }

        MidiCcMapping &owner_;
        juce::Component::SafePointer<juce::Component> editor_;
        juce::String learnedText_;
        int confirmedTicks_ = 0;
        int pulseTick_ = 0;
    };

    void ensureLearnBanner(juce::Component *anchor)
    {
        if (!juce::MessageManager::existsAndIsCurrentThread()) return;
        if (learnBanner_ == nullptr) learnBanner_ = std::make_unique<LearnBanner>(*this);
        learnBanner_->attach(anchor);
    }

    juce::AudioProcessor &processor_;
    std::atomic<std::uint32_t> revision_{0};
    std::atomic<std::uint64_t> mappedCcLo_{0};
    std::atomic<std::uint64_t> mappedCcHi_{0};
    std::atomic<int> learnIndex_{-1};
    std::atomic<int> lastLearnedIndex_{-1};
    std::atomic<int> lastLearnedCc_{-1};
    std::atomic<bool> learnHostDirty_{false};
    float copiedNorm_ = 0.0f;
    bool hasCopiedNorm_ = false;
    std::vector<std::unique_ptr<Entry>> entries_;
    std::map<juce::String, Entry *, std::less<>> byId_;
    std::unordered_map<const std::atomic<float> *, Entry *> byRaw_;
    std::unique_ptr<LearnBanner> learnBanner_;
};
