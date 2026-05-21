#pragma once
// ============================================================
//  MTFC Compressor — zstd backend
//
//  Each block is compressed independently with zstd level 19
//  and long-distance matching enabled (128 MB window).
//  If compressed >= original, block is stored raw (STORED type).
// ============================================================
#include <vector>
#include <cstdint>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <algorithm>
#include <zstd.h>

namespace mtfc {

static constexpr uint8_t  BLOCK_TYPE_STORED     = 0x00;
static constexpr uint8_t  BLOCK_TYPE_COMPRESSED = 0x01;
static constexpr uint32_t BLOCK_MAGIC           = 0x4346544Du; // 'MTFC'

// zstd compression level: 1=fastest, 22=max ratio. 19 is the sweet spot
// between ratio and speed; bump to 22 if you want maximum compression.
static constexpr int COMPRESSION_LEVEL = 19;

// Window log for long-distance matching (2^27 = 128 MB).
// Lets zstd find duplicate patterns across very large blocks.
static constexpr int LONG_WINDOW_LOG = 27;

// ---- I/O helpers --------------------------------------------
static void write_u32le(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back( x        & 0xFF);
    v.push_back((x >>  8) & 0xFF);
    v.push_back((x >> 16) & 0xFF);
    v.push_back((x >> 24) & 0xFF);
}
static void write_u64le(std::vector<uint8_t>& v, uint64_t x) {
    for (int k = 0; k < 8; ++k) v.push_back((x >> (k * 8)) & 0xFF);
}
static uint32_t read_u32le(const uint8_t* p) {
    return  static_cast<uint32_t>(p[0])
         | (static_cast<uint32_t>(p[1]) <<  8)
         | (static_cast<uint32_t>(p[2]) << 16)
         | (static_cast<uint32_t>(p[3]) << 24);
}
static uint64_t read_u64le(const uint8_t* p) {
    uint64_t v = 0;
    for (int k = 0; k < 8; ++k)
        v |= static_cast<uint64_t>(p[k]) << (k * 8);
    return v;
}

// ---- Block structures ---------------------------------------
struct CompressedBlock {
    std::vector<uint8_t> data;
    size_t original_size = 0;
    bool   stored        = false;
};

// Header: 4(magic) + 1(type) + 8(orig_size) = 13 bytes
static constexpr size_t BLOCK_HDR_SIZE = 13;

static void emit_stored(CompressedBlock& out, const uint8_t* src, size_t src_len) {
    out.stored = true;
    out.data.clear();
    out.data.reserve(BLOCK_HDR_SIZE + src_len);
    write_u32le(out.data, BLOCK_MAGIC);
    out.data.push_back(BLOCK_TYPE_STORED);
    write_u64le(out.data, static_cast<uint64_t>(src_len));
    out.data.insert(out.data.end(), src, src + src_len);
}

// ---- compress_block -----------------------------------------
// Compresses one block with zstd (level 19 + long mode).
// Falls back to STORED if compressed >= original (no expansion).
// Thread-safe: each call uses its own ZSTD_CCtx.
CompressedBlock compress_block(const uint8_t* src, size_t src_len) {
    CompressedBlock out;
    out.original_size = src_len;

    if (src_len == 0) {
        write_u32le(out.data, BLOCK_MAGIC);
        out.data.push_back(BLOCK_TYPE_STORED);
        write_u64le(out.data, 0);
        out.stored = true;
        return out;
    }

    ZSTD_CCtx* cctx = ZSTD_createCCtx();
    if (!cctx) {
        emit_stored(out, src, src_len);
        return out;
    }

    // Configure: high compression + long-distance matching for big window
    ZSTD_CCtx_setParameter(cctx, ZSTD_c_compressionLevel, COMPRESSION_LEVEL);
    ZSTD_CCtx_setParameter(cctx, ZSTD_c_enableLongDistanceMatching, 1);
    ZSTD_CCtx_setParameter(cctx, ZSTD_c_windowLog, LONG_WINDOW_LOG);
    // Embed original size in frame header so decompressor can pre-allocate
    ZSTD_CCtx_setParameter(cctx, ZSTD_c_contentSizeFlag, 1);

    size_t bound = ZSTD_compressBound(src_len);
    std::vector<uint8_t> zbuf(bound);

    size_t zlen = ZSTD_compress2(cctx, zbuf.data(), bound, src, src_len);
    ZSTD_freeCCtx(cctx);

    if (ZSTD_isError(zlen) || zlen >= src_len) {
        emit_stored(out, src, src_len);
        return out;
    }

    out.data.reserve(BLOCK_HDR_SIZE + zlen);
    write_u32le(out.data, BLOCK_MAGIC);
    out.data.push_back(BLOCK_TYPE_COMPRESSED);
    write_u64le(out.data, static_cast<uint64_t>(src_len));
    out.data.insert(out.data.end(), zbuf.data(), zbuf.data() + zlen);
    out.stored = false;
    return out;
}

// ---- decompress_block ---------------------------------------
std::vector<uint8_t> decompress_block(const uint8_t* src, size_t src_len) {
    if (src_len < BLOCK_HDR_SIZE)
        throw std::runtime_error("Block too small to be a valid MTFC block");

    size_t pos = 0;
    uint32_t magic = read_u32le(src + pos); pos += 4;
    if (magic != BLOCK_MAGIC)
        throw std::runtime_error("Bad block magic — not an MTFC block");

    uint8_t  btype   = src[pos++];
    uint64_t orig_sz = read_u64le(src + pos); pos += 8;

    std::vector<uint8_t> out;
    out.resize(static_cast<size_t>(orig_sz));

    if (btype == BLOCK_TYPE_STORED) {
        if (pos + orig_sz > src_len)
            throw std::runtime_error("Stored block truncated");
        std::copy(src + pos, src + pos + orig_sz, out.data());
        return out;
    }

    if (btype != BLOCK_TYPE_COMPRESSED)
        throw std::runtime_error("Unknown block type: " + std::to_string(btype));

    ZSTD_DCtx* dctx = ZSTD_createDCtx();
    if (!dctx) throw std::runtime_error("ZSTD_createDCtx failed");
    // Allow large windows on decode (must match encoder's windowLog)
    ZSTD_DCtx_setParameter(dctx, ZSTD_d_windowLogMax, LONG_WINDOW_LOG);

    size_t result = ZSTD_decompressDCtx(
        dctx, out.data(), static_cast<size_t>(orig_sz),
        src + pos, src_len - pos);
    ZSTD_freeDCtx(dctx);

    if (ZSTD_isError(result))
        throw std::runtime_error(std::string("zstd decompress error: ")
                                 + ZSTD_getErrorName(result));
    if (result != orig_sz)
        throw std::runtime_error("zstd output size mismatch");

    return out;
}

} // namespace mtfc
