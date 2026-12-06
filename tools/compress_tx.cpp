// Fast multi-threaded BC1 (DXT1) / BC3 (DXT5) texture compressor for Storm Engine .tx files.
// Reads uncompressed .tx (A8R8G8B8, X8R8G8B8, R5G6B5, A1R5G5B5, A4R4G4B4) or raw .tga files
// and writes valid TX_FILE_HEADER + DXT1 (opaque) or DXT5 (alpha) mip chains.
//
// Build:
//   clang++ -O3 -std=c++20 -pthread -I experiments/native-metal/inputs/native \
//     tools/compress_tx.cpp -o experiments/native-metal/.cache/compress-tx
//
// Usage:
//   compress-tx --jobs N --batch <tasks.tsv>
// Each line in tasks.tsv: <src_path>\t<dst_path>\t<dither:0|1>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_TGA
#include <stb_image.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace
{

constexpr uint32_t kTxFlagsNone = 0;
constexpr uint32_t kTxfA8R8G8B8 = 21;
constexpr uint32_t kTxfX8R8G8B8 = 22;
constexpr uint32_t kTxfR5G6B5 = 23;
constexpr uint32_t kTxfA1R5G5B5 = 25;
constexpr uint32_t kTxfA4R4G4B4 = 26;
constexpr uint32_t kTxfDxt1 = 0x31545844u;
constexpr uint32_t kTxfDxt5 = 0x35545844u;

#pragma pack(push, 1)
struct TxHeader
{
    int32_t flags;
    int32_t width;
    int32_t height;
    int32_t nmips;
    uint32_t format;
    int32_t mip_size;
};
#pragma pack(pop)
static_assert(sizeof(TxHeader) == 24);

uint32_t MipSize(uint32_t fmt, uint32_t w, uint32_t h)
{
    switch (fmt)
    {
    case kTxfDxt1:
        return ((w + 3) / 4) * ((h + 3) / 4) * 8u;
    case kTxfDxt5:
        return ((w + 3) / 4) * ((h + 3) / 4) * 16u;
    case kTxfA8R8G8B8:
    case kTxfX8R8G8B8:
        return w * h * 4u;
    case kTxfR5G6B5:
    case kTxfA1R5G5B5:
    case kTxfA4R4G4B4:
        return w * h * 2u;
    default:
        return 0;
    }
}

uint32_t MaxMipCount(uint32_t w, uint32_t h)
{
    uint32_t n = 1;
    for (uint32_t d = std::max(w, h); d > 1; d /= 2)
        ++n;
    return n;
}

bool IsPowerOfTwo(uint32_t v)
{
    return v > 0 && (v & (v - 1)) == 0;
}

inline uint8_t ClampU8(int v)
{
    return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v));
}

inline uint16_t PackRgb565(int r, int g, int b)
{
    int r5 = (std::clamp(r, 0, 255) * 31 + 127) / 255;
    int g6 = (std::clamp(g, 0, 255) * 63 + 127) / 255;
    int b5 = (std::clamp(b, 0, 255) * 31 + 127) / 255;
    return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}

inline void UnpackRgb565(uint16_t c, int &r, int &g, int &b)
{
    int r5 = (c >> 11) & 31;
    int g6 = (c >> 5) & 63;
    int b5 = c & 31;
    r = (r5 << 3) | (r5 >> 2);
    g = (g6 << 2) | (g6 >> 4);
    b = (b5 << 3) | (b5 >> 2);
}

// Ordered 4x4 Bayer matrix in [-7, +7] range for subtle dithering on smooth gradients
constexpr int kBayer4x4[16] = {
    -7,  1, -5,  3,
     5, -3,  7, -1,
    -4,  4, -6,  2,
     8,  0,  6, -2,
};

