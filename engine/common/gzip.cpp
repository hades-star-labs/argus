#include "gzip.hpp"

#include <array>
#include <cstdint>

namespace hades::watcher::gzip {

namespace {

uint32_t Crc32(const std::string &bytes) {
    static const std::array<uint32_t, 256> table = [] {
        std::array<uint32_t, 256> made{};
        for (uint32_t n = 0; n < 256; n++) {
            uint32_t c = n;
            for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            made[n] = c;
        }
        return made;
    }();
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned char byte : bytes) crc = table[(crc ^ byte) & 0xFF] ^ (crc >> 8);
    return crc ^ 0xFFFFFFFFu;
}

void Little(std::string &out, uint32_t value, int bytes) {
    for (int i = 0; i < bytes; i++) out.push_back((char)((value >> (8 * i)) & 0xFF));
}

}  // namespace

std::string Stored(const std::string &bytes) {
    // Magic, deflate, no flags, no time, no extra flags, unknown system.
    std::string out{"\x1f\x8b\x08\x00\x00\x00\x00\x00\x00\xff", 10};
    size_t at = 0;
    do {
        size_t length = std::min<size_t>(bytes.size() - at, 65535);
        bool last = at + length == bytes.size();
        out.push_back(last ? 1 : 0);
        Little(out, (uint32_t)length, 2);
        Little(out, (uint32_t)(~length & 0xFFFF), 2);
        out.append(bytes, at, length);
        at += length;
    } while (at < bytes.size());
    Little(out, Crc32(bytes), 4);
    Little(out, (uint32_t)bytes.size(), 4);
    return out;
}

}  // namespace hades::watcher::gzip
