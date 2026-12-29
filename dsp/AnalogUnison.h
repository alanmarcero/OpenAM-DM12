/* SPDX-License-Identifier: MPL-2.0 */
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace openam_unison
{
struct Settings {
    int model = 1; // Classic, Analog tight, Analog full
    float vintage = 1.0f;
    float body = 1.0f;

    float detune(int slot, int count) const
    {
        const float scale = model == 1 ? 0.6f : 1.0f;
        if (count <= 2)
            return scale * (slot == 0 ? -0.32f : 0.68f);
        const int step = (slot & 1) ? slot : -slot;
        return scale * static_cast<float>(step) / static_cast<float>(count - 1);
    }
};

// Keep the native per-sample interpolation, but give a held voice 5 ms
// to reach its new pan and level after a model or stack-size change.
struct Transition {
    int count = 0;
    float remaining = 0.0f;

    float advance(int activeCount, float dt, bool fresh)
    {
        if (count != activeCount) {
            remaining = 0.005f;
            count = activeCount;
        }
        if (fresh || remaining <= dt) {
            remaining = 0.0f;
            return 1.0f;
        }
        const float fraction = dt / remaining;
        remaining -= dt;
        return fraction;
    }
};

// Keep the root in the middle for 3+ voices, and oppose L/R at equal 0.500 mean
// pan^2 power for 2-voice stacks while Body keeps the fundamental centered.
inline float pan(int slot, int count)
{
    if (count == 2)
        return slot == 0 ? -0.70710678f : 0.70710678f;
    const int pairs = (count - 1) / 2;
    if (slot == 0 || slot > pairs * 2)
        return 0.0f;
    const int pair = (slot + 1) / 2;
    const float width = std::sqrt(static_cast<float>(pair) / static_cast<float>(pairs));
    return ((slot ^ pair) & 1) ? width : -width;
}

// Limit the total side amplitude at full Body. Seven sides can add
// coherently even when each has little power on its own.
inline float centerShare(float count, float body)
{
    const float sides = count - 1.0f;
    const float maximum = std::max(0.965f, sides / (sides + 0.35f * 0.35f));
    return (1.0f - body) / count + body * maximum;
}

// Each lane is a permanent trim on one physical voice, independent of note allocation.
inline float trim(uint32_t card, uint32_t lane)
{
    uint32_t x = (card + 1u) * 0x9e3779b9u + (lane + 1u) * 0x85ebca6bu;
    x = (x ^ (x >> 16)) * 0x7feb352du;
    x = (x ^ (x >> 15)) * 0x846ca68bu;
    x ^= x >> 16;
    return static_cast<float>(x >> 8) * (1.0f / 8388608.0f) - 1.0f;
}

struct SumStage {
    float drive = 0.0f;

    void process(float &left, float &right, bool active, float rate)
    {
        if (!active && drive <= 0.0f)
            return;
        const float step = 0.18f / (0.005f * rate);
        drive = std::clamp(drive + (active ? step : -step), 0.0f, 0.18f);
        left /= std::sqrt(1.0f + drive * left * left);
        right /= std::sqrt(1.0f + drive * right * right);
    }
};

// A slow independent trajectory for each oscillator. Index it by elapsed
// audio time so it keeps moving even while the voice is asleep.
inline float wander(uint32_t card, double seconds)
{
    const double phase = seconds * (0.65 + 0.20 * trim(card, 16)) + 0.5 * (1.0 + trim(card, 17));
    const auto epoch = static_cast<uint32_t>(phase);
    const float t = static_cast<float>(phase - static_cast<double>(epoch));
    const float a = trim(card, 18u + epoch);
    const float b = trim(card, 19u + epoch);
    return a + t * t * (3.0f - 2.0f * t) * (b - a);
}

// Test at most eight assignments of tuning roles to cards using normalized
// complex fundamental phasors. Keep the first healthy attack without phase jumps.
template <int Capacity>
void chooseSlotsPhasors(int (&slots)[Capacity], const float *px, const float *py, int count,
                        float hz, float cents, const Settings &settings, uint32_t seed)
{
    if (count < 2)
        return;
    int order[Capacity];
    float rotX[3][Capacity], rotY[3][Capacity];
    constexpr float kTimes[3] = {0.010f, 0.045f, 0.085f};
    for (int i = 0; i < count; ++i) {
        order[i] = i;
        const float turns = hz * (std::exp2(settings.detune(i, count) * cents / 1200.0f) - 1.0f);
        for (int ti = 0; ti < 3; ++ti) {
            const float ang = 6.28318531f * kTimes[ti] * turns;
            rotX[ti][i] = std::cos(ang);
            rotY[ti][i] = std::sin(ang);
        }
    }
    const float share = centerShare(static_cast<float>(count), settings.body);
    const float center = std::sqrt(share);
    const float side = std::sqrt((1.0f - share) / static_cast<float>(count - 1));
    float best = 1e6f;
    for (int attempt = 0; attempt < 8; ++attempt) {
        float sum = 0.0f, penalty = 0.0f;
        for (int ti = 0; ti < 3; ++ti) {
            float x = 0.0f, y = 0.0f;
            for (int i = 0; i < count; ++i) {
                const int role = order[i];
                const float w = role == 0 ? center : side;
                x += w * (px[i] * rotX[ti][role] - py[i] * rotY[ti][role]);
                y += w * (px[i] * rotY[ti][role] + py[i] * rotX[ti][role]);
            }
            const float power = x * x + y * y;
            penalty += std::max(0.0f, 0.25f - power);
            sum += power;
        }
        penalty += std::max(0.0f, 1.68f - sum) + std::max(0.0f, sum - 6.0f);
        if (penalty < best) {
            std::copy_n(order, count, slots);
            best = penalty;
        }
        if (best == 0.0f)
            return;
        for (int i = count - 1; i > 0; --i) {
            seed = seed * 1664525u + 1013904223u;
            std::swap(order[i], order[(seed >> 8) % static_cast<uint32_t>(i + 1)]);
        }
    }
}

template <int Capacity>
void chooseSlots(int (&slots)[Capacity], const float *phases, int count, float hz,
                 float cents, const Settings &settings, uint32_t seed)
{
    float px[Capacity], py[Capacity];
    for (int i = 0; i < count; ++i) {
        const float a = 6.28318531f * phases[i];
        px[i] = std::cos(a);
        py[i] = std::sin(a);
    }
    chooseSlotsPhasors(slots, px, py, count, hz, cents, settings, seed);
}

// Track both fundamentals when OSC 2 forms a sub-octave or harmonic interval,
// keep full Body when OSC 1 and OSC 2 are clock-locked at unison, and moderate
// Body only when OSC 1 and OSC 2 beat rapidly against each other inside a card.
struct Focus {
    bool useSecond;
    bool useDual;
    float amount;

    static Focus forPair(float p1, float p2, float a1, float a2, float body)
    {
        const float loud = std::max(a1, a2);
        if (loud < 1e-5f || body <= 0.0f)
            return {false, false, 0.0f};
        const float ratio = std::min(a1, a2) / loud;
        const float diff = std::fabs(p2 - p1);
        if (diff >= 4.5f && ratio > 0.15f)
            return {false, true, body};
        if (diff < 0.03f || ratio < 0.15f)
            return {a2 > a1, false, body};
        const float mix = std::clamp(1.25f - 0.70f * ratio, 0.55f, 1.0f);
        return {a2 > a1, false, body * mix};
    }
};

// Distribute just the fundamental (and optional sub/interval second fundamental)
// differently. With 1/sqrt(N) voice gain the sum of squared weights stays one.
struct Body {
    float band = 0.0f, low = 0.0f, subBand = 0.0f, subLow = 0.0f;
    float k = 0.0f, ks = 0.0f, m = 0.0f, ms = 0.0f, inv = 0.0f;
    float gain = 0.0f, target = 0.0f, step = 0.0f;
    float lastMainCps = -1.0f, lastSecondCps = -1.0f;
    int lastSlot = -1, lastCount = -1;
    float lastAmount = -1.0f, lastSlew = -1.0f;

    void reset() noexcept
    {
        *this = Body{};
    }

    void tune(float mainCyclesPerSample, float secondCyclesPerSample,
              int slot, int count, float amount, float smoothing)
    {
        if (slot != lastSlot || count != lastCount || amount != lastAmount || smoothing != lastSlew) {
            const float n = static_cast<float>(count);
            float next = 0.0f;
            if (amount > 0.0f && count > 1) {
                const float power = n * centerShare(n, amount);
                const float weight = slot == 0 ? power : (n - power) / (n - 1.0f);
                next = std::sqrt(weight) - 1.0f;
            }
            target = next;
            step = smoothing;
            lastSlot = slot;
            lastCount = count;
            lastAmount = amount;
            lastSlew = smoothing;
        }
        if (smoothing >= 1.0f)
            gain = target;
        if (mainCyclesPerSample == lastMainCps && secondCyclesPerSample == lastSecondCps) {
            if (secondCyclesPerSample <= 0.0f)
                subBand = subLow = 0.0f;
            return;
        }
        lastMainCps = mainCyclesPerSample;
        lastSecondCps = secondCyclesPerSample;
        const float w = 3.14159265f * std::clamp(mainCyclesPerSample, 0.00005f, 0.44f);
        k = std::tan(w);
        m = 1.0f / (1.0f + k * k);
        if (secondCyclesPerSample > 0.0f) {
            ks = std::tan(3.14159265f * std::clamp(secondCyclesPerSample, 0.00005f, 0.44f));
            ms = 1.0f / (1.0f + ks * ks);
            inv = 1.0f / (2.0f + k * m + ks * ms);
        } else {
            ks = 0.0f;
            ms = 1.0f;
            subBand = subLow = 0.0f;
            inv = 1.0f / (2.0f + k * m);
        }
    }

    // Coupled trapezoidal integrators, Q=2. Returns upper harmonics hp and outputs
    // weighted fundamental lowWeighted so stereo spread never lopsides 2-voice bass.
    float processSplit(float x, float &lowWeighted)
    {
        gain += step * (target - gain);
        const float a = (band - k * low) * m;
        if (ks == 0.0f) {
            const float hp = (2.0f * x - a) * inv;
            const float bp = a + k * m * hp;
            band = 2.0f * bp - band;
            low += 2.0f * k * bp;
            lowWeighted = (1.0f + gain) * (x - hp);
            return hp;
        }
        const float b = (subBand - ks * subLow) * ms;
        const float hp = (2.0f * x - a - b) * inv;
        const float bp = a + k * m * hp;
        const float sb = b + ks * ms * hp;
        band = 2.0f * bp - band;
        low += 2.0f * k * bp;
        subBand = 2.0f * sb - subBand;
        subLow += 2.0f * ks * sb;
        lowWeighted = (1.0f + gain) * (x - hp);
        return hp;
    }

    float process(float x)
    {
        float lowWeighted = 0.0f;
        return processSplit(x, lowWeighted) + lowWeighted;
    }
};
} // namespace openam_unison