// High-quality BC1 color block encoder: PCA axis projection + 2-pass least-squares endpoint refine.
// Always uses 4-color opaque mode (c0 >= c1); never emits punch-through alpha index 3.
void EncodeDxt1ColorBlock(const uint8_t block[64], uint8_t out[8], bool dither)
{
    int px[16][3];
    int min_c[3] = {255, 255, 255};
    int max_c[3] = {0, 0, 0};
    double mean[3] = {0.0, 0.0, 0.0};

    for (int i = 0; i < 16; ++i)
    {
        int d = dither ? (kBayer4x4[i] >> 1) : 0;
        px[i][0] = std::clamp(int(block[i * 4 + 0]) + d, 0, 255);
        px[i][1] = std::clamp(int(block[i * 4 + 1]) + (d >> 1), 0, 255);
        px[i][2] = std::clamp(int(block[i * 4 + 2]) + d, 0, 255);
        for (int c = 0; c < 3; ++c)
        {
            min_c[c] = std::min(min_c[c], px[i][c]);
            max_c[c] = std::max(max_c[c], px[i][c]);
            mean[c] += px[i][c];
        }
    }

    if (min_c[0] == max_c[0] && min_c[1] == max_c[1] && min_c[2] == max_c[2])
    {
        uint16_t c = PackRgb565(min_c[0], min_c[1], min_c[2]);
        out[0] = static_cast<uint8_t>(c & 0xff);
        out[1] = static_cast<uint8_t>(c >> 8);
        out[2] = out[0];
        out[3] = out[1];
        out[4] = out[5] = out[6] = out[7] = 0;
        return;
    }

    for (int c = 0; c < 3; ++c)
        mean[c] *= (1.0 / 16.0);

    // Covariance matrix + 4 power iterations for principal color axis
    double cov[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 16; ++i)
    {
        double dr = px[i][0] - mean[0];
        double dg = px[i][1] - mean[1];
        double db = px[i][2] - mean[2];
        cov[0] += dr * dr;
        cov[1] += dr * dg;
        cov[2] += dr * db;
        cov[3] += dg * dg;
        cov[4] += dg * db;
        cov[5] += db * db;
    }
    double ax[3] = {double(max_c[0] - min_c[0]), double(max_c[1] - min_c[1]), double(max_c[2] - min_c[2])};
    for (int it = 0; it < 4; ++it)
    {
        double nr = cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2];
        double ng = cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2];
        double nb = cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2];
        double norm = std::max({std::abs(nr), std::abs(ng), std::abs(nb), 1e-9});
        ax[0] = nr / norm;
        ax[1] = ng / norm;
        ax[2] = nb / norm;
    }

    // Project onto principal axis to pick initial endpoints
    double min_p = 1e30, max_p = -1e30;
    int min_idx = 0, max_idx = 0;
    for (int i = 0; i < 16; ++i)
    {
        double p = px[i][0] * ax[0] + px[i][1] * ax[1] + px[i][2] * ax[2];
        if (p < min_p)
        {
            min_p = p;
            min_idx = i;
        }
        if (p > max_p)
        {
            max_p = p;
            max_idx = i;
        }
    }

    uint16_t c0 = PackRgb565(px[max_idx][0], px[max_idx][1], px[max_idx][2]);
    uint16_t c1 = PackRgb565(px[min_idx][0], px[min_idx][1], px[min_idx][2]);

    auto eval_indices = [&](uint16_t e0, uint16_t e1, uint32_t &mask_out) -> uint64_t {
        if (e0 < e1)
            std::swap(e0, e1);
        int pal[4][3];
        UnpackRgb565(e0, pal[0][0], pal[0][1], pal[0][2]);
        UnpackRgb565(e1, pal[1][0], pal[1][1], pal[1][2]);
        for (int c = 0; c < 3; ++c)
        {
            pal[2][c] = (2 * pal[0][c] + pal[1][c] + 1) / 3;
            pal[3][c] = (pal[0][c] + 2 * pal[1][c] + 1) / 3;
        }
        uint32_t mask = 0;
        uint64_t total_err = 0;
        for (int i = 0; i < 16; ++i)
        {
            int best_k = 0;
            int best_e = 1 << 30;
            for (int k = 0; k < 4; ++k)
            {
                int dr = px[i][0] - pal[k][0];
                int dg = px[i][1] - pal[k][1];
                int db = px[i][2] - pal[k][2];
                // Perceptual weighting (2, 4, 1) reduces visible color error
                int e = dr * dr * 2 + dg * dg * 4 + db * db;
                if (e < best_e)
                {
                    best_e = e;
                    best_k = k;
                }
            }
            mask |= (static_cast<uint32_t>(best_k) << (i * 2));
            total_err += static_cast<uint64_t>(best_e);
        }
        mask_out = mask;
        return total_err;
    };

    if (c0 < c1)
        std::swap(c0, c1);
    uint32_t best_mask = 0;
    uint64_t best_err = eval_indices(c0, c1, best_mask);

    // 2-pass least-squares endpoint refinement
    static constexpr double w_lut[4] = {1.0, 0.0, 2.0 / 3.0, 1.0 / 3.0};
    for (int pass = 0; pass < 2; ++pass)
    {
        double aa = 0, ab = 0, bb = 0;
        double a_rgb[3] = {0, 0, 0};
        double b_rgb[3] = {0, 0, 0};
        for (int i = 0; i < 16; ++i)
        {
            int k = (best_mask >> (i * 2)) & 3;
            double wa = w_lut[k];
            double wb = 1.0 - wa;
            aa += wa * wa;
            ab += wa * wb;
            bb += wb * wb;
            for (int c = 0; c < 3; ++c)
            {
                a_rgb[c] += wa * px[i][c];
                b_rgb[c] += wb * px[i][c];
            }
        }
        double det = aa * bb - ab * ab;
        if (std::abs(det) < 1e-6)
            break;
        double inv = 1.0 / det;
        int nr0 = int(std::lround((bb * a_rgb[0] - ab * b_rgb[0]) * inv));
        int ng0 = int(std::lround((bb * a_rgb[1] - ab * b_rgb[1]) * inv));
        int nb0 = int(std::lround((bb * a_rgb[2] - ab * b_rgb[2]) * inv));
        int nr1 = int(std::lround((aa * b_rgb[0] - ab * a_rgb[0]) * inv));
        int ng1 = int(std::lround((aa * b_rgb[1] - ab * a_rgb[1]) * inv));
        int nb1 = int(std::lround((aa * b_rgb[2] - ab * a_rgb[2]) * inv));
        uint16_t nc0 = PackRgb565(nr0, ng0, nb0);
        uint16_t nc1 = PackRgb565(nr1, ng1, nb1);
        if (nc0 < nc1)
            std::swap(nc0, nc1);
        uint32_t nmask = 0;
        uint64_t nerr = eval_indices(nc0, nc1, nmask);
        if (nerr < best_err)
        {
            c0 = nc0;
            c1 = nc1;
            best_mask = nmask;
            best_err = nerr;
        }
        else
        {
            break;
        }
    }

    if (c0 == c1)
        best_mask = 0;

    out[0] = static_cast<uint8_t>(c0 & 0xff);
    out[1] = static_cast<uint8_t>(c0 >> 8);
    out[2] = static_cast<uint8_t>(c1 & 0xff);
    out[3] = static_cast<uint8_t>(c1 >> 8);
    out[4] = static_cast<uint8_t>(best_mask & 0xff);
    out[5] = static_cast<uint8_t>((best_mask >> 8) & 0xff);
    out[6] = static_cast<uint8_t>((best_mask >> 16) & 0xff);
    out[7] = static_cast<uint8_t>((best_mask >> 24) & 0xff);
}

