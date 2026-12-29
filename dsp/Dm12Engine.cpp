/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Engine.h"

#include <algorithm>
#include <cmath>
#include <cstring>

#if !defined(DM12_HAS_SSE2)
#if defined(__SSE2__) || defined(_M_X64) || (defined(_M_IX86_FP) && _M_IX86_FP >= 2)
#define DM12_HAS_SSE2 1
#else
#define DM12_HAS_SSE2 0
#endif
#endif
#if DM12_HAS_SSE2
#include <emmintrin.h>
#endif

namespace dm12 {

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kTwoPi = 6.28318530717958647692f;
constexpr float kSqrt2 = 1.41421356237309504880f;
constexpr int kCtrlRateStride = 8; // Mod matrix & envelope/LFO control stride
constexpr float kOtaVt = 1.8f;
constexpr float kInvOtaVt = 1.0f / kOtaVt;
constexpr float kVcaHeadroom = 2.0f;
constexpr float kInvVcaHeadroom = 1.0f / kVcaHeadroom;
constexpr float kBassBoostGain = 2.9810717f; // 10^(12/20) - 1 (+12 dB low shelf)
constexpr double kNoiseRollOffHz = 30.0;     // Pink-noise low-frequency roll-off. Manual 8.3.10 gives no corner frequency.
constexpr float kNoiseGain = 0.309f;         // Keeps the 20 Hz..20 kHz noise RMS of the old pink/white mix.
constexpr float kVcfMinHz = 50.0f;           // DeepMind 12 manual: VCF 50 Hz .. 20 kHz
constexpr float kVcfSpanOct = 8.64385619f;   // log2(20000 / 50)
constexpr float kVcfKybdPivotNote = 36.0f;   // C2 hardware DCO/VCF tracking pivot (matches OpenAM-01)

inline uint32_t xorshift32(uint32_t &state) noexcept
{
    uint32_t x = state ? state : 0x6D2B79F5u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
}

inline float randBipolar(uint32_t &state) noexcept
{
    const uint32_t r = xorshift32(state);
    return static_cast<float>(static_cast<int32_t>(r)) * (1.0f / 2147483648.0f);
}

inline float fastExp2f(float x) noexcept
{
    const float xc = std::clamp(x, -126.0f, 126.0f);
    const int32_t ni = static_cast<int32_t>(xc + 126.5f) - 126;
    const float f = xc - static_cast<float>(ni);
    const float p = 1.0f + f * (0.69314721f + f * (0.24022243f
                  + f * (0.055503274f + f * (0.009671460f + f * 0.0013400289f))));
    const uint32_t bits = static_cast<uint32_t>(ni + 127) << 23;
    float scale;
    std::memcpy(&scale, &bits, sizeof(scale));
    return p * scale;
}

inline float fastTanh(float x) noexcept
{
    if (x >= 3.0f) return 1.0f;
    if (x <= -3.0f) return -1.0f;
    const float x2 = x * x;
    return std::clamp(x * (27.0f + x2) / (27.0f + 9.0f * x2), -1.0f, 1.0f);
}

inline float flushDenormal(float x) noexcept
{
    return (std::abs(x) < 1e-24f) ? 0.0f : x;
}

inline float wrapUnit(float phase) noexcept
{
    return phase - std::floor(phase);
}

inline float polyBlepInv(float t, float dt, float invDt) noexcept
{
    if (t < dt) {
        const float x = t * invDt;
        return x + x - x * x - 1.0f;
    }
    if (t > 1.0f - dt) {
        const float x = (t - 1.0f) * invDt;
        return x * x + x + x + 1.0f;
    }
    return 0.0f;
}

#if DM12_HAS_SSE2
inline __m128 rcpNr4(__m128 den) noexcept
{
    const __m128 r0 = _mm_rcp_ps(den);
    return _mm_mul_ps(r0, _mm_sub_ps(_mm_set1_ps(2.0f), _mm_mul_ps(den, r0)));
}

inline __m128 fastTanh4(__m128 x) noexcept
{
    const __m128 signMask = _mm_set1_ps(-0.0f);
    const __m128 kThree = _mm_set1_ps(3.0f);
    const __m128 kOne = _mm_set1_ps(1.0f);
    const __m128 absX = _mm_andnot_ps(signMask, x);
    const __m128 satMask = _mm_cmpge_ps(absX, kThree);
    const __m128 signOne = _mm_or_ps(_mm_and_ps(signMask, x), kOne);
    if (_mm_movemask_ps(satMask) == 0xF) {
        return signOne;
    }
    const __m128 xc = _mm_max_ps(_mm_set1_ps(-3.0f), _mm_min_ps(kThree, x));
    const __m128 x2 = _mm_mul_ps(xc, xc);
    const __m128 num = _mm_mul_ps(xc, _mm_add_ps(_mm_set1_ps(27.0f), x2));
    const __m128 den = _mm_add_ps(_mm_set1_ps(27.0f), _mm_mul_ps(_mm_set1_ps(9.0f), x2));
    __m128 y = _mm_mul_ps(num, rcpNr4(den));
    y = _mm_max_ps(_mm_set1_ps(-1.0f), _mm_min_ps(kOne, y));
    return _mm_or_ps(_mm_and_ps(satMask, signOne), _mm_andnot_ps(satMask, y));
}

// Solves w + c * fastTanh(w) = b (c >= 0) and returns fastTanh(w*) with 0 divps.
inline __m128 solveTanhImplicit4(__m128 b, __m128 c, __m128 inv1PlusC) noexcept
{
    const __m128 signMask = _mm_set1_ps(-0.0f);
    const __m128 kThree = _mm_set1_ps(3.0f);
    const __m128 kNegThree = _mm_set1_ps(-3.0f);
    const __m128 kNine = _mm_set1_ps(9.0f);
    const __m128 k27 = _mm_set1_ps(27.0f);
    const __m128 kOne = _mm_set1_ps(1.0f);

    const __m128 absB = _mm_andnot_ps(signMask, b);
    const __m128 satMask = _mm_cmpge_ps(absB, _mm_add_ps(kThree, c));
    const __m128 signOne = _mm_or_ps(_mm_and_ps(signMask, b), kOne);
    if (_mm_movemask_ps(satMask) == 0xF) {
        return signOne;
    }

    __m128 w = _mm_max_ps(kNegThree, _mm_min_ps(kThree, _mm_mul_ps(b, inv1PlusC)));

    for (int iter = 0; iter < 2; ++iter) {
        const __m128 w2 = _mm_mul_ps(w, w);
        const __m128 s = _mm_add_ps(kThree, w2);
        const __m128 t = _mm_mul_ps(kNine, s);
        const __m128 inner = _mm_add_ps(_mm_mul_ps(_mm_sub_ps(w, b), t),
                                        _mm_mul_ps(_mm_mul_ps(c, w), _mm_add_ps(k27, w2)));
        const __m128 num = _mm_mul_ps(s, inner);
        const __m128 nineMinusW2 = _mm_sub_ps(kNine, w2);
        const __m128 den = _mm_add_ps(_mm_mul_ps(s, t),
                                      _mm_mul_ps(c, _mm_mul_ps(nineMinusW2, nineMinusW2)));
        const __m128 dw = _mm_mul_ps(num, rcpNr4(den));
        w = _mm_max_ps(kNegThree, _mm_min_ps(kThree, _mm_sub_ps(w, dw)));
    }

    const __m128 w2 = _mm_mul_ps(w, w);
    const __m128 thNum = _mm_mul_ps(w, _mm_add_ps(k27, w2));
    const __m128 thDen = _mm_add_ps(k27, _mm_mul_ps(kNine, w2));
    __m128 th = _mm_mul_ps(thNum, rcpNr4(thDen));
    th = _mm_max_ps(_mm_set1_ps(-1.0f), _mm_min_ps(kOne, th));
    return _mm_or_ps(_mm_and_ps(satMask, signOne), _mm_andnot_ps(satMask, th));
}

inline __m128 solveOtaStage4(__m128 x, __m128 &state, __m128 g, __m128 gVt, __m128 inv1PlusG) noexcept
{
    const __m128 d = _mm_mul_ps(_mm_sub_ps(x, state), _mm_set1_ps(kInvOtaVt));
    const __m128 th = solveTanhImplicit4(d, g, inv1PlusG);
    const __m128 v = _mm_mul_ps(gVt, th);
    const __m128 y = _mm_add_ps(state, v);
    state = _mm_add_ps(y, v);
    return y;
}
#else
inline float solveTanhImplicitScalar(float b, float c, float inv1PlusC) noexcept
{
    if (std::abs(b) >= 3.0f + c) {
        return std::copysign(1.0f, b);
    }
    float w = std::clamp(b * inv1PlusC, -3.0f, 3.0f);
    for (int iter = 0; iter < 2; ++iter) {
        const float w2 = w * w;
        const float s = 3.0f + w2;
        const float t = 9.0f * s;
        const float num = s * ((w - b) * t + c * w * (27.0f + w2));
        const float nm = 9.0f - w2;
        const float den = s * t + c * nm * nm;
        w = std::clamp(w - num / den, -3.0f, 3.0f);
    }
    const float w2 = w * w;
    return std::clamp(w * (27.0f + w2) / (27.0f + 9.0f * w2), -1.0f, 1.0f);
}

inline float solveOtaStageScalar(float x, float &state, float g, float gVt, float inv1PlusG) noexcept
{
    const float d = (x - state) * kInvOtaVt;
    const float v = gVt * solveTanhImplicitScalar(d, g, inv1PlusG);
    const float y = state + v;
    state = y + v;
    return y;
}
#endif

struct VoiceBatch {
    float oscRaw[kCtrlRateStride * 4][4];
    float noiseExc[kCtrlRateStride * 4][4];
    float startG[4], dG[4];
    float startSmallG[4], dg[4];
    float k4Eff[4];
    float y4Scale[4], y2Scale[4];
    float startPoleMix[4], dPoleMix[4];
    float startGL[4], dgL[4], startGR[4], dgR[4];
    float startGLoL[4], dgLoL[4], startGLoR[4], dgLoR[4];
    float s1[4], s2[4], s3[4], s4[4];
    float stealFade[4];
    float declickL[4], declickR[4];
    float lastSampleL[4], lastSampleR[4];
    float bodyGain[4], bodyTarget[4], bodyStep[4];
    float bodyBand[4], bodyLow[4], bodySubBand[4], bodySubLow[4];
    float bodyK[4], bodyKs[4], bodyM[4], bodyMs[4], bodyInv[4];
    float *dstL[4];
    float *dstR[4];
    int voiceIdx[4];
    bool filterBody[4];
    int count = 0;
    bool anyResonance = false;
    bool anyStealFade = false;
    bool anyFilterBody = false;
    bool allFilterBody = true;
    bool anyBodyDual = false;
    bool anyDeclick = false;

    void clear() noexcept
    {
        count = 0;
        anyResonance = false;
        anyStealFade = false;
        anyFilterBody = false;
        allFilterBody = true;
        anyBodyDual = false;
        anyDeclick = false;
    }
};

void processVoiceBatch(VoiceBatch &batch, int osChunk, float osInvSampleRate,
                       bool singleMainBus, float *mainBusL, float *mainBusR) noexcept
{
    const int cnt = batch.count;
    const float declickDecay = 1.0f - std::min(0.25f, osInvSampleRate * 950.0f);

#if DM12_HAS_SSE2
    for (int l = cnt; l < 4; ++l) {
        for (int n = 0; n < osChunk; ++n) {
            batch.oscRaw[n][l] = 0.0f;
            batch.noiseExc[n][l] = 0.0f;
        }
        batch.startG[l] = batch.dG[l] = 0.0f;
        batch.startSmallG[l] = batch.dg[l] = 0.0f;
        batch.k4Eff[l] = 0.0f;
        batch.y4Scale[l] = batch.y2Scale[l] = 0.0f;
        batch.startPoleMix[l] = batch.dPoleMix[l] = 0.0f;
        batch.startGL[l] = batch.dgL[l] = batch.startGR[l] = batch.dgR[l] = 0.0f;
        batch.startGLoL[l] = batch.dgLoL[l] = batch.startGLoR[l] = batch.dgLoR[l] = 0.0f;
        batch.s1[l] = batch.s2[l] = batch.s3[l] = batch.s4[l] = 0.0f;
        batch.stealFade[l] = 1.0f;
        batch.declickL[l] = batch.declickR[l] = 0.0f;
        batch.lastSampleL[l] = batch.lastSampleR[l] = 0.0f;
        batch.bodyGain[l] = batch.bodyTarget[l] = batch.bodyStep[l] = 0.0f;
        batch.bodyBand[l] = batch.bodyLow[l] = batch.bodySubBand[l] = batch.bodySubLow[l] = 0.0f;
        batch.bodyK[l] = batch.bodyKs[l] = batch.bodyM[l] = 0.0f;
        batch.bodyMs[l] = 1.0f;
        batch.bodyInv[l] = 0.5f;
        batch.filterBody[l] = batch.allFilterBody;
    }

    const __m128 kOne = _mm_set1_ps(1.0f);
    const __m128 signMask = _mm_set1_ps(-0.0f);
    __m128 curG = _mm_loadu_ps(batch.startG);
    const __m128 dG = _mm_loadu_ps(batch.dG);
    __m128 curSmallG = _mm_loadu_ps(batch.startSmallG);
    const __m128 dg = _mm_loadu_ps(batch.dg);
    const __m128 k4Eff = _mm_loadu_ps(batch.k4Eff);
    const __m128 y4Scale = _mm_loadu_ps(batch.y4Scale);
    const __m128 y2Scale = _mm_loadu_ps(batch.y2Scale);
    __m128 curPoleMix = _mm_loadu_ps(batch.startPoleMix);
    const __m128 dPoleMix = _mm_loadu_ps(batch.dPoleMix);
    __m128 curGL = _mm_loadu_ps(batch.startGL);
    const __m128 dgL = _mm_loadu_ps(batch.dgL);
    __m128 curGR = _mm_loadu_ps(batch.startGR);
    const __m128 dgR = _mm_loadu_ps(batch.dgR);
    __m128 curGLoL = _mm_loadu_ps(batch.startGLoL);
    const __m128 dgLoL = _mm_loadu_ps(batch.dgLoL);
    __m128 curGLoR = _mm_loadu_ps(batch.startGLoR);
    const __m128 dgLoR = _mm_loadu_ps(batch.dgLoR);

    __m128 s1 = _mm_loadu_ps(batch.s1);
    __m128 s2 = _mm_loadu_ps(batch.s2);
    __m128 s3 = _mm_loadu_ps(batch.s3);
    __m128 s4 = _mm_loadu_ps(batch.s4);
    __m128 stealFade = _mm_loadu_ps(batch.stealFade);
    const __m128 stealStep = _mm_set1_ps(osInvSampleRate * 500.0f);
    __m128 declickL = _mm_loadu_ps(batch.declickL);
    __m128 declickR = _mm_loadu_ps(batch.declickR);
    const __m128 declickDecayVec = _mm_set1_ps(declickDecay);
    __m128 lastOutL = _mm_setzero_ps();
    __m128 lastOutR = _mm_setzero_ps();

    __m128 bodyGain = _mm_loadu_ps(batch.bodyGain);
    const __m128 bodyTarget = _mm_loadu_ps(batch.bodyTarget);
    const __m128 bodyStep = _mm_loadu_ps(batch.bodyStep);
    __m128 bodyBand = _mm_loadu_ps(batch.bodyBand);
    __m128 bodyLow = _mm_loadu_ps(batch.bodyLow);
    __m128 bodySubBand = _mm_loadu_ps(batch.bodySubBand);
    __m128 bodySubLow = _mm_loadu_ps(batch.bodySubLow);
    const __m128 bodyK = _mm_loadu_ps(batch.bodyK);
    const __m128 bodyKs = _mm_loadu_ps(batch.bodyKs);
    const __m128 bodyM = _mm_loadu_ps(batch.bodyM);
    const __m128 bodyMs = _mm_loadu_ps(batch.bodyMs);
    const __m128 bodyInv = _mm_loadu_ps(batch.bodyInv);
    const __m128 bodyKM = _mm_mul_ps(bodyK, bodyM);
    const __m128 bodyTwoK = _mm_add_ps(bodyK, bodyK);
    const __m128 bodyKsMs = _mm_mul_ps(bodyKs, bodyMs);
    const __m128 bodyTwoKs = _mm_add_ps(bodyKs, bodyKs);

    float bodyMaskFloats[4];
    for (int l = 0; l < 4; ++l) {
        const uint32_t bits = batch.filterBody[l] ? 0xFFFFFFFFu : 0u;
        std::memcpy(&bodyMaskFloats[l], &bits, sizeof(float));
    }
    const __m128 bodyMask = _mm_loadu_ps(bodyMaskFloats);

    for (int n = 0; n < osChunk; ++n) {
        curG = _mm_add_ps(curG, dG);
        curSmallG = _mm_add_ps(curSmallG, dg);
        curPoleMix = _mm_add_ps(curPoleMix, dPoleMix);
        curGL = _mm_add_ps(curGL, dgL);
        curGR = _mm_add_ps(curGR, dgR);

        const __m128 oscMix = fastTanh4(_mm_loadu_ps(batch.oscRaw[n]));
        const __m128 mix = _mm_add_ps(oscMix, _mm_loadu_ps(batch.noiseExc[n]));
        const __m128 inv1PlusG = _mm_sub_ps(kOne, curG);

        __m128 u = mix;
        if (batch.anyResonance) {
            const __m128 G2 = _mm_mul_ps(curG, curG);
            const __m128 G3 = _mm_mul_ps(G2, curG);
            const __m128 G4 = _mm_mul_ps(G2, G2);
            const __m128 sSum = _mm_add_ps(
                _mm_add_ps(_mm_mul_ps(G3, s1), _mm_mul_ps(G2, s2)),
                _mm_add_ps(_mm_mul_ps(curG, s3), s4));
            const __m128 S = _mm_mul_ps(inv1PlusG, sSum);
            const __m128 b = _mm_add_ps(_mm_mul_ps(G4, mix), S);
            const __m128 c = _mm_mul_ps(k4Eff, G4);
            const __m128 inv1PlusC = rcpNr4(_mm_add_ps(kOne, c));
            const __m128 thY4 = solveTanhImplicit4(b, c, inv1PlusC);
            u = _mm_sub_ps(mix, _mm_mul_ps(k4Eff, thY4));
        }

        const __m128 gVt = _mm_mul_ps(curSmallG, _mm_set1_ps(kOtaVt));
        const __m128 y1 = solveOtaStage4(u, s1, curSmallG, gVt, inv1PlusG);
        const __m128 y2 = solveOtaStage4(y1, s2, curSmallG, gVt, inv1PlusG);
        const __m128 y3 = solveOtaStage4(y2, s3, curSmallG, gVt, inv1PlusG);
        const __m128 y4 = solveOtaStage4(y3, s4, curSmallG, gVt, inv1PlusG);

        const __m128 y4Out = _mm_mul_ps(y4, y4Scale);
        const __m128 y2Out = _mm_mul_ps(y2, y2Scale);
        const __m128 filtOut = _mm_add_ps(y4Out, _mm_mul_ps(_mm_sub_ps(y2Out, y4Out), curPoleMix));

        if (batch.anyStealFade) {
            stealFade = _mm_min_ps(kOne, _mm_add_ps(stealFade, stealStep));
        }
        const __m128 postVcf = _mm_mul_ps(
            _mm_set1_ps(kVcaHeadroom),
            fastTanh4(_mm_mul_ps(_mm_mul_ps(filtOut, stealFade), _mm_set1_ps(kInvVcaHeadroom))));

        __m128 outL;
        __m128 outR;
        if (!batch.anyFilterBody) {
            outL = _mm_mul_ps(postVcf, curGL);
            outR = _mm_mul_ps(postVcf, curGR);
        } else {
            curGLoL = _mm_add_ps(curGLoL, dgLoL);
            curGLoR = _mm_add_ps(curGLoR, dgLoR);
            bodyGain = _mm_add_ps(bodyGain, _mm_mul_ps(bodyStep, _mm_sub_ps(bodyTarget, bodyGain)));
            const __m128 a = _mm_mul_ps(_mm_sub_ps(bodyBand, _mm_mul_ps(bodyK, bodyLow)), bodyM);
            __m128 hp;
            if (!batch.anyBodyDual) {
                hp = _mm_mul_ps(_mm_sub_ps(_mm_add_ps(postVcf, postVcf), a), bodyInv);
                const __m128 bp = _mm_add_ps(a, _mm_mul_ps(bodyKM, hp));
                bodyBand = _mm_sub_ps(_mm_add_ps(bp, bp), bodyBand);
                bodyLow = _mm_add_ps(bodyLow, _mm_mul_ps(bodyTwoK, bp));
            } else {
                const __m128 b = _mm_mul_ps(_mm_sub_ps(bodySubBand, _mm_mul_ps(bodyKs, bodySubLow)), bodyMs);
                hp = _mm_mul_ps(_mm_sub_ps(_mm_sub_ps(_mm_add_ps(postVcf, postVcf), a), b), bodyInv);
                const __m128 bp = _mm_add_ps(a, _mm_mul_ps(bodyKM, hp));
                const __m128 sb = _mm_add_ps(b, _mm_mul_ps(bodyKsMs, hp));
                bodyBand = _mm_sub_ps(_mm_add_ps(bp, bp), bodyBand);
                bodyLow = _mm_add_ps(bodyLow, _mm_mul_ps(bodyTwoK, bp));
                bodySubBand = _mm_sub_ps(_mm_add_ps(sb, sb), bodySubBand);
                bodySubLow = _mm_add_ps(bodySubLow, _mm_mul_ps(bodyTwoKs, sb));
            }
            const __m128 lowW = _mm_mul_ps(_mm_add_ps(kOne, bodyGain), _mm_sub_ps(postVcf, hp));
            const __m128 bodyOutL = _mm_add_ps(_mm_mul_ps(hp, curGL), _mm_mul_ps(lowW, curGLoL));
            const __m128 bodyOutR = _mm_add_ps(_mm_mul_ps(hp, curGR), _mm_mul_ps(lowW, curGLoR));
            if (batch.allFilterBody) {
                outL = bodyOutL;
                outR = bodyOutR;
            } else {
                outL = _mm_or_ps(_mm_and_ps(bodyMask, bodyOutL), _mm_andnot_ps(bodyMask, _mm_mul_ps(postVcf, curGL)));
                outR = _mm_or_ps(_mm_and_ps(bodyMask, bodyOutR), _mm_andnot_ps(bodyMask, _mm_mul_ps(postVcf, curGR)));
            }
        }

        lastOutL = outL;
        lastOutR = outR;

        if (batch.anyDeclick) {
            const __m128 maxDec = _mm_max_ps(_mm_andnot_ps(signMask, declickL),
                                             _mm_andnot_ps(signMask, declickR));
            const __m128 decActive = _mm_cmpgt_ps(maxDec, _mm_set1_ps(1e-7f));
            outL = _mm_add_ps(outL, _mm_and_ps(decActive, declickL));
            outR = _mm_add_ps(outR, _mm_and_ps(decActive, declickR));
            declickL = _mm_or_ps(_mm_and_ps(decActive, _mm_mul_ps(declickL, declickDecayVec)),
                                 _mm_andnot_ps(decActive, declickL));
            declickR = _mm_or_ps(_mm_and_ps(decActive, _mm_mul_ps(declickR, declickDecayVec)),
                                 _mm_andnot_ps(decActive, declickR));
        }

        if (singleMainBus && cnt == 4) {
            const __m128 shufL = _mm_shuffle_ps(outL, outL, _MM_SHUFFLE(2, 3, 0, 1));
            const __m128 sumL = _mm_add_ps(outL, shufL);
            mainBusL[n] += _mm_cvtss_f32(_mm_add_ss(sumL, _mm_movehl_ps(shufL, sumL)));

            const __m128 shufR = _mm_shuffle_ps(outR, outR, _MM_SHUFFLE(2, 3, 0, 1));
            const __m128 sumR = _mm_add_ps(outR, shufR);
            mainBusR[n] += _mm_cvtss_f32(_mm_add_ss(sumR, _mm_movehl_ps(shufR, sumR)));
        } else {
            float laneL[4];
            float laneR[4];
            _mm_storeu_ps(laneL, outL);
            _mm_storeu_ps(laneR, outR);
            for (int l = 0; l < cnt; ++l) {
                batch.dstL[l][n] += laneL[l];
                batch.dstR[l][n] += laneR[l];
            }
        }
    }

    _mm_storeu_ps(batch.s1, s1);
    _mm_storeu_ps(batch.s2, s2);
    _mm_storeu_ps(batch.s3, s3);
    _mm_storeu_ps(batch.s4, s4);
    _mm_storeu_ps(batch.stealFade, stealFade);
    _mm_storeu_ps(batch.declickL, declickL);
    _mm_storeu_ps(batch.declickR, declickR);
    _mm_storeu_ps(batch.lastSampleL, lastOutL);
    _mm_storeu_ps(batch.lastSampleR, lastOutR);
    if (batch.anyFilterBody) {
        _mm_storeu_ps(batch.bodyGain, bodyGain);
        _mm_storeu_ps(batch.bodyBand, bodyBand);
        _mm_storeu_ps(batch.bodyLow, bodyLow);
        if (batch.anyBodyDual) {
            _mm_storeu_ps(batch.bodySubBand, bodySubBand);
            _mm_storeu_ps(batch.bodySubLow, bodySubLow);
        }
    }
#else
    (void)singleMainBus;
    (void)mainBusL;
    (void)mainBusR;
    const float stealStep = osInvSampleRate * 500.0f;
    for (int l = 0; l < cnt; ++l) {
        float curG = batch.startG[l];
        const float dG = batch.dG[l];
        float curSmallG = batch.startSmallG[l];
        const float dg = batch.dg[l];
        const float k4 = batch.k4Eff[l];
        const float y4Scale = batch.y4Scale[l];
        const float y2Scale = batch.y2Scale[l];
        float curPoleMix = batch.startPoleMix[l];
        const float dPoleMix = batch.dPoleMix[l];
        float curGL = batch.startGL[l];
        const float dgL = batch.dgL[l];
        float curGR = batch.startGR[l];
        const float dgR = batch.dgR[l];
        float curGLoL = batch.startGLoL[l];
        const float dgLoL = batch.dgLoL[l];
        float curGLoR = batch.startGLoR[l];
        const float dgLoR = batch.dgLoR[l];
        float s1 = batch.s1[l];
        float s2 = batch.s2[l];
        float s3 = batch.s3[l];
        float s4 = batch.s4[l];
        float stealFade = batch.stealFade[l];
        float decL = batch.declickL[l];
        float decR = batch.declickR[l];
        float lastL = 0.0f;
        float lastR = 0.0f;
        const bool fb = batch.filterBody[l];
        float bGain = batch.bodyGain[l];
        const float bTarget = batch.bodyTarget[l];
        const float bStep = batch.bodyStep[l];
        float bBand = batch.bodyBand[l];
        float bLow = batch.bodyLow[l];
        float bSubBand = batch.bodySubBand[l];
        float bSubLow = batch.bodySubLow[l];
        const float bK = batch.bodyK[l];
        const float bKs = batch.bodyKs[l];
        const float bM = batch.bodyM[l];
        const float bMs = batch.bodyMs[l];
        const float bInv = batch.bodyInv[l];
        float *outBusL = batch.dstL[l];
        float *outBusR = batch.dstR[l];

        for (int n = 0; n < osChunk; ++n) {
            curG += dG;
            curSmallG += dg;
            curPoleMix += dPoleMix;
            curGL += dgL;
            curGR += dgR;

            const float mix = fastTanh(batch.oscRaw[n][l]) + batch.noiseExc[n][l];
            const float inv1PlusG = 1.0f - curG;
            float u = mix;
            if (k4 > 0.0f) {
                const float G2 = curG * curG;
                const float G3 = G2 * curG;
                const float G4 = G2 * G2;
                const float S = inv1PlusG * (G3 * s1 + G2 * s2 + curG * s3 + s4);
                const float c = k4 * G4;
                const float thY4 = solveTanhImplicitScalar(G4 * mix + S, c, 1.0f / (1.0f + c));
                u = mix - k4 * thY4;
            }
            const float gVt = curSmallG * kOtaVt;
            const float y1 = solveOtaStageScalar(u, s1, curSmallG, gVt, inv1PlusG);
            const float y2 = solveOtaStageScalar(y1, s2, curSmallG, gVt, inv1PlusG);
            const float y3 = solveOtaStageScalar(y2, s3, curSmallG, gVt, inv1PlusG);
            const float y4 = solveOtaStageScalar(y3, s4, curSmallG, gVt, inv1PlusG);

            const float y4Out = y4 * y4Scale;
            const float y2Out = y2 * y2Scale;
            const float filtOut = y4Out + (y2Out - y4Out) * curPoleMix;
            if (stealFade < 1.0f) {
                stealFade = std::min(1.0f, stealFade + stealStep);
            }
            const float postVcf = kVcaHeadroom * fastTanh(filtOut * stealFade * kInvVcaHeadroom);
            float outL;
            float outR;
            if (fb) {
                curGLoL += dgLoL;
                curGLoR += dgLoR;
                bGain += bStep * (bTarget - bGain);
                const float a = (bBand - bK * bLow) * bM;
                float hp;
                if (bKs == 0.0f) {
                    hp = (2.0f * postVcf - a) * bInv;
                    const float bp = a + bK * bM * hp;
                    bBand = 2.0f * bp - bBand;
                    bLow += 2.0f * bK * bp;
                } else {
                    const float b = (bSubBand - bKs * bSubLow) * bMs;
                    hp = (2.0f * postVcf - a - b) * bInv;
                    const float bp = a + bK * bM * hp;
                    const float sb = b + bKs * bMs * hp;
                    bBand = 2.0f * bp - bBand;
                    bLow += 2.0f * bK * bp;
                    bSubBand = 2.0f * sb - bSubBand;
                    bSubLow += 2.0f * bKs * sb;
                }
                const float lowW = (1.0f + bGain) * (postVcf - hp);
                outL = hp * curGL + lowW * curGLoL;
                outR = hp * curGR + lowW * curGLoR;
            } else {
                outL = postVcf * curGL;
                outR = postVcf * curGR;
            }
            lastL = outL;
            lastR = outR;
            if (std::max(std::abs(decL), std::abs(decR)) > 1e-7f) {
                outL += decL;
                outR += decR;
                decL *= declickDecay;
                decR *= declickDecay;
            }
            outBusL[n] += outL;
            outBusR[n] += outR;
        }

        batch.s1[l] = s1;
        batch.s2[l] = s2;
        batch.s3[l] = s3;
        batch.s4[l] = s4;
        batch.stealFade[l] = stealFade;
        batch.declickL[l] = decL;
        batch.declickR[l] = decR;
        batch.lastSampleL[l] = lastL;
        batch.lastSampleR[l] = lastR;
        if (fb) {
            batch.bodyGain[l] = bGain;
            batch.bodyBand[l] = bBand;
            batch.bodyLow[l] = bLow;
            batch.bodySubBand[l] = bSubBand;
            batch.bodySubLow[l] = bSubLow;
        }
    }
#endif
}

inline float midiNoteToHz(float midiNote) noexcept
{
    return 440.0f * fastExp2f((midiNote - 69.0f) * (1.0f / 12.0f));
}

inline float envTimeSecLog2(float norm01, float minSec, float log2MaxOverMin) noexcept
{
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    return minSec * fastExp2f(c * log2MaxOverMin);
}

// Hardware-tapered Attack duration (0.6 ms .. 32.0 s) and Decay/Release RC time constant (3.5 ms .. 7.2 s -> ~33 s tail)
inline float attackDurSec(float norm01) noexcept
{
    const float x = std::clamp(norm01, 0.0f, 1.0f);
    const float x2 = x * x;
    const float x3 = x2 * x;
    const float x5 = x2 * x3;
    const float x10 = x5 * x5;
    return 0.0006f + 0.045f * x2 + 0.42f * x3 + 31.5344f * x10 * std::sqrt(x);
}

inline float decayRelTauSec(float norm01) noexcept
{
    const float x = std::clamp(norm01, 0.0f, 1.0f);
    const float x2 = x * x;
    const float x3 = x2 * x;
    const float x4 = x2 * x2;
    return 0.0035f + 0.22f * x + 0.90f * x3 + 6.08f * (x4 * x3);
}

// DeepMind 12 manual: 0..255 maps 0.041..65.4 Hz; mod matrix can push up to 1280 Hz
inline float lfoRateHz(float norm, float maxHz) noexcept
{
    constexpr float kMinHz = 0.041f;
    constexpr float kLog2Span = 10.6394575f; // log2(65.4 / 0.041)
    const float c = std::clamp(norm, 0.0f, 2.0f);
    return std::min(kMinHz * fastExp2f(c * kLog2Span), maxHz);
}

// DeepMind 12 manual: 0 = fast (25-50 ms cycle), 255 = slow (2.5-5.0 s cycle)
inline float driftRateHz(float norm01, float maxHz) noexcept
{
    const float c = std::clamp(norm01, 0.0f, 1.0f);
    return std::min(40.0f * fastExp2f(-6.64385619f * c), maxHz);
}

inline float oscRangeSemitones(uint8_t range) noexcept
{
    if (range == 0) return -12.0f;
    if (range == 2) return +12.0f;
    return 0.0f;
}

inline float osc2PitchSemitones(uint8_t rawVal) noexcept
{
    if (rawVal < 128) {
        return (static_cast<float>(rawVal) - 128.0f) * (12.0f / 128.0f);
    }
    return (static_cast<float>(rawVal) - 128.0f) * (12.0f / 127.0f);
}

inline float portaFixedOffsetSemitones(int mode) noexcept
{
    switch (mode) {
        case 6:  return +2.0f;
        case 7:  return -2.0f;
        case 8:  return +5.0f;
        case 9:  return -5.0f;
        case 10: return +12.0f;
        case 11: return -12.0f;
        case 12: return +24.0f;
        case 13: return -24.0f;
        default: return 0.0f;
    }
}

constexpr ArpStep parseArpStep(char ch) noexcept
{
    switch (ch) {
        case '.': return {0, ARP_GATE_REST};
        case '-': return {100, ARP_GATE_TIE};
        case 's': return {88, 55};
        case 'g': return {52, 65};
        case 'X': return {127, 110};
        case 'l': return {96, 150};
        default:  return {100, 100};
    }
}

template <size_t N>
constexpr ArpPattern makeArpPattern(const char (&spec)[N]) noexcept
{
    static_assert(N >= 2 && N <= MAX_ARP_PATTERN_STEPS + 1, "Arp pattern must be 1..32 steps");
    ArpPattern pat{};
    pat.length = static_cast<uint8_t>(N - 1);
    for (size_t i = 0; i < N - 1; ++i) {
        pat.steps[i] = parseArpStep(spec[i]);
    }
    return pat;
}

// Clean-room 32 preset patterns using the manual's 1..32-step vel/gate/rest/tie model
// (the manual does not publish factory Preset 1..32 step grids).
constexpr std::array<ArpPattern, NUM_ARP_PATTERNS> kArpPresetPatterns = {{
    makeArpPattern("XxxxgxxsXxxxgxxs"),
    makeArpPattern("X.x.x.x.X.x.x.x."),
    makeArpPattern("X..sX..sX..sX.gs"),
    makeArpPattern("X-s.X.gsX-s.gxs."),
    makeArpPattern("X.sX.gs.X.sX.g.s"),
    makeArpPattern("XxsXxsXsXxsXxsXs"),
    makeArpPattern("X-..x-..X.s.x-s."),
    makeArpPattern("X..x..x.X..x..x."),
    makeArpPattern("Xxx.Xxx.X.s.X.s."),
    makeArpPattern("X-xX-xs.X-xX-xgs"),
    makeArpPattern("X.X.s.X.g.X.s.x."),
    makeArpPattern("Xsxx.xsxXsxx.x.s"),
    makeArpPattern("X.g.X-..s.g.X-s."),
    makeArpPattern("X-s.x-s.X-s.x-x."),
    makeArpPattern("Xxs.s.XsXxs.gxs."),
    makeArpPattern("X.l-.xs.X.l-.g.s"),
    makeArpPattern("Xxs"),
    makeArpPattern("X.xs"),
    makeArpPattern("X-s.x"),
    makeArpPattern("X.xgs."),
    makeArpPattern("Xxs.X.s"),
    makeArpPattern("X-s.x.gs"),
    makeArpPattern("XxsXxs.xsXxs"),
    makeArpPattern("X-..x.X-..gs"),
    makeArpPattern("X.g.s.X-g.s.X.x.g.X-s.x."),
    makeArpPattern("Xxs.Xxs.X-s.gxs.Xxs.X.l-"),
    makeArpPattern("X-s.x.g.X.s.x-g.X-s.x.X.s.g.x.s."),
    makeArpPattern("X..x..X.x..x..X.s.X..x..g.X-s.x."),
    makeArpPattern("X-x-s.g.X.x.s-..X-x-g.s.X.l-.xs."),
    makeArpPattern("X.x.g.x.X-..s.x.g.X.x.s.X-s.g.x."),
    makeArpPattern("XsgsX.l-Xsgsx.s.XsgsX-x.g.X.s.l-"),
    makeArpPattern("X---x-s.X-..gxs.X---x.l-s.X.g.x."),
}};

inline float evalSplitPulseRawPrecomp(float phase, bool pureSq,
                                      float e1, float e2, float e3, float e4) noexcept
{
    if (pureSq) {
        return (phase < 0.5f) ? 1.0f : -1.0f;
    }
    if (phase < 0.5f) {
        if (phase < e1) return 1.0f;
        if (phase < e2) return -1.0f;
        return 1.0f;
    }
    if (phase < e3) return -1.0f;
    if (phase < e4) return 1.0f;
    return -1.0f;
}

inline float evalSplitPulseSquareFallback(float phase, float inc, float invInc,
                                          bool pureSq, float e1, float e2, float e3, float e4,
                                          bool skipZeroPostBlep, float maxLookaheadDt) noexcept
{
    auto edgeBlepAt = [&](float edge, float dir) noexcept -> float {
        if (inc <= 1e-12f) {
            return 0.0f;
        }
        float t = phase - edge;
        if (t < 0.0f) t += 1.0f;
        if (t < inc) {
            if (skipZeroPostBlep && edge == 0.0f) {
                return 0.0f;
            }
            const float x = t * invInc;
            return dir * (x + x - x * x - 1.0f);
        }
        if (t > 1.0f - inc) {
            const float ahead = (1.0f - t) * invInc;
            if (ahead > maxLookaheadDt) {
                return 0.0f;
            }
            const float x = -ahead;
            return dir * (x * x + x + x + 1.0f);
        }
        return 0.0f;
    };

    if (pureSq) {
        float y = (phase < 0.5f) ? 1.0f : -1.0f;
        y += edgeBlepAt(0.0f, +1.0f);
        y += edgeBlepAt(0.5f, -1.0f);
        return y;
    }

    float y = evalSplitPulseRawPrecomp(phase, false, e1, e2, e3, e4);
    y += edgeBlepAt(0.0f, +1.0f);
    y += edgeBlepAt(e1,   -1.0f);
    y += edgeBlepAt(e2,   +1.0f);
    y += edgeBlepAt(0.5f, -1.0f);
    y += edgeBlepAt(e3,   +1.0f);
    y += edgeBlepAt(e4,   -1.0f);
    return y;
}

} // namespace

