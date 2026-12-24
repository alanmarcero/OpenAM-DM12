/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#pragma once

#include "Dm12Program.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace dm12 {

constexpr uint8_t SYX_START = 0xF0;
constexpr uint8_t SYX_END = 0xF7;
constexpr uint8_t SYX_MFR_ID0 = 0x00;
constexpr uint8_t SYX_MFR_ID1 = 0x20;
constexpr uint8_t SYX_MFR_ID2 = 0x32;
constexpr uint8_t SYX_DM12_MODEL = 0x20;

constexpr uint8_t SYX_CMD_PROGRAM_DUMP = 0x02;
constexpr uint8_t SYX_CMD_EDIT_BUFFER_DUMP = 0x04;

constexpr uint8_t SYX_PROTO_V6 = 0x06;
constexpr uint8_t SYX_PROTO_V7 = 0x07;

constexpr size_t SYX_V6_PACKED_BYTES = 278; // 34*8 + 6 -> 243 bytes (first 242 used)
constexpr size_t SYX_V7_PACKED_BYTES = 280; // 35*8     -> 245 bytes (0..241 params, 242..244 pad)

// 7-to-8-bit ("Packed MS bit") codec used by DeepMind 12 SysEx dumps.
// Every 8-byte MIDI group [M, d0..d6] unpacks to 7 raw bytes: raw[i] = d[i] | (((M >> i) & 1) << 7).
std::vector<uint8_t> pack7Bit(const uint8_t *raw, size_t rawLen);
bool unpack7Bit(const uint8_t *packed, size_t packedLen, std::vector<uint8_t> &rawOut);
bool unpack7BitNoAlloc(const uint8_t *packed, size_t packedLen,
                       uint8_t *rawOut, size_t maxRawLen, size_t &outLen) noexcept;

// Zero-allocation real-time parser for a single DeepMind 12 SysEx message (F0..F7).
// Supports cmd = 0x02 (Single Program Dump) and cmd = 0x04 (Edit Buffer Dump),
// and both protocol v6 (0x06) and v7 (0x07).
bool parseSingleSyxMessageNoAlloc(const uint8_t *data, size_t len, Dm12Program &outProgram,
                                  bool *isEditBufferOut = nullptr) noexcept;

// Convenience wrapper delegating to parseSingleSyxMessageNoAlloc().
bool parseSingleSyxMessage(const uint8_t *data, size_t len, Dm12Program &outProgram,
                           bool *isEditBufferOut = nullptr);

// Parse a buffer containing one or more concatenated DeepMind 12 SysEx messages (e.g., a 128-patch bank).
std::vector<Dm12Program> parseSyxBank(const uint8_t *data, size_t len);

// Hardware SysEx stores PBEND UP/DOWN as 0..24 or as semitones + 232 (208..255); the plugin stores int8.
// It stores SEQ LENGTH as steps - 2; the plugin stores steps - 1.
// parseSyxBank and serializeSyxBank apply these. Single-message parse and serialize keep the stored bytes.
void decodeHardwareFields(Dm12Program &prog) noexcept;
Dm12Program encodeHardwareFields(Dm12Program prog) noexcept;

// Serialize a single program as a Single Program Dump (cmd = 0x02).
// Uses prog.protocolVersion (6 -> 289 bytes, 7 -> 291 bytes).
std::vector<uint8_t> serializeProgramDump(const Dm12Program &prog);

// Serialize a single program as an Edit Buffer Dump (cmd = 0x04).
// Uses prog.protocolVersion (6 -> 287 bytes, 7 -> 289 bytes).
std::vector<uint8_t> serializeEditBufferDump(const Dm12Program &prog);

// Serialize a vector of programs into a concatenated .syx bank buffer.
std::vector<uint8_t> serializeSyxBank(const std::vector<Dm12Program> &programs);

} // namespace dm12
