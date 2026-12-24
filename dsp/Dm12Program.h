/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace dm12 {

constexpr int RAW_PROGRAM_SIZE = 242;
constexpr int V7_UNPACKED_SIZE = 245;
constexpr int NUM_MOD_SLOTS = 8;
constexpr int NUM_SEQ_STEPS = 32;
constexpr int NUM_FX_BYTES = 58;
constexpr int FX_OFFSET = 165;
constexpr int NAME_OFFSET = 223;
constexpr int NAME_LENGTH = 16;
constexpr int NUM_MOD_SOURCES = 25;   // 0..24
constexpr int NUM_MOD_DESTS = 133;    // 0..132
constexpr int NUM_CATEGORIES = 17;    // 0..16
constexpr int NUM_POLY_MODES = 13;    // 0..12
constexpr int NUM_PORTA_MODES = 14;   // 0..13
constexpr int NUM_SEQ_CLOCKS = 20;    // 0..19
constexpr int NUM_ARP_MODES = 11;     // 0..10
constexpr int NUM_ARP_CLOCKS = 13;    // 0..12
constexpr int NUM_LFO_SHAPES = 7;     // 0..6

// Exact DeepMind 12 unpacked byte offsets (0..241), matching NRPN 14-bit IDs.
enum ParamOffset : int {
    // LFO 1 (0..6)
    P_LFO1_RATE = 0,
    P_LFO1_DELAY = 1,
    P_LFO1_SHAPE = 2,
    P_LFO1_KEY_SYNC = 3,
    P_LFO1_ARP_SYNC = 4,
    P_LFO1_MONO_MODE = 5,
    P_LFO1_SLEW = 6,

    // LFO 2 (7..13)
    P_LFO2_RATE = 7,
    P_LFO2_DELAY = 8,
    P_LFO2_SHAPE = 9,
    P_LFO2_KEY_SYNC = 10,
    P_LFO2_ARP_SYNC = 11,
    P_LFO2_MONO_MODE = 12,
    P_LFO2_SLEW = 13,

    // OSC 1 & 2 + Noise (14..33)
    P_OSC1_RANGE = 14,
    P_OSC2_RANGE = 15,
    P_OSC1_PWM_SRC = 16,
    P_OSC2_TMOD_SRC = 17,
    P_OSC1_PULSE_EN = 18,
    P_OSC1_SAW_EN = 19,
    P_OSC_SYNC_EN = 20,
    P_OSC1_PMOD_DEPTH = 21,
    P_OSC1_PMOD_SEL = 22,
    P_OSC1_AFT_PITCH = 23,
    P_OSC1_MW_PITCH = 24,
    P_OSC1_PWM_DEPTH = 25,
    P_OSC2_LEVEL = 26,
    P_OSC2_PITCH = 27,
    P_OSC2_TMOD_DEPTH = 28,
    P_OSC2_PMOD_DEPTH = 29,
    P_OSC2_AFT_PITCH = 30,
    P_OSC2_MW_PITCH = 31,
    P_OSC2_PMOD_SEL = 32,
    P_NOISE_LEVEL = 33,

    // Portamento & Pitch Bend (34..38)
    P_PORTA_TIME = 34,
    P_PORTA_MODE = 35,
    P_PBEND_UP = 36,
    P_PBEND_DOWN = 37,
    P_OSC1_PMOD_MODE = 38,

    // VCF & HPF (39..52)
    P_VCF_FREQ = 39,
    P_HPF_FREQ = 40,
    P_VCF_RES = 41,
    P_VCF_ENV_DEPTH = 42,
    P_VCF_ENV_VEL = 43,
    P_VCF_PBEND_FREQ = 44,
    P_VCF_LFO_DEPTH = 45,
    P_VCF_LFO_SEL = 46,
    P_VCF_AFT_LFO = 47,
    P_VCF_MW_LFO = 48,
    P_VCF_KYBD = 49,
    P_VCF_ENV_POL = 50,
    P_VCF_2POLE = 51,
    P_BASS_BOOST = 52,

    // VCA Env / Env 1 (53..61)
    P_ENV1_A = 53,
    P_ENV1_D = 54,
    P_ENV1_S = 55,
    P_ENV1_R = 56,
    P_ENV1_TRIG = 57,
    P_ENV1_A_CURVE = 58,
    P_ENV1_D_CURVE = 59,
    P_ENV1_S_CURVE = 60,
    P_ENV1_R_CURVE = 61,

    // VCF Env / Env 2 (62..70)
    P_ENV2_A = 62,
    P_ENV2_D = 63,
    P_ENV2_S = 64,
    P_ENV2_R = 65,
    P_ENV2_TRIG = 66,
    P_ENV2_A_CURVE = 67,
    P_ENV2_D_CURVE = 68,
    P_ENV2_S_CURVE = 69,
    P_ENV2_R_CURVE = 70,

    // MOD Env / Env 3 (71..79)
    P_ENV3_A = 71,
    P_ENV3_D = 72,
    P_ENV3_S = 73,
    P_ENV3_R = 74,
    P_ENV3_TRIG = 75,
    P_ENV3_A_CURVE = 76,
    P_ENV3_D_CURVE = 77,
    P_ENV3_S_CURVE = 78,
    P_ENV3_R_CURVE = 79,

    // VCA & Poly (80..92)
    P_VCA_LEVEL = 80,
    P_VCA_ENV_DEPTH = 81,
    P_VCA_VEL_SENS = 82,
    P_VCA_PAN_SPREAD = 83,
    P_VOICE_PRIORITY = 84,
    P_POLY_MODE = 85,
    P_ENV_TRIG_MODE = 86,
    P_UNISON_DETUNE = 87,
    P_VOICE_DRIFT = 88,
    P_PARAM_DRIFT = 89,
    P_DRIFT_RATE = 90,
    P_PORTA_BALANCE = 91,
    P_OSC_KEY_RESET = 92,

    // 8-Slot Modulation Matrix (93..116): 8 x (Src, Dest, Depth)
    P_MOD1_SRC = 93,
    P_MOD1_DST = 94,
    P_MOD1_DEP = 95,
    P_MOD8_DEP = 116,

    // 32-Step Control Sequencer (117..154)
    P_SEQ_ENABLE = 117,
    P_SEQ_CLOCK = 118,
    P_SEQ_LENGTH = 119,
    P_SEQ_SWING = 120,
    P_SEQ_KEY_LOOP = 121,
    P_SEQ_SLEW = 122,
    P_SEQ_STEP1 = 123,
    P_SEQ_STEP32 = 154,

    // Arpeggiator (155..164)
    P_ARP_ON = 155,
    P_ARP_MODE = 156,
    P_ARP_RATE = 157,
    P_ARP_CLOCK = 158,
    P_ARP_KEY_SYNC = 159,
    P_ARP_GATE = 160,
    P_ARP_HOLD = 161,
    P_ARP_PATTERN = 162,
    P_ARP_SWING = 163,
    P_ARP_OCTAVES = 164,

    // FX Section (165..222) — preserved losslessly, skipped in DSP
    P_FX_START = 165,
    P_FX_END = 222,

    // Program metadata (223..241)
    P_NAME_START = 223,
    P_NAME_TERM = 239,
    P_CATEGORY = 240,
    P_TRANSPOSE = 241,
};

// Verified firmware runtime ModSource enum (0..24)
enum ModSource : uint8_t {
    MSRC_NONE = 0,
    MSRC_PITCH_BEND = 1,
    MSRC_MOD_WHEEL = 2,
    MSRC_FOOT_CTRL = 3,
    MSRC_BREATH_CTRL = 4,
    MSRC_PRESSURE = 5,
    MSRC_LFO1 = 6,
    MSRC_LFO2 = 7,
    MSRC_ENV1 = 8,
    MSRC_ENV2 = 9,
    MSRC_ENV3 = 10,
    MSRC_NOTE_NUM = 11,
    MSRC_NOTE_VEL = 12,
    MSRC_CTRL_SEQ = 13,
    MSRC_LFO1_UNI = 14,
    MSRC_LFO2_UNI = 15,
    MSRC_LFO1_FADE = 16,
    MSRC_LFO2_FADE = 17,
    MSRC_NOTEOFF_VEL = 18,
    MSRC_VOICE_NUM = 19,
    MSRC_CC_X = 20,
    MSRC_CC_Y = 21,
    MSRC_CC_Z = 22,
    MSRC_UNI_VOICE = 23,
    MSRC_EXPRESSION = 24,
};

// Verified firmware runtime ModDest enum (0..132)
enum ModDest : uint8_t {
    MDST_NONE = 0,
    MDST_LFO1_RATE = 1,
    MDST_LFO1_DELAY = 2,
    MDST_LFO1_SLEW = 3,
    MDST_LFO1_SHAPE = 4,
    MDST_LFO2_RATE = 5,
    MDST_LFO2_DELAY = 6,
    MDST_LFO2_SLEW = 7,
    MDST_LFO2_SHAPE = 8,
    MDST_OSC12_PITCH = 9,
    MDST_OSC1_PITCH = 10,
    MDST_OSC2_PITCH = 11,
    MDST_OSC1_PM_DEP = 12,
    MDST_PWM_DEPTH = 13,
    MDST_TMOD_DEPTH = 14,
    MDST_OSC2_PM_DEP = 15,
    MDST_PORTA_TIME = 16,
    MDST_VCF_FREQ = 17,
    MDST_VCF_RES = 18,
    MDST_VCF_ENV = 19,
    MDST_VCF_LFO = 20,
    MDST_ENV_RATES = 21,
    MDST_ALL_ATK = 22,
    MDST_ALL_DEC = 23,
    MDST_ALL_SUS = 24,
    MDST_ALL_REL = 25,
    MDST_ENV1_RATES = 26,
    MDST_ENV2_RATES = 27,
    MDST_ENV3_RATES = 28,
    MDST_ENV1_CURVES = 29,
    MDST_ENV2_CURVES = 30,
    MDST_ENV3_CURVES = 31,
    MDST_ENV1_A = 32,
    MDST_ENV1_D = 33,
    MDST_ENV1_S = 34,
    MDST_ENV1_R = 35,
    MDST_ENV1_AC = 36,
    MDST_ENV1_DC = 37,
    MDST_ENV1_SC = 38,
    MDST_ENV1_RC = 39,
    MDST_ENV2_A = 40,
    MDST_ENV2_D = 41,
    MDST_ENV2_S = 42,
    MDST_ENV2_R = 43,
    MDST_ENV2_AC = 44,
    MDST_ENV2_DC = 45,
    MDST_ENV2_SC = 46,
    MDST_ENV2_RC = 47,
    MDST_ENV3_A = 48,
    MDST_ENV3_D = 49,
    MDST_ENV3_S = 50,
    MDST_ENV3_R = 51,
    MDST_ENV3_AC = 52,
    MDST_ENV3_DC = 53,
    MDST_ENV3_SC = 54,
    MDST_ENV3_RC = 55,
    MDST_VCA_ALL = 56,
    MDST_VCA_ACTIVE = 57,
    MDST_VCA_ENV_DEP = 58,
    MDST_PAN_SPREAD = 59,
    MDST_VCA_PAN = 60,
    MDST_OSC2_LVL = 61,
    MDST_NOISE_LVL = 62,
    MDST_HPF_FREQ = 63,
    MDST_UNI_DETUNE = 64,
    MDST_OSC_DRIFT = 65,
    MDST_PARAM_DRIFT = 66,
    MDST_DRIFT_RATE = 67,
    MDST_ARP_GATE = 68,
    MDST_SEQ_SLEW = 69,
    MDST_MOD1_DEP = 70,
    MDST_MOD2_DEP = 71,
    MDST_MOD3_DEP = 72,
    MDST_MOD4_DEP = 73,
    MDST_MOD5_DEP = 74,
    MDST_MOD6_DEP = 75,
    MDST_MOD7_DEP = 76,
    MDST_MOD8_DEP = 77,
    MDST_FX_FIRST = 78,
    MDST_FX_LAST = 129,
    MDST_OSC12_FINE = 130,
    MDST_OSC1_FINE = 131,
    MDST_OSC2_FINE = 132,
};

enum PolyMode : uint8_t {
    POLY_36 = 0,     // DeepMind "Poly" -> full 36 voices in OpenAM-DM12
    POLY_UNI2 = 1,
    POLY_UNI3 = 2,
    POLY_UNI4 = 3,
    POLY_UNI6 = 4,
    POLY_UNI12 = 5,
    POLY_MONO = 6,
    POLY_MONO2 = 7,
    POLY_MONO3 = 8,
    POLY_MONO4 = 9,
    POLY_MONO6 = 10,
    POLY_6 = 11,
    POLY_8 = 12,
};

enum LfoShape : uint8_t {
    LFO_SINE = 0,
    LFO_TRI = 1,
    LFO_SQUARE = 2,
    LFO_RAMP_UP = 3,
    LFO_RAMP_DN = 4,
    LFO_SH = 5,
    LFO_SG = 6,
};

struct ParamMeta {
    int offset;
    const char *id;
    const char *name;
    const char *section;
    int minVal;
    int maxVal;
    int defaultVal;
    bool isSignedInt8;
    bool isBipolar128;
};

struct Dm12Program {
    std::array<uint8_t, RAW_PROGRAM_SIZE> raw{};
    std::array<uint8_t, 3> v7Tail{0, 0, 0}; // bytes 242..244 preserved for v7 bit-exact round-trip
    uint8_t protocolVersion = 7;            // 6 or 7
    uint8_t unpackedSize = 0;               // 0 = version default, or 242..245 preserved from SysEx
    uint8_t bank = 0;                       // 0..7
    uint8_t programNumber = 0;              // 0..127
    uint8_t deviceId = 0;                   // 0..15 or 127
    uint8_t bendOffsetForm = 0;             // SysEx form of PBEND UP (bit 0) and DOWN (bit 1): 1 = semitones + 232

    uint8_t get(int offset) const noexcept;
    void set(int offset, uint8_t value) noexcept;

    int8_t pitchBendUp() const noexcept;
    int8_t pitchBendDown() const noexcept;
    void setPitchBendUp(int8_t semitones) noexcept;
    void setPitchBendDown(int8_t semitones) noexcept;

    int transposeSemitones() const noexcept;
    void setTransposeSemitones(int semitones) noexcept;

    std::string name() const;
    void setName(const std::string &n);

    uint8_t category() const noexcept { return raw[P_CATEGORY]; }
    void setCategory(uint8_t cat) noexcept { raw[P_CATEGORY] = cat; }

    int modSource(int slot) const noexcept { return raw[P_MOD1_SRC + slot * 3]; }
    int modDest(int slot) const noexcept { return raw[P_MOD1_DST + slot * 3]; }
    int modDepthSigned(int slot) const noexcept { return static_cast<int>(raw[P_MOD1_DEP + slot * 3]) - 128; }
    void setModSlot(int slot, uint8_t src, uint8_t dst, int depthSigned) noexcept;

    uint64_t contentHash() const noexcept;

    static Dm12Program initProgram();
};

const ParamMeta &paramMeta(int offset);
bool isSynthParam(int offset) noexcept;
bool isFxParam(int offset) noexcept;

const char *lfoShapeName(int shape) noexcept;
const char *oscRangeName(int range) noexcept;
const char *oscModSourceName(int src) noexcept;
const char *oscPitchModSourceName(int src) noexcept;
const char *portaModeName(int mode) noexcept;
const char *envTrigSourceName(int mode) noexcept;
const char *envTrigModeName(int mode) noexcept;
const char *voicePriorityName(int prio) noexcept;
const char *polyModeName(int mode) noexcept;
const char *modSourceName(int src) noexcept;
const char *modDestName(int dst) noexcept;
const char *seqClockName(int div) noexcept;
const char *seqKeyLoopName(int mode) noexcept;
const char *arpModeName(int mode) noexcept;
const char *arpClockName(int div) noexcept;
const char *categoryName(int cat) noexcept;

// Beat multiplier (beats per cycle or step) for tempo-synced clocks
double seqClockBeatsPerStep(int div) noexcept;
double arpClockBeatsPerStep(int div) noexcept;
double lfoSyncBeatsPerCycle(int div) noexcept;

// Format / parse a parameter value in hardware-accurate LCD units
std::string formatParamValue(int offset, uint8_t rawValue);
bool parseParamValue(int offset, const std::string &text, int &outValue);

} // namespace dm12