ChordMemory::ChordMemory()
{
    constexpr int8_t kDefaults[12][4] = {
        {0, 4, 7, 11}, {0, 4, 7, 10}, {0, 3, 7, 10}, {0, 4, 7, 11},
        {0, 3, 7, 10}, {0, 4, 7, 11}, {0, 3, 6, 10}, {0, 4, 7, 10},
        {0, 4, 7, 11}, {0, 3, 7, 10}, {0, 4, 7, 10}, {0, 3, 7, 10},
    };
    for (int pc = 0; pc < 12; ++pc) {
        polyCounts[static_cast<size_t>(pc)] = 4;
        polyIntervals[static_cast<size_t>(pc)].fill(0);
        for (int k = 0; k < 4; ++k) {
            polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)] = kDefaults[pc][k];
        }
    }
}

Dm12Engine::Dm12Engine()
{
    program_ = Dm12Program::initProgram();
    rebuildModMatrixCache();
    resetTuningTo12Tet(440.0, 0.0);

    uint32_t dispRng = 0xD15EA5E5u;
    for (int i = 0; i < MAX_VOICES; ++i) {
        auto &v = voices_[static_cast<size_t>(i)];
        v.rng = 0x13579BDFu + static_cast<uint32_t>(i) * 0x9E3779B9u;
        v.lfo1.rng = 0x2468ACE1u + static_cast<uint32_t>(i) * 0x45D9F3Bu;
        v.lfo2.rng = 0x7654321Fu + static_cast<uint32_t>(i) * 0x27D4EB2Du;
        v.lfo1.phase = 0.5f + 0.5f * openam_unison::trim(static_cast<uint32_t>(i), 20u);
        v.lfo2.phase = 0.5f + 0.5f * openam_unison::trim(static_cast<uint32_t>(i), 21u);
        v.driftPhase1 = wrapUnit(static_cast<float>(i) * 0.271828f);
        v.driftPhase2 = wrapUnit(static_cast<float>(i) * 0.618034f);
        v.driftPhase3 = wrapUnit(static_cast<float>(i) * 0.414214f);
        v.driftPhase4 = wrapUnit(static_cast<float>(i) * 0.732051f);

        // Deterministic per-voice analog component dispersion tolerances
        v.dispOsc1St = randBipolar(dispRng) * 0.12f;
        v.dispOsc2St = randBipolar(dispRng) * 0.14f;
        v.dispVcfOct = randBipolar(dispRng) * 0.18f;
        v.dispVcfRes = randBipolar(dispRng) * 0.05f;
        v.dispEnvScale = randBipolar(dispRng) * 0.10f;
        v.dispVcaGain = std::pow(10.0f, (randBipolar(dispRng) * 0.65f) * 0.05f);
    }
    updateNoiseCoeffs();
}

void Dm12Engine::updateNoiseCoeffs() noexcept
{
    const double osSr = std::max(8000.0, sampleRate_ * static_cast<double>(oversampleFactor_));
    const double ratio = 44100.0 / osSr;
    // Economy pinking filter designed at 44.1 kHz. Each pole moves to osSr and keeps its branch's DC gain.
    pinkA0_ = static_cast<float>(std::pow(0.99765, ratio));
    pinkA1_ = static_cast<float>(std::pow(0.96300, ratio));
    pinkA2_ = static_cast<float>(std::pow(0.57000, ratio));
    pinkG0_ = (1.0f - pinkA0_) * (0.0990460f / 0.00235f);
    pinkG1_ = (1.0f - pinkA1_) * (0.2965164f / 0.03700f);
    pinkG2_ = (1.0f - pinkA2_) * (1.0526913f / 0.43000f);
    pinkLowA_ = static_cast<float>(std::exp(-2.0 * kPi * kNoiseRollOffHz / osSr));
    noiseSrScale_ = static_cast<float>(std::sqrt(osSr / 44100.0));
}

void Dm12Engine::prepare(double sampleRate, int /*maxBlockSize*/)
{
    sampleRate_ = (sampleRate > 8000.0 && sampleRate <= 384000.0) ? sampleRate : 48000.0;
    invSampleRate_ = static_cast<float>(1.0 / sampleRate_);
    dcCoeff_ = static_cast<float>(std::exp(-2.0 * 3.14159265358979323846 * 5.0 / sampleRate_));
    const float boostG = std::tan(kPi * 100.0f * invSampleRate_);
    boostA_ = boostG / (1.0f + boostG);
    cachedEffHpf_ = -1.0f;
    updateNoiseCoeffs();
    reset();
}

void Dm12Engine::reset()
{
    for (int i = 0; i < MAX_VOICES; ++i) {
        auto &v = voices_[static_cast<size_t>(i)];
        v.active = false;
        v.lastHz1 = v.lastHz2 = 0.0f;
        v.idleSamples = 0;
        v.body = {};
        v.transition = {};
        v.gate = false;
        v.sustained = false;
        v.arpOwned = false;
        v.polyPressure = 0.0f;
        v.osc1Phase = 0.0f;
        v.osc2Phase = 0.0f;
        v.driftPitch = 0.0f;
        v.driftParam = 0.0f;
        v.driftPhase1 = wrapUnit(static_cast<float>(i) * 0.271828f);
        v.driftPhase2 = wrapUnit(static_cast<float>(i) * 0.618034f);
        v.driftPhase3 = wrapUnit(static_cast<float>(i) * 0.414214f);
        v.driftPhase4 = wrapUnit(static_cast<float>(i) * 0.732051f);
        v.rng = 0x13579BDFu + static_cast<uint32_t>(i) * 0x9E3779B9u;
        v.latchedPitchWheel = 0.0f;
        v.latchedMpeBend = 0.0f;
        v.env1 = EnvState{};
        v.env2 = EnvState{};
        v.env3 = EnvState{};
        v.vcf.reset();
        v.lfo1 = LfoState{};
        v.lfo1.rng = 0x2468ACE1u + static_cast<uint32_t>(i) * 0x45D9F3Bu;
        v.lfo1.phase = 0.5f + 0.5f * openam_unison::trim(static_cast<uint32_t>(i), 20u);
        v.lfo2 = LfoState{};
        v.lfo2.rng = 0x7654321Fu + static_cast<uint32_t>(i) * 0x27D4EB2Du;
        v.lfo2.phase = 0.5f + 0.5f * openam_unison::trim(static_cast<uint32_t>(i), 21u);
        v.lastLfo1Mod = LfoModCache{};
        v.lastLfo2Mod = LfoModCache{};
        v.smoothInit = false;
        v.lastGainL = 0.0f;
        v.lastGainR = 0.0f;
        v.lastLoGainL = 0.0f;
        v.lastLoGainR = 0.0f;
        v.stealFade = 1.0f;
        v.gateEnv = 0.0f;
        v.lastLevel = 0.0f;
        v.lastSampleL = v.lastSampleR = 0.0f;
        v.declickL = v.declickR = 0.0f;
        v.pinkB0 = v.pinkB1 = v.pinkB2 = v.pinkLow = 0.0f;
    }
    voiceAgeCounter_ = 1;
    for (auto &d : busDecimators_) {
        d.reset();
    }
    for (auto &ch : mpeChannels_) {
        ch = MpeChannelState{};
    }
    heldKeyCount_ = 0;
    arpHeldCount_ = 0;
    arpSeqCount_ = 0;
    arpPlayingCount_ = 0;
    arpSeqPos_ = 0;
    arpChordOctPos_ = 0;
    arpPatternPos_ = 0;
    arpStepTimer_ = 0.0;
    arpGateTimer_ = 0.0;
    seqStep_ = 0;
    seqPhaseSamples_ = 0.0;
    seqTargetVal_ = 0.0f;
    seqCurrentVal_ = 0.0f;
    seqStoppedOneShot_ = false;
    sustainDown_ = false;
    hpfStateL_ = hpfStateR_ = 0.0f;
    boostStateL_ = boostStateR_ = 0.0f;
    dcInL_ = dcOutL_ = dcInR_ = dcOutR_ = 0.0f;
    globalHpfMod_ = 0.0f;
    globalArpGateMod_ = 0.0f;
    globalSeqSlewMod_ = 0.0f;
    lastGlobalLfo1Mod_ = LfoModCache{};
    lastGlobalLfo2Mod_ = LfoModCache{};
    globalLfo1_ = LfoState{};
    globalLfo1_.rng = 0x12345678u;
    globalLfo2_ = LfoState{};
    globalLfo2_.rng = 0x87654321u;
    sumStage_ = {};
    analogTime_ = 0.0;
    thermal_ = 0.0f;
    voiceRobin_ = 0;
    unisonSmoothSnap_ = true;
    telemetry_ = Telemetry{};
    scopeRing_.fill(0.0f);
    scopeWritePos_ = 0;
    scopeSamplesSinceUpdate_ = 0;
}

void Dm12Engine::loadProgram(const Dm12Program &program)
{
    const bool arpWasOn = program_.get(P_ARP_ON) != 0;
    const uint8_t prevPolyMode = program_.get(P_POLY_MODE);
    program_ = program;
    rebuildModMatrixCache();
    unisonVoicesOverride_ = 0;
    unisonSmoothSnap_ = true;
    if (arpWasOn) {
        stopArpActiveNotes(blockSampleOffset_);
    }
    if (prevPolyMode != program_.get(P_POLY_MODE)) {
        allNotesOff();
    }
    initControlSequencerStep();
}

void Dm12Engine::setParam(int offset, uint8_t value) noexcept
{
    if (offset < 0 || offset >= RAW_PROGRAM_SIZE) {
        return;
    }
    const uint8_t prev = program_.get(offset);
    program_.set(offset, value);

    if (offset >= P_MOD1_SRC && offset <= P_MOD8_DEP) {
        rebuildModMatrixCache();
    }

    if (offset == P_ARP_ON && prev != 0 && value == 0) {
        stopArpActiveNotes(blockSampleOffset_);
        arpHeldCount_ = 0;
        arpSeqCount_ = 0;
    }
    if (offset == P_ARP_HOLD && prev != 0 && value == 0) {
        // Immediately prune all non-held latched notes when Hold turns off
        rebuildArpHeldFromPhysicalKeys();
        rebuildArpSequence();
        if (arpHeldCount_ == 0) {
            stopArpActiveNotes(blockSampleOffset_);
        }
    }
    if (offset == P_ARP_MODE || offset == P_ARP_OCTAVES) {
        rebuildArpSequence();
    }
    if (offset == P_POLY_MODE && prev != value) {
        const bool isUniMode = (value >= POLY_UNI2 && value <= POLY_UNI12)
                            || (value >= POLY_MONO2 && value <= POLY_MONO6);
        if (!isUniMode) {
            unisonVoicesOverride_ = 0;
        }
        syncMonoUnisonStack();
    }
}

void Dm12Engine::setMasterVolume(float norm01) noexcept
{
    masterVolume_ = std::clamp(norm01, 0.0f, 1.0f);
}

void Dm12Engine::setOctaveShift(int octaves) noexcept
{
    octaveShift_ = std::clamp(octaves, -2, 2);
}

void Dm12Engine::setGlobalTranspose(int semitones) noexcept
{
    globalTranspose_ = std::clamp(semitones, -48, 48);
}

void Dm12Engine::setHostTempo(double bpm, bool hostPlaying) noexcept
{
    if (bpm >= 20.0 && bpm <= 300.0) {
        hostBpm_ = bpm;
    }
    hostPlaying_ = hostPlaying;
}

double Dm12Engine::effectiveBpm() const noexcept
{
    if (hostPlaying_ && hostBpm_ >= 20.0) {
        return hostBpm_;
    }
    return 20.0 + static_cast<double>(program_.get(P_ARP_RATE));
}

void Dm12Engine::setPitchBendRangeOverride(int semitones) noexcept
{
    pitchBendRangeOverride_ = std::clamp(semitones, 0, 48);
}

void Dm12Engine::setOversamplingFactor(int factor) noexcept
{
    const int normalized = (factor >= 4) ? 4 : ((factor >= 2) ? 2 : 1);
    if (oversampleFactor_ == normalized) {
        return;
    }
    oversampleFactor_ = normalized;
    updateNoiseCoeffs();
    for (auto &d : busDecimators_) {
        d.reset();
    }
}

int Dm12Engine::oversamplerLatencySamples() const noexcept
{
    // The 15-tap half-band decimators delay 2x by 3.4 samples and 4x by 5.4 samples (measured against 1x).
    if (oversampleFactor_ == 4) return 5;
    if (oversampleFactor_ == 2) return 3;
    return 0;
}

void Dm12Engine::setMpeConfig(bool enabled, bool lowerZone, int memberChannels, int pitchBendRange) noexcept
{
    mpeEnabled_ = enabled;
    mpeLowerZone_ = lowerZone;
    mpeMemberChannels_ = std::clamp(memberChannels, 1, 15);
    mpePitchBendRange_ = std::clamp(pitchBendRange, 1, 96);
}

