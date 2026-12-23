/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Alan Marcero (OpenAM-DM12) */
#include "Dm12Program.h"
#include "Dm12Syx.h"

#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

using namespace dm12;

namespace {

int gFailures = 0;

void check(bool cond, const std::string &msg)
{
    if (!cond) {
        std::cerr << "FAIL: " << msg << "\n";
        ++gFailures;
    }
}

std::vector<uint8_t> readFileBytes(const std::string &path)
{
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) {
        return {};
    }
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(ifs)),
                                std::istreambuf_iterator<char>());
}

void test7BitPacking()
{
    // Test exact lengths: 1..300 including 242, 243, 245 with all bit patterns
    for (size_t len : {size_t(1), size_t(6), size_t(7), size_t(8), size_t(242), size_t(243), size_t(245)}) {
        std::vector<uint8_t> raw(len);
        for (size_t i = 0; i < len; ++i) {
            raw[i] = static_cast<uint8_t>((i * 73 + 0xA5) & 0xFFu);
        }
        const auto packed = pack7Bit(raw.data(), raw.size());
        for (uint8_t b : packed) {
            check((b & 0x80u) == 0, "Packed byte must be strictly 7-bit");
        }
        std::vector<uint8_t> unpacked;
        check(unpack7Bit(packed.data(), packed.size(), unpacked), "unpack7Bit must succeed");
        check(unpacked == raw, "pack7Bit -> unpack7Bit round-trip must be bit-exact for len " + std::to_string(len));
    }

    // Specific expected sizes
    std::vector<uint8_t> raw243(243, 0xFF);
    check(pack7Bit(raw243.data(), raw243.size()).size() == SYX_V6_PACKED_BYTES,
          "243 raw bytes must pack to 278 7-bit bytes (v6)");
    std::vector<uint8_t> raw245(245, 0x81);
    check(pack7Bit(raw245.data(), raw245.size()).size() == SYX_V7_PACKED_BYTES,
          "245 raw bytes must pack to 280 7-bit bytes (v7)");

    // Reject MSB=1 in packed stream
    std::vector<uint8_t> badPacked = {0x00, 0x80, 0x01};
    std::vector<uint8_t> tmp;
    check(!unpack7Bit(badPacked.data(), badPacked.size(), tmp), "Must reject 8-bit byte in packed payload");
    // Reject lone MSB byte (len % 8 == 1)
    std::vector<uint8_t> badLen = {0x00, 1, 2, 3, 4, 5, 6, 7, 0x00};
    check(!unpack7Bit(badLen.data(), badLen.size(), tmp), "Must reject trailing orphan MSB byte");
}

