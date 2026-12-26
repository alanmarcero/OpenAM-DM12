/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Program.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace dm12 {

namespace {

constexpr const char *kLfoShapes[NUM_LFO_SHAPES] = {
    "Sine", "Triangle", "Square", "Ramp Up", "Ramp Dn", "S&H", "S&G"
};

constexpr const char *kOscRanges[3] = {"16'", "8'", "4'"};

constexpr const char *kOscModSrcs[6] = {
    "Manual", "LFO 1", "LFO 2", "VCA Env", "VCF Env", "Mod Env"
};

constexpr const char *kOscPitchModSrcs[7] = {
    "LFO 1", "LFO 2", "VCA Env", "VCF Env", "Mod Env", "LFO1 Uni", "LFO2 Uni"
};

constexpr const char *kPortaModes[NUM_PORTA_MODES] = {
    "Normal", "Fingered", "Fix Rate", "FixRt Fg", "Expon", "Exp Fing",
    "Fix +2", "Fix -2", "Fix +5", "Fix -5", "Fix +12", "Fix -12", "Fix +24", "Fix -24"
};

constexpr const char *kEnvTrigSrcs[5] = {
    "Key", "LFO 1", "LFO 2", "Loop", "Ctrl Seq"
};

constexpr const char *kEnvTrigModes[4] = {
    "Mono", "Re-Trig", "Legato", "One-Shot"
};

constexpr const char *kVoicePrios[3] = {"Lowest", "Highest", "Last"};

constexpr const char *kPolyModes[NUM_POLY_MODES] = {
    "POLY-36", "UNI-2", "UNI-3", "UNI-4", "UNI-6", "UNI-12",
    "MONO", "MONO-2", "MONO-3", "MONO-4", "MONO-6", "POLY-6", "POLY-8"
};

// Verified firmware runtime ModSource table (0..24)
constexpr const char *kModSources[NUM_MOD_SOURCES] = {
    "None", "PitchBnd", "ModWheel", "FootCtrl", "Breath",
    "Pressure", "LFO 1", "LFO 2", "VCA Env", "VCF Env",
    "Mod Env", "Note Num", "Note Vel", "Ctrl Seq", "LFO1 Uni",
    "LFO2 Uni", "LFO1Fade", "LFO2Fade", "Rel Vel", "VoiceNum",
    "CC X 115", "CC Y 116", "CC Z 117", "UniVoice", "Expressn"
};

// Verified firmware runtime ModDest table (0..132)
constexpr const char *kModDests[NUM_MOD_DESTS] = {
    "None",
    "LFO1 Rat", "LFO1 Dly", "LFO1 Slw", "LFO1 Shp",
    "LFO2 Rat", "LFO2 Dly", "LFO2 Slw", "LFO2 Shp",
    "OSC1+2Pt", "OSC1 Pit", "OSC2 Pit", "OSC1 PM",
    "PWM Dep", "TMod Dep", "OSC2 PM", "PortaTm",
    "VCF Freq", "VCF Res", "VCF Env", "VCF LFO",
    "EnvRates", "All Atk", "All Dec", "All Sus", "All Rel",
    "Env1Rate", "Env2Rate", "Env3Rate",
    "Env1Curv", "Env2Curv", "Env3Curv",
    "Env1 Atk", "Env1 Dec", "Env1 Sus", "Env1 Rel",
    "Env1ACrv", "Env1DCrv", "Env1SCrv", "Env1RCrv",
    "Env2 Atk", "Env2 Dec", "Env2 Sus", "Env2 Rel",
    "Env2ACrv", "Env2DCrv", "Env2SCrv", "Env2RCrv",
    "Env3 Atk", "Env3 Dec", "Env3 Sus", "Env3 Rel",
    "Env3ACrv", "Env3DCrv", "Env3SCrv", "Env3RCrv",
    "VCA All", "VCA Actv", "VCA Env", "PanSprd", "VCA Pan",
    "OSC2 Lvl", "NoiseLvl", "HPF Freq", "UniDetun",
    "OscDrift", "PrmDrift", "DrftRate", "Arp Gate", "Seq Slew",
    "Mod1 Dep", "Mod2 Dep", "Mod3 Dep", "Mod4 Dep",
    "Mod5 Dep", "Mod6 Dep", "Mod7 Dep", "Mod8 Dep",
    // 78..129 FX destinations (no-op in dry DSP)
    "FX1 P1*", "FX1 P2*", "FX1 P3*", "FX1 P4*", "FX1 P5*", "FX1 P6*",
    "FX1 P7*", "FX1 P8*", "FX1 P9*", "FX1 P10*", "FX1 P11*", "FX1 P12*", "FX1 Lvl*",
    "FX2 P1*", "FX2 P2*", "FX2 P3*", "FX2 P4*", "FX2 P5*", "FX2 P6*",
    "FX2 P7*", "FX2 P8*", "FX2 P9*", "FX2 P10*", "FX2 P11*", "FX2 P12*", "FX2 Lvl*",
    "FX3 P1*", "FX3 P2*", "FX3 P3*", "FX3 P4*", "FX3 P5*", "FX3 P6*",
    "FX3 P7*", "FX3 P8*", "FX3 P9*", "FX3 P10*", "FX3 P11*", "FX3 P12*", "FX3 Lvl*",
    "FX4 P1*", "FX4 P2*", "FX4 P3*", "FX4 P4*", "FX4 P5*", "FX4 P6*",
    "FX4 P7*", "FX4 P8*", "FX4 P9*", "FX4 P10*", "FX4 P11*", "FX4 P12*", "FX4 Lvl*",
    // 130..132 Fine pitch
    "OSC1+2Fn", "OSC1 Fin", "OSC2 Fin"
};

constexpr const char *kSeqClocks[NUM_SEQ_CLOCKS] = {
    "4", "3", "2", "1", "1/2", "3/8", "1/3", "1/4", "3/16", "1/6",
    "1/8", "3/32", "1/12", "1/16", "3/64", "1/24", "1/32", "3/128", "1/48", "1/64"
};

constexpr double kSeqClockBeats[NUM_SEQ_CLOCKS] = {
    16.0, 12.0, 8.0, 4.0, 2.0, 1.5, 4.0 / 3.0, 1.0, 0.75, 2.0 / 3.0,
    0.5, 0.375, 1.0 / 3.0, 0.25, 0.1875, 1.0 / 6.0, 0.125, 0.09375, 1.0 / 12.0, 0.0625
};

constexpr const char *kSeqKeyLoop[3] = {"Loop", "KeySync", "Key&Loop"};

constexpr const char *kArpModes[NUM_ARP_MODES] = {
    "UP", "DOWN", "UP-DOWN", "UP-INV", "DN-INV", "UD-INV",
    "UP-ALT", "DN-ALT", "RAND", "AS-PLAY", "CHORD"
};

constexpr const char *kArpClocks[NUM_ARP_CLOCKS] = {
    "1/2", "3/8", "1/3", "1/4", "3/16", "1/6", "1/8",
    "3/32", "1/12", "1/16", "1/24", "1/32", "1/48"
};

constexpr double kArpClockBeats[NUM_ARP_CLOCKS] = {
    2.0, 1.5, 4.0 / 3.0, 1.0, 0.75, 2.0 / 3.0, 0.5,
    0.375, 1.0 / 3.0, 0.25, 1.0 / 6.0, 0.125, 1.0 / 12.0
};

constexpr const char *kCategories[NUM_CATEGORIES] = {
    "NONE", "BASS", "PAD", "LEAD", "MONO", "POLY", "STAB", "SFX",
    "ARP", "SEQ", "PERC", "AMBIENT", "MODULAR", "USER-1", "USER-2", "USER-3", "USER-4"
};

std::array<ParamMeta, RAW_PROGRAM_SIZE> buildMetaTable()
{
    std::array<ParamMeta, RAW_PROGRAM_SIZE> t{};
    static std::array<std::string, RAW_PROGRAM_SIZE> dynamicIds;
    static std::array<std::string, RAW_PROGRAM_SIZE> dynamicNames;

    for (int i = 0; i < RAW_PROGRAM_SIZE; ++i) {
        dynamicIds[i] = "p_" + std::to_string(i);
        dynamicNames[i] = "Param " + std::to_string(i);
        t[i] = {i, dynamicIds[i].c_str(), dynamicNames[i].c_str(), "OTHER", 0, 255, 0, false, false};
    }

    auto reg = [&](int off, const char *id, const char *name, const char *sec,
                   int mn, int mx, int def, bool s8 = false, bool bip = false) {
        t[off] = {off, id, name, sec, mn, mx, def, s8, bip};
    };

    // LFO 1
    reg(P_LFO1_RATE,      "lfo1_rate",      "LFO1 RATE",      "LFO 1", 0, 255, 0);
    reg(P_LFO1_DELAY,     "lfo1_delay",     "LFO1 DELAY",     "LFO 1", 0, 255, 0);
    reg(P_LFO1_SHAPE,     "lfo1_shape",     "LFO1 SHAPE",     "LFO 1", 0, 6,   1);
    reg(P_LFO1_KEY_SYNC,  "lfo1_keysync",   "LFO1 KEYSYNC",   "LFO 1", 0, 1,   0);
    reg(P_LFO1_ARP_SYNC,  "lfo1_arpsync",   "LFO1 ARPSYNC",   "LFO 1", 0, 1,   0);
    reg(P_LFO1_MONO_MODE, "lfo1_mono",      "LFO1 PHASE",     "LFO 1", 0, 255, 0);
    reg(P_LFO1_SLEW,      "lfo1_slew",      "LFO1 SLEW",      "LFO 1", 0, 255, 0);

    // LFO 2
    reg(P_LFO2_RATE,      "lfo2_rate",      "LFO2 RATE",      "LFO 2", 0, 255, 0);
    reg(P_LFO2_DELAY,     "lfo2_delay",     "LFO2 DELAY",     "LFO 2", 0, 255, 0);
    reg(P_LFO2_SHAPE,     "lfo2_shape",     "LFO2 SHAPE",     "LFO 2", 0, 6,   1);
    reg(P_LFO2_KEY_SYNC,  "lfo2_keysync",   "LFO2 KEYSYNC",   "LFO 2", 0, 1,   0);
    reg(P_LFO2_ARP_SYNC,  "lfo2_arpsync",   "LFO2 ARPSYNC",   "LFO 2", 0, 1,   0);
    reg(P_LFO2_MONO_MODE, "lfo2_mono",      "LFO2 PHASE",     "LFO 2", 0, 255, 0);
    reg(P_LFO2_SLEW,      "lfo2_slew",      "LFO2 SLEW",      "LFO 2", 0, 255, 0);

    // OSC 1 & 2 + Noise
    reg(P_OSC1_RANGE,      "osc1_range",      "OSC1 RANGE",     "OSC", 0, 2,   1);
    reg(P_OSC2_RANGE,      "osc2_range",      "OSC2 RANGE",     "OSC", 0, 2,   1);
    reg(P_OSC1_PWM_SRC,    "osc1_pwm_src",    "OSC1 PWM SRC",   "OSC", 0, 5,   0);
    reg(P_OSC2_TMOD_SRC,   "osc2_tmod_src",   "OSC2 TMOD SRC",  "OSC", 0, 5,   0);
    reg(P_OSC1_PULSE_EN,   "osc1_pulse",      "OSC1 PULSE",     "OSC", 0, 1,   1);
    reg(P_OSC1_SAW_EN,     "osc1_saw",        "OSC1 SAW",       "OSC", 0, 1,   1);
    reg(P_OSC_SYNC_EN,     "osc_sync",        "OSC SYNC",       "OSC", 0, 1,   0);
    reg(P_OSC1_PMOD_DEPTH, "osc1_pmod_dep",   "OSC1 PMOD",      "OSC", 0, 255, 0);
    reg(P_OSC1_PMOD_SEL,   "osc1_pmod_sel",   "OSC1 PMOD SRC",  "OSC", 0, 6,   0);
    reg(P_OSC1_AFT_PITCH,  "osc1_aft_pitch",  "OSC1 AFT>PM",    "OSC", 0, 255, 0);
    reg(P_OSC1_MW_PITCH,   "osc1_mw_pitch",   "OSC1 MW>PM",     "OSC", 0, 255, 0);
    reg(P_OSC1_PWM_DEPTH,  "osc1_pwm_dep",    "OSC1 PWM",       "OSC", 0, 255, 0);
    reg(P_OSC2_LEVEL,      "osc2_level",      "OSC2 LEVEL",     "OSC", 0, 255, 0);
    reg(P_OSC2_PITCH,      "osc2_pitch",      "OSC2 PITCH",     "OSC", 0, 255, 128, false, true);
    reg(P_OSC2_TMOD_DEPTH, "osc2_tmod_dep",   "OSC2 TONE MOD",  "OSC", 0, 255, 0);
    reg(P_OSC2_PMOD_DEPTH, "osc2_pmod_dep",   "OSC2 PMOD",      "OSC", 0, 255, 0);
    reg(P_OSC2_AFT_PITCH,  "osc2_aft_pitch",  "OSC2 AFT>PM",    "OSC", 0, 255, 0);
    reg(P_OSC2_MW_PITCH,   "osc2_mw_pitch",   "OSC2 MW>PM",     "OSC", 0, 255, 0);
    reg(P_OSC2_PMOD_SEL,   "osc2_pmod_sel",   "OSC2 PMOD SRC",  "OSC", 0, 6,   0);
    reg(P_NOISE_LEVEL,     "noise_level",     "NOISE LEVEL",    "OSC", 0, 255, 0);

    // Porta & Pitch Bend
    reg(P_PORTA_TIME,     "porta_time",     "PORTAMENTO",     "POLY", 0, 255, 0);
    reg(P_PORTA_MODE,     "porta_mode",     "PORTA MODE",     "POLY", 0, 13,  5);
    reg(P_PBEND_UP,       "pbend_up",       "PBEND UP",       "POLY", -24, 24, 2, true);
    reg(P_PBEND_DOWN,     "pbend_down",     "PBEND DOWN",     "POLY", -24, 24, 2, true);
    reg(P_OSC1_PMOD_MODE, "osc1_pmod_mode", "OSC1 PM MODE",   "OSC",  0, 1,   0);

    // VCF & HPF
    reg(P_VCF_FREQ,       "vcf_freq",       "VCF FREQ",       "VCF", 0, 255, 255);
    reg(P_HPF_FREQ,       "hpf_freq",       "HPF FREQ",       "HPF", 0, 255, 0);
    reg(P_VCF_RES,        "vcf_res",        "VCF RES",        "VCF", 0, 255, 0);
    reg(P_VCF_ENV_DEPTH,  "vcf_env",        "VCF ENV",        "VCF", 0, 255, 0);
    reg(P_VCF_ENV_VEL,    "vcf_env_vel",    "VCF ENV VEL",    "VCF", 0, 255, 128);
    reg(P_VCF_PBEND_FREQ, "vcf_pbend",      "VCF PB>FREQ",    "VCF", 0, 255, 0);
    reg(P_VCF_LFO_DEPTH,  "vcf_lfo",        "VCF LFO",        "VCF", 0, 255, 0);
    reg(P_VCF_LFO_SEL,    "vcf_lfo_sel",    "VCF LFO SEL",    "VCF", 0, 1,   1);
    reg(P_VCF_AFT_LFO,    "vcf_aft_lfo",    "VCF AFT>LFO",    "VCF", 0, 255, 0);
    reg(P_VCF_MW_LFO,     "vcf_mw_lfo",     "VCF MW>LFO",     "VCF", 0, 255, 0);
    reg(P_VCF_KYBD,       "vcf_kybd",       "VCF KYBD",       "VCF", 0, 255, 0);
    reg(P_VCF_ENV_POL,    "vcf_env_pol",    "VCF ENV POL",    "VCF", 0, 1,   1);
    reg(P_VCF_2POLE,      "vcf_2pole",      "VCF 2-POLE",     "VCF", 0, 1,   0);
    reg(P_BASS_BOOST,     "bass_boost",     "BASS BOOST",     "HPF", 0, 1,   0);

    // Envelopes 1..3
    const char *envTag[3] = {"vca_env", "vcf_env", "mod_env"};
    const char *envSec[3] = {"VCA ENV", "VCF ENV", "MOD ENV"};
    const char *envN[3]   = {"VCA", "VCF", "MOD"};
    for (int e = 0; e < 3; ++e) {
        const int base = P_ENV1_A + e * 9;
        const int defA = 0;
        const int defD = 128;
        const int defS = (e == 0) ? 255 : 128;
        const int defR = 128;
        const char *sufId[9] = {"_a", "_d", "_s", "_r", "_trig", "_ac", "_dc", "_sc", "_rc"};
        const char *sufNm[9] = {" ATK", " DEC", " SUS", " REL", " TRIG", " A-CRV", " D-CRV", " S-CRV", " R-CRV"};
        const int defs[9]    = {defA, defD, defS, defR, 0, 128, 0, 128, 0};
        const int maxs[9]    = {255, 255, 255, 255, 4, 255, 255, 255, 255};
        for (int k = 0; k < 9; ++k) {
            dynamicIds[base + k] = std::string(envTag[e]) + sufId[k];
            dynamicNames[base + k] = std::string(envN[e]) + sufNm[k];
            reg(base + k, dynamicIds[base + k].c_str(), dynamicNames[base + k].c_str(),
                envSec[e], 0, maxs[k], defs[k], false, k >= 5);
        }
    }

    // VCA & Poly
    reg(P_VCA_LEVEL,      "vca_level",      "VCA LEVEL",      "VCA",  0, 255, 170, false, true);
    reg(P_VCA_ENV_DEPTH,  "vca_env_dep",    "VCA ENV DEP",    "VCA",  0, 255, 255);
    reg(P_VCA_VEL_SENS,   "vca_vel",        "VCA VELOCITY",   "VCA",  0, 255, 128);
    reg(P_VCA_PAN_SPREAD, "vca_pan_spread", "PAN SPREAD",     "VCA",  0, 255, 128, false, true);
    reg(P_VOICE_PRIORITY, "voice_priority", "VOICE PRIO",     "POLY", 0, 2,   2);
    reg(P_POLY_MODE,      "poly_mode",      "POLYPHONY",      "POLY", 0, 12,  0);
    reg(P_ENV_TRIG_MODE,  "env_trig_mode",  "ENV TRIG MODE",  "POLY", 0, 3,   0);
    reg(P_UNISON_DETUNE,  "unison_detune",  "UNISON DETUNE",  "POLY", 0, 255, 0);
    reg(P_VOICE_DRIFT,    "voice_drift",    "VOICE DRIFT",    "POLY", 0, 255, 0);
    reg(P_PARAM_DRIFT,    "param_drift",    "PARAM DRIFT",    "POLY", 0, 255, 0);
    reg(P_DRIFT_RATE,     "drift_rate",     "DRIFT RATE",     "POLY", 0, 255, 0);
    reg(P_PORTA_BALANCE,  "porta_balance",  "PORTA BAL",      "POLY", 0, 255, 128, false, true);
    reg(P_OSC_KEY_RESET,  "osc_key_reset",  "OSC KEY RESET",  "POLY", 0, 1,   0);

    // Mod Matrix 1..8
    for (int m = 0; m < NUM_MOD_SLOTS; ++m) {
        const int base = P_MOD1_SRC + m * 3;
        const std::string n = std::to_string(m + 1);
        dynamicIds[base]     = "mod" + n + "_src";
        dynamicNames[base]   = "MOD" + n + " SRC";
        dynamicIds[base + 1] = "mod" + n + "_dst";
        dynamicNames[base + 1] = "MOD" + n + " DST";
        dynamicIds[base + 2] = "mod" + n + "_dep";
        dynamicNames[base + 2] = "MOD" + n + " DEP";
        reg(base,     dynamicIds[base].c_str(),     dynamicNames[base].c_str(),     "MOD", 0, NUM_MOD_SOURCES - 1, 0);
        reg(base + 1, dynamicIds[base + 1].c_str(), dynamicNames[base + 1].c_str(), "MOD", 0, NUM_MOD_DESTS - 1,   0);
        reg(base + 2, dynamicIds[base + 2].c_str(), dynamicNames[base + 2].c_str(), "MOD", 0, 255, 128, false, true);
    }

    // Control Sequencer
    reg(P_SEQ_ENABLE,   "seq_enable",   "SEQ ENABLE",   "SEQ", 0, 1,   0);
    reg(P_SEQ_CLOCK,    "seq_clock",    "SEQ CLOCK",    "SEQ", 0, 19,  10);
    reg(P_SEQ_LENGTH,   "seq_length",   "SEQ LENGTH",   "SEQ", 0, 31,  15);
    reg(P_SEQ_SWING,    "seq_swing",    "SEQ SWING",    "SEQ", 0, 25,  0);
    reg(P_SEQ_KEY_LOOP, "seq_key_loop", "SEQ MODE",     "SEQ", 0, 2,   2);
    reg(P_SEQ_SLEW,     "seq_slew",     "SEQ SLEW",     "SEQ", 0, 255, 0);
    for (int s = 0; s < NUM_SEQ_STEPS; ++s) {
        const int off = P_SEQ_STEP1 + s;
        dynamicIds[off] = "seq_step_" + std::to_string(s + 1);
        dynamicNames[off] = "SEQ STEP " + std::to_string(s + 1);
        reg(off, dynamicIds[off].c_str(), dynamicNames[off].c_str(), "SEQ", 0, 255, 128, false, true);
    }

    // Arpeggiator
    reg(P_ARP_ON,       "arp_on",       "ARP ON/OFF",   "ARP", 0, 1,   0);
    reg(P_ARP_MODE,     "arp_mode",     "ARP MODE",     "ARP", 0, 10,  0);
    reg(P_ARP_RATE,     "arp_rate",     "ARP RATE",     "ARP", 0, 255, 100);
    reg(P_ARP_CLOCK,    "arp_clock",    "ARP CLOCK",    "ARP", 0, 12,  9);
    reg(P_ARP_KEY_SYNC, "arp_keysync",  "ARP KEYSYNC",  "ARP", 0, 1,   1);
    reg(P_ARP_GATE,     "arp_gate",     "ARP GATE",     "ARP", 0, 255, 128);
    reg(P_ARP_HOLD,     "arp_hold",     "ARP HOLD",     "ARP", 0, 1,   0);
    reg(P_ARP_PATTERN,  "arp_pattern",  "ARP PATTERN",  "ARP", 0, 64,  0);
    reg(P_ARP_SWING,    "arp_swing",    "ARP SWING",    "ARP", 0, 25,  0);
    reg(P_ARP_OCTAVES,  "arp_octaves",  "ARP OCTAVES",  "ARP", 0, 5,   1);

    // Metadata
    reg(P_CATEGORY,  "category",  "CATEGORY",  "PROG", 0, 16,  0);
    reg(P_TRANSPOSE, "transpose", "TRANSPOSE", "PROG", 80, 176, 128, false, true);

    return t;
}

} // namespace

uint8_t Dm12Program::get(int offset) const noexcept
{
    if (offset < 0 || offset >= RAW_PROGRAM_SIZE) {
        return 0;
    }
    return raw[static_cast<size_t>(offset)];
}

void Dm12Program::set(int offset, uint8_t value) noexcept
{
    if (offset < 0 || offset >= RAW_PROGRAM_SIZE) {
        return;
    }
    raw[static_cast<size_t>(offset)] = value;
}

int8_t Dm12Program::pitchBendUp() const noexcept
{
    return static_cast<int8_t>(raw[P_PBEND_UP]);
}

int8_t Dm12Program::pitchBendDown() const noexcept
{
    return static_cast<int8_t>(raw[P_PBEND_DOWN]);
}

void Dm12Program::setPitchBendUp(int8_t semitones) noexcept
{
    const int clamped = std::clamp(static_cast<int>(semitones), -24, 24);
    raw[P_PBEND_UP] = static_cast<uint8_t>(static_cast<int8_t>(clamped));
}

void Dm12Program::setPitchBendDown(int8_t semitones) noexcept
{
    const int clamped = std::clamp(static_cast<int>(semitones), -24, 24);
    raw[P_PBEND_DOWN] = static_cast<uint8_t>(static_cast<int8_t>(clamped));
}

int Dm12Program::transposeSemitones() const noexcept
{
    return std::clamp(static_cast<int>(raw[P_TRANSPOSE]) - 128, -48, 48);
}

void Dm12Program::setTransposeSemitones(int semitones) noexcept
{
    raw[P_TRANSPOSE] = static_cast<uint8_t>(std::clamp(semitones, -48, 48) + 128);
}

std::string Dm12Program::name() const
{
    std::string out;
    out.reserve(NAME_LENGTH);
    for (int i = 0; i < NAME_LENGTH; ++i) {
        const uint8_t ch = raw[static_cast<size_t>(NAME_OFFSET + i)];
        if (ch == 0) {
            break;
        }
        out.push_back((ch >= 32 && ch <= 126) ? static_cast<char>(ch) : ' ');
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

void Dm12Program::setName(const std::string &n)
{
    for (int i = 0; i < NAME_LENGTH; ++i) {
        if (i < static_cast<int>(n.size())) {
            const unsigned char c = static_cast<unsigned char>(n[static_cast<size_t>(i)]);
            raw[static_cast<size_t>(NAME_OFFSET + i)] = (c >= 32 && c <= 126) ? c : static_cast<uint8_t>(' ');
        } else {
            raw[static_cast<size_t>(NAME_OFFSET + i)] = static_cast<uint8_t>(' ');
        }
    }
    raw[P_NAME_TERM] = 0;
}

void Dm12Program::setModSlot(int slot, uint8_t src, uint8_t dst, int depthSigned) noexcept
{
    if (slot < 0 || slot >= NUM_MOD_SLOTS) {
        return;
    }
    const int base = P_MOD1_SRC + slot * 3;
    raw[static_cast<size_t>(base)] = std::min<uint8_t>(src, NUM_MOD_SOURCES - 1);
    raw[static_cast<size_t>(base + 1)] = std::min<uint8_t>(dst, NUM_MOD_DESTS - 1);
    raw[static_cast<size_t>(base + 2)] = static_cast<uint8_t>(std::clamp(depthSigned, -128, 127) + 128);
}

uint64_t Dm12Program::contentHash() const noexcept
{
    uint64_t h = 14695981039346656037ULL;
    for (uint8_t b : raw) {
        h ^= b;
        h *= 1099511628211ULL;
    }
    for (uint8_t b : v7Tail) {
        h ^= b;
        h *= 1099511628211ULL;
    }
    return h;
}

Dm12Program Dm12Program::initProgram()
{
    Dm12Program p;
    p.raw.fill(0);
    p.v7Tail = {0, 0, 0};
    p.protocolVersion = 7;

    for (int i = 0; i < RAW_PROGRAM_SIZE; ++i) {
        const auto &m = paramMeta(i);
        if (m.isSignedInt8) {
            p.raw[static_cast<size_t>(i)] = static_cast<uint8_t>(static_cast<int8_t>(m.defaultVal));
        } else if (i < P_FX_START || i >= P_CATEGORY) {
            p.raw[static_cast<size_t>(i)] = static_cast<uint8_t>(m.defaultVal);
        }
    }
    // FX Mode = Bypass (2) by default in clean-room patches
    p.raw[P_FX_END] = 2;
    p.setName("Init Poly");
    return p;
}

const ParamMeta &paramMeta(int offset)
{
    static const auto kTable = buildMetaTable();
    const int idx = std::clamp(offset, 0, RAW_PROGRAM_SIZE - 1);
    return kTable[static_cast<size_t>(idx)];
}

bool isSynthParam(int offset) noexcept
{
    return (offset >= 0 && offset < P_FX_START) || offset == P_TRANSPOSE;
}

bool isFxParam(int offset) noexcept
{
    return offset >= P_FX_START && offset <= P_FX_END;
}

const char *lfoShapeName(int shape) noexcept { return kLfoShapes[std::clamp(shape, 0, NUM_LFO_SHAPES - 1)]; }
const char *oscRangeName(int range) noexcept { return kOscRanges[std::clamp(range, 0, 2)]; }
const char *oscModSourceName(int src) noexcept { return kOscModSrcs[std::clamp(src, 0, 5)]; }
const char *oscPitchModSourceName(int src) noexcept { return kOscPitchModSrcs[std::clamp(src, 0, 6)]; }
const char *portaModeName(int mode) noexcept { return kPortaModes[std::clamp(mode, 0, NUM_PORTA_MODES - 1)]; }
const char *envTrigSourceName(int mode) noexcept { return kEnvTrigSrcs[std::clamp(mode, 0, 4)]; }
const char *envTrigModeName(int mode) noexcept { return kEnvTrigModes[std::clamp(mode, 0, 3)]; }
const char *voicePriorityName(int prio) noexcept { return kVoicePrios[std::clamp(prio, 0, 2)]; }
const char *polyModeName(int mode) noexcept { return kPolyModes[std::clamp(mode, 0, NUM_POLY_MODES - 1)]; }
const char *modSourceName(int src) noexcept { return kModSources[std::clamp(src, 0, NUM_MOD_SOURCES - 1)]; }
const char *modDestName(int dst) noexcept { return kModDests[std::clamp(dst, 0, NUM_MOD_DESTS - 1)]; }
const char *seqClockName(int div) noexcept { return kSeqClocks[std::clamp(div, 0, NUM_SEQ_CLOCKS - 1)]; }
const char *seqKeyLoopName(int mode) noexcept { return kSeqKeyLoop[std::clamp(mode, 0, 2)]; }
const char *arpModeName(int mode) noexcept { return kArpModes[std::clamp(mode, 0, NUM_ARP_MODES - 1)]; }
const char *arpClockName(int div) noexcept { return kArpClocks[std::clamp(div, 0, NUM_ARP_CLOCKS - 1)]; }
const char *categoryName(int cat) noexcept { return kCategories[std::clamp(cat, 0, NUM_CATEGORIES - 1)]; }

double seqClockBeatsPerStep(int div) noexcept
{
    return kSeqClockBeats[std::clamp(div, 0, NUM_SEQ_CLOCKS - 1)];
}

double arpClockBeatsPerStep(int div) noexcept
{
    return kArpClockBeats[std::clamp(div, 0, NUM_ARP_CLOCKS - 1)];
}

double lfoSyncBeatsPerCycle(int div) noexcept
{
    return kSeqClockBeats[std::clamp(div, 0, NUM_SEQ_CLOCKS - 1)];
}

std::string formatParamValue(int offset, uint8_t rawValue)
{
    char buf[64]{};
    switch (offset) {
        case P_LFO1_SHAPE:
        case P_LFO2_SHAPE:
            return lfoShapeName(rawValue);
        case P_LFO1_KEY_SYNC:
        case P_LFO1_ARP_SYNC:
        case P_LFO2_KEY_SYNC:
        case P_LFO2_ARP_SYNC:
        case P_OSC1_PULSE_EN:
        case P_OSC1_SAW_EN:
        case P_OSC_SYNC_EN:
        case P_BASS_BOOST:
        case P_OSC_KEY_RESET:
        case P_SEQ_ENABLE:
        case P_ARP_ON:
        case P_ARP_KEY_SYNC:
        case P_ARP_HOLD:
            return rawValue ? "ON" : "OFF";
        case P_LFO1_MONO_MODE:
        case P_LFO2_MONO_MODE:
            if (rawValue == 0) return "POLY";
            if (rawValue == 1) return "MONO";
            std::snprintf(buf, sizeof(buf), "SPREAD %d", static_cast<int>(rawValue) - 1);
            return buf;
        case P_OSC1_RANGE:
        case P_OSC2_RANGE:
            return oscRangeName(rawValue);
        case P_OSC1_PWM_SRC:
        case P_OSC2_TMOD_SRC:
            return oscModSourceName(rawValue);
        case P_OSC1_PMOD_SEL:
        case P_OSC2_PMOD_SEL:
            return oscPitchModSourceName(rawValue);
        case P_OSC1_PMOD_MODE:
            return rawValue ? "OSC1 ONLY" : "OSC1+2";
        case P_OSC2_PITCH: {
            const float st = (rawValue < 128)
                ? (static_cast<float>(rawValue) - 128.0f) * (12.0f / 128.0f)
                : (static_cast<float>(rawValue) - 128.0f) * (12.0f / 127.0f);
            std::snprintf(buf, sizeof(buf), "%+.1f st", st);
            return buf;
        }
        case P_PORTA_MODE:
            return portaModeName(rawValue);
        case P_PBEND_UP:
        case P_PBEND_DOWN: {
            const int s = static_cast<int>(static_cast<int8_t>(rawValue));
            std::snprintf(buf, sizeof(buf), "%+d st", s);
            return buf;
        }
        case P_VCF_LFO_SEL:
            return rawValue ? "LFO 2" : "LFO 1";
        case P_VCF_ENV_POL:
            return rawValue ? "POS" : "NEG (INV)";
        case P_VCF_2POLE:
            return rawValue ? "12dB 2-POLE" : "24dB 4-POLE";
        case P_ENV1_TRIG:
        case P_ENV2_TRIG:
        case P_ENV3_TRIG:
            return envTrigSourceName(rawValue);
        case P_VOICE_PRIORITY:
            return voicePriorityName(rawValue);
        case P_POLY_MODE:
            return polyModeName(rawValue);
        case P_ENV_TRIG_MODE:
            return envTrigModeName(rawValue);
        case P_UNISON_DETUNE: {
            const float cents = (static_cast<float>(rawValue) / 255.0f) * 50.0f;
            std::snprintf(buf, sizeof(buf), "+/-%.1f cents", cents);
            return buf;
        }
        case P_VCA_LEVEL: {
            const float db = (static_cast<float>(rawValue) / 255.0f) * 18.0f - 12.0f;
            std::snprintf(buf, sizeof(buf), "%+.1f dB", db);
            return buf;
        }
        case P_VCA_PAN_SPREAD:
        case P_PORTA_BALANCE: {
            const int v = static_cast<int>(rawValue) - 128;
            std::snprintf(buf, sizeof(buf), "%+d", v);
            return buf;
        }
        case P_SEQ_CLOCK:
            return seqClockName(rawValue);
        case P_SEQ_LENGTH:
            std::snprintf(buf, sizeof(buf), "%d steps", static_cast<int>(rawValue) + 1);
            return buf;
        case P_SEQ_SWING:
        case P_ARP_SWING:
            std::snprintf(buf, sizeof(buf), "%d%%", 50 + std::min<int>(rawValue, 25));
            return buf;
        case P_SEQ_KEY_LOOP:
            return seqKeyLoopName(rawValue);
        case P_ARP_MODE:
            return arpModeName(rawValue);
        case P_ARP_RATE:
            std::snprintf(buf, sizeof(buf), "%d BPM", 20 + static_cast<int>(rawValue));
            return buf;
        case P_ARP_CLOCK:
            return arpClockName(rawValue);
        case P_ARP_OCTAVES:
            std::snprintf(buf, sizeof(buf), "%d Oct", std::min<int>(rawValue, 5) + 1);
            return buf;
        case P_ARP_PATTERN:
            if (rawValue == 0) return "None";
            if (rawValue <= 32) {
                std::snprintf(buf, sizeof(buf), "Preset %d", static_cast<int>(rawValue));
            } else {
                std::snprintf(buf, sizeof(buf), "User %d", static_cast<int>(rawValue) - 32);
            }
            return buf;
        case P_CATEGORY:
            return categoryName(rawValue);
        case P_TRANSPOSE: {
            const int st = static_cast<int>(rawValue) - 128;
            std::snprintf(buf, sizeof(buf), "%+d st", st);
            return buf;
        }
        default:
            break;
    }

    if (offset >= P_MOD1_SRC && offset <= P_MOD8_DEP) {
        const int rem = (offset - P_MOD1_SRC) % 3;
        if (rem == 0) return modSourceName(rawValue);
        if (rem == 1) return modDestName(rawValue);
        std::snprintf(buf, sizeof(buf), "%+d", static_cast<int>(rawValue) - 128);
        return buf;
    }
    if (offset >= P_SEQ_STEP1 && offset <= P_SEQ_STEP32) {
        if (rawValue == 0) return "SKIP";
        std::snprintf(buf, sizeof(buf), "%+d", static_cast<int>(rawValue) - 128);
        return buf;
    }

    std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(rawValue));
    return buf;
}

bool parseParamValue(int offset, const std::string &text, int &outValue)
{
    const auto &m = paramMeta(offset);
    auto trimLower = [](const std::string &s) {
        size_t a = 0;
        while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
        size_t b = s.size();
        while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
        std::string r;
        r.reserve(b - a);
        for (size_t i = a; i < b; ++i)
            r.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(s[i]))));
        return r;
    };

    const std::string low = trimLower(text);
    if (low.empty()) {
        return false;
    }

    // Match against formatted enum/label strings first across the full parameter range
    if ((m.maxVal - m.minVal) <= 255) {
        for (int v = m.minVal; v <= m.maxVal; ++v) {
            const uint8_t rawByte = m.isSignedInt8
                ? static_cast<uint8_t>(static_cast<int8_t>(v))
                : static_cast<uint8_t>(std::clamp(v, 0, 255));
            if (trimLower(formatParamValue(offset, rawByte)) == low) {
                outValue = v;
                return true;
            }
        }
    }

    if (m.minVal == 0 && m.maxVal == 1) {
        if (low == "on" || low == "true" || low == "yes" || low == "1") {
            outValue = 1;
            return true;
        }
        if (low == "off" || low == "false" || low == "no" || low == "0") {
            outValue = 0;
            return true;
        }
    }

    if (offset >= P_SEQ_STEP1 && offset <= P_SEQ_STEP32 && low == "skip") {
        outValue = 0;
        return true;
    }

    const bool isModDepth = (offset >= P_MOD1_SRC && offset <= P_MOD8_DEP)
                            && ((offset - P_MOD1_SRC) % 3 == 2);
    const bool isBipolarParam = isModDepth
        || offset == P_VCA_PAN_SPREAD || offset == P_PORTA_BALANCE || offset == P_TRANSPOSE
        || offset == P_OSC2_PITCH || offset == P_PBEND_UP || offset == P_PBEND_DOWN
        || (offset >= P_SEQ_STEP1 && offset <= P_SEQ_STEP32);
    if (isBipolarParam && (low == "c" || low == "center")) {
        outValue = m.isSignedInt8 ? 0 : 128;
        return true;
    }

    const std::string numStr = (low.rfind("+/-", 0) == 0) ? low.substr(3) : low;
    char *endPtr = nullptr;
    const double parsed = std::strtod(numStr.c_str(), &endPtr);
    if (endPtr == numStr.c_str()) {
        return false;
    }

    if (offset == P_ARP_RATE) {
        outValue = std::clamp(static_cast<int>(std::lround(parsed)) - 20, m.minVal, m.maxVal);
        return true;
    }
    if (isModDepth || offset == P_VCA_PAN_SPREAD || offset == P_PORTA_BALANCE || offset == P_TRANSPOSE) {
        outValue = std::clamp(static_cast<int>(std::lround(parsed)) + 128, m.minVal, m.maxVal);
        return true;
    }
    if (offset >= P_SEQ_STEP1 && offset <= P_SEQ_STEP32) {
        outValue = std::clamp(static_cast<int>(std::lround(parsed)) + 128, 1, m.maxVal);
        return true;
    }
    if (offset == P_OSC2_PITCH) {
        const double raw = (parsed < 0.0) ? (128.0 + parsed * (128.0 / 12.0)) : (128.0 + parsed * (127.0 / 12.0));
        outValue = std::clamp(static_cast<int>(std::lround(raw)), m.minVal, m.maxVal);
        return true;
    }
    if (offset == P_VCA_LEVEL) {
        const double raw = ((parsed + 12.0) / 18.0) * 255.0;
        outValue = std::clamp(static_cast<int>(std::lround(raw)), m.minVal, m.maxVal);
        return true;
    }
    if (offset == P_UNISON_DETUNE) {
        const double raw = (parsed / 50.0) * 255.0;
        outValue = std::clamp(static_cast<int>(std::lround(raw)), m.minVal, m.maxVal);
        return true;
    }
    if (offset == P_SEQ_SWING || offset == P_ARP_SWING) {
        const int iv = static_cast<int>(std::lround(parsed));
        const int adj = (low.find('%') != std::string::npos || iv >= 50) ? (iv - 50) : iv;
        outValue = std::clamp(adj, m.minVal, m.maxVal);
        return true;
    }
    if (offset == P_SEQ_LENGTH || offset == P_ARP_OCTAVES) {
        const int iv = static_cast<int>(std::lround(parsed));
        outValue = std::clamp(iv >= 1 ? (iv - 1) : 0, m.minVal, m.maxVal);
        return true;
    }

    outValue = std::clamp(static_cast<int>(std::lround(parsed)), m.minVal, m.maxVal);
    return true;
}

} // namespace dm12