void Dm12Engine::setTuningMidiTable(const std::array<float, 128> &midiFloatTable) noexcept
{
    tuningMidiTable_ = midiFloatTable;
}

void Dm12Engine::resetTuningTo12Tet(double a4Hz, double fineCents) noexcept
{
    const double clampedA4 = std::clamp(a4Hz, 415.0, 466.0);
    const double clampedCents = std::clamp(fineCents, -100.0, 100.0);
    const double offsetSt = 12.0 * std::log2(clampedA4 / 440.0) + clampedCents / 100.0;
    for (int n = 0; n < 128; ++n) {
        tuningMidiTable_[static_cast<size_t>(n)] = static_cast<float>(static_cast<double>(n) + offsetSt);
    }
}

void Dm12Engine::setScaleLock(int rootPc, int scaleType) noexcept
{
    scaleLockRoot_ = ((rootPc % 12) + 12) % 12;
    scaleLockType_ = std::clamp(scaleType, 0, 11);
}

void Dm12Engine::setVintageDrift(float norm01) noexcept
{
    vintageDrift_ = std::clamp(norm01, 0.0f, 1.0f);
}

void Dm12Engine::setAnalogUnison(int model, float vintage, float body) noexcept
{
    unison_ = {std::clamp(model, 0, 2), std::clamp(vintage, 0.0f, 1.0f), std::clamp(body, 0.0f, 1.0f)};
}

void Dm12Engine::setUnisonVoicesOverride(int count) noexcept
{
    const int clamped = (count <= 1) ? 0 : std::clamp(count, 2, 24);
    if (unisonVoicesOverride_ == clamped) {
        return;
    }
    unisonVoicesOverride_ = clamped;
    syncMonoUnisonStack();
}

void Dm12Engine::setVoiceSpread(float norm01) noexcept
{
    voiceSpread_ = std::clamp(norm01, 0.0f, 1.0f);
}

void Dm12Engine::setPolyphonyLimit(int limit) noexcept
{
    polyphonyLimit_ = std::clamp(limit, 0, MAX_VOICES);
}

void Dm12Engine::setVoiceStealPriority(int mode) noexcept
{
    voiceStealPriority_ = std::clamp(mode, 0, 3);
}

void Dm12Engine::setNotePriorityOverride(int mode) noexcept
{
    notePriorityOverride_ = std::clamp(mode, -1, 2);
}

void Dm12Engine::setMidiOutCallback(MidiOutNoteCallback cb, void *ctx) noexcept
{
    midiOutCb_ = cb;
    midiOutCtx_ = ctx;
}

void Dm12Engine::setMidiParamCallback(MidiParamCallback cb, void *ctx) noexcept
{
    midiParamCb_ = cb;
    midiParamCtx_ = ctx;
}

void Dm12Engine::emitMidiOut(int sampleOffset, int note, float vel, bool isOn, int ch) noexcept
{
    if (midiOutCb_ == nullptr) {
        return;
    }
    MidiOutNoteEvent ev;
    ev.sampleOffset = std::max(0, sampleOffset);
    ev.midiNote = std::clamp(note, 0, 127);
    ev.velocity = std::clamp(vel, 0.0f, 1.0f);
    ev.isNoteOn = isOn;
    ev.channel = std::clamp(ch, 0, 15);
    midiOutCb_(midiOutCtx_, ev);
}

void Dm12Engine::notifyMidiParam(int offset, uint8_t val, bool isMasterVol, float masterVolNorm) noexcept
{
    if (midiParamCb_ != nullptr) {
        midiParamCb_(midiParamCtx_, offset, val, isMasterVol, masterVolNorm);
    }
}

bool Dm12Engine::isMpeMemberChannel(int ch) const noexcept
{
    if (!mpeEnabled_ || ch < 0 || ch > 15) {
        return false;
    }
    if (mpeLowerZone_) {
        return ch >= 1 && ch <= mpeMemberChannels_;
    }
    return ch <= 14 && ch >= (15 - mpeMemberChannels_);
}

float Dm12Engine::tunedMidiNote(float continuousMidi) const noexcept
{
    const float clamped = std::clamp(continuousMidi, 0.0f, 127.0f);
    const int idx = std::min(126, static_cast<int>(std::floor(clamped)));
    const float frac = clamped - static_cast<float>(idx);
    const float t0 = tuningMidiTable_[static_cast<size_t>(idx)];
    const float t1 = tuningMidiTable_[static_cast<size_t>(idx + 1)];
    const float outOfBounds = continuousMidi - clamped;
    return t0 + (t1 - t0) * frac + outOfBounds;
}

int Dm12Engine::applyScaleLockIfEnabled(int midiNote) const noexcept
{
    const int note = std::clamp(midiNote, 0, 127);
    if (scaleLockType_ <= 0) {
        return note;
    }
    static constexpr uint16_t kMasks[12] = {
        0x0FFFu, 0x0AB5u, 0x05ADu, 0x06ADu, 0x05ABu, 0x0AD5u,
        0x06B5u, 0x0295u, 0x04A9u, 0x09ADu, 0x0555u, 0x04E9u
    };
    const uint16_t mask = kMasks[std::clamp(scaleLockType_, 0, 11)];
    const int rel = ((note - scaleLockRoot_) % 12 + 12) % 12;
    if ((mask & (1u << rel)) != 0) {
        return note;
    }
    for (int d = 1; d <= 6; ++d) {
        if (note - d >= 0) {
            const int rLo = ((note - d - scaleLockRoot_) % 12 + 12) % 12;
            if ((mask & (1u << rLo)) != 0) return note - d;
        }
        if (note + d <= 127) {
            const int rHi = ((note + d - scaleLockRoot_) % 12 + 12) % 12;
            if ((mask & (1u << rHi)) != 0) return note + d;
        }
    }
    return note;
}

void Dm12Engine::tapTempo(double deltaSeconds) noexcept
{
    if (deltaSeconds < 0.21 || deltaSeconds > 3.0) {
        return;
    }
    const int bpm = std::clamp(static_cast<int>(std::lround(60.0 / deltaSeconds)), 20, 275);
    program_.set(P_ARP_RATE, static_cast<uint8_t>(bpm - 20));
}

void Dm12Engine::learnChordFromHeldNotes() noexcept
{
    if (heldKeyCount_ <= 0) {
        return;
    }
    int minNote = heldKeys_[0].shiftedNote;
    for (int i = 1; i < heldKeyCount_; ++i) {
        minNote = std::min(minNote, heldKeys_[static_cast<size_t>(i)].shiftedNote);
    }
    const int count = std::min(heldKeyCount_, MAX_CHORD_NOTES);
    std::array<int8_t, MAX_CHORD_NOTES> intervals{};
    for (int i = 0; i < count; ++i) {
        intervals[static_cast<size_t>(i)] = static_cast<int8_t>(
            std::clamp(heldKeys_[static_cast<size_t>(i)].shiftedNote - minNote, -36, 36));
    }
    std::sort(intervals.begin(), intervals.begin() + count);

    if (chordMem_.polyChordEnabled) {
        const int pc = ((minNote % 12) + 12) % 12;
        chordMem_.polyCounts[static_cast<size_t>(pc)] = count;
        chordMem_.polyIntervals[static_cast<size_t>(pc)] = intervals;
        return;
    }
    chordMem_.chordCount = count;
    chordMem_.chordIntervals = intervals;
}

int Dm12Engine::maxVoiceLimitForMode() const noexcept
{
    const int uni = unisonCountForMode();
    int modeLimit = MAX_VOICES;
    switch (program_.get(P_POLY_MODE)) {
        case POLY_6:     modeLimit = 6; break;
        case POLY_8:     modeLimit = 8; break;
        case POLY_MONO:  modeLimit = 1; break;
        case POLY_MONO2:
        case POLY_MONO3:
        case POLY_MONO4:
        case POLY_MONO6: modeLimit = uni; break;
        default:         modeLimit = MAX_VOICES; break;
    }
    if (polyphonyLimit_ > 0) {
        modeLimit = std::min(modeLimit, std::max(uni, polyphonyLimit_));
    }
    if (uni > 1 && modeLimit > uni) {
        modeLimit = (modeLimit / uni) * uni;
    }
    return modeLimit;
}

int Dm12Engine::unisonCountForMode() const noexcept
{
    int base = 1;
    switch (program_.get(P_POLY_MODE)) {
        case POLY_UNI2:
        case POLY_MONO2: base = 2; break;
        case POLY_UNI3:
        case POLY_MONO3: base = 3; break;
        case POLY_UNI4:
        case POLY_MONO4: base = 4; break;
        case POLY_UNI6:
        case POLY_MONO6: base = 6; break;
        case POLY_UNI12: base = 12; break;
        default:         return 1;
    }
    return unisonVoicesOverride_ >= 2 ? unisonVoicesOverride_ : base;
}

const ArpPattern &Dm12Engine::presetArpPattern(int index) noexcept
{
    return kArpPresetPatterns[static_cast<size_t>(std::clamp(index, 0, NUM_ARP_PATTERNS - 1))];
}

const ArpPattern &Dm12Engine::userArpPattern(int index) const noexcept
{
    return userArpPatterns_[static_cast<size_t>(std::clamp(index, 0, NUM_ARP_PATTERNS - 1))];
}

void Dm12Engine::setUserArpPattern(int index, const ArpPattern &pattern) noexcept
{
    if (index < 0 || index >= NUM_ARP_PATTERNS) {
        return;
    }
    ArpPattern sanitized = pattern;
    sanitized.length = static_cast<uint8_t>(std::clamp<int>(pattern.length, 1, MAX_ARP_PATTERN_STEPS));
    userArpPatterns_[static_cast<size_t>(index)] = sanitized;
}

const ArpPattern *Dm12Engine::activeArpPattern(int patternIdx) const noexcept
{
    if (patternIdx <= 0) {
        return nullptr;
    }
    if (patternIdx <= NUM_ARP_PATTERNS) {
        return &kArpPresetPatterns[static_cast<size_t>(patternIdx - 1)];
    }
    const int userIdx = patternIdx - NUM_ARP_PATTERNS - 1;
    if (userIdx >= NUM_ARP_PATTERNS) {
        return nullptr;
    }
    return &userArpPatterns_[static_cast<size_t>(userIdx)];
}

bool Dm12Engine::isMonoMode() const noexcept
{
    const uint8_t m = program_.get(P_POLY_MODE);
    return (m >= POLY_MONO && m <= POLY_MONO6)
        || (m == POLY_UNI12 && maxVoiceLimitForMode() <= 12);
}

int Dm12Engine::allocateVoiceSlot(int maxVoices)
{
    const int limit = std::clamp(maxVoices, 1, MAX_VOICES);

    // 1. Free inactive voice
    for (int i = 0; i < limit; ++i) {
        if (!voices_[static_cast<size_t>(i)].active) {
            return i;
        }
    }

    // 2. Steal releasing voice according to priority
    int bestRel = -1;
    double lowestRelLvl = 1e9;
    for (int i = 0; i < limit; ++i) {
        const auto &v = voices_[static_cast<size_t>(i)];
        if (!v.gate && v.env1.level < lowestRelLvl) {
            lowestRelLvl = v.env1.level;
            bestRel = i;
        }
    }
    if (bestRel >= 0) {
        return bestRel;
    }

    // 3. Steal active voice honoring voiceStealPriority_ (0=Oldest, 1=Quietest, 2=Lowest, 3=Highest)
    int best = 0;
    for (int i = 1; i < limit; ++i) {
        const auto &cand = voices_[static_cast<size_t>(i)];
        const auto &cur = voices_[static_cast<size_t>(best)];
        bool better = false;
        switch (voiceStealPriority_) {
            case 1: better = (cand.env1.level < cur.env1.level); break;
            case 2: better = (cand.midiNote < cur.midiNote); break;
            case 3: better = (cand.midiNote > cur.midiNote); break;
            case 0:
            default: better = (cand.age < cur.age); break;
        }
        if (better) {
            best = i;
        }
    }
    return best;
}

void Dm12Engine::resumeFreeRunCard(int slot, float fallbackNote) noexcept
{
    auto &v = voices_[static_cast<size_t>(slot)];
    if (v.active) {
        return;
    }
    const double seconds = static_cast<double>(v.idleSamples) / sampleRate_;
    auto resume = [&](float phase, float &hz, uint32_t lane) {
        if (hz <= 0.0f) {
            phase = 0.5f + 0.5f * openam_unison::trim(static_cast<uint32_t>(slot), lane);
            hz = midiNoteToHz(fallbackNote);
        }
        const double turns = phase + seconds * hz;
        return static_cast<float>(turns - std::floor(turns));
    };
    v.osc1Phase = resume(v.osc1Phase, v.lastHz1, 13);
    v.osc2Phase = resume(v.osc2Phase, v.lastHz2, 14);
    if (seconds > 0.0) {
        const auto card = static_cast<uint32_t>(slot);
        if (program_.get(P_LFO1_KEY_SYNC) == 0 && program_.get(P_LFO1_MONO_MODE) == 0 && program_.get(P_LFO1_ARP_SYNC) == 0) {
            const float r1 = static_cast<float>(program_.get(P_LFO1_RATE)) / 255.0f
                           + 0.003f * unison_.vintage * openam_unison::trim(card, 22u);
            const double t1 = v.lfo1.phase + seconds * static_cast<double>(lfoRateHz(r1, 1280.0f));
            v.lfo1.phase = static_cast<float>(t1 - std::floor(t1));
        }
        if (program_.get(P_LFO2_KEY_SYNC) == 0 && program_.get(P_LFO2_MONO_MODE) == 0 && program_.get(P_LFO2_ARP_SYNC) == 0) {
            const float r2 = static_cast<float>(program_.get(P_LFO2_RATE)) / 255.0f
                           + 0.003f * unison_.vintage * openam_unison::trim(card, 23u);
            const double t2 = v.lfo2.phase + seconds * static_cast<double>(lfoRateHz(r2, 1280.0f));
            v.lfo2.phase = static_cast<float>(t2 - std::floor(t2));
        }
    }
    v.idleSamples = 0;
}

void Dm12Engine::evalCardPhasor(int slot, float &outX, float &outY) const noexcept
{
    const auto &v = voices_[static_cast<size_t>(slot)];
    const bool sawEn = program_.get(P_OSC1_SAW_EN) != 0;
    const bool pulseEn = program_.get(P_OSC1_PULSE_EN) != 0;
    const bool syncEn = program_.get(P_OSC_SYNC_EN) != 0;
    const float osc2Lvl = static_cast<float>(program_.get(P_OSC2_LEVEL)) / 255.0f;
    const float osc1RangeSt = oscRangeSemitones(program_.get(P_OSC1_RANGE));
    const float osc2PitchDiff = std::fabs(oscRangeSemitones(program_.get(P_OSC2_RANGE))
                                        + osc2PitchSemitones(program_.get(P_OSC2_PITCH)) - osc1RangeSt);

    float z1r = 0.0f, z1i = 0.0f;
    if (sawEn) {
        z1i += 0.63661977f;
    }
    if (pulseEn) {
        const float pwmBase = (program_.get(P_OSC1_PWM_SRC) == 0)
            ? (static_cast<float>(program_.get(P_OSC1_PWM_DEPTH)) / 255.0f)
            : 0.0f;
        const float d = std::clamp(0.50f + pwmBase * 0.45f, 0.05f, 0.95f);
        z1r += 0.5411268f * std::sin(kTwoPi * d);
        z1i -= 0.5411268f * (1.0f - std::cos(kTwoPi * d));
    }
    const float osc1Scale = 0.65f * ((sawEn && pulseEn) ? 0.68f : 1.0f);
    z1r *= osc1Scale;
    z1i *= osc1Scale;
    const float mag1 = std::hypot(z1r, z1i);

    float mag2 = 0.0f;
    if (osc2Lvl > 0.01f && (!syncEn || mag1 < 1e-5f) && (mag1 < 1e-5f || osc2PitchDiff < 0.35f)) {
        const float tmodBase = (program_.get(P_OSC2_TMOD_SRC) == 0)
            ? (static_cast<float>(program_.get(P_OSC2_TMOD_DEPTH)) / 255.0f)
            : 0.0f;
        const float w = std::clamp(tmodBase * 0.30f, 0.0f, 0.30f);
        mag2 = 0.60f * osc2Lvl * 1.2732395f * std::max(0.15f, 1.0f - 2.0f * std::sin(0.5f * kPi * w));
    }

    if (mag1 < 1e-5f && mag2 < 1e-5f) {
        const float a = kTwoPi * v.osc1Phase;
        outX = std::cos(a);
        outY = std::sin(a);
        return;
    }

    const float a1 = kTwoPi * v.osc1Phase;
    const float c1 = std::cos(a1), s1 = std::sin(a1);
    float rx = z1r * c1 - z1i * s1;
    float ry = z1r * s1 + z1i * c1;
    if (mag2 > 0.0f) {
        const float a2 = kTwoPi * v.osc2Phase;
        rx += mag2 * std::sin(a2);
        ry -= mag2 * std::cos(a2);
    }
    const float norm = 1.0f / std::max(1e-5f, mag1 + mag2);
    outX = rx * norm;
    outY = ry * norm;
}

void Dm12Engine::syncMonoUnisonStack() noexcept
{
    if (!isMonoMode() || !voices_[0].active || !voices_[0].gate) {
        return;
    }
    const int newCount = unisonCountForMode();
    const auto &lead = voices_[0];
    const bool freeRun = unison_.model > 0 && newCount > 1 && program_.get(P_OSC_KEY_RESET) == 0;
    for (int u = 0; u < newCount; ++u) {
        auto &v = voices_[static_cast<size_t>(u)];
        if (v.active && v.gate) {
            v.unisonIndex = u;
            v.unisonCount = newCount;
            if (v.tuningSlot >= newCount) {
                v.tuningSlot = u;
            }
            continue;
        }
        if (freeRun) {
            resumeFreeRunCard(u, lead.targetNote);
        } else if (!v.active) {
            v.osc1Phase = static_cast<float>(u) / static_cast<float>(std::max(1, newCount));
            v.osc2Phase = std::fmod(v.osc1Phase + 0.37f, 1.0f);
        }
        v.active = true;
        v.gate = true;
        v.sustained = false;
        v.arpOwned = lead.arpOwned;
        v.midiNote = lead.midiNote;
        v.sourceKey = lead.sourceKey;
        v.midiChannel = lead.midiChannel;
        v.unisonIndex = u;
        v.unisonCount = newCount;
        v.tuningSlot = u;
        v.age = ++voiceAgeCounter_;
        v.velocity = lead.velocity;
        v.latchedPitchWheel = lead.latchedPitchWheel;
        v.latchedMpeBend = lead.latchedMpeBend;
        v.targetNote = lead.targetNote;
        v.currentNote1 = lead.currentNote1;
        v.currentNote2 = lead.currentNote2;
        v.portaStartNote = lead.portaStartNote;
        v.env1 = lead.env1;
        v.env2 = lead.env2;
        v.env3 = lead.env3;
        v.body = {};
        v.vcf.reset();
        v.stealFade = 0.0f;
        v.gateEnv = lead.gateEnv;
        v.lastVcfG = lead.lastVcfG;
        v.lastVcfSmallG = lead.lastVcfSmallG;
        v.lastPoleMix = lead.lastPoleMix;
        v.lastGainL = v.lastGainR = 0.0f;
        v.lastLoGainL = v.lastLoGainR = 0.0f;
        v.smoothInit = lead.smoothInit;
    }
    for (int i = newCount; i < MAX_VOICES; ++i) {
        auto &v = voices_[static_cast<size_t>(i)];
        if (!v.active || !v.gate) {
            continue;
        }
        v.gate = false;
        if (program_.get(P_ENV_TRIG_MODE) != 3) {
            v.env1.stage = EnvState::Release;
            v.env1.stagePhase = 0.0f;
            v.env1.startLevel = v.env1.level;
            v.env2.stage = EnvState::Release;
            v.env2.stagePhase = 0.0f;
            v.env2.startLevel = v.env2.level;
            v.env3.stage = EnvState::Release;
            v.env3.stagePhase = 0.0f;
            v.env3.startLevel = v.env3.level;
        }
    }
}

void Dm12Engine::triggerEnvelope(EnvState &env, bool hardReset) noexcept
{
    env.stage = EnvState::Attack;
    env.stagePhase = 0.0f;
    env.sustainElapsed = 0.0f;
    if (hardReset) {
        env.level = 0.0f;
        env.startLevel = 0.0f;
        return;
    }
    env.startLevel = env.level;
}