// BC3 / DXT5 8-byte interpolated alpha block encoder (evaluates both 8-level and 6-level+0/255 modes)
void EncodeDxt5AlphaBlock(const uint8_t block[64], uint8_t out[8])
{
    uint8_t a[16];
    uint8_t min_a = 255, max_a = 0;
    uint8_t min_nz = 255, max_nf = 0;
    bool has_extremes = false;
    for (int i = 0; i < 16; ++i)
    {
        a[i] = block[i * 4 + 3];
        min_a = std::min(min_a, a[i]);
        max_a = std::max(max_a, a[i]);
        if (a[i] == 0 || a[i] == 255)
        {
            has_extremes = true;
        }
        else
        {
            min_nz = std::min(min_nz, a[i]);
            max_nf = std::max(max_nf, a[i]);
        }
    }

    auto eval_alpha = [&](uint8_t a0, uint8_t a1, uint64_t &bits_out) -> uint32_t {
        int pal[8];
        pal[0] = a0;
        pal[1] = a1;
        if (a0 > a1)
        {
            for (int k = 1; k <= 6; ++k)
                pal[k + 1] = ((7 - k) * a0 + k * a1 + 3) / 7;
        }
        else
        {
            for (int k = 1; k <= 4; ++k)
                pal[k + 1] = ((5 - k) * a0 + k * a1 + 2) / 5;
            pal[6] = 0;
            pal[7] = 255;
        }
        uint64_t bits = 0;
        uint32_t total = 0;
        for (int i = 0; i < 16; ++i)
        {
            int best_k = 0;
            int best_d = 1 << 20;
            for (int k = 0; k < 8; ++k)
            {
                int d = int(a[i]) - pal[k];
                int e = d * d;
                if (e < best_d)
                {
                    best_d = e;
                    best_k = k;
                }
            }
            bits |= (static_cast<uint64_t>(best_k) << (i * 3));
            total += static_cast<uint32_t>(best_d);
        }
        bits_out = bits;
        return total;
    };

    uint8_t best_a0 = max_a, best_a1 = min_a;
    uint64_t best_bits = 0;
    uint32_t best_err = eval_alpha(best_a0, best_a1, best_bits);

    if (has_extremes && min_nz <= max_nf)
    {
        uint64_t bits6 = 0;
        uint32_t err6 = eval_alpha(min_nz, max_nf, bits6);
        if (err6 < best_err)
        {
            best_a0 = min_nz;
            best_a1 = max_nf;
            best_bits = bits6;
            best_err = err6;
        }
    }

    out[0] = best_a0;
    out[1] = best_a1;
    for (int i = 0; i < 6; ++i)
        out[2 + i] = static_cast<uint8_t>((best_bits >> (i * 8)) & 0xff);
}

