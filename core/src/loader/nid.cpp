#include "gunther/loader/nid.h"

#include <array>
#include <cstring>

namespace gunther {

namespace {

// Well-known 16-byte Orbis dynlib NID SHA-1 suffix
constexpr std::array<u8, 16> kOrbisNidSuffix = {
    0x51, 0x8D, 0x64, 0xA6, 0x35, 0xDE, 0xD8, 0xC1,
    0xE6, 0xB0, 0x39, 0xB1, 0xC3, 0xE5, 0x52, 0x30
};

inline u32 rotl32(u32 v, int n) {
    return (v << n) | (v >> (32 - n));
}

// Orbis Base64 alphabet uses '-' in place of '/'
constexpr char kBase64Nid[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";

} // namespace

std::vector<u8> sha1Digest(const u8* data, std::size_t len) {
    u32 h0 = 0x67452301u;
    u32 h1 = 0xEFCDAB89u;
    u32 h2 = 0x98BADCFEu;
    u32 h3 = 0x10325476u;
    u32 h4 = 0xC3D2E1F0u;

    std::vector<u8> msg(data, data + len);
    u64 bitLen = static_cast<u64>(len) * 8ULL;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) {
        msg.push_back(0x00);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<u8>((bitLen >> (i * 8)) & 0xFF));
    }

    std::array<u32, 80> w{};
    for (std::size_t offset = 0; offset < msg.size(); offset += 64) {
        for (int i = 0; i < 16; ++i) {
            std::size_t j = offset + static_cast<std::size_t>(i * 4);
            w[i] = (static_cast<u32>(msg[j]) << 24) |
                   (static_cast<u32>(msg[j + 1]) << 16) |
                   (static_cast<u32>(msg[j + 2]) << 8) |
                   (static_cast<u32>(msg[j + 3]));
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        u32 a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            u32 f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999u;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1u;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCu;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6u;
            }
            u32 temp = rotl32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rotl32(b, 30);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::vector<u8> out(20);
    const u32 hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = static_cast<u8>((hs[i] >> 24) & 0xFF);
        out[i * 4 + 1] = static_cast<u8>((hs[i] >> 16) & 0xFF);
        out[i * 4 + 2] = static_cast<u8>((hs[i] >> 8) & 0xFF);
        out[i * 4 + 3] = static_cast<u8>(hs[i] & 0xFF);
    }
    return out;
}

u64 computeOrbisNidValue(const std::string& symbolName) {
    std::vector<u8> input;
    input.reserve(symbolName.size() + kOrbisNidSuffix.size());
    input.insert(input.end(), symbolName.begin(), symbolName.end());
    input.insert(input.end(), kOrbisNidSuffix.begin(), kOrbisNidSuffix.end());
    std::vector<u8> digest = sha1Digest(input.data(), input.size());
    // First 8 bytes reversed (big-endian interpretation of reversed LE bytes)
    u64 value = 0;
    for (int i = 7; i >= 0; --i) {
        value = (value << 8) | static_cast<u64>(digest[static_cast<std::size_t>(i)]);
    }
    return value;
}

std::string computeOrbisNid(const std::string& symbolName) {
    u64 v = computeOrbisNidValue(symbolName);
    // Pack 8 bytes big-endian then Base64 encode without padding (yields 11 chars)
    u8 raw[8];
    for (int i = 0; i < 8; ++i) {
        raw[i] = static_cast<u8>((v >> ((7 - i) * 8)) & 0xFF);
    }
    std::string out;
    out.reserve(11);
    for (int i = 0; i < 8; i += 3) {
        u32 n = static_cast<u32>(raw[i]) << 16;
        if (i + 1 < 8) n |= static_cast<u32>(raw[i + 1]) << 8;
        if (i + 2 < 8) n |= static_cast<u32>(raw[i + 2]);
        out.push_back(kBase64Nid[(n >> 18) & 0x3F]);
        out.push_back(kBase64Nid[(n >> 12) & 0x3F]);
        if (i + 1 < 8) out.push_back(kBase64Nid[(n >> 6) & 0x3F]);
        if (i + 2 < 8) out.push_back(kBase64Nid[n & 0x3F]);
    }
    return out;
}

} // namespace gunther