void Dm12Engine::triggerNoteDirect(int midiNote, float velocity01, int sourceKey, bool arpOwned, int midiChannel)
{
    const int clampedNote = std::clamp(midiNote, 0, 127);
    const float vel = std::clamp(velocity01, 0.01f, 1.0f);
    const int uniCount = unisonCountForMode();
    const int maxLimit = maxVoiceLimitForMode();
    const bool mono = isMonoMode();
    const uint8_t envTrig = program_.get(P_ENV_TRIG_MODE); // 0=Mono,1=ReTrig,2=Legato,3=OneShot
    const uint8_t portaMode = program_.get(P_PORTA_MODE);
    const bool keyReset = program_.get(P_OSC_KEY_RESET) != 0;

    if (program_.get(P_SEQ_ENABLE) != 0 && program_.get(P_SEQ_KEY_LOOP) != 0) {
        initControlSequencerStep();
    }

    bool anyGateHeld = false;
    for (int i = 0; i < maxLimit; ++i) {
        if (voices_[static_cast<size_t>(i)].active && voices_[static_cast<size_t>(i)].gate) {
            anyGateHeld = true;
            break;
        }
    }

    const float prevNoteFloat = static_cast<float>(lastTriggeredNote_);
    const bool fingeredMode = (portaMode == 1 || portaMode == 3 || portaMode == 5);
    const float fixedOffset = portaFixedOffsetSemitones(portaMode);
    const bool willGlide = (fixedOffset != 0.0f)
        || (program_.get(P_PORTA_TIME) > 12 && (!fingeredMode || anyGateHeld));

    const bool freeRun = unison_.model && uniCount > 1 && !keyReset;
    bool select = freeRun && !willGlide && !program_.get(P_OSC_SYNC_EN)
               && (program_.get(P_OSC1_SAW_EN) || program_.get(P_OSC1_PULSE_EN) || program_.get(P_OSC2_LEVEL) > 0);
    int cards[MAX_VOICES];
    auto assignRoles = [&] {
        if (!select)
            return;
        float px[MAX_VOICES], py[MAX_VOICES];
        int roles[MAX_VOICES];
        for (int i = 0; i < uniCount; ++i)
            evalCardPhasor(cards[i], px[i], py[i]);
        const bool osc1Aud = program_.get(P_OSC1_SAW_EN) != 0 || program_.get(P_OSC1_PULSE_EN) != 0;
        const float rangeSt = osc1Aud ? oscRangeSemitones(program_.get(P_OSC1_RANGE))
                                      : (oscRangeSemitones(program_.get(P_OSC2_RANGE)) + osc2PitchSemitones(program_.get(P_OSC2_PITCH)));
        const float hz = midiNoteToHz(tunedMidiNote(static_cast<float>(clampedNote))
                         + rangeSt + static_cast<float>(program_.transposeSemitones() + globalTranspose_));
        const float cents = static_cast<float>(program_.get(P_UNISON_DETUNE)) * (50.0f / 255.0f);
        openam_unison::chooseSlotsPhasors(roles, px, py, uniCount, hz, cents, unison_, static_cast<uint32_t>(voiceAgeCounter_));
        for (int i = 0; i < uniCount; ++i)
            voices_[static_cast<size_t>(cards[i])].tuningSlot = roles[i];
    };

    auto initVoice = [&](int slot, int uniIdx, bool isLegatoReuse) {
        auto &v = voices_[static_cast<size_t>(slot)];
        const bool wasActive = v.active;
        if (!isLegatoReuse && freeRun && !wasActive) {
            resumeFreeRunCard(slot, static_cast<float>(clampedNote));
        }
        v.active = true;
        v.gate = true;
        v.sustained = false;
        v.arpOwned = arpOwned;
        v.midiNote = clampedNote;
        v.sourceKey = sourceKey;
        v.midiChannel = std::clamp(midiChannel, 0, 15);
        cards[uniIdx] = slot;
        if (isLegatoReuse)
            select = false;
        if (!isLegatoReuse || v.unisonCount != uniCount)
            v.tuningSlot = uniIdx;
        v.unisonIndex = uniIdx;
        v.unisonCount = uniCount;
        v.age = ++voiceAgeCounter_;
        v.velocity = vel;
        v.polyPressure = 0.0f;
        v.latchedPitchWheel = pitchWheelSmooth_;
        v.latchedMpeBend = isMpeMemberChannel(v.midiChannel)
            ? mpeChannels_[static_cast<size_t>(v.midiChannel)].pitchBend
            : 0.0f;
        v.targetNote = static_cast<float>(clampedNote);

        if (fixedOffset != 0.0f) {
            v.currentNote1 = v.targetNote + fixedOffset;
            v.currentNote2 = v.targetNote + fixedOffset;
            v.portaStartNote = static_cast<float>(v.currentNote1);
        } else if (program_.get(P_PORTA_TIME) > 0 && (!fingeredMode || anyGateHeld || isLegatoReuse)) {
            if (!isLegatoReuse) {
                v.currentNote1 = prevNoteFloat;
                v.currentNote2 = prevNoteFloat;
            }
            v.portaStartNote = static_cast<float>(v.currentNote1);
        } else {
            v.currentNote1 = v.targetNote;
            v.currentNote2 = v.targetNote;
            v.portaStartNote = v.targetNote;
        }

        if (!isLegatoReuse) {
            v.body = {};
            if (!freeRun && (keyReset || !wasActive)) {
                v.osc1Phase = keyReset ? 0.0f : static_cast<float>(uniIdx) / static_cast<float>(std::max(1, uniCount));
                v.osc2Phase = keyReset ? 0.0f : std::fmod(v.osc1Phase + 0.37f, 1.0f);
            }
            v.idleSamples = 0;
            if (wasActive) {
                v.declickL += v.lastSampleL;
                v.declickR += v.lastSampleR;
                v.lastSampleL = v.lastSampleR = 0.0f;
            }
            if (wasActive && (v.env1.level > 0.005f || std::max(std::abs(v.declickL), std::abs(v.declickR)) > 1e-5f)) {
                v.stealFade = 0.0f;
            } else {
                v.stealFade = 1.0f;
                v.gateEnv = 0.0f;
                v.vcf.reset();
                v.smoothInit = false;
            }
            v.lastLfo1Mod = LfoModCache{};
            v.lastLfo2Mod = LfoModCache{};
        }

        // LFO key sync & fade-in
        const float lfo1DelayInit = (program_.get(P_LFO1_DELAY) > 0) ? 0.0f : 1.0f;
        if (program_.get(P_LFO1_KEY_SYNC) != 0) {
            v.lfo1.phase = 0.0f;
            v.lfo1.phaseInit = false;
            v.lfo1.delayPhase = lfo1DelayInit;
            v.lfo1.fadeGain = lfo1DelayInit;
        } else if (!wasActive) {
            v.lfo1.phaseInit = false;
            v.lfo1.delayPhase = lfo1DelayInit;
            v.lfo1.fadeGain = lfo1DelayInit;
        }
        const float lfo2DelayInit = (program_.get(P_LFO2_DELAY) > 0) ? 0.0f : 1.0f;
        if (program_.get(P_LFO2_KEY_SYNC) != 0) {
            v.lfo2.phase = 0.0f;
            v.lfo2.phaseInit = false;
            v.lfo2.delayPhase = lfo2DelayInit;
            v.lfo2.fadeGain = lfo2DelayInit;
        } else if (!wasActive) {
            v.lfo2.phaseInit = false;
            v.lfo2.delayPhase = lfo2DelayInit;
            v.lfo2.fadeGain = lfo2DelayInit;
        }

        // Envelope trigger logic: Re-Trig (envTrig == 1) hard-resets envelopes to 0!
        const bool skipRetrig = isLegatoReuse && (envTrig == 0 || envTrig == 2);
        if (!skipRetrig) {
            const bool hardReset = (!wasActive) || (envTrig == 1);
            triggerEnvelope(v.env1, hardReset);
            triggerEnvelope(v.env2, hardReset);
            triggerEnvelope(v.env3, hardReset);
        }
    };

    if (mono) {
        float monoSumX = 0.0f, monoSumY = 0.0f;
        for (int u = 0; u < uniCount; ++u) {
            const bool legato = voices_[static_cast<size_t>(u)].active && voices_[static_cast<size_t>(u)].gate;
            if (!legato && freeRun && !anyGateHeld && uniCount < MAX_VOICES) {
                resumeFreeRunCard(u, static_cast<float>(clampedNote));
                float cx = 0.0f, cy = 0.0f;
                evalCardPhasor(u, cx, cy);
                const float mag2 = cx * cx + cy * cy;
                const float sumMag2 = monoSumX * monoSumX + monoSumY * monoSumY;
                const bool bad = (mag2 < 0.35f)
                    || (u > 0 && sumMag2 > 1e-4f && (cx * monoSumX + cy * monoSumY) < -0.15f * std::sqrt(mag2 * sumMag2));
                if (bad) {
                    const int pool = MAX_VOICES - uniCount;
                    for (int step = 0; step < pool; ++step) {
                        const int cand = uniCount + ((voiceRobin_ + step) % pool);
                        if (voices_[static_cast<size_t>(cand)].active) {
                            continue;
                        }
                        resumeFreeRunCard(cand, static_cast<float>(clampedNote));
                        float kx = 0.0f, ky = 0.0f;
                        evalCardPhasor(cand, kx, ky);
                        const float kMag2 = kx * kx + ky * ky;
                        if (kMag2 >= 0.35f && (u == 0 || sumMag2 <= 1e-4f
                            || (kx * monoSumX + ky * monoSumY) >= -0.15f * std::sqrt(kMag2 * sumMag2))) {
                            std::swap(voices_[static_cast<size_t>(u)].osc1Phase, voices_[static_cast<size_t>(cand)].osc1Phase);
                            std::swap(voices_[static_cast<size_t>(u)].osc2Phase, voices_[static_cast<size_t>(cand)].osc2Phase);
                            std::swap(voices_[static_cast<size_t>(u)].lastHz1, voices_[static_cast<size_t>(cand)].lastHz1);
                            std::swap(voices_[static_cast<size_t>(u)].lastHz2, voices_[static_cast<size_t>(cand)].lastHz2);
                            voiceRobin_ = (voiceRobin_ + step + 1) % MAX_VOICES;
                            cx = kx;
                            cy = ky;
                            break;
                        }
                    }
                }
                monoSumX += cx;
                monoSumY += cy;
            }
            initVoice(u, u, legato);
        }
        assignRoles();
        for (int i = uniCount; i < MAX_VOICES; ++i) {
            voices_[static_cast<size_t>(i)].gate = false;
        }
        lastTriggeredNote_ = clampedNote;
        return;
    }

    // Poly / Unison: never overwrite a held voice belonging to a DIFFERENT sourceKey
    int reused = 0;
    float sumX = 0.0f, sumY = 0.0f;
    for (int i = 0; i < maxLimit && reused < uniCount; ++i) {
        auto &v = voices_[static_cast<size_t>(i)];
        const bool sameOwner = (!v.gate) || (v.sourceKey == sourceKey && (!mpeEnabled_ || v.midiChannel == midiChannel));
        if (v.active && v.midiNote == clampedNote && v.arpOwned == arpOwned && sameOwner) {
            initVoice(i, reused, false);
            if (freeRun) {
                float cx = 0.0f, cy = 0.0f;
                evalCardPhasor(i, cx, cy);
                sumX += cx;
                sumY += cy;
            }
            ++reused;
        }
    }
    for (int u = reused; u < uniCount; ++u) {
        int slot = -1;
        if (freeRun) {
            int bestSlot = -1;
            float bestScore = -1e9f;
            const float sumMag2 = sumX * sumX + sumY * sumY;
            for (int step = 0; step < maxLimit; ++step) {
                const int cand = (voiceRobin_ + step) % maxLimit;
                if (voices_[static_cast<size_t>(cand)].active) {
                    continue;
                }
                resumeFreeRunCard(cand, static_cast<float>(clampedNote));
                float cx = 0.0f, cy = 0.0f;
                evalCardPhasor(cand, cx, cy);
                const float mag2 = cx * cx + cy * cy;
                const float rx = sumX + cx, ry = sumY + cy;
                const float resPow = rx * rx + ry * ry;
                const float score = (u == 0) ? mag2 : (resPow + 0.35f * mag2);
                if (score > bestScore) {
                    bestScore = score;
                    bestSlot = cand;
                }
                const bool healthyCard = mag2 >= 0.35f;
                const bool nonOpposing = (u == 0) || (sumMag2 < 1e-4f)
                    || ((cx * sumX + cy * sumY) >= -0.15f * std::sqrt(mag2 * sumMag2));
                if (healthyCard && nonOpposing) {
                    bestSlot = cand;
                    break;
                }
            }
            if (bestSlot >= 0) {
                slot = bestSlot;
                voiceRobin_ = (slot + 1) % maxLimit;
                float cx = 0.0f, cy = 0.0f;
                evalCardPhasor(slot, cx, cy);
                sumX += cx;
                sumY += cy;
            }
        }
        if (slot < 0) {
            slot = allocateVoiceSlot(maxLimit);
        }
        initVoice(slot, u, false);
    }
    assignRoles();
    lastTriggeredNote_ = clampedNote;
}

void Dm12Engine::releaseNoteDirect(int midiNote, float releaseVel01, bool arpOwned, int sourceKey, int midiChannel)
{
    const float rvel = std::clamp(releaseVel01, 0.0f, 1.0f);
    for (auto &v : voices_) {
        if (!v.active || !v.gate) {
            continue;
        }
        if (v.arpOwned != arpOwned) {
            continue;
        }
        if (midiNote >= 0 && v.midiNote != midiNote) {
            continue;
        }
        if (sourceKey >= 0 && v.sourceKey != sourceKey) {
            continue;
        }
        if (midiChannel >= 0 && mpeEnabled_ && v.midiChannel != midiChannel) {
            continue;
        }

        v.releaseVel = rvel;
        if (sustainDown_ && !arpOwned) {
            v.sustained = true;
            continue;
        }
        v.gate = false;
        if (program_.get(P_ENV_TRIG_MODE) != 3) {
            v.env1.stage = EnvState::Release;
            v.env1.stagePhase = 0.0f;
            v.env1.startLevel = v.env1.level;
            v.env2.stage = EnvState::Release;
            v.env2.stagePhase = 0.0f;
            v.env2.startLevel = v.env2.level;
            v.env3.stage = EnvState::Release;
            v.env3.stagePhase = 0.0f;
            v.env3.startLevel = v.env3.level;
        }
    }
}

void Dm12Engine::noteOn(int midiNote, float velocity01, int midiChannel)
{
    const int rawNote = std::clamp(midiNote, 0, 127);
    const int ch = std::clamp(midiChannel, 0, 15);
    const int shiftedNote = applyScaleLockIfEnabled(std::clamp(rawNote + octaveShift_ * 12, 0, 127));
    const float vel = std::clamp(velocity01, 0.01f, 1.0f);

    // Track physical held keys by rawNote (and channel in MPE) so octaveShift changes never cause stuck notes
    bool exists = false;
    for (int i = 0; i < heldKeyCount_; ++i) {
        auto &hk = heldKeys_[static_cast<size_t>(i)];
        if (hk.rawNote == rawNote && (!mpeEnabled_ || hk.midiChannel == ch)) {
            hk.shiftedNote = shiftedNote;
            hk.velocity = vel;
            exists = true;
            break;
        }
    }
    if (!exists && heldKeyCount_ < static_cast<int>(heldKeys_.size())) {
        heldKeys_[static_cast<size_t>(heldKeyCount_++)] = {rawNote, shiftedNote, vel, ch};
    }

    // Expand Chord / PolyChord notes
    std::array<int, MAX_CHORD_NOTES> notes{};
    int noteCount = 0;
    const bool expandedChord = chordMem_.polyChordEnabled || chordMem_.chordEnabled;
    if (chordMem_.polyChordEnabled) {
        const int pc = ((shiftedNote % 12) + 12) % 12;
        const int cnt = std::clamp(chordMem_.polyCounts[static_cast<size_t>(pc)], 1, MAX_CHORD_NOTES);
        for (int k = 0; k < cnt; ++k) {
            const int n = shiftedNote + static_cast<int>(chordMem_.polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)]);
            if (n >= 0 && n <= 127) {
                notes[static_cast<size_t>(noteCount++)] = applyScaleLockIfEnabled(n);
            }
        }
    } else if (chordMem_.chordEnabled) {
        const int cnt = std::clamp(chordMem_.chordCount, 1, MAX_CHORD_NOTES);
        for (int k = 0; k < cnt; ++k) {
            const int n = shiftedNote + static_cast<int>(chordMem_.chordIntervals[static_cast<size_t>(k)]);
            if (n >= 0 && n <= 127) {
                notes[static_cast<size_t>(noteCount++)] = applyScaleLockIfEnabled(n);
            }
        }
    } else {
        notes[0] = shiftedNote;
        noteCount = 1;
    }

    // Route through Arpeggiator if enabled
    if (program_.get(P_ARP_ON) != 0) {
        if (program_.get(P_ARP_HOLD) != 0 && heldKeyCount_ == 1) {
            arpHeldCount_ = 0;
        }
        const bool wasEmpty = (arpHeldCount_ == 0);
        for (int k = 0; k < noteCount; ++k) {
            const int n = notes[static_cast<size_t>(k)];
            bool dup = false;
            for (int j = 0; j < arpHeldCount_; ++j) {
                if (arpHeldNotes_[static_cast<size_t>(j)] == n) {
                    arpHeldVels_[static_cast<size_t>(j)] = vel;
                    dup = true;
                    break;
                }
            }
            if (!dup && arpHeldCount_ < static_cast<int>(arpHeldNotes_.size())) {
                arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = n;
                arpHeldVels_[static_cast<size_t>(arpHeldCount_)] = vel;
                ++arpHeldCount_;
            }
        }
        rebuildArpSequence();
        if (wasEmpty && program_.get(P_ARP_KEY_SYNC) != 0) {
            arpSeqPos_ = 0;
            arpChordOctPos_ = 0;
            arpPatternPos_ = 0;
            arpStepTimer_ = 0.0;
        }
        return;
    }

    for (int k = 0; k < noteCount; ++k) {
        const int n = notes[static_cast<size_t>(k)];
        triggerNoteDirect(n, vel, rawNote, false, ch);
        if (expandedChord) {
            emitMidiOut(blockSampleOffset_, n, vel, true, ch);
        }
    }
}

void Dm12Engine::rebuildArpHeldFromPhysicalKeys()
{
    const int maxHeld = static_cast<int>(arpHeldNotes_.size());
    arpHeldCount_ = 0;
    for (int h = 0; h < heldKeyCount_; ++h) {
        const int base = heldKeys_[static_cast<size_t>(h)].shiftedNote;
        const float v = heldKeys_[static_cast<size_t>(h)].velocity;
        if (chordMem_.polyChordEnabled) {
            const int pc = ((base % 12) + 12) % 12;
            const int cnt = std::clamp(chordMem_.polyCounts[static_cast<size_t>(pc)], 1, MAX_CHORD_NOTES);
            for (int k = 0; k < cnt && arpHeldCount_ < maxHeld; ++k) {
                const int n = base + chordMem_.polyIntervals[static_cast<size_t>(pc)][static_cast<size_t>(k)];
                if (n >= 0 && n <= 127) {
                    arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = applyScaleLockIfEnabled(n);
                    arpHeldVels_[static_cast<size_t>(arpHeldCount_++)] = v;
                }
            }
        } else if (chordMem_.chordEnabled) {
            const int cnt = std::clamp(chordMem_.chordCount, 1, MAX_CHORD_NOTES);
            for (int k = 0; k < cnt && arpHeldCount_ < maxHeld; ++k) {
                const int n = base + chordMem_.chordIntervals[static_cast<size_t>(k)];
                if (n >= 0 && n <= 127) {
                    arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = applyScaleLockIfEnabled(n);
                    arpHeldVels_[static_cast<size_t>(arpHeldCount_++)] = v;
                }
            }
        } else if (arpHeldCount_ < maxHeld) {
            arpHeldNotes_[static_cast<size_t>(arpHeldCount_)] = base;
            arpHeldVels_[static_cast<size_t>(arpHeldCount_++)] = v;
        }
    }
}

void Dm12Engine::noteOff(int midiNote, float releaseVel01, int midiChannel)
{
    const int rawNote = std::clamp(midiNote, 0, 127);
    const int ch = std::clamp(midiChannel, 0, 15);
    const bool expandedChord = chordMem_.polyChordEnabled || chordMem_.chordEnabled;

    // Remove by rawNote (immune to octaveShift changing while held)
    for (int i = 0; i < heldKeyCount_; ++i) {
        const auto &hk = heldKeys_[static_cast<size_t>(i)];
        if (hk.rawNote == rawNote && (!mpeEnabled_ || hk.midiChannel == ch)) {
            for (int j = i + 1; j < heldKeyCount_; ++j) {
                heldKeys_[static_cast<size_t>(j - 1)] = heldKeys_[static_cast<size_t>(j)];
            }
            --heldKeyCount_;
            break;
        }
    }

    if (program_.get(P_ARP_ON) != 0) {
        if (program_.get(P_ARP_HOLD) == 0 && !sustainDown_) {
            rebuildArpHeldFromPhysicalKeys();
            rebuildArpSequence();
            if (arpHeldCount_ == 0) {
                stopArpActiveNotes(blockSampleOffset_);
            }
        }
        releaseNoteDirect(-1, releaseVel01, false, rawNote, mpeEnabled_ ? ch : -1); // a voice this key started before ARP was on
        return;
    }

    // Mono voice priority recovery when another physical key is still held (even while sustain pedal is down)
    if (isMonoMode() && heldKeyCount_ > 0) {
        // Map notePriorityOverride_ (0=Last,1=Low,2=High) vs DM12 P_VOICE_PRIORITY (0=Low,1=High,2=Last)
        int prio = static_cast<int>(program_.get(P_VOICE_PRIORITY));
        if (notePriorityOverride_ == 0) prio = 2;      // Last
        else if (notePriorityOverride_ == 1) prio = 0; // Low
        else if (notePriorityOverride_ == 2) prio = 1; // High

        int chosenIdx = heldKeyCount_ - 1;
        if (prio == 0) {
            for (int i = 0; i < heldKeyCount_; ++i) {
                if (heldKeys_[static_cast<size_t>(i)].shiftedNote < heldKeys_[static_cast<size_t>(chosenIdx)].shiftedNote) {
                    chosenIdx = i;
                }
            }
        } else if (prio == 1) {
            for (int i = 0; i < heldKeyCount_; ++i) {
                if (heldKeys_[static_cast<size_t>(i)].shiftedNote > heldKeys_[static_cast<size_t>(chosenIdx)].shiftedNote) {
                    chosenIdx = i;
                }
            }
        }
        const auto &chosen = heldKeys_[static_cast<size_t>(chosenIdx)];
        const auto &lead = voices_[0];
        const bool alreadySounding = lead.active && lead.gate && !lead.arpOwned
                                  && lead.sourceKey == chosen.rawNote
                                  && (!mpeEnabled_ || lead.midiChannel == chosen.midiChannel);
        if (!alreadySounding) {
            triggerNoteDirect(chosen.shiftedNote, chosen.velocity, chosen.rawNote, false, chosen.midiChannel);
        }
        return;
    }

    // Release ONLY voices matching this raw sourceKey (never releasing another chord key's shared pitch!)
    if (expandedChord) {
        for (const auto &v : voices_) {
            if (v.active && v.gate && !v.arpOwned && v.sourceKey == rawNote
                && (!mpeEnabled_ || v.midiChannel == ch) && v.unisonIndex == 0) {
                emitMidiOut(blockSampleOffset_, v.midiNote, releaseVel01, false, v.midiChannel);
            }
        }
    }
    releaseNoteDirect(-1, releaseVel01, false, rawNote, mpeEnabled_ ? ch : -1);
}

void Dm12Engine::allNotesOff()
{
    heldKeyCount_ = 0;
    sustainDown_ = false;
    stopArpActiveNotes(blockSampleOffset_);
    arpHeldCount_ = 0;
    arpSeqCount_ = 0;
    for (auto &v : voices_) {
        if (v.active && v.gate) {
            v.gate = false;
            v.sustained = false;
            v.env1.stage = EnvState::Release;
            v.env1.stagePhase = 0.0f;
            v.env1.startLevel = v.env1.level;
            v.env2.stage = EnvState::Release;
            v.env2.stagePhase = 0.0f;
            v.env2.startLevel = v.env2.level;
            v.env3.stage = EnvState::Release;
            v.env3.stagePhase = 0.0f;
            v.env3.startLevel = v.env3.level;
        }
    }
}

void Dm12Engine::panic()
{
    reset();
}

void Dm12Engine::setPitchWheel(float bipolarMinus1To1, int midiChannel) noexcept
{
    const float clamped = std::clamp(bipolarMinus1To1, -1.0f, 1.0f);
    if (isMpeMemberChannel(midiChannel)) {
        mpeChannels_[static_cast<size_t>(midiChannel)].pitchBend = clamped;
        return;
    }
    pitchWheel_ = clamped;
}

void Dm12Engine::setModWheel(float norm01) noexcept
{
    modWheel_ = std::clamp(norm01, 0.0f, 1.0f);
}

void Dm12Engine::setAftertouch(float norm01, int midiChannel) noexcept
{
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    if (isMpeMemberChannel(midiChannel)) {
        mpeChannels_[static_cast<size_t>(midiChannel)].pressure = clamped;
        return;
    }
    aftertouch_ = clamped;
}

void Dm12Engine::setPolyAftertouch(int midiNote, float norm01, int midiChannel) noexcept
{
    const float clamped = std::clamp(norm01, 0.0f, 1.0f);
    for (auto &v : voices_) {
        if (!v.active) continue;
        if (v.midiNote == midiNote || v.sourceKey == midiNote) {
            if (!mpeEnabled_ || v.midiChannel == midiChannel) {
                v.polyPressure = clamped;
            }
        }
    }
}

void Dm12Engine::setSustainPedal(bool down)
{
    if (sustainDown_ == down) {
        return;
    }
    sustainDown_ = down;
    if (down) {
        return;
    }

    const bool oneShot = (program_.get(P_ENV_TRIG_MODE) == 3);
    const bool keepMonoHeld = isMonoMode() && heldKeyCount_ > 0;
    for (auto &v : voices_) {
        if (v.active && v.sustained) {
            v.sustained = false;
            if (keepMonoHeld) {
                continue;
            }
            v.gate = false;
            if (!oneShot) {
                v.env1.stage = EnvState::Release;
                v.env1.stagePhase = 0.0f;
                v.env1.startLevel = v.env1.level;
                v.env2.stage = EnvState::Release;
                v.env2.stagePhase = 0.0f;
                v.env2.startLevel = v.env2.level;
                v.env3.stage = EnvState::Release;
                v.env3.stagePhase = 0.0f;
                v.env3.startLevel = v.env3.level;
            }
        }
    }
    if (program_.get(P_ARP_ON) != 0 && program_.get(P_ARP_HOLD) == 0 && heldKeyCount_ == 0) {
        stopArpActiveNotes(blockSampleOffset_);
        arpHeldCount_ = 0;
        arpSeqCount_ = 0;
    }
}

void Dm12Engine::handleMidiCc(int cc, int value, int midiChannel)
{
    const int val = std::clamp(value, 0, 127);
    const int ch = std::clamp(midiChannel, 0, 15);
    const float norm = static_cast<float>(val) / 127.0f;
    const uint8_t scaled255 = static_cast<uint8_t>((val * 255 + 63) / 127);

    // MPE Slide / Timbre (CC 74 on member channels)
    if (cc == 74 && isMpeMemberChannel(ch)) {
        mpeChannels_[static_cast<size_t>(ch)].slide = norm;
        return;
    }

    switch (cc) {
        case 1:   setModWheel(norm); return;
        case 2:   breathCtrl_ = norm; return;
        case 4:   footCtrl_ = norm; return;
        case 5:
            setParam(P_PORTA_TIME, scaled255);
            notifyMidiParam(P_PORTA_TIME, scaled255);
            return;
        case 7:
            setMasterVolume(norm);
            notifyMidiParam(-1, 0, true, norm);
            return;
        case 11:  expression_ = norm; return;
        case 64:  setSustainPedal(val >= 64); return;
        case 71:
            setParam(P_VCF_RES, scaled255);
            notifyMidiParam(P_VCF_RES, scaled255);
            return;
        case 72:
            setParam(P_ENV1_R, scaled255);
            notifyMidiParam(P_ENV1_R, scaled255);
            return;
        case 73:
            setParam(P_ENV1_A, scaled255);
            notifyMidiParam(P_ENV1_A, scaled255);
            return;
        case 74:
            setParam(P_VCF_FREQ, scaled255);
            notifyMidiParam(P_VCF_FREQ, scaled255);
            return;
        case 98:
            nrpnLsb_ = val;
            paramAddrMode_ = (nrpnMsb_ == 127 && nrpnLsb_ == 127) ? ParamAddrMode::None : ParamAddrMode::Nrpn;
            return;
        case 99:
            nrpnMsb_ = val;
            paramAddrMode_ = (nrpnMsb_ == 127 && nrpnLsb_ == 127) ? ParamAddrMode::None : ParamAddrMode::Nrpn;
            return;
        case 100:
            rpnLsb_ = val;
            paramAddrMode_ = (rpnMsb_ == 127 && rpnLsb_ == 127) ? ParamAddrMode::None : ParamAddrMode::Rpn;
            return;
        case 101:
            rpnMsb_ = val;
            paramAddrMode_ = (rpnMsb_ == 127 && rpnLsb_ == 127) ? ParamAddrMode::None : ParamAddrMode::Rpn;
            return;
        case 6: { // Data Entry MSB (exclusively RPN or NRPN)
            if (paramAddrMode_ == ParamAddrMode::Rpn) {
                if (rpnMsb_ == 0 && rpnLsb_ == 0) {
                    // RPN 0,0: Pitch Bend Sensitivity
                    if (mpeEnabled_ && isMpeMemberChannel(ch)) {
                        mpePitchBendRange_ = std::clamp(val, 1, 96);
                    } else {
                        const int8_t st = static_cast<int8_t>(std::clamp(val, 0, 24));
                        program_.setPitchBendUp(st);
                        program_.setPitchBendDown(st);
                        notifyMidiParam(P_PBEND_UP, program_.get(P_PBEND_UP));
                        notifyMidiParam(P_PBEND_DOWN, program_.get(P_PBEND_DOWN));
                    }
                } else if (rpnMsb_ == 0 && rpnLsb_ == 6) {
                    // RPN 0,6: MPE Configuration Message (MCM)
                    if (ch == 0) {
                        mpeEnabled_ = (val > 0);
                        mpeLowerZone_ = true;
                        if (val > 0) mpeMemberChannels_ = std::clamp(val, 1, 15);
                    } else if (ch == 15) {
                        mpeEnabled_ = (val > 0);
                        mpeLowerZone_ = false;
                        if (val > 0) mpeMemberChannels_ = std::clamp(val, 1, 15);
                    }
                }
                return;
            }
            if (paramAddrMode_ == ParamAddrMode::Nrpn && nrpnEnabled_) {
                nrpnDataMsb_ = val;
                if (nrpnMsb_ >= 0 && nrpnLsb_ >= 0) {
                    const int paramId = (nrpnMsb_ << 7) | nrpnLsb_;
                    if (paramId >= 0 && paramId < RAW_PROGRAM_SIZE) {
                        const auto &meta = paramMeta(paramId);
                        if (meta.maxVal <= 127 && !meta.isSignedInt8) {
                            const uint8_t b = static_cast<uint8_t>(std::clamp(val, meta.minVal, meta.maxVal));
                            setParam(paramId, b);
                            notifyMidiParam(paramId, b);
                        } else if (meta.isSignedInt8) {
                            const uint8_t b = static_cast<uint8_t>(static_cast<int8_t>(std::clamp(val - 24, -24, 24)));
                            setParam(paramId, b);
                            notifyMidiParam(paramId, b);
                        }
                    }
                }
            }
            return;
        }
        case 38: { // Data Entry LSB (only applies to 14-bit NRPN params with maxVal > 127)
            if (paramAddrMode_ != ParamAddrMode::Nrpn || !nrpnEnabled_) {
                return;
            }
            if (nrpnMsb_ >= 0 && nrpnLsb_ >= 0) {
                const int paramId = (nrpnMsb_ << 7) | nrpnLsb_;
                if (paramId >= 0 && paramId < RAW_PROGRAM_SIZE) {
                    const auto &meta = paramMeta(paramId);
                    if (!meta.isSignedInt8 && meta.maxVal > 127) {
                        const int full14 = (nrpnDataMsb_ << 7) | val;
                        const uint8_t b = static_cast<uint8_t>(std::clamp(full14, meta.minVal, meta.maxVal));
                        setParam(paramId, b);
                        notifyMidiParam(paramId, b);
                    }
                }
            }
            return;
        }
        case 115: ccX_ = norm; return;
        case 116: ccY_ = norm; return;
        case 117: ccZ_ = norm; return;
        case 120: panic(); return;
        case 121:
            pitchWheel_ = 0.0f;
            modWheel_ = 0.0f;
            aftertouch_ = 0.0f;
            footCtrl_ = 0.0f;
            breathCtrl_ = 0.0f;
            expression_ = 1.0f;
            ccX_ = 0.0f;
            ccY_ = 0.0f;
            ccZ_ = 0.0f;
            for (auto &mc : mpeChannels_) {
                mc = MpeChannelState{};
            }
            setSustainPedal(false);
            return;
        case 123: allNotesOff(); return;
        default: break;
    }
}

