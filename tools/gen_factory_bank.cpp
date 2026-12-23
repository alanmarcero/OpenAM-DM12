/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
// Clean-room deterministic generator for the 128-patch OpenAM-DM12 Factory Bank (.syx, protocol v7).
#include "Dm12Program.h"
#include "Dm12Syx.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace dm12;

namespace {

Dm12Program makeBase(const std::string &name, uint8_t cat, int slot)
{
    Dm12Program p = Dm12Program::initProgram();
    p.protocolVersion = SYX_PROTO_V7;
    p.bank = 0;
    p.programNumber = static_cast<uint8_t>(slot & 127);
    p.deviceId = 0;
    p.setName(name);
    p.setCategory(cat);
    p.setPitchBendUp(2);
    p.setPitchBendDown(2);
    p.set(P_VCA_LEVEL, 200);
    p.set(P_VCA_ENV_DEPTH, 255);
    p.set(P_VCA_VEL_SENS, 70);
    p.set(P_VCF_ENV_POL, 1);
    return p;
}

void setEnv(Dm12Program &p, int idx, uint8_t a, uint8_t d, uint8_t s, uint8_t r,
            uint8_t ac = 128, uint8_t dc = 160, uint8_t sc = 128, uint8_t rc = 160)
{
    const int base = P_ENV1_A + idx * 9;
    p.set(base + 0, a);
    p.set(base + 1, d);
    p.set(base + 2, s);
    p.set(base + 3, r);
    p.set(base + 5, ac);
    p.set(base + 6, dc);
    p.set(base + 7, sc);
    p.set(base + 8, rc);
}

void setSeqPattern(Dm12Program &p, const std::vector<int> &steps, uint8_t clk, uint8_t slew = 0, uint8_t swing = 0)
{
    p.set(P_SEQ_ENABLE, 1);
    p.set(P_SEQ_CLOCK, clk);
    p.set(P_SEQ_LENGTH, static_cast<uint8_t>(std::clamp<int>(static_cast<int>(steps.size()) - 1, 0, 31)));
    p.set(P_SEQ_SWING, swing);
    p.set(P_SEQ_KEY_LOOP, 2); // Key&Loop
    p.set(P_SEQ_SLEW, slew);
    for (int i = 0; i < NUM_SEQ_STEPS; ++i) {
        if (i < static_cast<int>(steps.size())) {
            const int v = steps[static_cast<size_t>(i)];
            p.set(P_SEQ_STEP1 + i, (v == -999) ? 0 : static_cast<uint8_t>(std::clamp(v + 128, 1, 255)));
        } else {
            p.set(P_SEQ_STEP1 + i, 128);
        }
    }
}

std::vector<Dm12Program> buildFactoryBank()
{
    std::vector<Dm12Program> bank;
    bank.reserve(128);

    // 0..15: LUSH PADS (Category 2 = PAD)
    struct PadDef {
        const char *name; uint8_t vcf, res, env, a, r, pwm, tmod, uni, det, spread, lfoR, twoPole;
    };
    const PadDef pads[16] = {
        {"Velvet Juno Pad",  142, 42, 68, 118, 148, 132, 64,  POLY_UNI2, 54, 198, 42, 0},
        {"Obsidian Strings", 168, 30, 52, 132, 155, 165, 120, POLY_UNI3, 66, 215, 36, 0},
        {"Midnight Sweep",   112, 84, 115, 145, 162, 110, 95, POLY_UNI2, 48, 205, 28, 0},
        {"Hollow Glass Pad", 174, 60, 44, 112, 150, 40,  188, POLY_UNI2, 44, 210, 52, 1},
        {"Analog Horizon",   128, 52, 92, 136, 168, 148, 84,  POLY_UNI4, 72, 232, 24, 0},
        {"Silk Choir 36",    156, 76, 62, 128, 158, 178, 142, POLY_UNI3, 58, 220, 48, 1},
        {"Warm Tape Pad",    118, 28, 54, 115, 144, 96,  42,  POLY_UNI2, 62, 185, 34, 0},
        {"Arctic Mist",      162, 66, 78, 150, 175, 140, 168, POLY_UNI3, 74, 236, 22, 1},
        {"Rosewood Warmth",  134, 38, 64, 108, 140, 118, 72,  POLY_36,   28, 196, 44, 0},
        {"Silver Cloud",     182, 48, 46, 122, 164, 156, 150, POLY_UNI2, 50, 212, 38, 1},
        {"Deep Sea Swell",   98,  92, 134, 160, 180, 124, 110, POLY_UNI4, 80, 240, 18, 0},
        {"Pastel Saw Pad",   152, 34, 72, 104, 136, 86,  60,  POLY_UNI2, 46, 192, 50, 0},
        {"Phase String 84",  166, 58, 48, 118, 148, 184, 198, POLY_UNI3, 64, 224, 56, 0},
        {"Subharmonic Pad",  122, 44, 82, 142, 166, 102, 88,  POLY_UNI2, 52, 200, 30, 0},
        {"Solstice Choir",   170, 72, 58, 130, 160, 162, 154, POLY_UNI3, 68, 228, 40, 1},
        {"Cathedral 36V",    148, 50, 74, 148, 182, 144, 118, POLY_UNI4, 76, 238, 26, 0},
    };
    for (int i = 0; i < 16; ++i) {
        const auto &d = pads[i];
        auto p = makeBase(d.name, 2, static_cast<int>(bank.size()));
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, 1);
        p.set(P_OSC1_PWM_SRC, 1); // LFO 1
        p.set(P_OSC1_PWM_DEPTH, d.pwm);
        p.set(P_OSC2_LEVEL, 185);
        p.set(P_OSC2_PITCH, (i % 3 == 0) ? 129 : (i % 3 == 1 ? 0 : 255));
        p.set(P_OSC2_TMOD_SRC, 2); // LFO 2
        p.set(P_OSC2_TMOD_DEPTH, d.tmod);
        p.set(P_LFO1_RATE, d.lfoR);
        p.set(P_LFO1_SHAPE, LFO_SINE);
        p.set(P_LFO1_MONO_MODE, static_cast<uint8_t>(20 + i * 7)); // Phase spread!
        p.set(P_LFO2_RATE, static_cast<uint8_t>(d.lfoR + 14));
        p.set(P_LFO2_SHAPE, LFO_TRI);
        p.set(P_VCF_FREQ, d.vcf);
        p.set(P_VCF_RES, d.res);
        p.set(P_VCF_ENV_DEPTH, d.env);
        p.set(P_VCF_KYBD, 150);
        p.set(P_VCF_2POLE, d.twoPole);
        p.set(P_HPF_FREQ, 28);
        p.set(P_POLY_MODE, d.uni);
        p.set(P_UNISON_DETUNE, d.det);
        p.set(P_VCA_PAN_SPREAD, d.spread);
        p.set(P_VOICE_DRIFT, 42);
        p.set(P_PARAM_DRIFT, 34);
        p.set(P_DRIFT_RATE, 48);
        setEnv(p, 0, d.a, 140, 224, d.r, 92, 148, 128, 170);
        setEnv(p, 1, static_cast<uint8_t>(std::min(255, d.a + 18)), 168, 145, static_cast<uint8_t>(std::min(255, d.r + 12)), 88, 154, 128, 162);
        p.setModSlot(0, MSRC_MOD_WHEEL, MDST_VCF_FREQ, 48);
        p.setModSlot(1, MSRC_PRESSURE, MDST_LFO1_RATE, 32);
        p.setModSlot(2, MSRC_LFO2, MDST_VCF_FREQ, 18);
        bank.push_back(p);
    }

