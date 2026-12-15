// Reads back a gzip file the watcher wrote (gzip.cpp), for the tests: the build image has no zlib, and the watcher
// writes stored (uncompressed) deflate blocks only, so this reads those and refuses anything else. The CRC32 and
// length in the trailer are checked.
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

namespace hades::test {

inline uint32_t Crc32(const std::string &bytes) {
    uint32_t crc = 0xffffffffu;
    for (unsigned char byte : bytes) {
        crc ^= byte;
        for (int bit = 0; bit < 8; bit++) crc = crc & 1 ? (crc >> 1) ^ 0xedb88320u : crc >> 1;
    }
    return ~crc;
}

inline std::string Gunzip(const std::filesystem::path &path) {
    std::ifstream file(path, std::ios::binary);
    std::vector<uint8_t> data{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
    auto fail = [&](const char *why) { throw std::runtime_error(path.string() + ": " + why); };
    if (data.size() < 18 || data[0] != 0x1f || data[1] != 0x8b || data[2] != 8) fail("not gzip");
    if (data[3] != 0) fail("gzip header flags are not read here");
    size_t at = 10;
    std::string out;
    while (true) {
        if (at + 5 > data.size()) fail("cut short");
        uint8_t head = data[at];
        if ((head >> 1) != 0) fail("a compressed block, which only stored blocks are read here");
        size_t length = data[at + 1] | data[at + 2] << 8;
        size_t check = data[at + 3] | data[at + 4] << 8;
        if ((length ^ 0xffff) != check) fail("a stored block's length does not check");
        at += 5;
        if (at + length > data.size()) fail("cut short");
        out.append((const char *)data.data() + at, length);
        at += length;
        if (head & 1) break;
    }
    if (at + 8 != data.size()) fail("the trailer is not where it should be");
    uint32_t crc = data[at] | data[at + 1] << 8 | data[at + 2] << 16 | (uint32_t)data[at + 3] << 24;
    uint32_t size = data[at + 4] | data[at + 5] << 8 | data[at + 6] << 16 | (uint32_t)data[at + 7] << 24;
    if (crc != Crc32(out) || size != (uint32_t)out.size()) fail("the CRC or length does not match");
    return out;
}

}  // namespace hades::test