void CompressMipRgba(const uint8_t *rgba, uint32_t w, uint32_t h, bool use_dxt5, bool dither,
                     std::vector<uint8_t> &out)
{
    const uint32_t bx_count = (w + 3) / 4;
    const uint32_t by_count = (h + 3) / 4;
    const size_t block_bytes = use_dxt5 ? 16 : 8;
    const size_t offset = out.size();
    out.resize(offset + size_t(bx_count) * by_count * block_bytes);

    uint8_t block[64];
    for (uint32_t by = 0; by < by_count; ++by)
    {
        for (uint32_t bx = 0; bx < bx_count; ++bx)
        {
            for (uint32_t py = 0; py < 4; ++py)
            {
                const uint32_t sy = std::min(by * 4 + py, h - 1);
                for (uint32_t px = 0; px < 4; ++px)
                {
                    const uint32_t sx = std::min(bx * 4 + px, w - 1);
                    const uint8_t *src = rgba + (size_t(sy) * w + sx) * 4;
                    uint8_t *dst = block + (py * 4 + px) * 4;
                    dst[0] = src[0];
                    dst[1] = src[1];
                    dst[2] = src[2];
                    dst[3] = src[3];
                }
            }
            uint8_t *dst_blk = out.data() + offset + (size_t(by) * bx_count + bx) * block_bytes;
            if (use_dxt5)
            {
                EncodeDxt5AlphaBlock(block, dst_blk);
                EncodeDxt1ColorBlock(block, dst_blk + 8, dither);
            }
            else
            {
                EncodeDxt1ColorBlock(block, dst_blk, dither);
            }
        }
    }
}