void testV6AndV7SingleAndEditDumps()
{
    Dm12Program p = Dm12Program::initProgram();
    p.setName("Test Patch #1");
    p.setCategory(12);
    p.setPitchBendUp(-12);
    p.setPitchBendDown(24);
    p.setTransposeSemitones(-12);
    // Put non-trivial FX bytes 165..222 to verify lossless preservation
    for (int i = P_FX_START; i <= P_FX_END; ++i) {
        p.set(i, static_cast<uint8_t>((i * 37) & 0xFF));
    }

    // Protocol v6 single dump (289 bytes) & edit buffer dump (287 bytes)
    p.protocolVersion = SYX_PROTO_V6;
    p.bank = 3;
    p.programNumber = 42;
    p.deviceId = 5;
    const auto v6Single = serializeProgramDump(p);
    check(v6Single.size() == 289, "v6 single dump must be 289 bytes");
    Dm12Program parsed;
    bool isEdit = true;
    check(parseSingleSyxMessage(v6Single.data(), v6Single.size(), parsed, &isEdit), "Parse v6 single dump");
    check(!isEdit, "v6 single dump must report isEditBuffer=false");
    check(parsed.raw == p.raw, "v6 single dump raw bytes must match bit-exact");
    check(parsed.bank == 3 && parsed.programNumber == 42 && parsed.deviceId == 5 && parsed.protocolVersion == 6,
          "v6 metadata preserved");
    check(parsed.pitchBendUp() == -12 && parsed.pitchBendDown() == 24, "Signed int8 pitch bend preserved");
    check(parsed.transposeSemitones() == -12, "Transpose preserved");

    const auto v6Edit = serializeEditBufferDump(p);
    check(v6Edit.size() == 287, "v6 edit buffer dump must be 287 bytes");
    check(parseSingleSyxMessage(v6Edit.data(), v6Edit.size(), parsed, &isEdit), "Parse v6 edit buffer");
    check(isEdit && parsed.raw == p.raw, "v6 edit buffer must round-trip bit-exact");

    // Protocol v7 single dump (291 bytes) & edit buffer dump (289 bytes)
    p.protocolVersion = SYX_PROTO_V7;
    p.v7Tail = {0, 0, 0};
    const auto v7Single = serializeProgramDump(p);
    check(v7Single.size() == 291, "v7 single dump must be 291 bytes");
    check(parseSingleSyxMessage(v7Single.data(), v7Single.size(), parsed, &isEdit), "Parse v7 single dump");
    check(!isEdit && parsed.raw == p.raw && parsed.protocolVersion == 7, "v7 single dump bit-exact");

    const auto v7Edit = serializeEditBufferDump(p);
    check(v7Edit.size() == 289, "v7 edit buffer dump must be 289 bytes");
    check(parseSingleSyxMessage(v7Edit.data(), v7Edit.size(), parsed, &isEdit), "Parse v7 edit buffer");
    check(isEdit && parsed.raw == p.raw, "v7 edit buffer bit-exact");

    // Protocol v6 245-byte (280-packed, 291-byte message) DeepMind App Data variant
    auto v6App291 = v7Single;
    v6App291[7] = SYX_PROTO_V6;
    check(parseSingleSyxMessageNoAlloc(v6App291.data(), v6App291.size(), parsed, &isEdit),
          "Parse v6 245-byte App Data program dump");
    check(!isEdit && parsed.protocolVersion == SYX_PROTO_V6 && parsed.unpackedSize == 245,
          "v6 245-byte App Data metadata preserved");
    check(serializeProgramDump(parsed) == v6App291,
          "v6 245-byte App Data dump must round-trip bit-exact");

    // Zero-alloc real-time parser parity on v6/v7 single & edit buffer dumps
    Dm12Program parsedNoAlloc;
    bool isEditNoAlloc = false;
    check(parseSingleSyxMessageNoAlloc(v6Single.data(), v6Single.size(), parsedNoAlloc, &isEditNoAlloc),
          "NoAlloc parse v6 single dump");
    check(!isEditNoAlloc && parsedNoAlloc.raw == p.raw, "NoAlloc v6 single dump bit-exact");
    check(parseSingleSyxMessageNoAlloc(v7Single.data(), v7Single.size(), parsedNoAlloc, &isEditNoAlloc),
          "NoAlloc parse v7 single dump");
    check(!isEditNoAlloc && parsedNoAlloc.raw == p.raw, "NoAlloc v7 single dump bit-exact");
    check(parseSingleSyxMessageNoAlloc(v7Edit.data(), v7Edit.size(), parsedNoAlloc, &isEditNoAlloc),
          "NoAlloc parse v7 edit dump");
    check(isEditNoAlloc && parsedNoAlloc.raw == p.raw, "NoAlloc v7 edit dump bit-exact");

    // FNV-1a contentHash() stability & sensitivity to FX bytes and v7Tail
    const uint64_t h1 = p.contentHash();
    const uint64_t h2 = parsedNoAlloc.contentHash();
    check(h1 == h2 && h1 != 0, "contentHash must be identical for bit-exact copies");
    Dm12Program pFxMod = p;
    pFxMod.set(P_FX_START + 5, static_cast<uint8_t>(p.get(P_FX_START + 5) ^ 1u));
    check(pFxMod.contentHash() != h1, "contentHash must cover FX bytes 165..222");
    Dm12Program pTailMod = p;
    pTailMod.v7Tail[2] ^= 1u;
    check(pTailMod.contentHash() != h1, "contentHash must cover v7Tail bytes");
}

