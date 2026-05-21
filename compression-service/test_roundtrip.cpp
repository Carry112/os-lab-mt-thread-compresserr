#include "compressor.hpp"
#include <iostream>
#include <cstring>
#include <cassert>
#include <random>

bool test_roundtrip(const char* name, const uint8_t* data, size_t len) {
    auto blk = mtfc::compress_block(data, len);
    try {
        auto out = mtfc::decompress_block(blk.data.data(), blk.data.size());
        if (out.size() != len) {
            std::cerr << "FAIL [" << name << "]: size " << len << " -> " << out.size() << "\n";
            return false;
        }
        if (memcmp(out.data(), data, len) != 0) {
            std::cerr << "FAIL [" << name << "]: byte mismatch\n";
            // Print first diff
            for (size_t i = 0; i < len; ++i) {
                if (out[i] != data[i]) {
                    std::cerr << "  first diff at byte " << i
                              << " expected=" << (int)data[i]
                              << " got=" << (int)out[i] << "\n";
                    break;
                }
            }
            return false;
        }
        std::cerr << "OK  [" << name << "]: "
                  << len << " -> " << blk.data.size()
                  << " (" << (blk.stored ? "stored" : "compressed") << ")\n";
        return true;
    } catch (std::exception& e) {
        std::cerr << "EXC [" << name << "]: " << e.what() << "\n";
        return false;
    }
}

int main() {
    int fail = 0;

    // 1. Single byte
    { uint8_t d[] = {0x42}; if (!test_roundtrip("single_byte", d, 1)) ++fail; }

    // 2. All same byte
    { std::vector<uint8_t> d(1000, 0xAB); if (!test_roundtrip("all_same", d.data(), d.size())) ++fail; }

    // 3. Repetitive ASCII
    { 
        std::string s = "Hello World! ";
        while (s.size() < 50000) s += "Hello World! ";
        if (!test_roundtrip("repetitive_text", (uint8_t*)s.data(), s.size())) ++fail;
    }

    // 4. Random binary (triggers STORED path)
    {
        std::mt19937 rng(42);
        std::uniform_int_distribution<int> dist(0, 255);
        std::vector<uint8_t> d(200000);
        for (auto& b : d) b = static_cast<uint8_t>(dist(rng));
        if (!test_roundtrip("random_binary_200KB", d.data(), d.size())) ++fail;
    }

    // 5. Small with matches
    {
        std::string s = "abcdefabcdefabcdef";
        if (!test_roundtrip("small_pattern", (uint8_t*)s.data(), s.size())) ++fail;
    }

    // 6. Binary with long runs + matches (mixed)
    {
        std::vector<uint8_t> d;
        d.reserve(100000);
        std::mt19937 rng(99);
        std::uniform_int_distribution<int> dist(0, 15);
        for (int i = 0; i < 100000; ++i) d.push_back(static_cast<uint8_t>(dist(rng)));
        if (!test_roundtrip("low_entropy_binary", d.data(), d.size())) ++fail;
    }

    // 7. Empty
    {
        if (!test_roundtrip("empty", nullptr, 0)) ++fail;
    }

    // 8. Large repetitive block > 256KB
    {
        std::string s;
        while (s.size() < 300000) s += "The quick brown fox jumps over the lazy dog! ";
        if (!test_roundtrip("large_repetitive", (uint8_t*)s.data(), s.size())) ++fail;
    }

    std::cerr << "\n" << (fail == 0 ? "ALL TESTS PASSED" : std::to_string(fail) + " TESTS FAILED") << "\n";
    return fail;
}