void DecodeUncompressedMipToRgba(uint32_t fmt, const uint8_t *src, uint32_t w, uint32_t h,
                                 std::vector<uint8_t> &rgba, uint8_t &min_alpha)
{
    const size_t count = size_t(w) * h;
    rgba.resize(count * 4);
    for (size_t i = 0; i < count; ++i)
    {
        uint8_t r = 0, g = 0, b = 0, a = 255;
        if (fmt == kTxfA8R8G8B8 || fmt == kTxfX8R8G8B8)
        {
            const uint8_t *p = src + i * 4;
            b = p[0];
            g = p[1];
            r = p[2];
            a = (fmt == kTxfA8R8G8B8) ? p[3] : 255;
        }
        else if (fmt == kTxfR5G6B5)
        {
            uint16_t v = static_cast<uint16_t>(src[i * 2] | (src[i * 2 + 1] << 8));
            int ir, ig, ib;
            UnpackRgb565(v, ir, ig, ib);
            r = static_cast<uint8_t>(ir);
            g = static_cast<uint8_t>(ig);
            b = static_cast<uint8_t>(ib);
            a = 255;
        }
        else if (fmt == kTxfA1R5G5B5)
        {
            uint16_t v = static_cast<uint16_t>(src[i * 2] | (src[i * 2 + 1] << 8));
            r = static_cast<uint8_t>(((v >> 10) & 31) * 255 / 31);
            g = static_cast<uint8_t>(((v >> 5) & 31) * 255 / 31);
            b = static_cast<uint8_t>((v & 31) * 255 / 31);
            a = (v & 0x8000u) ? 255 : 0;
        }
        else if (fmt == kTxfA4R4G4B4)
        {
            uint16_t v = static_cast<uint16_t>(src[i * 2] | (src[i * 2 + 1] << 8));
            r = static_cast<uint8_t>(((v >> 8) & 15) * 17);
            g = static_cast<uint8_t>(((v >> 4) & 15) * 17);
            b = static_cast<uint8_t>((v & 15) * 17);
            a = static_cast<uint8_t>(((v >> 12) & 15) * 17);
        }
        rgba[i * 4 + 0] = r;
        rgba[i * 4 + 1] = g;
        rgba[i * 4 + 2] = b;
        rgba[i * 4 + 3] = a;
        if (a < min_alpha)
            min_alpha = a;
    }
}