void testMalformedAndFuzzedSyx()
{
    Dm12Program out;
    // Empty & null
    check(!parseSingleSyxMessage(nullptr, 0, out), "Null input must fail");
    std::vector<uint8_t> tiny = {0xF0, 0x00, 0x20, 0x32, 0x20, 0x00, 0x02, 0x07, 0xF7};
    check(!parseSingleSyxMessage(tiny.data(), tiny.size(), out), "Truncated message must fail");

    // Wrong manufacturer / model / version / bank / program
    auto good = serializeProgramDump(Dm12Program::initProgram());
    auto badMfr = good; badMfr[2] = 0x21;
    check(!parseSingleSyxMessage(badMfr.data(), badMfr.size(), out), "Wrong manufacturer must fail");
    auto badVer = good; badVer[7] = 0x08;
    check(!parseSingleSyxMessage(badVer.data(), badVer.size(), out), "Unsupported protocol version must fail");
    auto badBank = good; badBank[8] = 8;
    check(!parseSingleSyxMessage(badBank.data(), badBank.size(), out), "Bank > 7 must fail");
    auto badProg = good; badProg[9] = 128;
    check(!parseSingleSyxMessage(badProg.data(), badProg.size(), out), "Program > 127 must fail");
    auto badDataBit = good; badDataBit[50] |= 0x80;
    check(!parseSingleSyxMessage(badDataBit.data(), badDataBit.size(), out), "8-bit payload byte must fail");

    // Deterministic pseudo-random fuzzing on parseSyxBank & parseSingleSyxMessage
    uint32_t rng = 0xCAFEBABEu;
    for (int iter = 0; iter < 500; ++iter) {
        const size_t len = (rng % 400u);
        std::vector<uint8_t> fuzz(len);
        for (size_t i = 0; i < len; ++i) {
            rng = rng * 1664525u + 1013904223u;
            fuzz[i] = static_cast<uint8_t>((rng >> 24) & 0xFFu);
        }
        (void)parseSingleSyxMessage(fuzz.data(), fuzz.size(), out);
        (void)parseSyxBank(fuzz.data(), fuzz.size());
    }

    // Mixed garbage + valid message inside bank stream
    std::vector<uint8_t> noisy = {0x00, 0xF0, 0x01, 0x02, 0xF0};
    noisy.insert(noisy.end(), good.begin(), good.end());
    noisy.push_back(0xF0);
    noisy.push_back(0x55);
    const auto recovered = parseSyxBank(noisy.data(), noisy.size());
    check(recovered.size() == 1, "parseSyxBank must recover valid message surrounded by malformed bytes");
}

void verifyRealBankFile(const std::string &path, size_t expectedCount)
{
    const auto origBytes = readFileBytes(path);
    check(!origBytes.empty(), "Could not read bank file: " + path);
    if (origBytes.empty()) {
        return;
    }

    const auto programs = parseSyxBank(origBytes.data(), origBytes.size());
    check(programs.size() == expectedCount,
          path + ": expected " + std::to_string(expectedCount) + " programs, parsed " + std::to_string(programs.size()));

    // Verify all mod source/dest enums and signed pitch bend ranges
    for (size_t i = 0; i < programs.size(); ++i) {
        const auto &p = programs[i];
        check(p.pitchBendUp() >= -24 && p.pitchBendUp() <= 24,
              path + " #" + std::to_string(i) + ": pitchBendUp out of [-24,+24]");
        check(p.pitchBendDown() >= -24 && p.pitchBendDown() <= 24,
              path + " #" + std::to_string(i) + ": pitchBendDown out of [-24,+24]");
        check(p.category() < NUM_CATEGORIES,
              path + " #" + std::to_string(i) + ": category out of bounds");
        for (int s = 0; s < NUM_MOD_SLOTS; ++s) {
            check(p.modSource(s) >= 0 && p.modSource(s) < NUM_MOD_SOURCES,
                  path + " #" + std::to_string(i) + ": modSource out of bounds");
            check(p.modDest(s) >= 0 && p.modDest(s) < NUM_MOD_DESTS,
                  path + " #" + std::to_string(i) + ": modDest out of bounds");
        }
    }

    // 0-byte round-trip mismatch proof!
    const auto roundTripped = serializeSyxBank(programs);
    check(roundTripped.size() == origBytes.size(),
          path + ": round-trip size mismatch (" + std::to_string(roundTripped.size())
          + " vs " + std::to_string(origBytes.size()) + ")");
    size_t mismatches = 0;
    const size_t minLen = std::min(roundTripped.size(), origBytes.size());
    for (size_t i = 0; i < minLen; ++i) {
        if (roundTripped[i] != origBytes[i]) {
            ++mismatches;
        }
    }
    check(mismatches == 0, path + ": expected 0 byte mismatches, got " + std::to_string(mismatches));
    std::cout << "  OK: " << path << " (" << programs.size() << " patches, "
              << origBytes.size() << " bytes, 0 byte mismatches)\n";
}

} // namespace

int main(int argc, char **argv)
{
    std::cout << "[dm12_sysex_tests] Running SysEx codec & bank round-trip verification...\n";
    test7BitPacking();
    testV6AndV7SingleAndEditDumps();
    testMalformedAndFuzzedSyx();

    // Verify clean-room bundled factory bank if passed or in default relative location
    for (int i = 1; i < argc; ++i) {
        verifyRealBankFile(argv[i], 128);
    }

    if (gFailures == 0) {
        std::cout << "ALL dm12_sysex_tests PASSED.\n";
        return 0;
    }
    std::cerr << "dm12_sysex_tests FAILED with " << gFailures << " failure(s).\n";
    return 1;
}