float Dm12Engine::warpCurve(float t, float curveNorm) noexcept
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

float Dm12Engine::advanceEnvelope(EnvState &env, int envIdx, bool gate, float dt,
                                  const ModAccum &mod, float paramDrift, float dispEnvScale,
                                  uint32_t card, float analogVintage) noexcept
{
    const int base = P_ENV1_A + envIdx * 9;
    const float dispOff = dispEnvScale * vintageDrift_;
    const uint32_t laneBase = 5u + static_cast<uint32_t>(envIdx) * 3u;
    const float trimA = analogVintage > 0.0f ? 0.004f * analogVintage * openam_unison::trim(card, laneBase) : dispOff;
    const float trimD = analogVintage > 0.0f ? 0.003f * analogVintage * openam_unison::trim(card, laneBase + 1u) : dispOff;
    const float trimR = analogVintage > 0.0f ? 0.003f * analogVintage * openam_unison::trim(card, laneBase + 2u) : dispOff;
    const float aNorm = std::clamp(static_cast<float>(program_.get(base + 0)) / 255.0f + mod.envA[envIdx] + paramDrift * 0.04f + trimA, 0.0f, 1.0f);
    const float dNorm = std::clamp(static_cast<float>(program_.get(base + 1)) / 255.0f + mod.envD[envIdx] + paramDrift * 0.04f + trimD, 0.0f, 1.0f);
    const float sNorm = std::clamp(static_cast<float>(program_.get(base + 2)) / 255.0f + mod.envS[envIdx], 0.0f, 1.0f);
    const float rNorm = std::clamp(static_cast<float>(program_.get(base + 3)) / 255.0f + mod.envR[envIdx] + trimR, 0.0f, 1.0f);

    const float aCurve = std::clamp((static_cast<float>(program_.get(base + 5)) - 128.0f) / 127.0f + mod.envAC[envIdx], -1.0f, 1.0f);
    const float dCurve = std::clamp((static_cast<float>(program_.get(base + 6)) - 128.0f) / 127.0f + mod.envDC[envIdx], -1.0f, 1.0f);
    const float sCurve = std::clamp((static_cast<float>(program_.get(base + 7)) - 128.0f) / 127.0f + mod.envSC[envIdx], -1.0f, 1.0f);
    const float rCurve = std::clamp((static_cast<float>(program_.get(base + 8)) - 128.0f) / 127.0f + mod.envRC[envIdx], -1.0f, 1.0f);

    const uint8_t trigSrc = program_.get(base + 4);

    if (env.stage == EnvState::Idle) {
        env.level = 0.0f;
        return 0.0f;
    }

    if (env.stage == EnvState::Attack) {
        const float dur = attackDurSec(aNorm);
        env.stagePhase += dt / dur;
        if (env.stagePhase >= 1.0f) {
            env.level = 1.0f;
            env.stage = EnvState::Decay;
            env.stagePhase = 0.0f;
            env.startLevel = 1.0f;
        } else {
            const float w = warpCurve(env.stagePhase, aCurve);
            env.level = env.startLevel + (1.0f - env.startLevel) * w;
        }
        return static_cast<float>(env.level);
    }

    if (env.stage == EnvState::Decay) {
        const float tau = decayRelTauSec(dNorm);
        const double span = env.startLevel - sNorm;
        if (span <= 1e-4f) {
            env.stagePhase += dt / std::max(0.001f, tau * 2.2f);
            env.level = sNorm;
            if (env.stagePhase >= 1.0f) {
                if (trigSrc == 3 && gate) {
                    env.stage = EnvState::Attack;
                    env.stagePhase = 0.0f;
                    env.startLevel = env.level;
                } else if (!gate && program_.get(P_ENV_TRIG_MODE) == 3) {
                    env.stage = EnvState::Release;
                    env.stagePhase = 0.0f;
                    env.startLevel = env.level;
                } else {
                    env.stage = EnvState::Sustain;
                    env.stagePhase = 0.0f;
                    env.sustainElapsed = 0.0f;
                }
            }
            return static_cast<float>(env.level);
        }

        // Falling curve: dCurve=-1 (raw 0, hardware default) is concave RC discharge; +1 (raw 255) is convex.
        const double u = std::clamp((env.level - sNorm) / span, 0.0, 1.0);
        const float topRate = (dCurve <= 0.0f) ? (1.25f - 0.65f * dCurve) : (1.25f - 0.90f * dCurve);
        const float tailRate = (dCurve <= 0.0f) ? (2.60f + 1.65f * dCurve) : (2.60f + 0.80f * dCurve);
        const double rate = (tailRate + (topRate - tailRate) * u) / tau;
        const double rem = (env.level - sNorm) * std::exp(-rate * dt) - 1.5e-4f * span * (dt / tau);
        if (rem <= 5e-4f * span) {
            env.level = sNorm;
            if (trigSrc == 3 && gate) {
                env.stage = EnvState::Attack;
                env.stagePhase = 0.0f;
                env.startLevel = env.level;
            } else if (!gate && program_.get(P_ENV_TRIG_MODE) == 3) {
                env.stage = EnvState::Release;
                env.stagePhase = 0.0f;
                env.startLevel = env.level;
            } else {
                env.stage = EnvState::Sustain;
                env.stagePhase = 0.0f;
                env.sustainElapsed = 0.0f;
            }
        } else {
            env.level = sNorm + rem;
        }
        return static_cast<float>(env.level);
    }

    if (env.stage == EnvState::Sustain) {
        if (!gate) {
            env.stage = EnvState::Release;
            env.stagePhase = 0.0f;
            env.startLevel = env.level;
            return static_cast<float>(env.level);
        }
        if (std::abs(sCurve) > 0.01f) {
            env.sustainElapsed += dt;
            const float target = (sCurve > 0.0f) ? 1.0f : 0.0f;
            const double rate = sCurve * sCurve * 0.25f;
            env.level = std::clamp(env.level + (target - env.level) * (1.0f - std::exp(-dt * rate)), 0.0, 1.0);
            return static_cast<float>(env.level);
        }
        env.level += (sNorm - env.level) * std::min(1.0f, dt * 80.0f);
        return static_cast<float>(env.level);
    }

    // Asymptotic variable-curve exponential release: fades smoothly through -100 dBFS with zero abrupt cutoff.
    if (env.startLevel <= 1e-6f || env.level <= 0.0f) {
        env.level = 0.0f;
        env.stage = EnvState::Idle;
        return 0.0f;
    }
    const float tau = decayRelTauSec(rNorm);
    const double u = std::clamp(env.level / std::max(env.startLevel, 1e-5), 0.0, 1.0);
    const float topRate = (rCurve <= 0.0f) ? (1.25f - 0.65f * rCurve) : (1.25f - 0.90f * rCurve);
    const float tailRate = (rCurve <= 0.0f) ? (2.60f + 1.65f * rCurve) : (2.60f + 0.80f * rCurve);
    const double rate = (tailRate + (topRate - tailRate) * u) / tau;
    env.level *= std::exp(-rate * dt);
    if (env.level < 2.5e-5f) {
        env.level = std::max(0.0, env.level - 2.5e-5f * std::min(1.0f, dt / std::max(0.002f, tau * 0.35f)));
        if (env.level <= 1e-7f) {
            env.level = 0.0f;
            env.stage = EnvState::Idle;
        }
    }
    return static_cast<float>(env.level);
}

float Dm12Engine::advanceLfo(LfoState &lfo, int lfoIdx, float dt, float rateMod,
                             float delayMod, float slewMod, float shapeMod,
                             bool lockPhase, float lockedPhase) noexcept
{
    const int base = (lfoIdx == 0) ? P_LFO1_RATE : P_LFO2_RATE;
    const float rateNormRaw = static_cast<float>(program_.get(base + 0)) / 255.0f + rateMod;
    const float rateNorm = std::clamp(rateNormRaw, 0.0f, 1.0f);
    const float delayNorm = std::clamp(static_cast<float>(program_.get(base + 1)) / 255.0f + delayMod, 0.0f, 1.0f);
    const int baseShape = static_cast<int>(program_.get(base + 2));
    const int shape = std::clamp(baseShape + static_cast<int>(std::lround(shapeMod * 6.0f)), 0, NUM_LFO_SHAPES - 1);
    const bool arpSync = program_.get(base + 4) != 0;
    const float slewNorm = std::clamp(static_cast<float>(program_.get(base + 6)) / 255.0f + slewMod, 0.0f, 1.0f);

    lfo.prevOut = lfo.lastOut;
    lfo.wrapped = false;

    if (lockPhase) {
        const float nextPhase = std::fmod(lockedPhase + 4.0f, 1.0f);
        if (lfo.phaseInit && (lfo.phase - nextPhase) > 0.5f) {
            lfo.wrapped = true;
            lfo.shValue = lfo.shTarget;
            lfo.shTarget = randBipolar(lfo.rng);
        } else if (!lfo.phaseInit) {
            lfo.shValue = randBipolar(lfo.rng);
            lfo.shTarget = randBipolar(lfo.rng);
            lfo.phaseInit = true;
        }
        lfo.phase = nextPhase;
    } else {
        float freqHz = 1.0f;
        if (arpSync) {
            const int divIdx = std::clamp(static_cast<int>(rateNorm * static_cast<float>(NUM_SEQ_CLOCKS - 1) + 0.5f),
                                          0, NUM_SEQ_CLOCKS - 1);
            const double beatsPerCycle = lfoSyncBeatsPerCycle(divIdx);
            const double secPerCycle = (60.0 / effectiveBpm()) * beatsPerCycle;
            freqHz = static_cast<float>(1.0 / std::max(0.01, secPerCycle));
        } else {
            const float maxLfoHz = std::min(1280.0f, 0.4f / std::max(dt, 1e-6f));
            freqHz = lfoRateHz(rateNormRaw, maxLfoHz);
        }
        if (!lfo.phaseInit) {
            lfo.shValue = randBipolar(lfo.rng);
            lfo.shTarget = randBipolar(lfo.rng);
            lfo.phaseInit = true;
        }
        lfo.phase += freqHz * dt;
        if (lfo.phase >= 1.0f) {
            lfo.phase -= std::floor(lfo.phase);
            lfo.wrapped = true;
            lfo.shValue = lfo.shTarget;
            lfo.shTarget = randBipolar(lfo.rng);
        }
    }

    // Delay / Fade-in always advances with real dt (40% silent delay, 60% linear fade-in per §8.2.2)
    if (delayNorm <= 0.004f) {
        lfo.delayPhase = 1.0f;
        lfo.fadeGain = 1.0f;
    } else {
        const float totalDelaySec = envTimeSecLog2(delayNorm, 0.01f, 9.36413474f);
        lfo.delayPhase = std::min(1.0f, lfo.delayPhase + dt / totalDelaySec);
        lfo.fadeGain = (lfo.delayPhase <= 0.4f) ? 0.0f : (lfo.delayPhase - 0.4f) * (1.0f / 0.6f);
    }

    float rawWave = 0.0f;
    switch (shape) {
        case LFO_SINE:    rawWave = std::sin(lfo.phase * kTwoPi); break;
        case LFO_TRI:     rawWave = (lfo.phase < 0.25f) ? (lfo.phase * 4.0f)
                                  : (lfo.phase < 0.75f) ? (2.0f - lfo.phase * 4.0f)
                                                        : (lfo.phase * 4.0f - 4.0f); break;
        case LFO_SQUARE:  rawWave = (lfo.phase < 0.5f) ? 1.0f : -1.0f; break;
        case LFO_RAMP_UP: rawWave = 2.0f * lfo.phase - 1.0f; break;
        case LFO_RAMP_DN: rawWave = 1.0f - 2.0f * lfo.phase; break;
        case LFO_SH:      rawWave = lfo.shValue; break;
        case LFO_SG:      rawWave = lfo.shValue + (lfo.shTarget - lfo.shValue) * lfo.phase; break;
        default:          rawWave = std::sin(lfo.phase * kTwoPi); break;
    }

    if (slewNorm > 0.005f) {
        const float slewTau = 0.001f + slewNorm * slewNorm * 0.45f;
        const float coeff = 1.0f - std::exp(-dt / slewTau);
        lfo.slewState += (rawWave - lfo.slewState) * coeff;
        rawWave = lfo.slewState;
    } else {
        lfo.slewState = rawWave;
    }

    lfo.lastOut = rawWave * lfo.fadeGain;
    return lfo.lastOut;
}

float Dm12Engine::effectivePitchWheel(const Voice &v) const noexcept
{
    return (pitchBendHeldOnly_ && !v.gate) ? v.latchedPitchWheel : pitchWheelSmooth_;
}

float Dm12Engine::effectiveMpeBend(const Voice &v) const noexcept
{
    if (!isMpeMemberChannel(v.midiChannel)) {
        return 0.0f;
    }
    const auto &mpeCh = mpeChannels_[static_cast<size_t>(std::clamp(v.midiChannel, 0, 15))];
    return (pitchBendHeldOnly_ && !v.gate) ? v.latchedMpeBend : mpeCh.pitchBend;
}

float Dm12Engine::readModSource(const Voice &v, int src, float lfo1Val, float lfo2Val) const noexcept
{
    const bool mpeMember = isMpeMemberChannel(v.midiChannel);
    const auto &mpeCh = mpeChannels_[static_cast<size_t>(std::clamp(v.midiChannel, 0, 15))];

    switch (src) {
        case MSRC_NONE:        return 0.0f;
        case MSRC_PITCH_BEND:  return std::clamp(effectivePitchWheel(v) + effectiveMpeBend(v), -1.0f, 1.0f);
        case MSRC_MOD_WHEEL:   return modWheelSmooth_;
        case MSRC_FOOT_CTRL:   return footCtrl_;
        case MSRC_BREATH_CTRL: return breathCtrl_;
        case MSRC_PRESSURE:    return std::max({aftertouchSmooth_, v.polyPressure, mpeMember ? mpeCh.pressure : 0.0f});
        case MSRC_LFO1:        return lfo1Val;
        case MSRC_LFO2:        return lfo2Val;
        case MSRC_ENV1:        return static_cast<float>(v.env1.level);
        case MSRC_ENV2:        return static_cast<float>(v.env2.level);
        case MSRC_ENV3:        return static_cast<float>(v.env3.level);
        case MSRC_NOTE_NUM:    return (static_cast<float>(v.midiNote) - 60.0f) / 60.0f;
        case MSRC_NOTE_VEL:    return v.velocity;
        case MSRC_CTRL_SEQ:    return seqCurrentVal_;
        case MSRC_LFO1_UNI:    return 0.5f * (lfo1Val + 1.0f);
        case MSRC_LFO2_UNI:    return 0.5f * (lfo2Val + 1.0f);
        case MSRC_LFO1_FADE:   return v.lfo1.fadeGain;
        case MSRC_LFO2_FADE:   return v.lfo2.fadeGain;
        case MSRC_NOTEOFF_VEL: return v.releaseVel;
        case MSRC_VOICE_NUM: {
            const int denom = std::max(1, maxVoiceLimitForMode() - 1);
            return std::clamp(static_cast<float>(&v - voices_.data()) / static_cast<float>(denom), 0.0f, 1.0f);
        }
        case MSRC_CC_X:        return ccX_;
        case MSRC_CC_Y:        return mpeMember ? mpeCh.slide : ccY_;
        case MSRC_CC_Z:        return ccZ_;
        case MSRC_UNI_VOICE:   return (v.unisonCount > 1)
                                    ? (2.0f * static_cast<float>(v.unisonIndex) / static_cast<float>(v.unisonCount - 1) - 1.0f)
                                    : 0.0f;
        case MSRC_EXPRESSION:  return expression_;
        default:               return 0.0f;
    }
}

void Dm12Engine::rebuildModMatrixCache() noexcept
{
    std::array<int, NUM_MOD_SLOTS> srcs{};
    std::array<int, NUM_MOD_SLOTS> dsts{};
    std::array<float, NUM_MOD_SLOTS> baseDepths{};
    std::array<bool, NUM_MOD_SLOTS> canBeNonZero{};

    for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
        srcs[static_cast<size_t>(s)] = program_.modSource(s);
        dsts[static_cast<size_t>(s)] = program_.modDest(s);
        const int signedDep = program_.modDepthSigned(s);
        baseDepths[static_cast<size_t>(s)] = static_cast<float>(signedDep) * (1.0f / 128.0f);
        canBeNonZero[static_cast<size_t>(s)] = (signedDep != 0);
    }

    for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
        const int dst = dsts[static_cast<size_t>(s)];
        if (srcs[static_cast<size_t>(s)] != MSRC_NONE && canBeNonZero[static_cast<size_t>(s)]
            && dst >= MDST_MOD1_DEP && dst <= MDST_MOD8_DEP) {
            canBeNonZero[static_cast<size_t>(dst - MDST_MOD1_DEP)] = true;
        }
    }

    numActiveModSlots_ = 0;
    uint8_t neededMask = 0;
    for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
        const int src = srcs[static_cast<size_t>(s)];
        const int dst = dsts[static_cast<size_t>(s)];
        if (src == MSRC_NONE || dst == MDST_NONE || !canBeNonZero[static_cast<size_t>(s)]) {
            continue;
        }
        if (dst >= MDST_MOD1_DEP && dst <= MDST_FX_LAST) {
            continue;
        }
        activeModSlots_[static_cast<size_t>(numActiveModSlots_++)] = {
            static_cast<uint8_t>(s),
            static_cast<uint8_t>(src),
            static_cast<uint8_t>(dst),
            baseDepths[static_cast<size_t>(s)]
        };
        neededMask |= static_cast<uint8_t>(1u << s);
    }

    numActiveMetaModSlots_ = 0;
    if (numActiveModSlots_ == 0) {
        return;
    }

    for (int s = NUM_MOD_SLOTS - 1; s >= 0; --s) {
        const int dst = dsts[static_cast<size_t>(s)];
        if (srcs[static_cast<size_t>(s)] != MSRC_NONE && canBeNonZero[static_cast<size_t>(s)]
            && dst >= MDST_MOD1_DEP && dst <= MDST_MOD8_DEP) {
            const int target = dst - MDST_MOD1_DEP;
            if ((neededMask & (1u << target)) != 0) {
                neededMask |= static_cast<uint8_t>(1u << s);
            }
        }
    }

    for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
        const int dst = dsts[static_cast<size_t>(s)];
        if (srcs[static_cast<size_t>(s)] != MSRC_NONE && canBeNonZero[static_cast<size_t>(s)]
            && dst >= MDST_MOD1_DEP && dst <= MDST_MOD8_DEP) {
            const int target = dst - MDST_MOD1_DEP;
            if ((neededMask & (1u << target)) != 0) {
                activeMetaModSlots_[static_cast<size_t>(numActiveMetaModSlots_++)] = {
                    static_cast<uint8_t>(s),
                    static_cast<uint8_t>(srcs[static_cast<size_t>(s)]),
                    static_cast<uint8_t>(target),
                    baseDepths[static_cast<size_t>(s)]
                };
            }
        }
    }
}

void Dm12Engine::applyModDest(int dst, float amt, ModAccum &out) noexcept
{
    switch (dst) {
        case MDST_LFO1_RATE:  out.lfo1Rate  += amt; break;
        case MDST_LFO1_DELAY: out.lfo1Delay += amt; break;
        case MDST_LFO1_SLEW:  out.lfo1Slew  += amt; break;
        case MDST_LFO1_SHAPE: out.lfo1Shape += amt; break;
        case MDST_LFO2_RATE:  out.lfo2Rate  += amt; break;
        case MDST_LFO2_DELAY: out.lfo2Delay += amt; break;
        case MDST_LFO2_SLEW:  out.lfo2Slew  += amt; break;
        case MDST_LFO2_SHAPE: out.lfo2Shape += amt; break;
        case MDST_OSC12_PITCH: out.osc12Pitch += amt * 24.0f; break;
        case MDST_OSC1_PITCH:  out.osc1Pitch  += amt * 24.0f; break;
        case MDST_OSC2_PITCH:  out.osc2Pitch  += amt * 24.0f; break;
        case MDST_OSC1_PM_DEP: out.osc1PmDep  += amt; break;
        case MDST_PWM_DEPTH:   out.pwmDep     += amt; break;
        case MDST_TMOD_DEPTH:  out.tmodDep    += amt; break;
        case MDST_OSC2_PM_DEP: out.osc2PmDep  += amt; break;
        case MDST_PORTA_TIME:  out.portaTime  += amt; break;
        case MDST_VCF_FREQ:    out.vcfFreq    += amt; break;
        case MDST_VCF_RES:     out.vcfRes     += amt; break;
        case MDST_VCF_ENV:     out.vcfEnv     += amt; break;
        case MDST_VCF_LFO:     out.vcfLfo     += amt; break;
        case MDST_ENV_RATES:
            for (int e = 0; e < 3; ++e) {
                out.envA[e] += amt;
                out.envD[e] += amt;
                out.envR[e] += amt;
            }
            break;
        case MDST_ALL_ATK: for (int e = 0; e < 3; ++e) out.envA[e] += amt; break;
        case MDST_ALL_DEC: for (int e = 0; e < 3; ++e) out.envD[e] += amt; break;
        case MDST_ALL_SUS: for (int e = 0; e < 3; ++e) out.envS[e] += amt; break;
        case MDST_ALL_REL: for (int e = 0; e < 3; ++e) out.envR[e] += amt; break;
        case MDST_ENV1_RATES: out.envA[0] += amt; out.envD[0] += amt; out.envR[0] += amt; break;
        case MDST_ENV2_RATES: out.envA[1] += amt; out.envD[1] += amt; out.envR[1] += amt; break;
        case MDST_ENV3_RATES: out.envA[2] += amt; out.envD[2] += amt; out.envR[2] += amt; break;
        case MDST_ENV1_CURVES: out.envAC[0] += amt; out.envDC[0] += amt; out.envSC[0] += amt; out.envRC[0] += amt; break;
        case MDST_ENV2_CURVES: out.envAC[1] += amt; out.envDC[1] += amt; out.envSC[1] += amt; out.envRC[1] += amt; break;
        case MDST_ENV3_CURVES: out.envAC[2] += amt; out.envDC[2] += amt; out.envSC[2] += amt; out.envRC[2] += amt; break;
        case MDST_ENV1_A:  out.envA[0]  += amt; break;
        case MDST_ENV1_D:  out.envD[0]  += amt; break;
        case MDST_ENV1_S:  out.envS[0]  += amt; break;
        case MDST_ENV1_R:  out.envR[0]  += amt; break;
        case MDST_ENV1_AC: out.envAC[0] += amt; break;
        case MDST_ENV1_DC: out.envDC[0] += amt; break;
        case MDST_ENV1_SC: out.envSC[0] += amt; break;
        case MDST_ENV1_RC: out.envRC[0] += amt; break;
        case MDST_ENV2_A:  out.envA[1]  += amt; break;
        case MDST_ENV2_D:  out.envD[1]  += amt; break;
        case MDST_ENV2_S:  out.envS[1]  += amt; break;
        case MDST_ENV2_R:  out.envR[1]  += amt; break;
        case MDST_ENV2_AC: out.envAC[1] += amt; break;
        case MDST_ENV2_DC: out.envDC[1] += amt; break;
        case MDST_ENV2_SC: out.envSC[1] += amt; break;
        case MDST_ENV2_RC: out.envRC[1] += amt; break;
        case MDST_ENV3_A:  out.envA[2]  += amt; break;
        case MDST_ENV3_D:  out.envD[2]  += amt; break;
        case MDST_ENV3_S:  out.envS[2]  += amt; break;
        case MDST_ENV3_R:  out.envR[2]  += amt; break;
        case MDST_ENV3_AC: out.envAC[2] += amt; break;
        case MDST_ENV3_DC: out.envDC[2] += amt; break;
        case MDST_ENV3_SC: out.envSC[2] += amt; break;
        case MDST_ENV3_RC: out.envRC[2] += amt; break;
        case MDST_VCA_ALL:    out.vcaAll    += amt; break;
        case MDST_VCA_ACTIVE: out.vcaActive += amt; break;
        case MDST_VCA_ENV_DEP: out.vcaEnvDep += amt; break;
        case MDST_PAN_SPREAD: out.panSpread += amt; break;
        case MDST_VCA_PAN:    out.vcaPan    += amt; break;
        case MDST_OSC2_LVL:   out.osc2Lvl   += amt; break;
        case MDST_NOISE_LVL:  out.noiseLvl  += amt; break;
        case MDST_HPF_FREQ:   out.hpfFreq   += amt; break;
        case MDST_UNI_DETUNE: out.uniDetune += amt; break;
        case MDST_OSC_DRIFT:  out.oscDrift  += amt; break;
        case MDST_PARAM_DRIFT: out.paramDrift += amt; break;
        case MDST_DRIFT_RATE: out.driftRate += amt; break;
        case MDST_ARP_GATE:   out.arpGate   += amt; break;
        case MDST_SEQ_SLEW:   out.seqSlew   += amt; break;
        case MDST_OSC12_FINE: out.osc12Fine += amt * 2.0f; break;
        case MDST_OSC1_FINE:  out.osc1Fine  += amt * 2.0f; break;
        case MDST_OSC2_FINE:  out.osc2Fine  += amt * 2.0f; break;
        default: break;
    }
}