void DownsampleRgba2x(const std::vector<uint8_t> &src, uint32_t sw, uint32_t sh,
                      std::vector<uint8_t> &dst, uint32_t &dw, uint32_t &dh)
{
    dw = std::max(1u, sw / 2);
    dh = std::max(1u, sh / 2);
    dst.resize(size_t(dw) * dh * 4);
    for (uint32_t y = 0; y < dh; ++y)
    {
        uint32_t y0 = std::min(y * 2, sh - 1);
        uint32_t y1 = std::min(y * 2 + 1, sh - 1);
        for (uint32_t x = 0; x < dw; ++x)
        {
            uint32_t x0 = std::min(x * 2, sw - 1);
            uint32_t x1 = std::min(x * 2 + 1, sw - 1);
            const uint8_t *p[4] = {
                src.data() + (size_t(y0) * sw + x0) * 4,
                src.data() + (size_t(y0) * sw + x1) * 4,
                src.data() + (size_t(y1) * sw + x0) * 4,
                src.data() + (size_t(y1) * sw + x1) * 4,
            };
            int sum_a = p[0][3] + p[1][3] + p[2][3] + p[3][3];
            uint8_t *q = dst.data() + (size_t(y) * dw + x) * 4;
            if (sum_a > 0)
            {
                int r = 0, g = 0, b = 0;
                for (int k = 0; k < 4; ++k)
                {
                    r += int(p[k][0]) * p[k][3];
                    g += int(p[k][1]) * p[k][3];
                    b += int(p[k][2]) * p[k][3];
                }
                q[0] = ClampU8((r + sum_a / 2) / sum_a);
                q[1] = ClampU8((g + sum_a / 2) / sum_a);
                q[2] = ClampU8((b + sum_a / 2) / sum_a);
                q[3] = ClampU8((sum_a + 2) / 4);
            }
            else
            {
                q[0] = static_cast<uint8_t>((p[0][0] + p[1][0] + p[2][0] + p[3][0] + 2) / 4);
                q[1] = static_cast<uint8_t>((p[0][1] + p[1][1] + p[2][1] + p[3][1] + 2) / 4);
                q[2] = static_cast<uint8_t>((p[0][2] + p[1][2] + p[2][2] + p[3][2] + 2) / 4);
                q[3] = 0;
            }
        }
    }
}