    // 16..31: ANALOG BRASS & POLY SYNTH (Category 5 = POLY)
    struct PolyDef {
        const char *name; uint8_t vcf, res, env, a1, a2, d2, s2, r1, osc2p, uni, det, boost;
    };
    const PolyDef polys[16] = {
        {"DeepMind Brass",   112, 46, 138, 22, 44, 118, 125, 76,  129, POLY_UNI2, 42, 1},
        {"Juno 106 Keys",    138, 38, 112, 4,  8,  104, 108, 68,  0,   POLY_36,   24, 1},
        {"Prophet Horn",     104, 58, 152, 18, 52, 126, 110, 82,  130, POLY_UNI2, 54, 0},
        {"80s Stadium Poly", 148, 42, 124, 6,  16, 112, 138, 84,  127, POLY_UNI3, 62, 1},
        {"Bright Polysaw",   172, 32, 96,  2,  6,  94,  148, 64,  131, POLY_UNI2, 48, 0},
        {"Muted SynthHorn",  96,  64, 146, 26, 56, 110, 92,  72,  128, POLY_UNI2, 38, 0},
        {"Chrome Clav Poly", 124, 88, 164, 1,  2,  78,  42,  48,  255, POLY_36,   16, 0},
        {"Soft Rhodes Poly", 132, 26, 86,  2,  4,  128, 72,  92,  128, POLY_36,   20, 1},
        {"CS Brass Swell",   108, 52, 142, 34, 64, 132, 140, 96,  129, POLY_UNI2, 58, 0},
        {"Plucky PolyBell",  144, 72, 156, 1,  2,  86,  28,  98,  199, POLY_36,   22, 0},
        {"Analog Organ 88",  188, 24, 22,  2,  4,  40,  238, 32,  255, POLY_36,   18, 1},
        {"Vangelis Fanfare", 118, 62, 158, 28, 58, 140, 154, 114, 130, POLY_UNI3, 68, 1},
        {"Neon Keys",        156, 48, 118, 2,  4,  92,  96,  74,  128, POLY_UNI2, 40, 0},
        {"Vintage Harpsi",   176, 44, 108, 0,  1,  72,  18,  46,  255, POLY_36,   14, 0},
        {"Velvet PolyComp",  126, 36, 128, 3,  6,  88,  84,  62,  0,   POLY_UNI2, 36, 1},
        {"Grand Analog 36",  142, 40, 122, 12, 28, 120, 152, 98,  129, POLY_UNI4, 60, 1},
    };
    for (int i = 0; i < 16; ++i) {
        const auto &d = polys[i];
        auto p = makeBase(d.name, 5, static_cast<int>(bank.size()));
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, (i % 2 == 0) ? 1 : 0);
        p.set(P_OSC1_PWM_SRC, (i % 2 == 0) ? 1 : 0);
        p.set(P_OSC1_PWM_DEPTH, 78);
        p.set(P_OSC2_LEVEL, 195);
        p.set(P_OSC2_PITCH, d.osc2p);
        p.set(P_OSC2_TMOD_SRC, 4); // VCF Env
        p.set(P_OSC2_TMOD_DEPTH, static_cast<uint8_t>(40 + (i % 5) * 32));
        p.set(P_VCF_FREQ, d.vcf);
        p.set(P_VCF_RES, d.res);
        p.set(P_VCF_ENV_DEPTH, d.env);
        p.set(P_VCF_ENV_VEL, 118);
        p.set(P_VCF_KYBD, 168);
        p.set(P_BASS_BOOST, d.boost);
        p.set(P_POLY_MODE, d.uni);
        p.set(P_UNISON_DETUNE, d.det);
        p.set(P_VCA_PAN_SPREAD, 178);
        p.set(P_VOICE_DRIFT, 34);
        p.set(P_PARAM_DRIFT, 24);
        p.set(P_LFO1_RATE, 86);
        setEnv(p, 0, d.a1, 118, 210, d.r1, 118, 164, 128, 168);
        setEnv(p, 1, d.a2, d.d2, d.s2, static_cast<uint8_t>(std::min(255, d.r1 + 10)), 108, 178, 128, 165);
        p.setModSlot(0, MSRC_PRESSURE, MDST_VCF_FREQ, 44);
        p.setModSlot(1, MSRC_MOD_WHEEL, MDST_OSC1_PM_DEP, 36);
        bank.push_back(p);
    }

    // 32..47: BASSES (Category 1 = BASS)
    struct BassDef {
        const char *name; uint8_t vcf, res, env, d2, s2, osc2p, sync, tmod, poly, det, porta, boost;
    };
    const BassDef basses[16] = {
        {"Sub Punch Bass",   82,  44, 148, 82,  36, 0,   0, 24,  POLY_MONO,  0,  22, 1},
        {"Acid 303 Squelch", 74,  188, 176, 76, 18, 128, 0, 120, POLY_MONO,  0,  46, 1},
        {"Ladder Sub Bass",  90,  78, 156, 94,  52, 0,   0, 0,   POLY_MONO2, 44, 34, 1},
        {"Reese Unison 6",   116, 62, 84,  120, 176, 130, 0, 110, POLY_MONO6, 128, 42, 1},
        {"FM ToneMod Bass",  102, 54, 142, 72,  24, 199, 0, 210, POLY_MONO,  0,  14, 1},
        {"Sync Growl Bass",  126, 92, 150, 88,  64, 184, 1, 90,  POLY_MONO2, 52, 28, 1},
        {"Juno Sub Pulse",   88,  36, 132, 86,  48, 0,   0, 0,   POLY_MONO2, 32, 18, 1},
        {"Electro Funk",     96,  112, 168, 68, 22, 128, 0, 145, POLY_MONO,  0,  30, 1},
        {"Deep House Organ", 106, 28, 110, 62,  14, 199, 0, 160, POLY_MONO,  0,  0,  1},
        {"Rubber Pluck",     78,  136, 182, 58, 12, 0,   0, 64,  POLY_MONO,  0,  16, 1},
        {"Dark Drone Bass",  84,  88, 92,  156, 188, 126, 0, 172, POLY_MONO4, 86, 54, 1},
        {"Italo Octave",     112, 52, 148, 74,  34, 255, 0, 80,  POLY_MONO2, 38, 12, 1},
        {"Wobble Dub Bass",  94,  124, 108, 96, 142, 0,  0, 132, POLY_MONO3, 64, 24, 1},
        {"Hollow Sub Sq",    86, 32, 118, 80,  44, 0,   0, 190, POLY_MONO,  0,  20, 1},
        {"Slap Analog Bass", 104, 102, 174, 54, 16, 128, 0, 112, POLY_MONO,  0,  10, 1},
        {"Titan Unison 12",  118, 68, 138, 108, 120, 0,  0, 96,  POLY_UNI12, 110, 36, 1},
    };
    for (int i = 0; i < 16; ++i) {
        const auto &d = basses[i];
        auto p = makeBase(d.name, 1, static_cast<int>(bank.size()));
        p.set(P_OSC1_RANGE, 0); // 16'
        p.set(P_OSC2_RANGE, 0); // 16'
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, (i % 3 != 0) ? 1 : 0);
        p.set(P_OSC1_PWM_DEPTH, static_cast<uint8_t>((i % 3 == 1) ? 90 : 30));
        p.set(P_OSC2_LEVEL, 220);
        p.set(P_OSC2_PITCH, d.osc2p);
        p.set(P_OSC_SYNC_EN, d.sync);
        p.set(P_OSC2_TMOD_SRC, 4); // VCF Env
        p.set(P_OSC2_TMOD_DEPTH, d.tmod);
        p.set(P_VCF_FREQ, d.vcf);
        p.set(P_VCF_RES, d.res);
        p.set(P_VCF_ENV_DEPTH, d.env);
        p.set(P_VCF_ENV_VEL, 100);
        p.set(P_VCF_KYBD, 96);
        p.set(P_BASS_BOOST, d.boost);
        p.set(P_POLY_MODE, d.poly);
        p.set(P_UNISON_DETUNE, d.det);
        p.set(P_PORTA_TIME, d.porta);
        p.set(P_PORTA_MODE, 1); // Fingered
        p.set(P_VCA_PAN_SPREAD, (d.poly == POLY_MONO) ? 128 : 162);
        p.set(P_OSC_KEY_RESET, (d.poly == POLY_MONO) ? 1 : 0);
        setEnv(p, 0, 1, 96, 180, 34, 150, 186, 128, 175);
        setEnv(p, 1, 1, d.d2, d.s2, 38, 160, 198, 128, 180);
        if (i == 12) { // Wobble LFO -> VCF
            p.set(P_LFO1_ARP_SYNC, 1);
            p.set(P_LFO1_RATE, 130);
            p.set(P_VCF_LFO_DEPTH, 128);
        }
        p.setModSlot(0, MSRC_MOD_WHEEL, MDST_VCF_FREQ, 60);
        p.setModSlot(1, MSRC_NOTE_VEL, MDST_VCF_RES, 28);
        bank.push_back(p);
    }

    // 48..63: LEADS & SYNC LEADS (Category 3 = LEAD)
    struct LeadDef {
        const char *name; uint8_t vcf, res, env, osc2p, sync, tmod, poly, det, porta, pmDep, twoPole;
    };
    const LeadDef leads[16] = {
        {"Hard Sync Scream", 168, 86, 118, 196, 1, 80,  POLY_MONO2, 46, 54, 14, 0},
        {"Soaring Saw Lead",   176, 48, 92,  130, 0, 40,  POLY_MONO4, 72, 48, 12, 0},
        {"Lucky Square Ld",  154, 64, 84,  128, 0, 130, POLY_MONO,  0,  62, 16, 0},
        {"Cyber Sync Sweep",   142, 112, 148, 224, 1, 150, POLY_MONO2, 54, 38, 0,  0},
        {"Velvet Flute Ld",  136, 98, 62,  128, 0, 185, POLY_MONO,  0,  42, 18, 1},
        {"Trance Supersaw",  192, 44, 86,  129, 0, 56,  POLY_UNI6,  118, 28, 8,  0},
        {"Fifth Interval",   164, 56, 104, 202, 0, 68,  POLY_MONO2, 42, 44, 10, 0},
        {"Laser Sync Solo",    158, 134, 162, 240, 1, 112, POLY_MONO,  0,  32, 0,  0},
        {"Liquid Porta Ld",  148, 122, 112, 0,   0, 92,  POLY_MONO2, 36, 78, 14, 0},
        {"Metallic Tone Ld", 174, 74, 96,  164, 0, 228, POLY_MONO2, 48, 36, 12, 1},
        {"Fusion Mono Lead", 138, 66, 126, 129, 0, 72,  POLY_MONO,  0,  40, 10, 0},
        {"Detuned OctaLead",   182, 52, 88,  255, 0, 48,  POLY_MONO4, 82, 30, 12, 0},
        {"Self-Osc Whistle",   128, 250, 32, 128, 0, 0,   POLY_MONO,  0,  58, 14, 0},
        {"Biting Pulse Ld",  166, 72, 114, 127, 0, 140, POLY_MONO3, 62, 34, 16, 0},
        {"Sync Bender 12",     172, 92, 128, 212, 1, 124, POLY_MONO2, 50, 26, 0,  0},
        {"Heroic Unison Ld",   186, 58, 108, 131, 0, 84,  POLY_UNI4,  88, 46, 12, 0},
    };
    for (int i = 0; i < 16; ++i) {
        const auto &d = leads[i];
        auto p = makeBase(d.name, 3, static_cast<int>(bank.size()));
        p.set(P_OSC1_SAW_EN, (i == 12) ? 0 : 1);
        p.set(P_OSC1_PULSE_EN, (i == 2 || i == 13 || i == 4) ? 1 : 0);
        p.set(P_OSC1_PWM_SRC, 1);
        p.set(P_OSC1_PWM_DEPTH, 72);
        p.set(P_OSC2_LEVEL, (i == 12) ? 0 : 210);
        p.set(P_OSC2_PITCH, d.osc2p);
        p.set(P_OSC_SYNC_EN, d.sync);
        p.set(P_OSC2_TMOD_SRC, 2);
        p.set(P_OSC2_TMOD_DEPTH, d.tmod);
        p.set(P_LFO1_RATE, 128);
        p.set(P_LFO1_DELAY, 58);
        p.set(P_OSC1_PMOD_DEPTH, d.pmDep);
        p.set(P_OSC1_MW_PITCH, 56);
        p.set(P_OSC2_MW_PITCH, 56);
        p.set(P_VCF_FREQ, d.vcf);
        p.set(P_VCF_RES, d.res);
        p.set(P_VCF_ENV_DEPTH, d.env);
        p.set(P_VCF_KYBD, (i == 12) ? 255 : 196); // 1:1 tracking for self-osc whistle!
        p.set(P_VCF_2POLE, d.twoPole);
        p.set(P_POLY_MODE, d.poly);
        p.set(P_UNISON_DETUNE, d.det);
        p.set(P_PORTA_TIME, d.porta);
        p.set(P_PORTA_MODE, 1); // Fingered
        p.set(P_VCA_PAN_SPREAD, 184);
        p.setPitchBendUp(2);
        p.setPitchBendDown(2);
        setEnv(p, 0, 3, 98, 224, 52, 140, 155, 128, 165);
        setEnv(p, 1, 4, 114, 122, 62, 130, 175, 128, 165);
        setEnv(p, 2, 10, 126, 20, 48, 128, 185, 128, 160);
        if (d.sync) {
            p.setModSlot(0, MSRC_ENV3, MDST_OSC2_PITCH, 76); // classic hard-sync envelope sweep!
            p.setModSlot(1, MSRC_MOD_WHEEL, MDST_OSC2_PITCH, 64);
        } else {
            p.setModSlot(0, MSRC_PRESSURE, MDST_VCF_FREQ, 42);
            p.setModSlot(1, MSRC_MOD_WHEEL, MDST_VCF_LFO, 48);
        }
        bank.push_back(p);
    }

    // 64..79: ARPEGGIATORS (Category 8 = ARP)
    struct ArpDef {
        const char *name; uint8_t mode, rate, clk, oct, gate, pat, vcf, res, env;
    };
    const ArpDef arps[16] = {
        {"Midnight Arp 16",  0, 104, 9,  2, 120, 0,  118, 72, 148},
        {"Berlin School",    2, 98,  9,  1, 142, 3,  104, 88, 162},
        {"Trance Pluck Arp", 0, 118, 9,  2, 108, 1,  134, 56, 154},
        {"Glass Cascader",   1, 108, 9,  3, 152, 5,  148, 68, 138},
        {"Random Shimmer",   8, 112, 9,  3, 134, 7,  156, 84, 128},
        {"Alternating Bass", 6, 102, 6,  1, 116, 2,  92,  76, 164},
        {"Chord Pulse Arp",  10, 106, 9, 0, 110, 4,  126, 48, 142},
        {"Syncopated Arp",   2, 114, 9,  2, 124, 11, 122, 92, 158},
        {"Acid Octave Arp",  3, 110, 9,  2, 96,  9,  88,  164, 178},
        {"Neon Runner",      0, 122, 9,  1, 130, 6,  140, 64, 146},
        {"Downward Spiral",  1, 96,  9,  3, 128, 14, 112, 104, 152},
        {"Invert Bounce",    5, 108, 9,  2, 118, 8,  132, 78, 144},
        {"As-Played Riff",   9, 104, 6,  1, 136, 0,  124, 58, 150},
        {"Cosmic 1/32 Arp",  2, 92,  11, 3, 98,  12, 152, 112, 136},
        {"Poly Unison Arp",  0, 116, 9,  2, 122, 10, 138, 62, 148},
        {"Hold Space Arp",   4, 94,  9,  3, 146, 15, 128, 96, 156},
    };
    for (int i = 0; i < 16; ++i) {
        const auto &d = arps[i];
        auto p = makeBase(d.name, 8, static_cast<int>(bank.size()));
        p.set(P_ARP_ON, 1);
        p.set(P_ARP_MODE, d.mode);
        p.set(P_ARP_RATE, d.rate);
        p.set(P_ARP_CLOCK, d.clk);
        p.set(P_ARP_OCTAVES, d.oct);
        p.set(P_ARP_GATE, d.gate);
        p.set(P_ARP_PATTERN, d.pat);
        p.set(P_ARP_KEY_SYNC, 1);
        p.set(P_ARP_HOLD, (i == 15) ? 1 : 0);
        p.set(P_ARP_SWING, (i % 3 == 0) ? 8 : 0);
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, 1);
        p.set(P_OSC1_PWM_SRC, 1);
        p.set(P_OSC1_PWM_DEPTH, 96);
        p.set(P_OSC2_LEVEL, 180);
        p.set(P_OSC2_PITCH, (i % 2 == 0) ? 255 : 129);
        p.set(P_OSC2_TMOD_SRC, 4);
        p.set(P_OSC2_TMOD_DEPTH, 110);
        p.set(P_VCF_FREQ, d.vcf);
        p.set(P_VCF_RES, d.res);
        p.set(P_VCF_ENV_DEPTH, d.env);
        p.set(P_VCF_KYBD, 156);
        p.set(P_POLY_MODE, (i == 14) ? POLY_UNI3 : POLY_UNI2);
        p.set(P_UNISON_DETUNE, 44);
        p.set(P_VCA_PAN_SPREAD, 204);
        setEnv(p, 0, 1, 78, 96, 48, 150, 188, 128, 175);
        setEnv(p, 1, 1, 74, 24, 52, 160, 196, 128, 180);
        p.setModSlot(0, MSRC_LFO1, MDST_VCF_FREQ, 28);
        p.setModSlot(1, MSRC_VOICE_NUM, MDST_VCA_PAN, 46);
        bank.push_back(p);
    }

    // 80..95: 32-STEP CONTROL SEQUENCER PATCHES (Category 9 = SEQ)
    const char *seqNames[16] = {
        "Step Filter Plse", "Analog Step 16",   "Berlin Filt Seq",  "Skip Step Groove",
        "Pitch Seq Melody", "Reso Stepper",     "Slew Wave Seq",    "PWM Step Machine",
        "ToneMod Stepper",  "Dual Mod Seq",     "Trance Gate 16",   "Swing Funk Seq",
        "Octave Jump Seq",  "Acid Filter Seq",  "Slow Evolve Seq",  "Poly Rhythm Seq"
    };
    for (int i = 0; i < 16; ++i) {
        auto p = makeBase(seqNames[i], 9, static_cast<int>(bank.size()));
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, 1);
        p.set(P_OSC2_LEVEL, 196);
        p.set(P_OSC2_PITCH, (i % 3 == 0) ? 0 : 129);
        p.set(P_VCF_FREQ, static_cast<uint8_t>(96 + (i % 4) * 14));
        p.set(P_VCF_RES, static_cast<uint8_t>(92 + (i % 5) * 18));
        p.set(P_VCF_ENV_DEPTH, 68);
        p.set(P_POLY_MODE, (i % 4 == 0) ? POLY_MONO2 : POLY_UNI2);
        p.set(P_UNISON_DETUNE, 48);
        p.set(P_VCA_PAN_SPREAD, 192);
        p.set(P_ARP_RATE, static_cast<uint8_t>(100 + (i % 5) * 8));
        setEnv(p, 0, 4, 110, 224, 86, 128, 160, 128, 165);
        setEnv(p, 1, 6, 108, 112, 82, 128, 165, 128, 165);

        std::vector<int> steps(16);
        for (int s = 0; s < 16; ++s) {
            if (i == 3 && (s == 3 || s == 11)) {
                steps[static_cast<size_t>(s)] = -999; // explicit skip step!
            } else {
                const double ang = static_cast<double>(s) * (0.45 + 0.17 * static_cast<double>(i % 5));
                steps[static_cast<size_t>(s)] = static_cast<int>(std::lround(std::sin(ang) * 98.0 + ((s % 4 == 0) ? 24.0 : -12.0)));
            }
        }
        setSeqPattern(p, steps, (i == 14) ? 7 : 13, (i == 6 || i == 14) ? 140 : 18, (i == 11) ? 12 : 0);

        if (i == 4 || i == 12) {
            p.setModSlot(0, MSRC_CTRL_SEQ, MDST_OSC12_PITCH, 36);
            p.setModSlot(1, MSRC_CTRL_SEQ, MDST_VCF_FREQ, 44);
        } else if (i == 7) {
            p.setModSlot(0, MSRC_CTRL_SEQ, MDST_PWM_DEPTH, 96);
            p.setModSlot(1, MSRC_CTRL_SEQ, MDST_VCF_FREQ, 58);
        } else if (i == 8) {
            p.setModSlot(0, MSRC_CTRL_SEQ, MDST_TMOD_DEPTH, 112);
            p.setModSlot(1, MSRC_CTRL_SEQ, MDST_VCF_FREQ, 52);
        } else if (i == 10) {
            p.setModSlot(0, MSRC_CTRL_SEQ, MDST_VCA_ALL, 92);
            p.setModSlot(1, MSRC_CTRL_SEQ, MDST_VCF_FREQ, 76);
        } else {
            p.setModSlot(0, MSRC_CTRL_SEQ, MDST_VCF_FREQ, 86);
            p.setModSlot(1, MSRC_CTRL_SEQ, MDST_VCF_RES, 24);
        }
        p.setModSlot(2, MSRC_MOD_WHEEL, MDST_MOD1_DEP, 48); // Meta-modulation!
        bank.push_back(p);
    }

    // 96..107: STABS & CHORDS (Category 6 = STAB)
    const char *stabNames[12] = {
        "House Chord Stab", "Techno Detune",  "Rave Brass Stab", "Dub Minor Stab",
        "Analog Hit 88",    "Crisp 2Pole Stab","Reso Saw Stab",  "Deep Pluck Hit",
        "Club Unison 4",    "Warehouse Chord", "Bright SynthHit","FM Metallic Stab"
    };
    for (int i = 0; i < 12; ++i) {
        auto p = makeBase(stabNames[i], 6, static_cast<int>(bank.size()));
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, (i % 2 == 0) ? 1 : 0);
        p.set(P_OSC2_LEVEL, 210);
        p.set(P_OSC2_PITCH, (i % 3 == 0) ? 199 : (i % 3 == 1 ? 160 : 129));
        p.set(P_OSC2_TMOD_SRC, 4);
        p.set(P_OSC2_TMOD_DEPTH, static_cast<uint8_t>(60 + i * 12));
        p.set(P_VCF_FREQ, static_cast<uint8_t>(96 + (i % 4) * 14));
        p.set(P_VCF_RES, static_cast<uint8_t>(68 + (i % 5) * 16));
        p.set(P_VCF_ENV_DEPTH, 176);
        p.set(P_VCF_2POLE, (i == 5) ? 1 : 0);
        p.set(P_POLY_MODE, (i == 8) ? POLY_UNI4 : POLY_UNI2);
        p.set(P_UNISON_DETUNE, static_cast<uint8_t>(48 + i * 4));
        p.set(P_VCA_PAN_SPREAD, 196);
        p.set(P_BASS_BOOST, (i % 2 == 0) ? 1 : 0);
        setEnv(p, 0, 1, 78, 42, 54, 175, 196, 128, 180);
        setEnv(p, 1, 1, 68, 16, 48, 185, 208, 128, 185);
        bank.push_back(p);
    }

    // 108..119: AMBIENT & MODULAR (Categories 11 = AMBIENT, 12 = MODULAR)
    const char *modNames[12] = {
        "Modular Drift",    "Self-Osc Bell",   "S&H Resonator",  "Meta-Mod Matrix",
        "Binaural Drone",   "Looping Env Pad", "Space Telemetry","Solar Wind 36",
        "CrossMod Chaos",   "Subtle Orbit",    "Analog Rain",    "Phase Shifter"
    };
    for (int i = 0; i < 12; ++i) {
        const uint8_t cat = (i % 2 == 0) ? 12 : 11;
        auto p = makeBase(modNames[i], cat, static_cast<int>(bank.size()));
        p.set(P_OSC1_SAW_EN, 1);
        p.set(P_OSC1_PULSE_EN, 1);
        p.set(P_OSC1_PWM_SRC, 2);
        p.set(P_OSC1_PWM_DEPTH, 168);
        p.set(P_OSC2_LEVEL, 190);
        p.set(P_OSC2_PITCH, static_cast<uint8_t>(128 + ((i % 5) - 2) * 24));
        p.set(P_OSC_SYNC_EN, (i % 3 == 0) ? 1 : 0);
        p.set(P_OSC2_TMOD_SRC, 1);
        p.set(P_OSC2_TMOD_DEPTH, 180);
        p.set(P_NOISE_LEVEL, (i == 7 || i == 10) ? 120 : 28);
        p.set(P_LFO1_SHAPE, static_cast<uint8_t>(i % NUM_LFO_SHAPES));
        p.set(P_LFO1_RATE, static_cast<uint8_t>(48 + i * 11));
        p.set(P_LFO1_SLEW, (i == 2) ? 64 : 24);
        p.set(P_LFO2_SHAPE, static_cast<uint8_t>((i + 3) % NUM_LFO_SHAPES));
        p.set(P_LFO2_RATE, static_cast<uint8_t>(36 + i * 9));
        p.set(P_VCF_FREQ, static_cast<uint8_t>(112 + (i % 4) * 18));
        p.set(P_VCF_RES, (i == 1 || i == 2) ? 218 : 124);
        p.set(P_VCF_ENV_DEPTH, 96);
        p.set(P_VCF_KYBD, 192);
        p.set(P_POLY_MODE, POLY_UNI3);
        p.set(P_UNISON_DETUNE, 78);
        p.set(P_VCA_PAN_SPREAD, 232);
        p.set(P_VOICE_DRIFT, 96);
        p.set(P_PARAM_DRIFT, 84);
        p.set(P_DRIFT_RATE, 72);
        setEnv(p, 0, 96, 152, 200, 168, 96, 140, 128, 168);
        setEnv(p, 1, 110, 148, 124, 164, 92, 152, 128, 165);
        setEnv(p, 2, 64, 134, 60, 142, 110, 160, 128, 160);
        if (i == 5) {
            p.set(P_ENV2_TRIG, 3); // Looping VCF Env!
        }
        p.setModSlot(0, MSRC_LFO1, MDST_VCF_FREQ, 64);
        p.setModSlot(1, MSRC_LFO2, MDST_MOD1_DEP, 58); // Meta-modulation!
        p.setModSlot(2, MSRC_ENV3, MDST_OSC2_PITCH, (i % 3 == 0) ? 72 : 24);
        p.setModSlot(3, MSRC_UNI_VOICE, MDST_VCA_PAN, 80);
        bank.push_back(p);
    }

    // 120..127: PERC & SFX (Categories 10 = PERC, 7 = SFX)
    const char *fxNames[8] = {
        "Analog Kick 808", "Noise Snare Hit", "Zap Laser Tom", "Metallic Bell",
        "Sci-Fi Siren",    "Jet Whoosh FX",   "Computer S&H", "Init Poly 36V"
    };
    for (int i = 0; i < 8; ++i) {
        const uint8_t cat = (i < 4) ? 10 : (i < 7 ? 7 : 5);
        auto p = makeBase(fxNames[i], cat, static_cast<int>(bank.size()));
        if (i == 7) {
            // Classic clean Init Poly at slot 128 (index 127)
            p.set(P_OSC1_SAW_EN, 1);
            p.set(P_OSC2_LEVEL, 128);
            p.set(P_VCF_FREQ, 212);
            p.set(P_VCF_RES, 24);
            p.set(P_VCF_ENV_DEPTH, 64);
            p.set(P_POLY_MODE, POLY_36);
            bank.push_back(p);
            continue;
        }
        p.set(P_OSC1_SAW_EN, (i == 0 || i == 1) ? 0 : 1);
        p.set(P_OSC1_PULSE_EN, (i == 2 || i == 3) ? 1 : 0);
        p.set(P_OSC2_LEVEL, (i == 3) ? 220 : 140);
        p.set(P_OSC2_PITCH, (i == 3) ? 218 : 128);
        p.set(P_OSC2_TMOD_DEPTH, (i == 3) ? 225 : 64);
        p.set(P_NOISE_LEVEL, (i == 1 || i == 5) ? 235 : 40);
        p.set(P_VCF_FREQ, (i == 0) ? 56 : (i == 5 ? 118 : 138));
        p.set(P_VCF_RES, (i == 0 || i == 2 || i == 4) ? 226 : 112);
        p.set(P_VCF_ENV_DEPTH, (i < 4) ? 196 : 128);
        p.set(P_VCF_KYBD, (i == 0) ? 64 : 180);
        p.set(P_BASS_BOOST, (i == 0) ? 1 : 0);
        p.set(P_LFO1_SHAPE, (i == 6) ? LFO_SH : LFO_SINE);
        p.set(P_LFO1_RATE, (i == 6) ? 186 : 108);
        setEnv(p, 0, 0, (i == 0 ? 74 : 96), (i < 4 ? 0 : 180), (i < 4 ? 54 : 130), 180, 210, 128, 185);
        setEnv(p, 1, 0, (i == 0 ? 46 : 72), 0, 48, 190, 224, 128, 185);
        setEnv(p, 2, 0, 38, 0, 32, 195, 228, 128, 185);
        if (i == 0 || i == 2) {
            p.setModSlot(0, MSRC_ENV3, MDST_OSC12_PITCH, 96);
            p.setModSlot(1, MSRC_ENV3, MDST_VCF_FREQ, 92);
        } else if (i == 4 || i == 6) {
            p.setModSlot(0, MSRC_LFO1, MDST_OSC12_PITCH, 88);
            p.setModSlot(1, MSRC_LFO1, MDST_VCF_FREQ, 96);
        } else if (i == 5) {
            p.setModSlot(0, MSRC_LFO1, MDST_VCF_FREQ, 110);
            p.setModSlot(1, MSRC_LFO1, MDST_HPF_FREQ, 64);
        }
        bank.push_back(p);
    }

    return bank;
}

} // namespace

int main(int argc, char **argv)
{
    const std::string outPath = (argc > 1) ? argv[1] : "presets/OpenAM_DM12_Factory.syx";
    const auto bank = buildFactoryBank();
    if (bank.size() != 128) {
        std::cerr << "Expected 128 factory patches, got " << bank.size() << "\n";
        return 1;
    }

    const auto bytes = serializeSyxBank(bank);
    if (bytes.size() != 128u * 291u) {
        std::cerr << "Unexpected bank byte size: " << bytes.size() << "\n";
        return 1;
    }

    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        std::cerr << "Could not open output file: " << outPath << "\n";
        return 1;
    }
    ofs.write(reinterpret_cast<const char *>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    ofs.close();

    std::cout << "Wrote " << bank.size() << " clean-room DeepMind 12 patches (" << bytes.size()
              << " bytes) to " << outPath << "\n";
    return 0;
}