void Dm12Engine::evaluateModMatrix(const Voice &v, float lfo1Val, float lfo2Val,
                                   ModAccum &out) const noexcept
{
    out = ModAccum{};
    if (numActiveMetaModSlots_ == 0) {
        for (int i = 0; i < numActiveModSlots_; ++i) {
            const auto &ms = activeModSlots_[static_cast<size_t>(i)];
            const float amt = readModSource(v, ms.src, lfo1Val, lfo2Val) * ms.baseDepth;
            if (amt != 0.0f) {
                applyModDest(ms.dst, amt, out);
            }
        }
        return;
    }

    std::array<float, NUM_MOD_SLOTS> depths{};
    for (int i = 0; i < numActiveMetaModSlots_; ++i) {
        const auto &ms = activeMetaModSlots_[static_cast<size_t>(i)];
        depths[ms.slot] = ms.baseDepth;
    }
    for (int i = 0; i < numActiveModSlots_; ++i) {
        const auto &ms = activeModSlots_[static_cast<size_t>(i)];
        depths[ms.slot] = ms.baseDepth;
    }
    for (int i = 0; i < numActiveMetaModSlots_; ++i) {
        const auto &ms = activeMetaModSlots_[static_cast<size_t>(i)];
        const float srcVal = readModSource(v, ms.src, lfo1Val, lfo2Val);
        depths[ms.dst] = std::clamp(depths[ms.dst] + srcVal * depths[ms.slot], -1.5f, 1.5f);
    }
    for (int i = 0; i < numActiveModSlots_; ++i) {
        const auto &ms = activeModSlots_[static_cast<size_t>(i)];
        const float dep = depths[ms.slot];
        if (dep == 0.0f) {
            continue;
        }
        const float amt = readModSource(v, ms.src, lfo1Val, lfo2Val) * dep;
        if (amt != 0.0f) {
            applyModDest(ms.dst, amt, out);
        }
    }
}

void Dm12Engine::initControlSequencerStep() noexcept
{
    seqStep_ = 0;
    seqPhaseSamples_ = 0.0;
    seqStoppedOneShot_ = false;
    if (program_.get(P_SEQ_ENABLE) == 0) {
        seqTargetVal_ = 0.0f;
        seqCurrentVal_ = 0.0f;
        return;
    }
    const int length = std::clamp(static_cast<int>(program_.get(P_SEQ_LENGTH)) + 1, 1, NUM_SEQ_STEPS);
    for (int i = 0; i < length; ++i) {
        const uint8_t raw = program_.get(P_SEQ_STEP1 + i);
        if (raw != 0) {
            seqStep_ = i;
            seqTargetVal_ = (static_cast<float>(raw) - 128.0f) / 127.0f;
            seqCurrentVal_ = seqTargetVal_;
            return;
        }
    }
    seqTargetVal_ = 0.0f;
    seqCurrentVal_ = 0.0f;
}

void Dm12Engine::advanceControlSequencer(float dt)
{
    seqStepPulse_ = false;
    if (program_.get(P_SEQ_ENABLE) == 0) {
        seqCurrentVal_ = 0.0f;
        return;
    }

    const int length = std::clamp(static_cast<int>(program_.get(P_SEQ_LENGTH)) + 1, 1, NUM_SEQ_STEPS);
    const double beatsPerStep = seqClockBeatsPerStep(program_.get(P_SEQ_CLOCK));
    const double baseStepSec = (60.0 / effectiveBpm()) * beatsPerStep;
    const double swingFrac = static_cast<double>(std::min<uint8_t>(program_.get(P_SEQ_SWING), 25)) / 50.0;
    const double stepSec = baseStepSec * ((seqStep_ & 1) ? (1.0 - swingFrac * 0.5) : (1.0 + swingFrac * 0.5));
    const double stepSamples = std::max(64.0, stepSec * sampleRate_);

    if (!seqStoppedOneShot_) {
        seqPhaseSamples_ += static_cast<double>(dt) * sampleRate_;
        if (seqPhaseSamples_ >= stepSamples) {
            seqPhaseSamples_ -= stepSamples;
            int attempts = 0;
            do {
                ++seqStep_;
                if (seqStep_ >= length) {
                    if (program_.get(P_SEQ_KEY_LOOP) == 1) {
                        seqStep_ = length - 1;
                        seqStoppedOneShot_ = true;
                        break;
                    }
                    seqStep_ = 0;
                }
                ++attempts;
            } while (program_.get(P_SEQ_STEP1 + seqStep_) == 0 && attempts < length);

            const uint8_t rawStep = program_.get(P_SEQ_STEP1 + seqStep_);
            if (rawStep != 0) {
                seqTargetVal_ = (static_cast<float>(rawStep) - 128.0f) / 127.0f;
                seqStepPulse_ = true;
            }
        }
    }

    if (seqPhaseSamples_ < static_cast<double>(dt) * sampleRate_ * 2.0 && !seqStoppedOneShot_) {
        const uint8_t rawStep = program_.get(P_SEQ_STEP1 + std::clamp(seqStep_, 0, length - 1));
        if (rawStep != 0) {
            seqTargetVal_ = (static_cast<float>(rawStep) - 128.0f) / 127.0f;
        }
    }

    const float slewNorm = std::clamp(static_cast<float>(program_.get(P_SEQ_SLEW)) / 255.0f + globalSeqSlewMod_, 0.0f, 1.0f);
    if (slewNorm < 0.01f) {
        seqCurrentVal_ = seqTargetVal_;
    } else {
        const float tau = 0.002f + slewNorm * slewNorm * 0.6f;
        const float coeff = 1.0f - std::exp(-dt / tau);
        seqCurrentVal_ += (seqTargetVal_ - seqCurrentVal_) * coeff;
    }
}