bool WriteAtomicFile(const std::filesystem::path &dst, const TxHeader &hdr, const std::vector<uint8_t> &payload)
{
    std::error_code ec;
    std::filesystem::create_directories(dst.parent_path(), ec);
    const auto tmp = dst.parent_path() / (dst.filename().string() + ".tmp." + std::to_string(std::hash<std::thread::id>{}(std::this_thread::get_id())));
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
        return false;
    out.write(reinterpret_cast<const char *>(&hdr), sizeof(hdr));
    out.write(reinterpret_cast<const char *>(payload.data()), static_cast<std::streamsize>(payload.size()));
    out.flush();
    if (!out)
    {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    out.close();
    std::filesystem::rename(tmp, dst, ec);
    if (ec)
    {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

bool CompressTxFile(const std::filesystem::path &src, const std::filesystem::path &dst, bool dither,
                    uint64_t &bytes_in, uint64_t &bytes_out)
{
    std::ifstream in(src, std::ios::binary | std::ios::ate);
    if (!in)
        return false;
    const auto file_size = static_cast<uint64_t>(in.tellg());
    if (file_size < sizeof(TxHeader))
        return false;
    in.seekg(0);
    std::vector<uint8_t> raw(file_size);
    if (!in.read(reinterpret_cast<char *>(raw.data()), static_cast<std::streamsize>(file_size)))
        return false;

    TxHeader hdr{};
    std::memcpy(&hdr, raw.data(), sizeof(hdr));
    if (hdr.flags != kTxFlagsNone || hdr.width <= 0 || hdr.height <= 0 || hdr.nmips <= 0)
        return false;
    if (hdr.format != kTxfA8R8G8B8 && hdr.format != kTxfX8R8G8B8 && hdr.format != kTxfR5G6B5 &&
        hdr.format != kTxfA1R5G5B5 && hdr.format != kTxfA4R4G4B4)
        return false;
    if ((hdr.width % 4) != 0 || (hdr.height % 4) != 0)
        return false;

    const uint32_t w0 = static_cast<uint32_t>(hdr.width);
    const uint32_t h0 = static_cast<uint32_t>(hdr.height);
    const uint32_t nmips = std::min(static_cast<uint32_t>(hdr.nmips), MaxMipCount(w0, h0));

    // Decode all available mips and detect alpha
    std::vector<std::vector<uint8_t>> mips;
    mips.reserve(nmips);
    uint8_t min_alpha = 255;
    uint64_t offset = sizeof(TxHeader);
    uint32_t mw = w0, mh = h0;
    for (uint32_t m = 0; m < nmips; ++m)
    {
        const uint32_t sz = MipSize(hdr.format, mw, mh);
        if (sz == 0 || offset + sz > file_size)
            return false;
        std::vector<uint8_t> rgba;
        DecodeUncompressedMipToRgba(hdr.format, raw.data() + offset, mw, mh, rgba, min_alpha);
        mips.push_back(std::move(rgba));
        offset += sz;
        mw = std::max(1u, mw / 2);
        mh = std::max(1u, mh / 2);
    }

    const bool use_dxt5 = (min_alpha < 254);
    const uint32_t out_fmt = use_dxt5 ? kTxfDxt5 : kTxfDxt1;
    std::vector<uint8_t> payload;
    payload.reserve(file_size / 3);
    mw = w0;
    mh = h0;
    for (uint32_t m = 0; m < nmips; ++m)
    {
        CompressMipRgba(mips[m].data(), mw, mh, use_dxt5, dither && m == 0, payload);
        mw = std::max(1u, mw / 2);
        mh = std::max(1u, mh / 2);
    }

    const uint64_t total_out = sizeof(TxHeader) + payload.size();
    if (total_out >= file_size)
        return false;

    TxHeader out_hdr{};
    out_hdr.flags = kTxFlagsNone;
    out_hdr.width = hdr.width;
    out_hdr.height = hdr.height;
    out_hdr.nmips = static_cast<int32_t>(nmips);
    out_hdr.format = out_fmt;
    out_hdr.mip_size = static_cast<int32_t>(MipSize(out_fmt, w0, h0));

    if (!WriteAtomicFile(dst, out_hdr, payload))
        return false;
    bytes_in = file_size;
    bytes_out = total_out;
    return true;
}

bool CompressTgaFile(const std::filesystem::path &src, const std::filesystem::path &dst, bool dither,
                     uint64_t &bytes_in, uint64_t &bytes_out)
{
    std::error_code ec;
    const uint64_t file_size = std::filesystem::file_size(src, ec);
    if (ec || file_size < 18)
        return false;

    // Skip DDS-in-TGA containers (already GPU compressed)
    {
        std::ifstream chk(src, std::ios::binary);
        char magic[4] = {};
        if (!chk.read(magic, 4) || std::memcmp(magic, "DDS ", 4) == 0)
            return false;
    }

    int iw = 0, ih = 0, ch = 0;
    unsigned char *pixels = stbi_load(src.c_str(), &iw, &ih, &ch, 4);
    if (!pixels)
        return false;
    if (iw <= 0 || ih <= 0 || (iw % 4) != 0 || (ih % 4) != 0)
    {
        stbi_image_free(pixels);
        return false;
    }
    const uint32_t w0 = static_cast<uint32_t>(iw);
    const uint32_t h0 = static_cast<uint32_t>(ih);
    std::vector<uint8_t> cur(pixels, pixels + size_t(w0) * h0 * 4);
    stbi_image_free(pixels);

    uint8_t min_alpha = 255;
    for (size_t i = 3; i < cur.size(); i += 4)
        min_alpha = std::min(min_alpha, cur[i]);

    const bool use_dxt5 = (min_alpha < 254);
    const uint32_t out_fmt = use_dxt5 ? kTxfDxt5 : kTxfDxt1;
    const bool pot = IsPowerOfTwo(w0) && IsPowerOfTwo(h0);
    const uint32_t nmips = pot ? MaxMipCount(w0, h0) : 1u;

    std::vector<uint8_t> payload;
    uint32_t mw = w0, mh = h0;
    for (uint32_t m = 0; m < nmips; ++m)
    {
        CompressMipRgba(cur.data(), mw, mh, use_dxt5, dither && m == 0, payload);
        if (m + 1 < nmips)
        {
            std::vector<uint8_t> next;
            uint32_t nw = 0, nh = 0;
            DownsampleRgba2x(cur, mw, mh, next, nw, nh);
            cur = std::move(next);
            mw = nw;
            mh = nh;
        }
    }

    const uint64_t total_out = sizeof(TxHeader) + payload.size();
    if (total_out >= file_size)
        return false;

    TxHeader out_hdr{};
    out_hdr.flags = kTxFlagsNone;
    out_hdr.width = static_cast<int32_t>(w0);
    out_hdr.height = static_cast<int32_t>(h0);
    out_hdr.nmips = static_cast<int32_t>(nmips);
    out_hdr.format = out_fmt;
    out_hdr.mip_size = static_cast<int32_t>(MipSize(out_fmt, w0, h0));

    if (!WriteAtomicFile(dst, out_hdr, payload))
        return false;
    bytes_in = file_size;
    bytes_out = total_out;
    return true;
}

struct Task
{
    std::string src;
    std::string dst;
    bool dither = false;
};

} // namespace

int main(int argc, char **argv)
{
    int jobs = static_cast<int>(std::thread::hardware_concurrency());
    if (jobs < 1)
        jobs = 4;
    std::string batch_path;

    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "--jobs" && i + 1 < argc)
        {
            jobs = std::max(1, std::atoi(argv[++i]));
        }
        else if (arg == "--batch" && i + 1 < argc)
        {
            batch_path = argv[++i];
        }
        else
        {
            std::cerr << "Usage: compress-tx --jobs N --batch <tasks.tsv>\n";
            return 2;
        }
    }

    if (batch_path.empty())
    {
        std::cerr << "Missing --batch\n";
        return 2;
    }

    std::ifstream in(batch_path);
    if (!in)
    {
        std::cerr << "Cannot open batch file: " << batch_path << "\n";
        return 1;
    }

    std::vector<Task> tasks;
    std::string line;
    while (std::getline(in, line))
    {
        if (line.empty())
            continue;
        auto t1 = line.find('\t');
        auto t2 = (t1 == std::string::npos) ? std::string::npos : line.find('\t', t1 + 1);
        if (t1 == std::string::npos || t2 == std::string::npos)
            continue;
        Task task;
        task.src = line.substr(0, t1);
        task.dst = line.substr(t1 + 1, t2 - t1 - 1);
        task.dither = (line.substr(t2 + 1) == "1");
        tasks.push_back(std::move(task));
    }

    std::atomic<size_t> next_idx{0};
    std::atomic<uint64_t> ok_count{0};
    std::atomic<uint64_t> fail_count{0};
    std::atomic<uint64_t> total_in{0};
    std::atomic<uint64_t> total_out{0};

    auto worker = [&]() {
        for (;;)
        {
            const size_t idx = next_idx.fetch_add(1);
            if (idx >= tasks.size())
                break;
            const auto &t = tasks[idx];
            const std::filesystem::path src(t.src);
            const std::filesystem::path dst(t.dst);
            uint64_t bi = 0, bo = 0;
            bool ok = false;
            auto ext = src.extension().string();
            for (char &c : ext)
                c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            if (ext == ".tx")
                ok = CompressTxFile(src, dst, t.dither, bi, bo);
            else if (ext == ".tga")
                ok = CompressTgaFile(src, dst, t.dither, bi, bo);

            if (ok)
            {
                ok_count.fetch_add(1);
                total_in.fetch_add(bi);
                total_out.fetch_add(bo);
            }
            else
            {
                fail_count.fetch_add(1);
            }
        }
    };

    const int nthreads = std::min(jobs, static_cast<int>(std::max<size_t>(1, tasks.size())));
    std::vector<std::thread> pool;
    pool.reserve(nthreads);
    for (int i = 0; i < nthreads; ++i)
        pool.emplace_back(worker);
    for (auto &th : pool)
        th.join();

    std::cout << "compressed=" << ok_count.load()
              << " skipped=" << fail_count.load()
              << " bytes_in=" << total_in.load()
              << " bytes_out=" << total_out.load() << "\n";
    return 0;
}
