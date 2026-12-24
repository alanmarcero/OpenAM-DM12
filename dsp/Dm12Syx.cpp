/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Syx.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace dm12 {

std::vector<uint8_t> pack7Bit(const uint8_t *raw, size_t rawLen)
{
    std::vector<uint8_t> out;
    if (!raw || rawLen == 0) {
        return out;
    }

    const size_t fullGroups = rawLen / 7;
    const size_t rem = rawLen % 7;
    out.reserve(fullGroups * 8 + (rem > 0 ? rem + 1 : 0));

    size_t pos = 0;
    while (pos < rawLen) {
        const size_t count = std::min<size_t>(7, rawLen - pos);
        uint8_t msb = 0;
        for (size_t i = 0; i < count; ++i) {
            if (raw[pos + i] & 0x80u) {
                msb |= static_cast<uint8_t>(1u << i);
            }
        }
        out.push_back(msb);
        for (size_t i = 0; i < count; ++i) {
            out.push_back(static_cast<uint8_t>(raw[pos + i] & 0x7Fu));
        }
        pos += count;
    }
    return out;
}

bool unpack7BitNoAlloc(const uint8_t *packed, size_t packedLen,
                       uint8_t *rawOut, size_t maxRawLen, size_t &outLen) noexcept
{
    outLen = 0;
    if (!packed || !rawOut || packedLen == 0) {
        return false;
    }

    // Every packed byte in MIDI SysEx payload must have MSB = 0.
    for (size_t i = 0; i < packedLen; ++i) {
        if (packed[i] & 0x80u) {
            return false;
        }
    }

    // A lone MSB byte with no following data bytes is malformed.
    if (packedLen % 8 == 1) {
        return false;
    }

    const size_t expectedLen = (packedLen / 8) * 7 + (packedLen % 8 > 0 ? (packedLen % 8) - 1 : 0);
    if (expectedLen > maxRawLen) {
        return false;
    }

    size_t pos = 0;
    size_t dst = 0;
    while (pos < packedLen) {
        const uint8_t msb = packed[pos++];
        const size_t count = std::min<size_t>(7, packedLen - pos);
        for (size_t i = 0; i < count; ++i) {
            const uint8_t hi = static_cast<uint8_t>(((msb >> i) & 1u) << 7);
            rawOut[dst++] = static_cast<uint8_t>(packed[pos + i] | hi);
        }
        pos += count;
    }
    outLen = dst;
    return true;
}

bool unpack7Bit(const uint8_t *packed, size_t packedLen, std::vector<uint8_t> &rawOut)
{
    rawOut.clear();
    if (!packed || packedLen == 0 || (packedLen % 8 == 1)) {
        return false;
    }

    const size_t expectedLen = (packedLen / 8) * 7 + (packedLen % 8 > 0 ? (packedLen % 8) - 1 : 0);
    rawOut.resize(expectedLen);
    size_t actualLen = 0;
    if (!unpack7BitNoAlloc(packed, packedLen, rawOut.data(), rawOut.size(), actualLen)) {
        rawOut.clear();
        return false;
    }
    rawOut.resize(actualLen);
    return true;
}

bool parseSingleSyxMessageNoAlloc(const uint8_t *data, size_t len, Dm12Program &outProgram,
                                  bool *isEditBufferOut) noexcept
{
    if (!data || len < 10) {
        return false;
    }
    if (data[0] != SYX_START || data[len - 1] != SYX_END) {
        return false;
    }
    if (data[1] != SYX_MFR_ID0 || data[2] != SYX_MFR_ID1 ||
        data[3] != SYX_MFR_ID2 || data[4] != SYX_DM12_MODEL) {
        return false;
    }

    const uint8_t devId = data[5];
    const uint8_t cmd = data[6];
    const uint8_t ver = data[7];

    if (devId & 0x80u) {
        return false;
    }
    if (ver != SYX_PROTO_V6 && ver != SYX_PROTO_V7) {
        return false;
    }

    size_t headerLen = 0;
    uint8_t bank = 0;
    uint8_t prog = 0;
    bool isEditBuf = false;

    if (cmd == SYX_CMD_PROGRAM_DUMP) {
        headerLen = 10;
        if (len <= headerLen + 1) {
            return false;
        }
        bank = data[8];
        prog = data[9];
        if (bank > 7 || prog > 127) {
            return false;
        }
    } else if (cmd == SYX_CMD_EDIT_BUFFER_DUMP) {
        headerLen = 8;
        isEditBuf = true;
    } else {
        return false;
    }

    const size_t payloadLen = len - headerLen - 1;
    const bool validV6 = (ver == SYX_PROTO_V6) &&
                         (payloadLen == SYX_V6_PACKED_BYTES || payloadLen == 277 || payloadLen == SYX_V7_PACKED_BYTES);
    const bool validV7 = (ver == SYX_PROTO_V7) && (payloadLen == SYX_V7_PACKED_BYTES);
    if (!validV6 && !validV7) {
        return false;
    }

    std::array<uint8_t, V7_UNPACKED_SIZE> unpacked{};
    size_t unpackedLen = 0;
    if (!unpack7BitNoAlloc(data + headerLen, payloadLen, unpacked.data(), unpacked.size(), unpackedLen)) {
        return false;
    }
    if (unpackedLen < static_cast<size_t>(RAW_PROGRAM_SIZE)) {
        return false;
    }

    Dm12Program p;
    std::memcpy(p.raw.data(), unpacked.data(), RAW_PROGRAM_SIZE);
    p.v7Tail = {0, 0, 0};
    for (size_t i = 0; i < 3; ++i) {
        const size_t idx = static_cast<size_t>(RAW_PROGRAM_SIZE) + i;
        if (idx < unpackedLen) {
            p.v7Tail[i] = unpacked[idx];
        }
    }
    p.protocolVersion = ver;
    p.unpackedSize = static_cast<uint8_t>(unpackedLen);
    p.deviceId = devId;
    p.bank = bank;
    p.programNumber = prog;

    outProgram = p;
    if (isEditBufferOut) {
        *isEditBufferOut = isEditBuf;
    }
    return true;
}

bool parseSingleSyxMessage(const uint8_t *data, size_t len, Dm12Program &outProgram,
                           bool *isEditBufferOut)
{
    return parseSingleSyxMessageNoAlloc(data, len, outProgram, isEditBufferOut);
}

namespace {
constexpr std::array<int, 2> kBendOffsets{P_PBEND_UP, P_PBEND_DOWN};
} // namespace

void decodeHardwareFields(Dm12Program &prog) noexcept
{
    prog.bendOffsetForm = 0;
    for (size_t i = 0; i < kBendOffsets.size(); ++i) {
        auto &b = prog.raw[static_cast<size_t>(kBendOffsets[i])];
        if (b >= 208) {
            b = static_cast<uint8_t>(b - 232);
            prog.bendOffsetForm |= static_cast<uint8_t>(1u << i);
        }
    }
    if (auto &len = prog.raw[P_SEQ_LENGTH]; len <= 30) {
        len = static_cast<uint8_t>(len + 1);
    }
}

Dm12Program encodeHardwareFields(Dm12Program prog) noexcept
{
    for (size_t i = 0; i < kBendOffsets.size(); ++i) {
        auto &b = prog.raw[static_cast<size_t>(kBendOffsets[i])];
        const int v = static_cast<int8_t>(b);
        const bool offsetForm = ((prog.bendOffsetForm >> i) & 1u) != 0;
        // Negative values need the offset form; +24 only fits the plain form.
        if (v >= -24 && v <= 24 && (v < 0 || (offsetForm && v < 24))) {
            b = static_cast<uint8_t>(v + 232);
        }
    }
    // The hardware minimum is 2 steps, so the plugin's 1 step exports as 2.
    if (auto &len = prog.raw[P_SEQ_LENGTH]; len >= 1 && len <= 31) {
        len = static_cast<uint8_t>(len - 1);
    }
    return prog;
}

std::vector<Dm12Program> parseSyxBank(const uint8_t *data, size_t len)
{
    std::vector<Dm12Program> programs;
    if (!data || len < 10) {
        return programs;
    }

    size_t i = 0;
    while (i < len) {
        if (data[i] != SYX_START) {
            ++i;
            continue;
        }
        size_t end = i + 1;
        while (end < len && data[end] != SYX_END && data[end] != SYX_START) {
            ++end;
        }
        if (end < len && data[end] == SYX_END) {
            Dm12Program prog;
            if (parseSingleSyxMessageNoAlloc(data + i, end - i + 1, prog)) {
                decodeHardwareFields(prog);
                programs.push_back(prog);
            }
            i = end + 1;
            continue;
        }
        i = end;
    }
    return programs;
}

namespace {

std::vector<uint8_t> encodePayload(const Dm12Program &prog)
{
    const size_t defaultLen = (prog.protocolVersion == SYX_PROTO_V6)
        ? static_cast<size_t>(RAW_PROGRAM_SIZE + 1)
        : static_cast<size_t>(V7_UNPACKED_SIZE);
    const size_t rawLen = (prog.unpackedSize >= RAW_PROGRAM_SIZE && prog.unpackedSize <= V7_UNPACKED_SIZE
                           && (prog.protocolVersion != SYX_PROTO_V7 || prog.unpackedSize == V7_UNPACKED_SIZE))
        ? static_cast<size_t>(prog.unpackedSize)
        : defaultLen;

    std::array<uint8_t, V7_UNPACKED_SIZE> buf{};
    std::memcpy(buf.data(), prog.raw.data(), RAW_PROGRAM_SIZE);
    buf[RAW_PROGRAM_SIZE] = prog.v7Tail[0];
    buf[RAW_PROGRAM_SIZE + 1] = prog.v7Tail[1];
    buf[RAW_PROGRAM_SIZE + 2] = prog.v7Tail[2];
    return pack7Bit(buf.data(), rawLen);
}

} // namespace

std::vector<uint8_t> serializeProgramDump(const Dm12Program &prog)
{
    const uint8_t ver = (prog.protocolVersion == SYX_PROTO_V6) ? SYX_PROTO_V6 : SYX_PROTO_V7;
    const auto payload = encodePayload(prog);

    std::vector<uint8_t> msg;
    msg.reserve(11 + payload.size());
    msg.push_back(SYX_START);
    msg.push_back(SYX_MFR_ID0);
    msg.push_back(SYX_MFR_ID1);
    msg.push_back(SYX_MFR_ID2);
    msg.push_back(SYX_DM12_MODEL);
    msg.push_back(static_cast<uint8_t>(prog.deviceId & 0x7Fu));
    msg.push_back(SYX_CMD_PROGRAM_DUMP);
    msg.push_back(ver);
    msg.push_back(std::min<uint8_t>(prog.bank, 7));
    msg.push_back(std::min<uint8_t>(prog.programNumber, 127));
    msg.insert(msg.end(), payload.begin(), payload.end());
    msg.push_back(SYX_END);
    return msg;
}

std::vector<uint8_t> serializeEditBufferDump(const Dm12Program &prog)
{
    const uint8_t ver = (prog.protocolVersion == SYX_PROTO_V6) ? SYX_PROTO_V6 : SYX_PROTO_V7;
    const auto payload = encodePayload(prog);

    std::vector<uint8_t> msg;
    msg.reserve(9 + payload.size());
    msg.push_back(SYX_START);
    msg.push_back(SYX_MFR_ID0);
    msg.push_back(SYX_MFR_ID1);
    msg.push_back(SYX_MFR_ID2);
    msg.push_back(SYX_DM12_MODEL);
    msg.push_back(static_cast<uint8_t>(prog.deviceId & 0x7Fu));
    msg.push_back(SYX_CMD_EDIT_BUFFER_DUMP);
    msg.push_back(ver);
    msg.insert(msg.end(), payload.begin(), payload.end());
    msg.push_back(SYX_END);
    return msg;
}

std::vector<uint8_t> serializeSyxBank(const std::vector<Dm12Program> &programs)
{
    std::vector<uint8_t> out;
    out.reserve(programs.size() * 291);
    for (const auto &p : programs) {
        const auto msg = serializeProgramDump(encodeHardwareFields(p));
        out.insert(out.end(), msg.begin(), msg.end());
    }
    return out;
}

} // namespace dm12