void Dm12Engine::rebuildArpSequence()
{
    arpSeqCount_ = 0;
    if (arpHeldCount_ <= 0) {
        return;
    }

    const int mode = std::clamp<int>(program_.get(P_ARP_MODE), 0, NUM_ARP_MODES - 1);
    const int octaves = std::clamp<int>(program_.get(P_ARP_OCTAVES), 0, 5) + 1;

    struct ArpEntry { int note; float vel; };
    std::array<ArpEntry, MAX_ARP_NOTES> base{};
    const int heldCount = std::min(arpHeldCount_, static_cast<int>(base.size()));
    for (int i = 0; i < heldCount; ++i) {
        base[static_cast<size_t>(i)] = {arpHeldNotes_[static_cast<size_t>(i)], arpHeldVels_[static_cast<size_t>(i)]};
    }

    if (mode != 9) {
        std::sort(base.begin(), base.begin() + heldCount,
                  [](const ArpEntry &a, const ArpEntry &b) { return a.note < b.note; });
    }

    auto pushNote = [&](int n, float v) {
        if (arpSeqCount_ < static_cast<int>(arpSeqNotes_.size()) && n >= 0 && n <= 127) {
            arpSeqNotes_[static_cast<size_t>(arpSeqCount_)] = n;
            arpSeqVels_[static_cast<size_t>(arpSeqCount_)] = v;
            ++arpSeqCount_;
        }
    };

    std::array<ArpEntry, 128> ladder{};
    int ladderLen = 0;
    for (int oct = 0; oct < octaves; ++oct) {
        for (int i = 0; i < heldCount && ladderLen < 128; ++i) {
            const int n = base[static_cast<size_t>(i)].note + oct * 12;
            if (n <= 127) {
                ladder[static_cast<size_t>(ladderLen++)] = {n, base[static_cast<size_t>(i)].vel};
            }
        }
    }
    if (ladderLen == 0) {
        return;
    }

    switch (mode) {
        case 0:
        case 8:
        case 9:
        case 10:
            for (int i = 0; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            break;
        case 1:
            for (int i = ladderLen - 1; i >= 0; --i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            break;
        case 2:
            for (int i = 0; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            for (int i = ladderLen - 2; i >= 1; --i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            break;
        case 3:
            for (int i = 1; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            pushNote(ladder[0].note + 12, ladder[0].vel);
            break;
        case 4:
            pushNote(ladder[static_cast<size_t>(ladderLen - 1)].note - 12, ladder[static_cast<size_t>(ladderLen - 1)].vel);
            for (int i = ladderLen - 2; i >= 0; --i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            break;
        case 5:
            for (int i = 1; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            pushNote(ladder[0].note + 12, ladder[0].vel);
            for (int i = ladderLen - 1; i >= 1; --i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            break;
        case 6:
            for (int i = 1; i < ladderLen; ++i) {
                pushNote(ladder[0].note, ladder[0].vel);
                pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            }
            if (ladderLen == 1) pushNote(ladder[0].note, ladder[0].vel);
            break;
        case 7:
            for (int i = ladderLen - 2; i >= 0; --i) {
                pushNote(ladder[static_cast<size_t>(ladderLen - 1)].note, ladder[static_cast<size_t>(ladderLen - 1)].vel);
                pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            }
            if (ladderLen == 1) pushNote(ladder[0].note, ladder[0].vel);
            break;
        default:
            for (int i = 0; i < ladderLen; ++i) pushNote(ladder[static_cast<size_t>(i)].note, ladder[static_cast<size_t>(i)].vel);
            break;
    }

    if (arpSeqPos_ >= arpSeqCount_) {
        arpSeqPos_ = 0;
    }
}

void Dm12Engine::stopArpActiveNotes(int sampleOffsetInBlock)
{
    for (int i = 0; i < arpPlayingCount_; ++i) {
        const int n = arpPlayingNotes_[static_cast<size_t>(i)];
        releaseNoteDirect(n, 0.5f, true);
        emitMidiOut(sampleOffsetInBlock, n, 0.5f, false, 0);
    }
    arpPlayingCount_ = 0;
}

void Dm12Engine::advanceArpeggiator(float dt, int sampleOffsetInBlock)
{
    if (program_.get(P_ARP_ON) == 0 || arpSeqCount_ <= 0) {
        telemetry_.arpRunning = false;
        return;
    }

    telemetry_.arpRunning = true;

    if (arpPlayingCount_ > 0) {
        arpGateTimer_ -= static_cast<double>(dt);
        if (arpGateTimer_ <= 0.0) {
            stopArpActiveNotes(sampleOffsetInBlock);
        }
    }

    arpStepTimer_ -= static_cast<double>(dt);
    if (arpStepTimer_ > 0.0) {
        return;
    }

    const double beatsPerStep = arpClockBeatsPerStep(program_.get(P_ARP_CLOCK));
    const double baseSec = (60.0 / effectiveBpm()) * beatsPerStep;
    const double swingFrac = static_cast<double>(std::min<uint8_t>(program_.get(P_ARP_SWING), 25)) / 50.0;
    const double stepSec = std::max(0.012, baseSec * ((arpPatternPos_ & 1) ? (1.0 - swingFrac * 0.5) : (1.0 + swingFrac * 0.5)));
    arpStepTimer_ += stepSec;
    if (arpStepTimer_ < 0.0) {
        arpStepTimer_ = stepSec;
    }

    const ArpPattern *pat = activeArpPattern(program_.get(P_ARP_PATTERN));
    const int patLen = pat ? std::clamp<int>(pat->length, 1, MAX_ARP_PATTERN_STEPS) : 1;
    const int stepIdx = arpPatternPos_ % patLen;
    const ArpStep step = pat ? pat->steps[static_cast<size_t>(stepIdx)] : ArpStep{};
    const ArpStep nextStep = pat ? pat->steps[static_cast<size_t>((stepIdx + 1) % patLen)] : ArpStep{};
    const bool tiedToNext = (nextStep.gate == ARP_GATE_TIE);
    telemetry_.arpCurrentStep = stepIdx;
    arpPatternPos_ = (stepIdx + 1) % patLen;

    const float baseGate = static_cast<float>(program_.get(P_ARP_GATE)) / 255.0f + globalArpGateMod_;
    const float baseGateFrac = std::clamp(0.08f + baseGate * 0.90f, 0.05f, 0.98f);

    if (step.gate == ARP_GATE_TIE) {
        if (arpPlayingCount_ > 0) {
            arpGateTimer_ = tiedToNext ? (stepSec + 1.0) : (stepSec * static_cast<double>(baseGateFrac));
        }
        return;
    }

    stopArpActiveNotes(sampleOffsetInBlock);
    if (step.velocity == 0 || step.gate == ARP_GATE_REST) {
        return;
    }

    const float gateScale = static_cast<float>(std::min<uint8_t>(step.gate, 200)) * 0.01f;
    const float gateFrac = std::clamp(baseGateFrac * gateScale, 0.05f, 0.99f);
    arpGateTimer_ = tiedToNext ? (stepSec + 1.0) : (stepSec * static_cast<double>(gateFrac));
    const float velScale = static_cast<float>(std::min<uint8_t>(step.velocity, 127)) * 0.01f;

    const int mode = program_.get(P_ARP_MODE);

    if (mode == 10) {
        // CHORD mode: expand across P_ARP_OCTAVES with preserved per-note velocities
        const int octaves = std::clamp<int>(program_.get(P_ARP_OCTAVES), 0, 5) + 1;
        const int octShift = (arpChordOctPos_ % octaves) * 12;
        arpChordOctPos_ = (arpChordOctPos_ + 1) % octaves;
        const int count = std::min(arpHeldCount_, static_cast<int>(arpPlayingNotes_.size()));
        for (int i = 0; i < count; ++i) {
            const int n = arpHeldNotes_[static_cast<size_t>(i)] + octShift;
            if (n < 0 || n > 127) continue;
            const float stepVel = std::clamp(arpHeldVels_[static_cast<size_t>(i)] * velScale, 0.01f, 1.0f);
            triggerNoteDirect(n, stepVel, n, true, 0);
            emitMidiOut(sampleOffsetInBlock, n, stepVel, true, 0);
            arpPlayingNotes_[static_cast<size_t>(arpPlayingCount_++)] = n;
        }
        return;
    }

    int idx = arpSeqPos_;
    if (mode == 8) {
        idx = static_cast<int>(xorshift32(arpRng_) % static_cast<uint32_t>(arpSeqCount_));
    } else {
        arpSeqPos_ = (arpSeqPos_ + 1) % arpSeqCount_;
    }

    const int note = arpSeqNotes_[static_cast<size_t>(idx)];
    const float vel = std::clamp(arpSeqVels_[static_cast<size_t>(idx)] * velScale, 0.01f, 1.0f);
    triggerNoteDirect(note, vel, note, true, 0);
    emitMidiOut(sampleOffsetInBlock, note, vel, true, 0);
    arpPlayingNotes_[0] = note;
    arpPlayingCount_ = 1;
}

float Dm12Engine::nextNoiseSample(Voice &v) noexcept
{
    const float white = randBipolar(v.rng) * noiseSrScale_;
    v.pinkB0 = pinkA0_ * v.pinkB0 + white * pinkG0_;
    v.pinkB1 = pinkA1_ * v.pinkB1 + white * pinkG1_;
    v.pinkB2 = pinkA2_ * v.pinkB2 + white * pinkG2_;
    const float pink = v.pinkB0 + v.pinkB1 + v.pinkB2 + white * 0.1848f;
    v.pinkLow = pinkLowA_ * v.pinkLow + (1.0f - pinkLowA_) * pink;
    return (pink - v.pinkLow) * kNoiseGain;
}

void Dm12Engine::render(float *outL, float *outR, int numSamples)
{
    renderMultiOut(outL, outR, nullptr, nullptr, nullptr, nullptr, numSamples);
}

void Dm12Engine::renderMultiOut(float *mainL, float *mainR,
                                float *aux1L, float *aux1R,
                                float *aux2L, float *aux2R,
                                int numSamples)
{
    if (!mainL || !mainR || numSamples <= 0) {
        return;
    }

    const bool hasAux1 = (aux1L != nullptr && aux1R != nullptr);
    const bool hasAux2 = (aux2L != nullptr && aux2R != nullptr);

    std::memset(mainL, 0, sizeof(float) * static_cast<size_t>(numSamples));
    std::memset(mainR, 0, sizeof(float) * static_cast<size_t>(numSamples));
    if (hasAux1) {
        std::memset(aux1L, 0, sizeof(float) * static_cast<size_t>(numSamples));
        std::memset(aux1R, 0, sizeof(float) * static_cast<size_t>(numSamples));
    }
    if (hasAux2) {
        std::memset(aux2L, 0, sizeof(float) * static_cast<size_t>(numSamples));
        std::memset(aux2R, 0, sizeof(float) * static_cast<size_t>(numSamples));
    }

    const int osFactor = oversampleFactor_;
    const float osSampleRate = static_cast<float>(sampleRate_) * static_cast<float>(osFactor);
    const float osInvSampleRate = invSampleRate_ / static_cast<float>(osFactor);

    const float osc1RangeSt = oscRangeSemitones(program_.get(P_OSC1_RANGE));
    const float osc2RangeSt = oscRangeSemitones(program_.get(P_OSC2_RANGE));
    const float osc2PitchBaseSt = osc2PitchSemitones(program_.get(P_OSC2_PITCH));
    const float transposeSt = static_cast<float>(program_.transposeSemitones() + globalTranspose_);
    const bool osc1SawEn = program_.get(P_OSC1_SAW_EN) != 0;
    const bool osc1PulseEn = program_.get(P_OSC1_PULSE_EN) != 0;
    const bool oscSyncEn = program_.get(P_OSC_SYNC_EN) != 0;
    const bool osc1PmOnly = program_.get(P_OSC1_PMOD_MODE) != 0;
    const int osc1PwmSrc = program_.get(P_OSC1_PWM_SRC);
    const int osc2TmodSrc = program_.get(P_OSC2_TMOD_SRC);
    const int osc1PmSel = program_.get(P_OSC1_PMOD_SEL);
    const int osc2PmSel = program_.get(P_OSC2_PMOD_SEL);
    const float osc1PwmBase = static_cast<float>(program_.get(P_OSC1_PWM_DEPTH)) / 255.0f;
    const float osc2TmodBase = static_cast<float>(program_.get(P_OSC2_TMOD_DEPTH)) / 255.0f;
    const float osc1PmBase = static_cast<float>(program_.get(P_OSC1_PMOD_DEPTH)) / 255.0f;
    const float osc2PmBase = static_cast<float>(program_.get(P_OSC2_PMOD_DEPTH)) / 255.0f;
    const float osc1AftPm = static_cast<float>(program_.get(P_OSC1_AFT_PITCH)) / 255.0f;
    const float osc1MwPm = static_cast<float>(program_.get(P_OSC1_MW_PITCH)) / 255.0f;
    const float osc2AftPm = static_cast<float>(program_.get(P_OSC2_AFT_PITCH)) / 255.0f;
    const float osc2MwPm = static_cast<float>(program_.get(P_OSC2_MW_PITCH)) / 255.0f;
    const float osc2LvlBase = static_cast<float>(program_.get(P_OSC2_LEVEL)) / 255.0f;
    const float noiseLvlBase = static_cast<float>(program_.get(P_NOISE_LEVEL)) / 255.0f;

    const float vcfFreqBase = static_cast<float>(program_.get(P_VCF_FREQ)) / 255.0f;
    const float vcfResBase = static_cast<float>(program_.get(P_VCF_RES)) / 255.0f;
    const float vcfEnvBase = static_cast<float>(program_.get(P_VCF_ENV_DEPTH)) / 255.0f;
    const float vcfEnvVel = static_cast<float>(program_.get(P_VCF_ENV_VEL)) / 255.0f;
    const float vcfPbFreq = static_cast<float>(program_.get(P_VCF_PBEND_FREQ)) / 255.0f;
    const float vcfLfoBase = static_cast<float>(program_.get(P_VCF_LFO_DEPTH)) / 255.0f;
    const int vcfLfoSel = program_.get(P_VCF_LFO_SEL);
    const float vcfAftLfo = static_cast<float>(program_.get(P_VCF_AFT_LFO)) / 255.0f;
    const float vcfMwLfo = static_cast<float>(program_.get(P_VCF_MW_LFO)) / 255.0f;
    const float vcfKybd = static_cast<float>(program_.get(P_VCF_KYBD)) / 255.0f;
    const float vcfEnvPol = (program_.get(P_VCF_ENV_POL) != 0) ? 1.0f : -1.0f;
    const bool vcf2Pole = program_.get(P_VCF_2POLE) != 0;

    const float vcaLvlDb = (static_cast<float>(program_.get(P_VCA_LEVEL)) / 255.0f) * 18.0f - 12.0f;
    const float vcaLvlGain = fastExp2f(vcaLvlDb * 0.166096405f);
    const float vcaEnvDepBase = static_cast<float>(program_.get(P_VCA_ENV_DEPTH)) / 255.0f;
    const float vcaVelSens = static_cast<float>(program_.get(P_VCA_VEL_SENS)) / 255.0f;
    const float panSpreadTarget = (static_cast<float>(program_.get(P_VCA_PAN_SPREAD)) - 128.0f) / 127.0f;
    const float uniDetuneTarget = static_cast<float>(program_.get(P_UNISON_DETUNE)) / 255.0f;
    if (unisonSmoothSnap_) {
        panSpreadSmooth_ = panSpreadTarget;
        uniDetuneSmooth_ = uniDetuneTarget;
        unisonSmoothSnap_ = false;
    }
    const float voiceDriftBase = static_cast<float>(program_.get(P_VOICE_DRIFT)) / 255.0f;
    const float paramDriftBase = static_cast<float>(program_.get(P_PARAM_DRIFT)) / 255.0f;
    const float driftRateBase = static_cast<float>(program_.get(P_DRIFT_RATE)) / 255.0f;

    const float portaTimeBase = static_cast<float>(program_.get(P_PORTA_TIME)) / 255.0f;
    const int portaMode = program_.get(P_PORTA_MODE);
    const float portaBal = (static_cast<float>(program_.get(P_PORTA_BALANCE)) - 128.0f) / 127.0f;
    const int pbUp = (pitchBendRangeOverride_ > 0) ? pitchBendRangeOverride_ : std::clamp<int>(program_.pitchBendUp(), -24, 24);
    const int pbDn = (pitchBendRangeOverride_ > 0) ? pitchBendRangeOverride_ : std::clamp<int>(program_.pitchBendDown(), -24, 24);

    const uint8_t lfo1MonoMode = program_.get(P_LFO1_MONO_MODE);
    const uint8_t lfo2MonoMode = program_.get(P_LFO2_MONO_MODE);

    const float hpfRawBase = static_cast<float>(program_.get(P_HPF_FREQ)) / 255.0f;
    const bool bassBoostOn = program_.get(P_BASS_BOOST) != 0;

    float peakL = 0.0f;
    float peakR = 0.0f;

    // Pre-allocated stack buffers for oversampled chunk accumulation (max 8 * 4 = 32 samples)
    std::array<float, kCtrlRateStride * 4> osMainL{}, osMainR{};
    std::array<float, kCtrlRateStride * 4> osAux1L{}, osAux1R{};
    std::array<float, kCtrlRateStride * 4> osAux2L{}, osAux2R{};
    const ModAccum zeroMod{};
    VoiceBatch batch;

    int offset = 0;
    while (offset < numSamples) {
        const int chunk = std::min(kCtrlRateStride, numSamples - offset);
        const int osChunk = chunk * osFactor;
        const float dt = invSampleRate_ * static_cast<float>(chunk);
        const float smoothCoeff = 1.0f - std::exp(-dt / 0.008f);
        const float invOsChunk = 1.0f / static_cast<float>(osChunk);

        // Smooth continuous performance controllers using actual chunk dt
        pitchWheelSmooth_ += (pitchWheel_ - pitchWheelSmooth_) * smoothCoeff;
        modWheelSmooth_ += (modWheel_ - modWheelSmooth_) * smoothCoeff;
        aftertouchSmooth_ += (aftertouch_ - aftertouchSmooth_) * smoothCoeff;
        masterVolumeSmooth_ += (masterVolume_ - masterVolumeSmooth_) * smoothCoeff;
        panSpreadSmooth_ += (panSpreadTarget - panSpreadSmooth_) * smoothCoeff;
        uniDetuneSmooth_ += (uniDetuneTarget - uniDetuneSmooth_) * smoothCoeff;
        const float panSpreadBase = panSpreadSmooth_;
        const float uniDetuneBase = uniDetuneSmooth_;
        analogTime_ += static_cast<double>(dt);
        if (unison_.model) {
            thermal_ = 0.25f * openam_unison::wander(static_cast<uint32_t>(MAX_VOICES), 0.15 * analogTime_);
        }

        // Advance Global LFOs ONCE per chunk using previous chunk's global mod cache
        const float gLfo1 = advanceLfo(globalLfo1_, 0, dt,
                                       lastGlobalLfo1Mod_.rate, lastGlobalLfo1Mod_.delay,
                                       lastGlobalLfo1Mod_.slew, lastGlobalLfo1Mod_.shape);
        const float gLfo2 = advanceLfo(globalLfo2_, 1, dt,
                                       lastGlobalLfo2Mod_.rate, lastGlobalLfo2Mod_.delay,
                                       lastGlobalLfo2Mod_.slew, lastGlobalLfo2Mod_.shape);

        // Sequencer & Arpeggiator
        advanceControlSequencer(dt);
        advanceArpeggiator(dt, blockSampleOffset_ + offset);

        std::fill(osMainL.begin(), osMainL.begin() + osChunk, 0.0f);
        std::fill(osMainR.begin(), osMainR.begin() + osChunk, 0.0f);
        if (hasAux1) {
            std::fill(osAux1L.begin(), osAux1L.begin() + osChunk, 0.0f);
            std::fill(osAux1R.begin(), osAux1R.begin() + osChunk, 0.0f);
        }
        if (hasAux2) {
            std::fill(osAux2L.begin(), osAux2L.begin() + osChunk, 0.0f);
            std::fill(osAux2R.begin(), osAux2R.begin() + osChunk, 0.0f);
        }

        int activeCount = 0;
        bool analogBus = false;
        float lastEnv1 = 0.0f, lastEnv2 = 0.0f, lastEnv3 = 0.0f;
        float chunkHpfMod = 0.0f;
        float chunkArpGateMod = 0.0f;
        float chunkSeqSlewMod = 0.0f;
        LfoModCache accGlobalLfo1Mod{};
        LfoModCache accGlobalLfo2Mod{};

        const float gateAtkCoeff = 1.0f - std::exp(-dt / 0.0015f);
        const float gateRelCoeff = 1.0f - std::exp(-dt / 0.014f);
        const float gateFloorStep = 2.0e-5f * std::min(1.0f, dt / 0.005f);
        const float maxDriftHz = std::min(40.0f, 0.4f / std::max(dt, 1e-6f));
        const bool hasActiveMods = (numActiveModSlots_ > 0);
        const bool singleMainBus = (!hasAux1 && !hasAux2);
        ModAccum modScratch;
        batch.clear();

        auto flushBatch = [&]() noexcept {
            if (batch.count <= 0) {
                return;
            }
            processVoiceBatch(batch, osChunk, osInvSampleRate, singleMainBus, osMainL.data(), osMainR.data());
            for (int l = 0; l < batch.count; ++l) {
                auto &bv = voices_[static_cast<size_t>(batch.voiceIdx[l])];
                bv.vcf.s1 = flushDenormal(batch.s1[l]);
                bv.vcf.s2 = flushDenormal(batch.s2[l]);
                bv.vcf.s3 = flushDenormal(batch.s3[l]);
                bv.vcf.s4 = flushDenormal(batch.s4[l]);
                bv.stealFade = batch.stealFade[l];
                bv.declickL = flushDenormal(batch.declickL[l]);
                bv.declickR = flushDenormal(batch.declickR[l]);
                bv.lastSampleL = batch.lastSampleL[l];
                bv.lastSampleR = batch.lastSampleR[l];
                if (batch.filterBody[l]) {
                    bv.body.gain = batch.bodyGain[l];
                    bv.body.band = batch.bodyBand[l];
                    bv.body.low = batch.bodyLow[l];
                    if (batch.anyBodyDual) {
                        bv.body.subBand = batch.bodySubBand[l];
                        bv.body.subLow = batch.bodySubLow[l];
                    }
                }
            }
            batch.clear();
        };

        for (int vi = 0; vi < MAX_VOICES; ++vi) {
            auto &v = voices_[static_cast<size_t>(vi)];
            if (!v.active) {
                v.idleSamples += static_cast<uint64_t>(chunk);
                telemetry_.voiceLevels[static_cast<size_t>(vi)] = 0.0f;
                continue;
            }

            const bool analog = unison_.model && v.unisonCount >= 2 && !program_.get(P_OSC_KEY_RESET);
            analogBus = analogBus || analog;
            const auto card = static_cast<uint32_t>(vi);
            const float analogVintage = analog ? unison_.vintage : 0.0f;

            // Advance Voice LFOs EXACTLY ONCE per chunk (Poly, Mono, or Phase-Spread with real dt!)
            float lfo1Val = gLfo1;
            if (lfo1MonoMode == 0) {
                const float lfo1Trim = (analog && program_.get(P_LFO1_ARP_SYNC) == 0)
                    ? (0.003f * analogVintage * openam_unison::trim(card, 22u))
                    : 0.0f;
                lfo1Val = advanceLfo(v.lfo1, 0, dt,
                                     v.lastLfo1Mod.rate + lfo1Trim, v.lastLfo1Mod.delay,
                                     v.lastLfo1Mod.slew, v.lastLfo1Mod.shape);
            } else if (lfo1MonoMode >= 2) {
                const float spreadCycles = static_cast<float>(lfo1MonoMode - 1) * (1.0f / 360.0f);
                const float lockedPhase = wrapUnit(globalLfo1_.phase + static_cast<float>(vi) * spreadCycles);
                lfo1Val = advanceLfo(v.lfo1, 0, dt,
                                     0.0f, v.lastLfo1Mod.delay,
                                     v.lastLfo1Mod.slew, v.lastLfo1Mod.shape,
                                     true, lockedPhase);
            }

            float lfo2Val = gLfo2;
            if (lfo2MonoMode == 0) {
                const float lfo2Trim = (analog && program_.get(P_LFO2_ARP_SYNC) == 0)
                    ? (0.003f * analogVintage * openam_unison::trim(card, 23u))
                    : 0.0f;
                lfo2Val = advanceLfo(v.lfo2, 1, dt,
                                     v.lastLfo2Mod.rate + lfo2Trim, v.lastLfo2Mod.delay,
                                     v.lastLfo2Mod.slew, v.lastLfo2Mod.shape);
            } else if (lfo2MonoMode >= 2) {
                const float spreadCycles = static_cast<float>(lfo2MonoMode - 1) * (1.0f / 360.0f);
                const float lockedPhase = wrapUnit(globalLfo2_.phase + static_cast<float>(vi) * spreadCycles);
                lfo2Val = advanceLfo(v.lfo2, 1, dt,
                                     0.0f, v.lastLfo2Mod.delay,
                                     v.lastLfo2Mod.slew, v.lastLfo2Mod.shape,
                                     true, lockedPhase);
            }

            // Latch pitch bend while gated so Held mode retains last bend across release (v1.1.2)
            if (v.gate) {
                v.latchedPitchWheel = pitchWheelSmooth_;
                v.latchedMpeBend = isMpeMemberChannel(v.midiChannel)
                    ? mpeChannels_[static_cast<size_t>(std::clamp(v.midiChannel, 0, 15))].pitchBend
                    : 0.0f;
            }

            // Evaluate 8-slot Modulation Matrix ONCE per chunk (skipped when 0 slots active)
            if (hasActiveMods) {
                evaluateModMatrix(v, lfo1Val, lfo2Val, modScratch);
                chunkHpfMod += modScratch.hpfFreq;
                chunkArpGateMod += modScratch.arpGate;
                chunkSeqSlewMod += modScratch.seqSlew;

                v.lastLfo1Mod = {modScratch.lfo1Rate, modScratch.lfo1Delay, modScratch.lfo1Slew, modScratch.lfo1Shape};
                v.lastLfo2Mod = {modScratch.lfo2Rate, modScratch.lfo2Delay, modScratch.lfo2Slew, modScratch.lfo2Shape};
                accGlobalLfo1Mod.rate += modScratch.lfo1Rate;
                accGlobalLfo1Mod.delay += modScratch.lfo1Delay;
                accGlobalLfo1Mod.slew += modScratch.lfo1Slew;
                accGlobalLfo1Mod.shape += modScratch.lfo1Shape;
                accGlobalLfo2Mod.rate += modScratch.lfo2Rate;
                accGlobalLfo2Mod.delay += modScratch.lfo2Delay;
                accGlobalLfo2Mod.slew += modScratch.lfo2Slew;
                accGlobalLfo2Mod.shape += modScratch.lfo2Shape;
            } else {
                v.lastLfo1Mod = LfoModCache{};
                v.lastLfo2Mod = LfoModCache{};
            }
            const ModAccum &mod = hasActiveMods ? modScratch : zeroMod;

            // Analog voice & parameter drift (0 = 25-50 ms fast, 255 = 2.5-5.0 s slow)
            const float effVoiceDrift = std::clamp(voiceDriftBase + mod.oscDrift, 0.0f, 1.0f);
            const float effParamDrift = std::clamp(paramDriftBase + mod.paramDrift, 0.0f, 1.0f);
            float vDriftSt = 0.0f;
            float pDriftAmt = 0.0f;
            if (effVoiceDrift > 0.0f || effParamDrift > 0.0f) {
                const float dRateHz = driftRateHz(driftRateBase + mod.driftRate, maxDriftHz);
                v.driftPhase1 = wrapUnit(v.driftPhase1 + dRateHz * dt);
                v.driftPhase2 = wrapUnit(v.driftPhase2 + dRateHz * 0.713f * dt);
                v.driftPhase3 = wrapUnit(v.driftPhase3 + dRateHz * 0.8264f * dt);
                v.driftPhase4 = wrapUnit(v.driftPhase4 + dRateHz * 0.5f * dt);
                if (effVoiceDrift > 0.0f) {
                    v.driftPitch = std::sin(v.driftPhase1 * kTwoPi) * 0.65f + std::sin(v.driftPhase3 * kTwoPi) * 0.35f;
                    vDriftSt = effVoiceDrift * v.driftPitch * 0.20f;
                }
                if (effParamDrift > 0.0f) {
                    v.driftParam = std::cos(v.driftPhase2 * kTwoPi) * 0.7f + std::sin(v.driftPhase4 * kTwoPi) * 0.3f;
                    pDriftAmt = effParamDrift * v.driftParam;
                }
            }

            // Auto-trigger envelopes from LFO1 / LFO2 (both Poly & Phase-Spread use voice wrap!) / CtrlSeq
            auto checkAutoTrig = [&](EnvState &env, int envIdx) {
                const uint8_t trig = program_.get(P_ENV1_TRIG + envIdx * 9);
                if (!v.gate) return;
                if (trig == 1 && ((lfo1MonoMode == 1) ? globalLfo1_.wrapped : v.lfo1.wrapped)) {
                    triggerEnvelope(env, false);
                } else if (trig == 2 && ((lfo2MonoMode == 1) ? globalLfo2_.wrapped : v.lfo2.wrapped)) {
                    triggerEnvelope(env, false);
                } else if (trig == 4 && seqStepPulse_) {
                    triggerEnvelope(env, false);
                }
            };
            checkAutoTrig(v.env1, 0);
            checkAutoTrig(v.env2, 1);
            checkAutoTrig(v.env3, 2);

            const float dispersion = analog ? 0.0f : vintageDrift_;
            const float env1 = advanceEnvelope(v.env1, 0, v.gate, dt, mod, pDriftAmt, v.dispEnvScale, card, analogVintage);
            const float env2 = advanceEnvelope(v.env2, 1, v.gate, dt, mod, pDriftAmt, v.dispEnvScale, card, analogVintage);
            const float env3 = advanceEnvelope(v.env3, 2, v.gate, dt, mod, pDriftAmt, v.dispEnvScale, card, analogVintage);

            v.gateEnv += ((v.gate ? 1.0f : 0.0f) - v.gateEnv) * (v.gate ? gateAtkCoeff : gateRelCoeff);
            if (!v.gate && v.gateEnv < 2.0e-5f) {
                v.gateEnv = std::max(0.0f, v.gateEnv - gateFloorStep);
            }

            const float effVcaEnvDep = std::clamp(vcaEnvDepBase + mod.vcaEnvDep, 0.0f, 1.0f);
            const bool gateTailDone = (effVcaEnvDep >= 0.999f) || (v.gateEnv <= 1e-7f);
            if (v.env1.stage == EnvState::Idle && gateTailDone && !v.gate
                && std::max(std::abs(v.lastGainL), std::abs(v.lastGainR)) < 1.5e-5f
                && std::max(std::abs(v.declickL), std::abs(v.declickR)) < 1.5e-5f) {
                v.active = false;
                v.gateEnv = 0.0f;
                v.lastGainL = v.lastGainR = 0.0f;
                v.lastLoGainL = v.lastLoGainR = 0.0f;
                v.lastSampleL = v.lastSampleR = 0.0f;
                v.declickL = v.declickR = 0.0f;
                // This final envelope chunk does not tick the oscillators.
                v.idleSamples = static_cast<uint64_t>(chunk);
                telemetry_.voiceLevels[static_cast<size_t>(vi)] = 0.0f;
                continue;
            }

            ++activeCount;
            lastEnv1 = std::max(lastEnv1, env1);
            lastEnv2 = std::max(lastEnv2, env2);
            lastEnv3 = std::max(lastEnv3, env3);

            // Portamento glide
            const float effPorta = std::clamp(portaTimeBase + mod.portaTime, 0.0f, 1.0f);
            auto glideNote = [&](double &cur, float balSign) {
                // Manual p.78: positive balance shortens only the OSC 1 glide, negative only OSC 2. At full balance it is instant.
                const float balScale = std::clamp(1.0f - std::max(0.0f, -balSign * portaBal), 0.0f, 1.0f);
                if (effPorta <= 0.002f || balScale <= 0.0f || std::abs(v.targetNote - cur) < 0.0005f) {
                    cur = v.targetNote;
                    return;
                }
                const float timeSec = envTimeSecLog2(effPorta, 0.008f, 10.28771238f) * balScale;
                if (portaMode == 2 || portaMode == 3) {
                    const float step = (12.0f / timeSec) * dt;
                    if (cur < v.targetNote) cur = std::min<double>(v.targetNote, cur + step);
                    else cur = std::max<double>(v.targetNote, cur - step);
                } else if (portaMode >= 4) {
                    const float coeff = 1.0f - std::exp(-dt / (timeSec * 0.35f));
                    cur += (v.targetNote - cur) * coeff;
                } else {
                    const float span = std::max(1.0f, std::abs(v.targetNote - v.portaStartNote));
                    const float step = (span / timeSec) * dt;
                    if (cur < v.targetNote) cur = std::min<double>(v.targetNote, cur + step);
                    else cur = std::max<double>(v.targetNote, cur - step);
                }
            };
            glideNote(v.currentNote1, -1.0f);
            glideNote(v.currentNote2, +1.0f);

            // Pitch Bend (Global + MPE per-voice member bend)
            const bool mpeMember = isMpeMemberChannel(v.midiChannel);
            const auto &mpeCh = mpeChannels_[static_cast<size_t>(std::clamp(v.midiChannel, 0, 15))];
            const float voicePressure = std::max({aftertouchSmooth_, v.polyPressure, mpeMember ? mpeCh.pressure : 0.0f});

            const float voiceWheel = effectivePitchWheel(v);
            const float voiceMpeBend = effectiveMpeBend(v);
            const float bendSt = ((voiceWheel >= 0.0f)
                ? (voiceWheel * static_cast<float>(pbUp))
                : (voiceWheel * static_cast<float>(pbDn)))
                + voiceMpeBend * static_cast<float>(mpePitchBendRange_);

            // Unison Detune + Voice Drift + Static Analog Component Dispersion
            const float effDetune = std::clamp(uniDetuneBase + mod.uniDetune, 0.0f, 1.0f);
            float uniDetuneSt = 0.0f;
            if (v.unisonCount > 1) {
                const float pos = analog ? unison_.detune(v.tuningSlot, v.unisonCount)
                                         : 2.0f * static_cast<float>(v.unisonIndex) / static_cast<float>(v.unisonCount - 1) - 1.0f;
                uniDetuneSt = pos * effDetune * 0.50f;
            }

            auto evalPitchModSrc = [&](int sel) -> float {
                switch (sel) {
                    case 0: return lfo1Val;
                    case 1: return lfo2Val;
                    case 2: return env1;
                    case 3: return env2;
                    case 4: return env3;
                    case 5: return 0.5f * (lfo1Val + 1.0f);
                    case 6: return 0.5f * (lfo2Val + 1.0f);
                    default: return 0.0f;
                }
            };

            const float osc1PmDep = std::clamp(osc1PmBase + mod.osc1PmDep + voicePressure * osc1AftPm + modWheelSmooth_ * osc1MwPm, -1.5f, 1.5f);
            const float osc2PmDep = std::clamp(osc2PmBase + mod.osc2PmDep + voicePressure * osc2AftPm + modWheelSmooth_ * osc2MwPm, -1.5f, 1.5f);
            // Manual p.63: PITCH MOD gives 2.2 st at 40% fader travel and 36 st at full travel.
            auto pitchModSt = [](float depth) {
                const float d = std::min(std::abs(depth), 1.0f);
                return std::copysign(d <= 0.4f ? d * 5.5f : 2.2f + (d - 0.4f) * (33.8f / 0.6f), depth);
            };
            const float osc1PmSt = evalPitchModSrc(osc1PmSel) * pitchModSt(osc1PmDep);
            const float osc2PmSt = evalPitchModSrc(osc2PmSel) * pitchModSt(osc2PmDep);

            const float tuned1 = tunedMidiNote(static_cast<float>(v.currentNote1));
            const float tuned2 = tunedMidiNote(static_cast<float>(v.currentNote2));
            float analogCal1St = 0.0f;
            float analogCal2St = 0.0f;
            if (analog && analogVintage > 0.0f) {
                const float driftScale = 0.25f + 0.75f * vintageDrift_;
                const float baseCents = 1.2f * openam_unison::trim(card, 0)
                    + 0.24f * openam_unison::trim(card, 1) * (static_cast<float>(v.currentNote1) - 60.0f) / 12.0f
                    + (0.7f * openam_unison::wander(card * 2u, analogTime_) + thermal_) * driftScale;
                analogCal1St = analogVintage * baseCents * 0.01f;
                const float pairDiffSt = std::fabs(osc2RangeSt + osc2PitchBaseSt - osc1RangeSt);
                const bool lockAnchorPair = (v.tuningSlot == 0)
                    && (pairDiffSt < 0.03f || std::fabs(pairDiffSt - 12.0f) < 0.03f || std::fabs(pairDiffSt - 24.0f) < 0.03f);
                const float extra2Cents = lockAnchorPair
                    ? 0.0f
                    : (0.35f * openam_unison::trim(card, 10)
                       + 0.30f * openam_unison::wander(card * 2u + 1u, analogTime_) * driftScale);
                analogCal2St = analogVintage * (baseCents + extra2Cents) * 0.01f;
            }
            const float note1 = tuned1 + transposeSt + osc1RangeSt + bendSt + uniDetuneSt + vDriftSt
                              + v.dispOsc1St * dispersion + analogCal1St
                              + osc1PmSt + mod.osc12Pitch + mod.osc1Pitch + mod.osc12Fine + mod.osc1Fine;
            const float note2 = tuned2 + transposeSt + osc2RangeSt + osc2PitchBaseSt + bendSt + uniDetuneSt + vDriftSt
                              + v.dispOsc2St * dispersion + analogCal2St
                              + (osc1PmOnly ? 0.0f : osc1PmSt) + osc2PmSt + mod.osc12Pitch + mod.osc2Pitch + mod.osc12Fine + mod.osc2Fine;

            const float freq1 = std::clamp(midiNoteToHz(note1), 8.0f, osSampleRate * 0.45f);
            const float freq2 = std::clamp(midiNoteToHz(note2), 8.0f, osSampleRate * 0.45f);
            const float inc1 = freq1 * osInvSampleRate;
            const float inc2 = freq2 * osInvSampleRate;
            const float invInc1 = (inc1 > 1e-12f) ? (1.0f / inc1) : 0.0f;
            const float invInc2 = (inc2 > 1e-12f) ? (1.0f / inc2) : 0.0f;
            v.lastHz1 = freq1;
            v.lastHz2 = freq2;

            auto evalWaveModSrc = [&](int src) -> float {
                switch (src) {
                    case 1: return 0.5f * (lfo1Val + 1.0f);
                    case 2: return 0.5f * (lfo2Val + 1.0f);
                    case 3: return env1;
                    case 4: return env2;
                    case 5: return env3;
                    default: return 1.0f;
                }
            };
            const float pwmAmt = std::clamp(osc1PwmBase * evalWaveModSrc(osc1PwmSrc) + mod.pwmDep, -1.0f, 1.0f);
            const float pwTrim = analog ? (0.005f * analogVintage * openam_unison::trim(card, 3)) : 0.0f;
            const float pulseWidth = std::clamp(0.50f + pwmAmt * 0.49f + pwTrim, 0.01f, 0.99f);

            const float tmodAmt = std::clamp(std::abs(osc2TmodBase * evalWaveModSrc(osc2TmodSrc) + mod.tmodDep), 0.0f, 1.0f);
            const float tmodTrim = analog ? (0.005f * analogVintage * openam_unison::trim(card, 12)) : 0.0f;
            const float notchWidth = std::clamp(tmodAmt * 0.30f + (tmodAmt > 0.001f ? tmodTrim : 0.0f), 0.0f, 0.30f);

            const float effOsc2Lvl = std::clamp(osc2LvlBase + mod.osc2Lvl, 0.0f, 1.0f);
            const float effNoiseLvl = std::clamp(noiseLvlBase + mod.noiseLvl, 0.0f, 1.0f);

            float bodyFocusAmount = 0.0f;
            const bool filterBody = (analog && !oscSyncEn && unison_.body > 0.0f) || std::fabs(v.body.gain) > 1e-5f;
            if (filterBody) {
                const float osc1Level = (osc1SawEn || osc1PulseEn) ? 0.65f : 0.0f;
                const auto focus = openam_unison::Focus::forPair(note1, note2, osc1Level, effOsc2Lvl * 0.60f,
                                                                  analog && !oscSyncEn ? unison_.body : 0.0f);
                bodyFocusAmount = focus.amount;
                const float mainCps = focus.useDual ? inc1 : (focus.useSecond ? inc2 : inc1);
                const float secondCps = focus.useDual ? inc2 : 0.0f;
                v.body.tune(mainCps, secondCps, v.tuningSlot, v.unisonCount, focus.amount,
                            v.smoothInit ? 125.0f * osInvSampleRate : 1.0f);
            }

            // VCF Cutoff & Resonance (with MPE Slide CC74 + Voice Dispersion)
            const float vcfLfoSrc = (vcfLfoSel == 0) ? lfo1Val : lfo2Val;
            const float effVcfLfo = std::clamp(vcfLfoBase + mod.vcfLfo + voicePressure * vcfAftLfo + modWheelSmooth_ * vcfMwLfo, -1.5f, 1.5f);
            const float velEnvScale = (1.0f - vcfEnvVel) + vcfEnvVel * v.velocity;
            const float effVcfEnv = std::clamp(vcfEnvBase + mod.vcfEnv, -1.5f, 1.5f) * velEnvScale;

            const float baseCutOct = vcfFreqBase * kVcfSpanOct;
            const float kybdOct = vcfKybd * ((static_cast<float>(v.currentNote1) - kVcfKybdPivotNote) / 12.0f);
            const float envOct = vcfEnvPol * effVcfEnv * env2 * 8.0f;
            const float lfoOct = vcfLfoSrc * effVcfLfo * 4.0f;
            const float pbOct = voiceWheel * vcfPbFreq * 3.0f;
            const float mpeSlideOct = mpeMember ? ((mpeCh.slide - 0.5f) * 4.0f) : 0.0f;
            const float vcfCardTrimOct = analog ? (0.022f * analogVintage * openam_unison::trim(card, 2))
                                                : (v.dispVcfOct * dispersion);
            const float modOct = mod.vcfFreq * 7.0f + pDriftAmt * 0.25f + vcfCardTrimOct + mpeSlideOct;

            const float cutoffHz = std::clamp(kVcfMinHz * fastExp2f(baseCutOct + kybdOct + envOct + lfoOct + pbOct + modOct),
                                              18.0f, std::min(21500.0f, osSampleRate * 0.44f));
            const float targetSmallG = std::tan(kPi * cutoffHz * osInvSampleRate);
            const float targetG = targetSmallG / (1.0f + targetSmallG);

            const float vcfResTrim = analog ? (0.015f * analogVintage * openam_unison::trim(card, 4))
                                            : (v.dispVcfRes * dispersion);
            const float effRes = std::clamp(vcfResBase + mod.vcfRes + vcfResTrim, 0.0f, 1.0f);
            const float resCurve = effRes * effRes * 0.60f + effRes * 0.40f;
            const float k4 = resCurve * 5.0f;

            // VCA amplitude: smooth analog gate blend (when P_VCA_ENV_DEPTH < 255) + OpenAM-01 multi-card unison weight
            const float vcaVelScale = (1.0f - vcaVelSens) + vcaVelSens * v.velocity;
            const float vcaEnvMult = (1.0f - effVcaEnvDep) * v.gateEnv + effVcaEnvDep * env1;
            const float vcaModMult = std::clamp(1.0f + mod.vcaAll + mod.vcaActive, 0.0f, 2.0f);
            const bool monoStack = isMonoMode();
            const float uniNorm = (v.unisonCount <= 1)
                ? 1.0f
                : std::min(1.0f, (monoStack ? 1.75f : kSqrt2) / std::sqrt(static_cast<float>(v.unisonCount)));
            const float dispGain = analog ? (1.0f + 0.046f * analogVintage * openam_unison::trim(card, 9))
                                          : (1.0f + (v.dispVcaGain - 1.0f) * dispersion);
            const float voiceGain = vcaLvlGain * vcaVelScale * vcaEnvMult * vcaModMult * uniNorm * dispGain * 0.36f;

            // Stereo Pan Spread (combines patch P_VCA_PAN_SPREAD + mod.panSpread + RtSettings::voiceSpread)
            const float effPanSpread = std::clamp(panSpreadBase + mod.panSpread + voiceSpread_ * 0.65f, -1.0f, 1.0f);
            float voiceSlotPan = 0.0f;
            if (v.unisonCount > 1) {
                voiceSlotPan = analog ? openam_unison::pan(v.tuningSlot, v.unisonCount)
                                      : 2.0f * static_cast<float>(v.unisonIndex) / static_cast<float>(v.unisonCount - 1) - 1.0f;
            } else {
                voiceSlotPan = ((vi & 1) ? 1.0f : -1.0f) * (0.35f + 0.65f * static_cast<float>(vi % 6) / 5.0f);
            }
            const float ramp = v.transition.advance(analog ? v.unisonCount : 0, dt, !v.smoothInit);
            v.stackPan = ramp < 1.0f ? v.stackPan + ramp * (voiceSlotPan - v.stackPan) : voiceSlotPan;
            const float pan = std::clamp(v.stackPan * effPanSpread + mod.vcaPan, -0.985f, 0.985f);
            const float panAngle = (pan + 1.0f) * (0.25f * kPi);
            const float targetGainL = voiceGain * (pan == 0.0f ? 1.0f : std::cos(panAngle) * kSqrt2);
            const float targetGainR = voiceGain * (pan == 0.0f ? 1.0f : std::sin(panAngle) * kSqrt2);
            const float loPan = filterBody
                ? std::clamp(v.stackPan * effPanSpread * (1.0f - std::clamp(bodyFocusAmount, 0.0f, 1.0f)) + mod.vcaPan, -0.985f, 0.985f)
                : pan;
            const float loPanAngle = (loPan + 1.0f) * (0.25f * kPi);
            const float targetLoGainL = filterBody ? (voiceGain * (loPan == 0.0f ? 1.0f : std::cos(loPanAngle) * kSqrt2)) : targetGainL;
            const float targetLoGainR = filterBody ? (voiceGain * (loPan == 0.0f ? 1.0f : std::sin(loPanAngle) * kSqrt2)) : targetGainR;

            // Smoothly crossfade shared 4-pole / 2-pole OTA tap without resetting filter state
            const float targetPoleMix = vcf2Pole ? 1.0f : 0.0f;
            if (!v.smoothInit) {
                v.lastVcfG = targetG;
                v.lastVcfSmallG = targetSmallG;
                v.lastPoleMix = targetPoleMix;
                v.lastGainL = targetGainL;
                v.lastGainR = targetGainR;
                v.lastLoGainL = targetLoGainL;
                v.lastLoGainR = targetLoGainR;
                v.smoothInit = true;
            }
            const float nextPoleMix = v.lastPoleMix + (targetPoleMix - v.lastPoleMix) * smoothCoeff;

            const float startG = v.lastVcfG;
            const float startSmallG = v.lastVcfSmallG;
            const float startPoleMix = v.lastPoleMix;
            const float startGainL = v.lastGainL;
            const float startGainR = v.lastGainR;
            const float startLoGainL = v.lastLoGainL;
            const float startLoGainR = v.lastLoGainR;

            v.lastVcfG = targetG;
            v.lastVcfSmallG = targetSmallG;
            v.lastPoleMix = nextPoleMix;
            v.lastGainL = targetGainL;
            v.lastGainR = targetGainR;
            v.lastLoGainL = targetLoGainL;
            v.lastLoGainR = targetLoGainR;

            telemetry_.voiceLevels[static_cast<size_t>(vi)] = std::clamp(env1 * vcaVelScale, 0.0f, 1.0f);

            // Select destination bus (Main always; optional Aux1/Aux2 split when enabled by host)
            float *dstL = osMainL.data();
            float *dstR = osMainR.data();
            if (hasAux1 && (vi % 3) == 1) {
                dstL = osAux1L.data();
                dstR = osAux1R.data();
            } else if (hasAux2 && (vi % 3) == 2) {
                dstL = osAux2L.data();
                dstR = osAux2R.data();
            }

            // Stage A: render oscillator + noise + excitation samples for this lane (0 divisions)
            const int lane = batch.count;
            const bool osc1Active = osc1SawEn || osc1PulseEn || oscSyncEn;
            const bool osc2Audible = (effOsc2Lvl > 0.001f);
            const bool hasNoise = (effNoiseLvl > 0.001f);
            const float noiseScale = effNoiseLvl * 1.25f;
            const bool highResExc = (k4 > 3.8f);
            const float staticExc = 1e-6f * ((vi & 1) ? 1.0f : -1.0f);
            const float osc1MixGain = ((osc1SawEn && osc1PulseEn) ? (0.65f * 0.68f) : 0.65f) * 1.15f;
            const float osc2MixGain = effOsc2Lvl * 0.60f * 1.15f;
            const float pulseDcOffset = 2.0f * pulseWidth - 1.0f;

            const float splitW = std::clamp(notchWidth, 0.0f, 0.30f);
            const bool splitPureSq = (splitW < 0.004f);
            const float splitE1 = 0.25f - 0.5f * splitW;
            const float splitE2 = 0.25f + 0.5f * splitW;
            const float splitE3 = 0.75f - 0.5f * splitW;
            const float splitE4 = 0.75f + 0.5f * splitW;
            const float splitMinGap = splitPureSq ? 0.5f : std::min(splitE1, 0.5f * splitW);
            const bool canFastSplit = (inc2 > 1e-12f) && (inc2 < splitMinGap);

            for (int n = 0; n < osChunk; ++n) {
                float osc1 = 0.0f;
                bool osc1Wrapped = false;
                float wrapFrac = 0.0f;
                v.osc1Phase += inc1;
                if (osc1Active) {
                    if (v.osc1Phase >= 1.0f) {
                        v.osc1Phase -= 1.0f;
                        osc1Wrapped = true;
                        wrapFrac = (inc1 > 1e-7f) ? std::clamp(v.osc1Phase * invInc1, 0.0f, 1.0f) : 0.0f;
                    }
                    if (osc1SawEn) {
                        osc1 += (2.0f * v.osc1Phase - 1.0f) - polyBlepInv(v.osc1Phase, inc1, invInc1);
                    }
                    if (osc1PulseEn) {
                        float p = (v.osc1Phase < pulseWidth) ? 1.0f : -1.0f;
                        p += polyBlepInv(v.osc1Phase, inc1, invInc1);
                        float pwPhase = v.osc1Phase - pulseWidth;
                        if (pwPhase < 0.0f) pwPhase += 1.0f;
                        p -= polyBlepInv(pwPhase, inc1, invInc1);
                        p -= pulseDcOffset;
                        osc1 += p * 0.85f;
                    }
                } else if (v.osc1Phase >= 1.0f) {
                    v.osc1Phase -= 1.0f;
                }

                float osc2 = 0.0f;
                const bool osc2Synced = (oscSyncEn && osc1Wrapped);
                float syncStepCorr = 0.0f;
                if (osc2Synced) {
                    const float prev2 = v.osc2Phase;
                    const float dBefore = 1.0f - wrapFrac;
                    const float prePhaseRaw = prev2 + dBefore * inc2;
                    float prePhase = prePhaseRaw;
                    if (prePhase >= 1.0f) {
                        prePhase -= std::floor(prePhase);
                    }
                    if (osc2Audible) {
                        if (inc2 > 1e-12f) {
                            auto addPreSyncEdge = [&](float edge, float dir) noexcept {
                                const float ePos = (edge > prev2) ? edge : (edge + 1.0f);
                                if (ePos <= prePhaseRaw) {
                                    const float t = (ePos - prev2) * invInc2;
                                    if (t < 1.0f) {
                                        syncStepCorr -= dir * t * t;
                                    }
                                }
                            };
                            addPreSyncEdge(0.0f, +1.0f);
                            if (splitPureSq) {
                                addPreSyncEdge(0.5f, -1.0f);
                            } else {
                                addPreSyncEdge(splitE1, -1.0f);
                                addPreSyncEdge(splitE2, +1.0f);
                                addPreSyncEdge(0.5f,    -1.0f);
                                addPreSyncEdge(splitE3, +1.0f);
                                addPreSyncEdge(splitE4, -1.0f);
                            }
                        }
                        const float preVal = evalSplitPulseRawPrecomp(prePhase, splitPureSq, splitE1, splitE2, splitE3, splitE4);
                        const float jump = 1.0f - preVal;
                        if (std::abs(jump) > 0.01f) {
                            syncStepCorr -= 0.5f * jump * dBefore * dBefore;
                        }
                    }
                    v.osc2Phase = wrapFrac * inc2;
                    if (v.osc2Phase >= 1.0f) v.osc2Phase -= std::floor(v.osc2Phase);
                } else {
                    v.osc2Phase += inc2;
                    if (v.osc2Phase >= 1.0f) {
                        v.osc2Phase -= 1.0f;
                    }
                }
                if (osc2Audible) {
                    float maxLook = 1.0f;
                    if (oscSyncEn && inc1 > 1e-7f && (v.osc1Phase + inc1) >= 1.0f) {
                        const float dNext = std::clamp((1.0f - v.osc1Phase) * invInc1, 0.0f, 1.0f);
                        const float wNext = 1.0f - dNext;
                        maxLook = dNext;
                        float preNext = v.osc2Phase + dNext * inc2;
                        if (preNext >= 1.0f) preNext -= std::floor(preNext);
                        const float jumpNext = 1.0f - evalSplitPulseRawPrecomp(preNext, splitPureSq, splitE1, splitE2, splitE3, splitE4);
                        if (std::abs(jumpNext) > 0.01f) {
                            syncStepCorr += 0.5f * jumpNext * wNext * wNext;
                        }
                    }
                    if (canFastSplit && !osc2Synced && maxLook == 1.0f) {
                        const float ph = v.osc2Phase;
                        float rawY;
                        float edgeL;
                        float edgeR;
                        if (splitPureSq) {
                            if (ph < 0.5f) {
                                rawY = 1.0f; edgeL = 0.0f; edgeR = 0.5f;
                            } else {
                                rawY = -1.0f; edgeL = 0.5f; edgeR = 1.0f;
                            }
                        } else if (ph < 0.5f) {
                            if (ph < splitE1) {
                                rawY = 1.0f; edgeL = 0.0f; edgeR = splitE1;
                            } else if (ph < splitE2) {
                                rawY = -1.0f; edgeL = splitE1; edgeR = splitE2;
                            } else {
                                rawY = 1.0f; edgeL = splitE2; edgeR = 0.5f;
                            }
                        } else {
                            if (ph < splitE3) {
                                rawY = -1.0f; edgeL = 0.5f; edgeR = splitE3;
                            } else if (ph < splitE4) {
                                rawY = 1.0f; edgeL = splitE3; edgeR = splitE4;
                            } else {
                                rawY = -1.0f; edgeL = splitE4; edgeR = 1.0f;
                            }
                        }
                        float y = rawY;
                        const float tL = ph - edgeL;
                        if (tL < inc2) {
                            const float x = tL * invInc2;
                            y += rawY * (x + x - x * x - 1.0f);
                        }
                        const float tR = edgeR - ph;
                        if (tR < inc2) {
                            const float ahead = tR * invInc2;
                            y -= rawY * (ahead * ahead - ahead - ahead + 1.0f);
                        }
                        osc2 = y + syncStepCorr;
                    } else {
                        osc2 = evalSplitPulseSquareFallback(v.osc2Phase, inc2, invInc2, splitPureSq,
                                                            splitE1, splitE2, splitE3, splitE4,
                                                            osc2Synced, maxLook) + syncStepCorr;
                    }
                }

                const float noise = hasNoise ? nextNoiseSample(v) * noiseScale : 0.0f;
                const float exc = highResExc ? (randBipolar(v.rng) * 1e-4f) : staticExc;
                batch.oscRaw[n][lane] = osc1 * osc1MixGain + osc2 * osc2MixGain;
                batch.noiseExc[n][lane] = noise + exc;
            }
            if (hasNoise) {
                v.pinkB0 = flushDenormal(v.pinkB0);
                v.pinkB1 = flushDenormal(v.pinkB1);
                v.pinkB2 = flushDenormal(v.pinkB2);
                v.pinkLow = flushDenormal(v.pinkLow);
            }

            // Stage B queue: pack lane into 4-voice parallel SSE2 VCF + Body + Pan batch
            batch.voiceIdx[lane] = vi;
            batch.startG[lane] = startG;
            batch.dG[lane] = (targetG - startG) * invOsChunk;
            batch.startSmallG[lane] = startSmallG;
            batch.dg[lane] = (targetSmallG - startSmallG) * invOsChunk;
            const bool hasRes = (k4 > 1e-4f);
            batch.k4Eff[lane] = hasRes ? k4 : 0.0f;
            batch.anyResonance = batch.anyResonance || hasRes;
            batch.y4Scale[lane] = 1.0f + resCurve * 0.55f;
            batch.y2Scale[lane] = 1.0f - resCurve * 0.20f;
            batch.startPoleMix[lane] = startPoleMix;
            batch.dPoleMix[lane] = (nextPoleMix - startPoleMix) * invOsChunk;
            batch.startGL[lane] = startGainL;
            batch.dgL[lane] = (targetGainL - startGainL) * invOsChunk;
            batch.startGR[lane] = startGainR;
            batch.dgR[lane] = (targetGainR - startGainR) * invOsChunk;
            batch.startGLoL[lane] = startLoGainL;
            batch.dgLoL[lane] = (targetLoGainL - startLoGainL) * invOsChunk;
            batch.startGLoR[lane] = startLoGainR;
            batch.dgLoR[lane] = (targetLoGainR - startLoGainR) * invOsChunk;
            batch.s1[lane] = v.vcf.s1;
            batch.s2[lane] = v.vcf.s2;
            batch.s3[lane] = v.vcf.s3;
            batch.s4[lane] = v.vcf.s4;
            batch.stealFade[lane] = v.stealFade;
            batch.anyStealFade = batch.anyStealFade || (v.stealFade < 1.0f);
            batch.declickL[lane] = v.declickL;
            batch.declickR[lane] = v.declickR;
            batch.anyDeclick = batch.anyDeclick || (std::max(std::abs(v.declickL), std::abs(v.declickR)) > 1e-7f);
            batch.filterBody[lane] = filterBody;
            batch.anyFilterBody = batch.anyFilterBody || filterBody;
            batch.allFilterBody = batch.allFilterBody && filterBody;
            if (filterBody) {
                batch.bodyGain[lane] = v.body.gain;
                batch.bodyTarget[lane] = v.body.target;
                batch.bodyStep[lane] = v.body.step;
                batch.bodyBand[lane] = v.body.band;
                batch.bodyLow[lane] = v.body.low;
                batch.bodySubBand[lane] = v.body.subBand;
                batch.bodySubLow[lane] = v.body.subLow;
                batch.bodyK[lane] = v.body.k;
                batch.bodyKs[lane] = v.body.ks;
                batch.bodyM[lane] = v.body.m;
                batch.bodyMs[lane] = v.body.ms;
                batch.bodyInv[lane] = v.body.inv;
                batch.anyBodyDual = batch.anyBodyDual || (v.body.ks != 0.0f);
            } else {
                batch.bodyGain[lane] = batch.bodyTarget[lane] = batch.bodyStep[lane] = 0.0f;
                batch.bodyBand[lane] = batch.bodyLow[lane] = batch.bodySubBand[lane] = batch.bodySubLow[lane] = 0.0f;
                batch.bodyK[lane] = batch.bodyKs[lane] = batch.bodyM[lane] = 0.0f;
                batch.bodyMs[lane] = 1.0f;
                batch.bodyInv[lane] = 0.5f;
            }
            batch.dstL[lane] = dstL;
            batch.dstR[lane] = dstR;
            ++batch.count;
            if (batch.count == 4) {
                flushBatch();
            }
        }
        flushBatch();

        // Update global mod caches for next chunk
        if (activeCount > 0) {
            const float invAct = 1.0f / static_cast<float>(activeCount);
            globalHpfMod_ = chunkHpfMod * invAct;
            globalArpGateMod_ = chunkArpGateMod * invAct;
            globalSeqSlewMod_ = chunkSeqSlewMod * invAct;
            lastGlobalLfo1Mod_ = {accGlobalLfo1Mod.rate * invAct, accGlobalLfo1Mod.delay * invAct,
                                  accGlobalLfo1Mod.slew * invAct, accGlobalLfo1Mod.shape * invAct};
            lastGlobalLfo2Mod_ = {accGlobalLfo2Mod.rate * invAct, accGlobalLfo2Mod.delay * invAct,
                                  accGlobalLfo2Mod.slew * invAct, accGlobalLfo2Mod.shape * invAct};
        } else {
            globalHpfMod_ *= 0.9f;
            globalArpGateMod_ *= 0.9f;
            globalSeqSlewMod_ *= 0.9f;
            lastGlobalLfo1Mod_ = LfoModCache{};
            lastGlobalLfo2Mod_ = LfoModCache{};
        }

        // Decimate oversampled chunk (1x / 2x / 4x) to base sample rate
        auto decimateBus = [&](const float *srcL, const float *srcR, float *dstL, float *dstR, StereoDecimator &dec) {
            if (osFactor == 1) {
                for (int n = 0; n < chunk; ++n) {
                    dstL[n] = srcL[n];
                    dstR[n] = srcR[n];
                }
                return;
            }
            if (osFactor == 2) {
                for (int n = 0; n < chunk; ++n) {
                    dstL[n] = dec.stg1L.decimate2(srcL[n * 2], srcL[n * 2 + 1]);
                    dstR[n] = dec.stg1R.decimate2(srcR[n * 2], srcR[n * 2 + 1]);
                }
                return;
            }
            for (int n = 0; n < chunk; ++n) {
                const int b = n * 4;
                const float l0 = dec.stg1L.decimate2(srcL[b], srcL[b + 1]);
                const float l1 = dec.stg1L.decimate2(srcL[b + 2], srcL[b + 3]);
                const float r0 = dec.stg1R.decimate2(srcR[b], srcR[b + 1]);
                const float r1 = dec.stg1R.decimate2(srcR[b + 2], srcR[b + 3]);
                dstL[n] = dec.stg2L.decimate2(l0, l1);
                dstR[n] = dec.stg2R.decimate2(r0, r1);
            }
        };

        decimateBus(osMainL.data(), osMainR.data(), mainL + offset, mainR + offset, busDecimators_[0]);
        if (hasAux1) {
            decimateBus(osAux1L.data(), osAux1R.data(), aux1L + offset, aux1R + offset, busDecimators_[1]);
        }
        if (hasAux2) {
            decimateBus(osAux2L.data(), osAux2R.data(), aux2L + offset, aux2R + offset, busDecimators_[2]);
        }

        // Global HPF + Bass Boost + Sample-Rate-Invariant DC Blocker + Optional Built-in Soft Clip
        const float effHpf = std::clamp(hpfRawBase + globalHpfMod_, 0.0f, 1.0f);
        const bool hpfActive = effHpf > 0.004f;
        if (!hpfActive) {
            hpfStateL_ = 0.0f;
            hpfStateR_ = 0.0f;
        }
        if (!bassBoostOn) {
            boostStateL_ = 0.0f;
            boostStateR_ = 0.0f;
        }
        float hpfA = 0.0f;
        if (hpfActive) {
            if (effHpf != cachedEffHpf_) {
                cachedEffHpf_ = effHpf;
                const float hpfHz = 20.0f * fastExp2f(6.64385619f * effHpf);
                const float hpfG = std::tan(kPi * std::min(hpfHz, static_cast<float>(sampleRate_) * 0.4f) * invSampleRate_);
                cachedHpfA_ = hpfG / (1.0f + hpfG);
            }
            hpfA = cachedHpfA_;
        }
        const float boostA = boostA_;
        const float masterGain = masterVolumeSmooth_ * masterVolumeSmooth_ * 1.35f;

        for (int n = 0; n < chunk; ++n) {
            float l = mainL[offset + n];
            float r = mainR[offset + n];
            sumStage_.process(l, r, analogBus, static_cast<float>(sampleRate_));

            if (hpfActive) {
                const float lpL = hpfStateL_ + hpfA * (l - hpfStateL_);
                hpfStateL_ = lpL + hpfA * (l - hpfStateL_);
                l -= lpL;

                const float lpR = hpfStateR_ + hpfA * (r - hpfStateR_);
                hpfStateR_ = lpR + hpfA * (r - hpfStateR_);
                r -= lpR;
            }

            if (bassBoostOn) {
                const float lowL = boostStateL_ + boostA * (l - boostStateL_);
                boostStateL_ = lowL + boostA * (l - boostStateL_);
                l += lowL * kBassBoostGain;

                const float lowR = boostStateR_ + boostA * (r - boostStateR_);
                boostStateR_ = lowR + boostA * (r - boostStateR_);
                r += lowR * kBassBoostGain;
            }

            // Sample-rate-invariant ~5 Hz DC blocker
            const float yL = l - dcInL_ + dcCoeff_ * dcOutL_;
            dcInL_ = l;
            dcOutL_ = yL;
            const float yR = r - dcInR_ + dcCoeff_ * dcOutR_;
            dcInR_ = r;
            dcOutR_ = yR;

            const float scaledL = yL * masterGain;
            const float scaledR = yR * masterGain;
            const float finL = builtInSoftClip_ ? fastTanh(scaledL) : scaledL;
            const float finR = builtInSoftClip_ ? fastTanh(scaledR) : scaledR;
            mainL[offset + n] = std::isfinite(finL) ? finL : 0.0f;
            mainR[offset + n] = std::isfinite(finR) ? finR : 0.0f;

            if (hasAux1) {
                const float a1L = aux1L[offset + n] * masterGain;
                const float a1R = aux1R[offset + n] * masterGain;
                aux1L[offset + n] = std::isfinite(a1L) ? (builtInSoftClip_ ? fastTanh(a1L) : a1L) : 0.0f;
                aux1R[offset + n] = std::isfinite(a1R) ? (builtInSoftClip_ ? fastTanh(a1R) : a1R) : 0.0f;
            }
            if (hasAux2) {
                const float a2L = aux2L[offset + n] * masterGain;
                const float a2R = aux2R[offset + n] * masterGain;
                aux2L[offset + n] = std::isfinite(a2L) ? (builtInSoftClip_ ? fastTanh(a2L) : a2L) : 0.0f;
                aux2R[offset + n] = std::isfinite(a2R) ? (builtInSoftClip_ ? fastTanh(a2R) : a2R) : 0.0f;
            }

            peakL = std::max(peakL, std::abs(mainL[offset + n]));
            peakR = std::max(peakR, std::abs(mainR[offset + n]));
            scopeRing_[static_cast<size_t>(scopeWritePos_)] = 0.5f * (mainL[offset + n] + mainR[offset + n]);
            scopeWritePos_ = (scopeWritePos_ + 1) & 1023;
        }
        scopeSamplesSinceUpdate_ += chunk;
        if (scopeSamplesSinceUpdate_ >= 800) {
            updateScopeSnapshot(nullptr, 0, activeCount);
            scopeSamplesSinceUpdate_ = 0;
        }

        hpfStateL_ = flushDenormal(hpfStateL_);
        hpfStateR_ = flushDenormal(hpfStateR_);
        boostStateL_ = flushDenormal(boostStateL_);
        boostStateR_ = flushDenormal(boostStateR_);
        dcOutL_ = flushDenormal(dcOutL_);
        dcOutR_ = flushDenormal(dcOutR_);

        telemetry_.activeVoiceCount = activeCount;
        telemetry_.lfo1Value = gLfo1;
        telemetry_.lfo2Value = gLfo2;
        telemetry_.lfo1Phase = globalLfo1_.phase;
        telemetry_.lfo2Phase = globalLfo2_.phase;
        telemetry_.env1Level = lastEnv1;
        telemetry_.env2Level = lastEnv2;
        telemetry_.env3Level = lastEnv3;
        telemetry_.seqCurrentStep = seqStep_;
        telemetry_.seqValue = seqCurrentVal_;
        telemetry_.pitchWheel = pitchWheelSmooth_;
        telemetry_.modWheel = modWheelSmooth_;

        offset += chunk;
    }

    telemetry_.peakL = peakL;
    telemetry_.peakR = peakR;
    telemetry_.effectiveBpm = static_cast<int>(std::lround(effectiveBpm()));
}

void Dm12Engine::updateScopeSnapshot(const float * /*monoBuf*/, int /*numSamples*/, int activeVoices) noexcept
{
    constexpr int kRingMask = 1023;
    constexpr int kWindow = 384; // ~8 ms @ 48 kHz (~2 cycles of C4)
    constexpr int kSearchSpan = 512;

    float maxAbs = 0.0f;
    for (int i = 0; i < kWindow + kSearchSpan; ++i) {
        const float s = scopeRing_[static_cast<size_t>((scopeWritePos_ - 1 - i) & kRingMask)];
        maxAbs = std::max(maxAbs, std::abs(s));
    }
    if (activeVoices <= 0 && maxAbs < 4e-4f) {
        telemetry_.scopeActive = false;
        telemetry_.scopeWave.fill(0.0f);
        return;
    }

    // Trigger on a clean rising zero crossing with negative hysteresis so the LCD waveform stays phase-locked.
    const int baseStart = (scopeWritePos_ - kWindow - kSearchSpan) & kRingMask;
    int trigIdx = (scopeWritePos_ - kWindow) & kRingMask;
    const float hyst = std::max(2e-4f, maxAbs * 0.08f);
    bool armed = false;
    for (int i = 0; i < kSearchSpan; ++i) {
        const int idx = (baseStart + i) & kRingMask;
        const float s = scopeRing_[static_cast<size_t>(idx)];
        if (s < -hyst) {
            armed = true;
        } else if (armed && s >= 0.0f) {
            trigIdx = idx;
            break;
        }
    }

    const float normScale = (maxAbs > 0.12f) ? (0.92f / maxAbs) : 7.5f;
    for (int p = 0; p < SCOPE_POINTS; ++p) {
        const float pos = static_cast<float>(p) * (static_cast<float>(kWindow - 1) / static_cast<float>(SCOPE_POINTS - 1));
        const int i0 = static_cast<int>(pos);
        const float frac = pos - static_cast<float>(i0);
        const float s0 = scopeRing_[static_cast<size_t>((trigIdx + i0) & kRingMask)];
        const float s1 = scopeRing_[static_cast<size_t>((trigIdx + i0 + 1) & kRingMask)];
        telemetry_.scopeWave[static_cast<size_t>(p)] = std::clamp((s0 + (s1 - s0) * frac) * normScale, -1.0f, 1.0f);
    }
    telemetry_.scopeActive = true;
}

} // namespace dm12
