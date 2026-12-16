#import <Accelerate/Accelerate.h>
#import <CoreGraphics/CoreGraphics.h>
#import <Foundation/Foundation.h>
#import <ImageIO/ImageIO.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

struct ImageRGBA {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> pixels; // RGBA8, unpremultiplied
};

std::vector<uint8_t> readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("Cannot open file: " + path);
    const auto sz = static_cast<size_t>(in.tellg());
    std::vector<uint8_t> buf(sz);
    in.seekg(0);
    if (sz && !in.read(reinterpret_cast<char *>(buf.data()), static_cast<std::streamsize>(sz)))
        throw std::runtime_error("Cannot read file: " + path);
    return buf;
}

void writeFile(const std::string &path, const void *data, size_t size) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out || (size && !out.write(reinterpret_cast<const char *>(data), static_cast<std::streamsize>(size))))
        throw std::runtime_error("Cannot write file: " + path);
}

ImageRGBA loadPNG(const std::string &path, bool requireOpaque) {
    NSString *nsPath = [NSString stringWithUTF8String:path.c_str()];
    NSURL *url = [NSURL fileURLWithPath:nsPath];
    CGImageSourceRef src = CGImageSourceCreateWithURL((__bridge CFURLRef)url, nullptr);
    if (!src) throw std::runtime_error("CGImageSourceCreateWithURL failed: " + path);
    CGImageRef cg = CGImageSourceCreateImageAtIndex(src, 0, nullptr);
    CFRelease(src);
    if (!cg) throw std::runtime_error("CGImageSourceCreateImageAtIndex failed: " + path);

    const int w = static_cast<int>(CGImageGetWidth(cg));
    const int h = static_cast<int>(CGImageGetHeight(cg));
    ImageRGBA out{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 0)};

    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(out.pixels.data(), w, h, 8, static_cast<size_t>(w) * 4,
                                             cs, kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGColorSpaceRelease(cs);
    if (!ctx) {
        CGImageRelease(cg);
        throw std::runtime_error("CGBitmapContextCreate failed");
    }
    CGContextSetBlendMode(ctx, kCGBlendModeCopy);
    CGContextDrawImage(ctx, CGRectMake(0, 0, w, h), cg);
    CGContextRelease(ctx);
    CGImageRelease(cg);

    for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
        const uint8_t a = out.pixels[i * 4 + 3];
        if (requireOpaque && a != 255)
            throw std::runtime_error("PNG must be opaque: " + path);
        if (a > 0 && a < 255) {
            out.pixels[i * 4 + 0] = static_cast<uint8_t>(std::min(255, (out.pixels[i * 4 + 0] * 255 + a / 2) / a));
            out.pixels[i * 4 + 1] = static_cast<uint8_t>(std::min(255, (out.pixels[i * 4 + 1] * 255 + a / 2) / a));
            out.pixels[i * 4 + 2] = static_cast<uint8_t>(std::min(255, (out.pixels[i * 4 + 2] * 255 + a / 2) / a));
        }
    }
    return out;
}

void savePNG(const std::string &path, const ImageRGBA &img) {
    std::vector<uint8_t> premul(img.pixels.size());
    for (size_t i = 0, n = static_cast<size_t>(img.width) * img.height; i < n; ++i) {
        const uint32_t a = img.pixels[i * 4 + 3];
        premul[i * 4 + 0] = static_cast<uint8_t>((img.pixels[i * 4 + 0] * a + 127) / 255);
        premul[i * 4 + 1] = static_cast<uint8_t>((img.pixels[i * 4 + 1] * a + 127) / 255);
        premul[i * 4 + 2] = static_cast<uint8_t>((img.pixels[i * 4 + 2] * a + 127) / 255);
        premul[i * 4 + 3] = static_cast<uint8_t>(a);
    }
    CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    CGContextRef ctx = CGBitmapContextCreate(premul.data(), img.width, img.height, 8,
                                             static_cast<size_t>(img.width) * 4, cs,
                                             kCGImageAlphaPremultipliedLast | kCGBitmapByteOrder32Big);
    CGImageRef cg = CGBitmapContextCreateImage(ctx);
    NSString *nsPath = [NSString stringWithUTF8String:path.c_str()];
    NSURL *url = [NSURL fileURLWithPath:nsPath];
    CGImageDestinationRef dst = CGImageDestinationCreateWithURL((__bridge CFURLRef)url, CFSTR("public.png"), 1, nullptr);
    if (!dst) {
        CGImageRelease(cg);
        CGContextRelease(ctx);
        CGColorSpaceRelease(cs);
        throw std::runtime_error("CGImageDestinationCreateWithURL failed: " + path);
    }
    CGImageDestinationAddImage(dst, cg, nullptr);
    const bool ok = CGImageDestinationFinalize(dst);
    CFRelease(dst);
    CGImageRelease(cg);
    CGContextRelease(ctx);
    CGColorSpaceRelease(cs);
    if (!ok) throw std::runtime_error("CGImageDestinationFinalize failed: " + path);
}

ImageRGBA resizeLanczos(const ImageRGBA &src, int dstW, int dstH) {
    if (src.width == dstW && src.height == dstH) return src;
    ImageRGBA dst{dstW, dstH, std::vector<uint8_t>(static_cast<size_t>(dstW) * dstH * 4)};
    vImage_Buffer sb{const_cast<uint8_t *>(src.pixels.data()),
                     static_cast<vImagePixelCount>(src.height),
                     static_cast<vImagePixelCount>(src.width),
                     static_cast<size_t>(src.width) * 4};
    vImage_Buffer db{dst.pixels.data(),
                     static_cast<vImagePixelCount>(dstH),
                     static_cast<vImagePixelCount>(dstW),
                     static_cast<size_t>(dstW) * 4};
    const vImage_Error err = vImageScale_ARGB8888(&sb, &db, nullptr, kvImageHighQualityResampling);
    if (err != kvImageNoError) throw std::runtime_error("vImageScale_ARGB8888 failed");
    return dst;
}

ImageRGBA decodeTX(const std::string &path) {
    const auto data = readFile(path);
    if (data.size() < 24) throw std::runtime_error("Truncated .tx: " + path);
    uint32_t hdr[6];
    std::memcpy(hdr, data.data(), 24);
    const int w = static_cast<int>(hdr[1]), h = static_cast<int>(hdr[2]);
    const uint32_t fmt = hdr[4], size = hdr[5];
    if (data.size() < 24 + size) throw std::runtime_error("Truncated .tx level 0: " + path);
    const uint8_t *raw = data.data() + 24;
    ImageRGBA out{w, h, std::vector<uint8_t>(static_cast<size_t>(w) * h * 4, 255)};

    if (fmt == 21) { // D3DFMT_A8R8G8B8 (BGRA)
        for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
            out.pixels[i * 4 + 0] = raw[i * 4 + 2];
            out.pixels[i * 4 + 1] = raw[i * 4 + 1];
            out.pixels[i * 4 + 2] = raw[i * 4 + 0];
            out.pixels[i * 4 + 3] = 255;
        }
        return out;
    }
    if (fmt == 25) { // D3DFMT_A4R4G4B4
        for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
            const uint16_t v = static_cast<uint16_t>(raw[i * 2] | (raw[i * 2 + 1] << 8));
            out.pixels[i * 4 + 0] = static_cast<uint8_t>(((v >> 8) & 15) * 17);
            out.pixels[i * 4 + 1] = static_cast<uint8_t>(((v >> 4) & 15) * 17);
            out.pixels[i * 4 + 2] = static_cast<uint8_t>((v & 15) * 17);
            out.pixels[i * 4 + 3] = 255;
        }
        return out;
    }
    if (fmt == 23) { // D3DFMT_R5G6B5
        for (size_t i = 0, n = static_cast<size_t>(w) * h; i < n; ++i) {
            const uint16_t v = static_cast<uint16_t>(raw[i * 2] | (raw[i * 2 + 1] << 8));
            out.pixels[i * 4 + 0] = static_cast<uint8_t>(((v >> 11) & 31) * 255 / 31);
            out.pixels[i * 4 + 1] = static_cast<uint8_t>(((v >> 5) & 63) * 255 / 63);
            out.pixels[i * 4 + 2] = static_cast<uint8_t>((v & 31) * 255 / 31);
            out.pixels[i * 4 + 3] = 255;
        }
        return out;
    }
    const uint32_t dxt1 = 'D' | ('X' << 8) | ('T' << 16) | ('1' << 24);
    const uint32_t dxt5 = 'D' | ('X' << 8) | ('T' << 16) | ('5' << 24);
    if (fmt == dxt1 || fmt == dxt5) {
        const size_t stride = (fmt == dxt1) ? 8 : 16;
        const int bxCount = (w + 3) / 4, byCount = (h + 3) / 4;
        for (int by = 0; by < byCount; ++by) {
            for (int bx = 0; bx < bxCount; ++bx) {
                const uint8_t *blk = raw + (static_cast<size_t>(by) * bxCount + bx) * stride + (fmt == dxt5 ? 8 : 0);
                const uint16_t c0 = static_cast<uint16_t>(blk[0] | (blk[1] << 8));
                const uint16_t c1 = static_cast<uint16_t>(blk[2] | (blk[3] << 8));
                uint32_t bits = static_cast<uint32_t>(blk[4]) | (static_cast<uint32_t>(blk[5]) << 8) |
                                (static_cast<uint32_t>(blk[6]) << 16) | (static_cast<uint32_t>(blk[7]) << 24);
                int r[4], g[4], b[4];
                r[0] = ((c0 >> 11) & 31) * 255 / 31; g[0] = ((c0 >> 5) & 63) * 255 / 63; b[0] = (c0 & 31) * 255 / 31;
                r[1] = ((c1 >> 11) & 31) * 255 / 31; g[1] = ((c1 >> 5) & 63) * 255 / 63; b[1] = (c1 & 31) * 255 / 31;
                if (c0 > c1 || fmt == dxt5) {
                    r[2] = (2 * r[0] + r[1] + 1) / 3; g[2] = (2 * g[0] + g[1] + 1) / 3; b[2] = (2 * b[0] + b[1] + 1) / 3;
                    r[3] = (r[0] + 2 * r[1] + 1) / 3; g[3] = (g[0] + 2 * g[1] + 1) / 3; b[3] = (b[0] + 2 * b[1] + 1) / 3;
                } else {
                    r[2] = (r[0] + r[1]) / 2; g[2] = (g[0] + g[1]) / 2; b[2] = (b[0] + b[1]) / 2;
                    r[3] = g[3] = b[3] = 0;
                }
                for (int py = 0; py < 4; ++py) {
                    for (int px = 0; px < 4; ++px) {
                        const int idx = bits & 3;
                        bits >>= 2;
                        const int x = bx * 4 + px, y = by * 4 + py;
                        if (x < w && y < h) {
                            const size_t dst = (static_cast<size_t>(y) * w + x) * 4;
                            out.pixels[dst + 0] = static_cast<uint8_t>(r[idx]);
                            out.pixels[dst + 1] = static_cast<uint8_t>(g[idx]);
                            out.pixels[dst + 2] = static_cast<uint8_t>(b[idx]);
                            out.pixels[dst + 3] = 255;
                        }
                    }
                }
            }
        }
        return out;
    }
    throw std::runtime_error("Unsupported .tx format in " + path);
}

struct BakedTri {
    int32_t texIndex;
    float x[3], y[3], z[3], u[3], v[3];
};

void sampleBilinearClampTile(const ImageRGBA &img, float u, float v, float offsetU, float offsetV, uint8_t outRGB[3]) {
    const float fx = std::clamp((u - offsetU) * img.width - 0.5f, 0.0f, static_cast<float>(img.width - 1));
    const float fy = std::clamp((v - offsetV) * img.height - 0.5f, 0.0f, static_cast<float>(img.height - 1));
    const int x0 = static_cast<int>(std::floor(fx)), y0 = static_cast<int>(std::floor(fy));
    const int x1 = std::min(img.width - 1, x0 + 1), y1 = std::min(img.height - 1, y0 + 1);
    const float tx = fx - x0, ty = fy - y0;
    const uint8_t *p00 = &img.pixels[(static_cast<size_t>(y0) * img.width + x0) * 4];
    const uint8_t *p10 = &img.pixels[(static_cast<size_t>(y0) * img.width + x1) * 4];
    const uint8_t *p01 = &img.pixels[(static_cast<size_t>(y1) * img.width + x0) * 4];
    const uint8_t *p11 = &img.pixels[(static_cast<size_t>(y1) * img.width + x1) * 4];
    for (int c = 0; c < 3; ++c) {
        const float top = p00[c] * (1.0f - tx) + p10[c] * tx;
        const float bot = p01[c] * (1.0f - tx) + p11[c] * tx;
        outRGB[c] = static_cast<uint8_t>(std::clamp(std::lround(top * (1.0f - ty) + bot * ty), 0L, 255L));
    }
}

std::vector<uint8_t> boxBlur1Pass(const std::vector<uint8_t> &alpha, int size, int radius) {
    // Matches PIL ImageFilter.BoxBlur(radius) (1-pass horizontal + vertical box filter with clamped edges).
    const int win = 2 * radius + 1;
    std::vector<float> tmp(static_cast<size_t>(size) * size);
    std::vector<uint8_t> out(static_cast<size_t>(size) * size);

    for (int y = 0; y < size; ++y) {
        const uint8_t *row = alpha.data() + static_cast<size_t>(y) * size;
        float sum = 0.0f;
        for (int k = -radius; k <= radius; ++k)
            sum += row[std::clamp(k, 0, size - 1)];
        for (int x = 0; x < size; ++x) {
            tmp[static_cast<size_t>(y) * size + x] = sum / win;
            sum += row[std::clamp(x + radius + 1, 0, size - 1)] - row[std::clamp(x - radius, 0, size - 1)];
        }
    }
    for (int x = 0; x < size; ++x) {
        float sum = 0.0f;
        for (int k = -radius; k <= radius; ++k)
            sum += tmp[static_cast<size_t>(std::clamp(k, 0, size - 1)) * size + x];
        for (int y = 0; y < size; ++y) {
            out[static_cast<size_t>(y) * size + x] = static_cast<uint8_t>(std::clamp(std::lround(sum / win), 0L, 255L));
            sum += tmp[static_cast<size_t>(std::clamp(y + radius + 1, 0, size - 1)) * size + x] -
                   tmp[static_cast<size_t>(std::clamp(y - radius, 0, size - 1)) * size + x];
        }
    }
    return out;
}

uint16_t pack565(int r, int g, int b) {
    const int r5 = std::clamp((r * 31 + 127) / 255, 0, 31);
    const int g6 = std::clamp((g * 63 + 127) / 255, 0, 63);
    const int b5 = std::clamp((b * 31 + 127) / 255, 0, 31);
    return static_cast<uint16_t>((r5 << 11) | (g6 << 5) | b5);
}

void unpack565(uint16_t c, int &r, int &g, int &b) {
    r = ((c >> 11) & 31) * 255 / 31;
    g = ((c >> 5) & 63) * 255 / 63;
    b = (c & 31) * 255 / 31;
}

void encodeDXT1Block(const uint8_t block[16][3], uint8_t out[8]) {
    // Principal-axis + bounding-box endpoint fit in RGB space; strictly opaque 4-color BC1 mode.
    float mean[3] = {0.f, 0.f, 0.f};
    int minC[3] = {255, 255, 255}, maxC[3] = {0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        for (int c = 0; c < 3; ++c) {
            mean[c] += block[i][c];
            minC[c] = std::min<int>(minC[c], block[i][c]);
            maxC[c] = std::max<int>(maxC[c], block[i][c]);
        }
    }
    mean[0] *= 1.f / 16.f; mean[1] *= 1.f / 16.f; mean[2] *= 1.f / 16.f;

    float cov[6] = {0, 0, 0, 0, 0, 0};
    for (int i = 0; i < 16; ++i) {
        const float dr = block[i][0] - mean[0];
        const float dg = block[i][1] - mean[1];
        const float db = block[i][2] - mean[2];
        cov[0] += dr * dr; cov[1] += dr * dg; cov[2] += dr * db;
        cov[3] += dg * dg; cov[4] += dg * db; cov[5] += db * db;
    }
    float axis[3] = {float(maxC[0] - minC[0]), float(maxC[1] - minC[1]), float(maxC[2] - minC[2])};
    for (int it = 0; it < 6; ++it) {
        const float nx = cov[0] * axis[0] + cov[1] * axis[1] + cov[2] * axis[2];
        const float ny = cov[1] * axis[0] + cov[3] * axis[1] + cov[4] * axis[2];
        const float nz = cov[2] * axis[0] + cov[4] * axis[1] + cov[5] * axis[2];
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len < 1e-5f) break;
        axis[0] = nx / len; axis[1] = ny / len; axis[2] = nz / len;
    }
    uint16_t c0, c1;
    if (axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2] < 1e-5f) {
        c0 = pack565(int(std::lround(mean[0])), int(std::lround(mean[1])), int(std::lround(mean[2])));
        c1 = c0;
    } else {
        float lo = 1e9f, hi = -1e9f;
        int iLo = 0, iHi = 0;
        for (int i = 0; i < 16; ++i) {
            const float p = (block[i][0] - mean[0]) * axis[0] +
                            (block[i][1] - mean[1]) * axis[1] +
                            (block[i][2] - mean[2]) * axis[2];
            if (p < lo) { lo = p; iLo = i; }
            if (p > hi) { hi = p; iHi = i; }
        }
        // Inset slightly (1/16) to improve RMS error across 4-point ramp
        const float inset = (hi - lo) * (1.f / 16.f);
        lo += inset; hi -= inset;
        c0 = pack565(int(std::lround(mean[0] + axis[0] * hi)),
                     int(std::lround(mean[1] + axis[1] * hi)),
                     int(std::lround(mean[2] + axis[2] * hi)));
        c1 = pack565(int(std::lround(mean[0] + axis[0] * lo)),
                     int(std::lround(mean[1] + axis[1] * lo)),
                     int(std::lround(mean[2] + axis[2] * lo)));
        if (c0 == c1) {
            c0 = pack565(block[iHi][0], block[iHi][1], block[iHi][2]);
            c1 = pack565(block[iLo][0], block[iLo][1], block[iLo][2]);
        }
    }

    if (c0 == c1) {
        // Uniform block: index 0 selects c0 directly (strictly opaque even in 3-color mode!).
        out[0] = uint8_t(c0 & 255); out[1] = uint8_t(c0 >> 8);
        out[2] = uint8_t(c1 & 255); out[3] = uint8_t(c1 >> 8);
        out[4] = out[5] = out[6] = out[7] = 0;
        return;
    }
    if (c0 < c1) std::swap(c0, c1); // Guarantee c0 > c1 -> opaque 4-color mode!

    int pal[4][3];
    unpack565(c0, pal[0][0], pal[0][1], pal[0][2]);
    unpack565(c1, pal[1][0], pal[1][1], pal[1][2]);
    for (int c = 0; c < 3; ++c) {
        pal[2][c] = (2 * pal[0][c] + pal[1][c] + 1) / 3;
        pal[3][c] = (pal[0][c] + 2 * pal[1][c] + 1) / 3;
    }

    uint32_t indices = 0;
    for (int i = 0; i < 16; ++i) {
        int best = 0, bestErr = 1 << 30;
        for (int k = 0; k < 4; ++k) {
            const int dr = int(block[i][0]) - pal[k][0];
            const int dg = int(block[i][1]) - pal[k][1];
            const int db = int(block[i][2]) - pal[k][2];
            const int err = dr * dr * 3 + dg * dg * 6 + db * db;
            if (err < bestErr) { bestErr = err; best = k; }
        }
        indices |= (uint32_t(best) << (i * 2));
    }
    out[0] = uint8_t(c0 & 255); out[1] = uint8_t(c0 >> 8);
    out[2] = uint8_t(c1 & 255); out[3] = uint8_t(c1 >> 8);
    out[4] = uint8_t(indices & 255);
    out[5] = uint8_t((indices >> 8) & 255);
    out[6] = uint8_t((indices >> 16) & 255);
    out[7] = uint8_t((indices >> 24) & 255);
}

std::vector<uint8_t> encodeDXT1Level(const ImageRGBA &img) {
    const int bxCount = (img.width + 3) / 4;
    const int byCount = (img.height + 3) / 4;
    std::vector<uint8_t> payload(static_cast<size_t>(bxCount) * byCount * 8);
    for (int by = 0; by < byCount; ++by) {
        for (int bx = 0; bx < bxCount; ++bx) {
            uint8_t block[16][3];
            for (int py = 0; py < 4; ++py) {
                const int y = std::min(img.height - 1, by * 4 + py);
                for (int px = 0; px < 4; ++px) {
                    const int x = std::min(img.width - 1, bx * 4 + px);
                    const uint8_t *src = &img.pixels[(static_cast<size_t>(y) * img.width + x) * 4];
                    block[py * 4 + px][0] = src[0];
                    block[py * 4 + px][1] = src[1];
                    block[py * 4 + px][2] = src[2];
                }
            }
            encodeDXT1Block(block, payload.data() + (static_cast<size_t>(by) * bxCount + bx) * 8);
        }
    }
    return payload;
}

ImageRGBA rasterizeBake(const std::string &bakeBinPath, float x0, float z0, float side, int size,
                        const std::string &albedoSourcePng, int &outFaces) {
    const auto buf = readFile(bakeBinPath);
    size_t pos = 0;
    auto readU32 = [&]() {
        if (pos + 4 > buf.size()) throw std::runtime_error("Truncated bake input");
        uint32_t v; std::memcpy(&v, buf.data() + pos, 4); pos += 4; return v;
    };
    const uint32_t texCount = readU32();
    std::vector<ImageRGBA> textures(texCount);
    for (uint32_t i = 0; i < texCount; ++i) {
        const uint32_t len = readU32();
        if (pos + len > buf.size()) throw std::runtime_error("Truncated texture path");
        std::string p(reinterpret_cast<const char *>(buf.data() + pos), len);
        pos += len;
        textures[i] = decodeTX(p);
    }
    const uint32_t triCount = readU32();
    if (pos + static_cast<size_t>(triCount) * sizeof(BakedTri) != buf.size())
        throw std::runtime_error("Unexpected bake triangle stream size");
    const auto *tris = reinterpret_cast<const BakedTri *>(buf.data() + pos);

    ImageRGBA result{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4, 0)};
    int faces = 0;
    for (uint32_t ti = 0; ti < triCount; ++ti) {
        const BakedTri &t = tris[ti];
        if (std::max({t.y[0], t.y[1], t.y[2]}) < 0.0f) continue;
        float px[3], py[3];
        for (int k = 0; k < 3; ++k) {
            px[k] = (t.x[k] - x0) / side * size;
            py[k] = (z0 + side - t.z[k]) / side * size;
        }
        const int left = std::max(0, static_cast<int>(std::floor(std::min({px[0], px[1], px[2]}))));
        const int top = std::max(0, static_cast<int>(std::floor(std::min({py[0], py[1], py[2]}))));
        const int right = std::min(size, static_cast<int>(std::ceil(std::max({px[0], px[1], px[2]}))));
        const int bottom = std::min(size, static_cast<int>(std::ceil(std::max({py[0], py[1], py[2]}))));
        if (right <= left || bottom <= top) continue;

        const float det = (px[1] - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (py[1] - py[0]);
        if (std::abs(det) < 1e-8f) continue;
        const float invDet = 1.0f / det;

        const float offU = std::floor(std::min({t.u[0], t.u[1], t.u[2]}));
        const float offV = std::floor(std::min({t.v[0], t.v[1], t.v[2]}));
        const ImageRGBA &tex = textures.at(static_cast<size_t>(t.texIndex));

        for (int y = top; y < bottom; ++y) {
            const float sy = y + 0.5f;
            for (int x = left; x < right; ++x) {
                const float sx = x + 0.5f;
                const float w1 = ((sx - px[0]) * (py[2] - py[0]) - (px[2] - px[0]) * (sy - py[0])) * invDet;
                const float w2 = ((px[1] - px[0]) * (sy - py[0]) - (sx - px[0]) * (py[1] - py[0])) * invDet;
                const float w0 = 1.0f - w1 - w2;
                if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
                const float u = w0 * t.u[0] + w1 * t.u[1] + w2 * t.u[2];
                const float v = w0 * t.v[0] + w1 * t.v[1] + w2 * t.v[2];
                uint8_t rgb[3];
                sampleBilinearClampTile(tex, u, v, offU, offV, rgb);
                uint8_t *dst = &result.pixels[(static_cast<size_t>(y) * size + x) * 4];
                dst[0] = rgb[0]; dst[1] = rgb[1]; dst[2] = rgb[2]; dst[3] = 255;
            }
        }
        ++faces;
    }
    savePNG(albedoSourcePng, result);
    outFaces = faces;
    return result;
}

} // namespace

int main(int argc, char **argv) {
    @autoreleasepool {
        try {
            if (argc < 2) throw std::runtime_error("Usage: sea_chart_albedo_native <bake|material> ...");
            const std::string mode = argv[1];
            if (mode == "bake") {
                if (argc != 8) throw std::runtime_error("bake args: bakeBin x0 z0 side albedoSourcePng facesOutPath");
                int faces = 0;
                rasterizeBake(argv[2], std::stof(argv[3]), std::stof(argv[4]), std::stof(argv[5]),
                              4096, argv[6], faces);
                const std::string s = std::to_string(faces);
                writeFile(argv[7], s.data(), s.size());
                return 0;
            }
            if (mode == "material") {
                if (argc != 14)
                    throw std::runtime_error("material args: basePng nwPng nePng swPng sePng bakeBin x0 z0 side albedoSourcePng facesOut txOut");
                // Validate basePng is opaque
                (void)loadPNG(argv[2], true);
                const int size = 4096;
                const int span = static_cast<int>(std::lround(1728.0 / 3200.0 * size)); // 2212
                const int offset = size - span;                                         // 1884
                const int overlap = span - offset;                                      // 328

                const ImageRGBA nw = resizeLanczos(loadPNG(argv[3], true), span, span);
                const ImageRGBA ne = resizeLanczos(loadPNG(argv[4], true), span, span);
                const ImageRGBA sw = resizeLanczos(loadPNG(argv[5], true), span, span);
                const ImageRGBA se = resizeLanczos(loadPNG(argv[6], true), span, span);

                std::vector<uint8_t> ramp(span, 255);
                for (int i = 0; i < overlap; ++i) {
                    const double t = static_cast<double>(i) / overlap;
                    ramp[i] = static_cast<uint8_t>(std::lround(255.0 * t * t * (3.0 - 2.0 * t)));
                }

                auto composeHalf = [&](const ImageRGBA &west, const ImageRGBA &east) {
                    ImageRGBA half{size, span, std::vector<uint8_t>(static_cast<size_t>(size) * span * 4, 255)};
                    for (int y = 0; y < span; ++y) {
                        std::memcpy(&half.pixels[static_cast<size_t>(y) * size * 4],
                                    &west.pixels[static_cast<size_t>(y) * span * 4],
                                    static_cast<size_t>(span) * 4);
                        for (int x = 0; x < span; ++x) {
                            const uint32_t a = ramp[x];
                            uint8_t *dst = &half.pixels[(static_cast<size_t>(y) * size + (offset + x)) * 4];
                            const uint8_t *src = &east.pixels[(static_cast<size_t>(y) * span + x) * 4];
                            for (int c = 0; c < 3; ++c)
                                dst[c] = static_cast<uint8_t>((dst[c] * (255 - a) + src[c] * a + 127) / 255);
                            dst[3] = 255;
                        }
                    }
                    return half;
                };

                const ImageRGBA north = composeHalf(nw, ne);
                const ImageRGBA south = composeHalf(sw, se);

                ImageRGBA image{size, size, std::vector<uint8_t>(static_cast<size_t>(size) * size * 4, 255)};
                std::memcpy(image.pixels.data(), north.pixels.data(), north.pixels.size());
                for (int y = 0; y < span; ++y) {
                    const uint32_t a = ramp[y];
                    uint8_t *dstRow = &image.pixels[static_cast<size_t>(offset + y) * size * 4];
                    const uint8_t *srcRow = &south.pixels[static_cast<size_t>(y) * size * 4];
                    for (int x = 0; x < size; ++x) {
                        for (int c = 0; c < 3; ++c)
                            dstRow[x * 4 + c] = static_cast<uint8_t>((dstRow[x * 4 + c] * (255 - a) + srcRow[x * 4 + c] * a + 127) / 255);
                        dstRow[x * 4 + 3] = 255;
                    }
                }

                const float fx0 = std::stof(argv[8]), fz0 = std::stof(argv[9]), fside = std::stof(argv[10]);
                auto smoothBoxWeight = [](float mx, float mz, float xLo, float xHi, float zLo, float zHi, float feather) {
                    const float dx = std::max({xLo - mx, mx - xHi, 0.0f});
                    const float dz = std::max({zLo - mz, mz - zHi, 0.0f});
                    const float d = std::hypot(dx, dz);
                    if (d >= feather) return 0.0f;
                    const float t = 1.0f - d / feather;
                    return t * t * (3.0f - 2.0f * t);
                };

                int faces = 0;
                const ImageRGBA original = rasterizeBake(argv[7], fx0, fz0, fside, size, argv[11], faces);
                const std::string facesStr = std::to_string(faces);
                writeFile(argv[12], facesStr.data(), facesStr.size());

                std::vector<uint8_t> origAlpha(static_cast<size_t>(size) * size);
                for (size_t i = 0, n = origAlpha.size(); i < n; ++i)
                    origAlpha[i] = original.pixels[i * 4 + 3];
                const auto blurred = boxBlur1Pass(origAlpha, size, 96);

                for (int y = 0; y < size; ++y) {
                    const float mz = fz0 + fside - (y + 0.5f) / size * fside;
                    for (int x = 0; x < size; ++x) {
                        const size_t i = static_cast<size_t>(y) * size + x;
                        const float mx = fx0 + (x + 0.5f) / size * fside;
                        const int mapped = std::clamp(static_cast<int>(std::lround((int(blurred[i]) - 192) * 255.0 / 63.0)), 0, 255);
                        uint32_t cov = (static_cast<uint32_t>(mapped) * origAlpha[i] + 127) / 255;
                        if (cov > 0) {
                            const float sup = smoothBoxWeight(mx, mz, -520.0f, 860.0f, -1260.0f, -800.0f, 45.0f);
                            if (sup > 0.0f)
                                cov = static_cast<uint32_t>(std::lround(cov * (1.0f - sup)));
                        }
                        if (cov > 0) {
                            for (int c = 0; c < 3; ++c)
                                image.pixels[i * 4 + c] = static_cast<uint8_t>(
                                    (image.pixels[i * 4 + c] * (255 - cov) + original.pixels[i * 4 + c] * cov + 127) / 255);
                        }
                        const float zone = smoothBoxWeight(mx, mz, -60.0f, 380.0f, -1380.0f, -850.0f, 35.0f);
                        if (zone > 0.0f) {
                            const int r = image.pixels[i * 4 + 0];
                            const int g = image.pixels[i * 4 + 1];
                            const int b = image.pixels[i * 4 + 2];
                            const int excess = std::min(g - r, b - r + 6);
                            if (excess > 6) {
                                const float w = zone * std::min(1.0f, (excess - 6) / 22.0f);
                                const float lum = 0.299f * r + 0.587f * g + 0.114f * b;
                                const float tr = std::clamp(lum * 0.62f, 28.0f, 125.0f);
                                const float tg = std::clamp(lum * 0.78f, 38.0f, 148.0f);
                                const float tb = std::clamp(lum * 0.38f, 18.0f, 74.0f);
                                image.pixels[i * 4 + 0] = static_cast<uint8_t>(std::clamp(std::lround(r * (1.0f - w) + tr * w), 0L, 255L));
                                image.pixels[i * 4 + 1] = static_cast<uint8_t>(std::clamp(std::lround(g * (1.0f - w) + tg * w), 0L, 255L));
                                image.pixels[i * 4 + 2] = static_cast<uint8_t>(std::clamp(std::lround(b * (1.0f - w) + tb * w), 0L, 255L));
                            }
                        }
                        image.pixels[i * 4 + 3] = 255;
                    }
                }

                std::vector<std::vector<uint8_t>> levels;
                ImageRGBA mip = image;
                while (true) {
                    levels.push_back(encodeDXT1Level(mip));
                    if (mip.width == 1 && mip.height == 1) break;
                    mip = resizeLanczos(mip, std::max(1, mip.width / 2), std::max(1, mip.height / 2));
                }

                const uint32_t dxt1 = 'D' | ('X' << 8) | ('T' << 16) | ('1' << 24);
                const uint32_t hdr[6] = {0, uint32_t(size), uint32_t(size),
                                         uint32_t(levels.size()), dxt1, uint32_t(levels[0].size())};
                size_t total = 24;
                for (const auto &lvl : levels) total += lvl.size();
                std::vector<uint8_t> tx(total);
                std::memcpy(tx.data(), hdr, 24);
                size_t off = 24;
                for (const auto &lvl : levels) {
                    std::memcpy(tx.data() + off, lvl.data(), lvl.size());
                    off += lvl.size();
                }
                writeFile(argv[13], tx.data(), tx.size());
                return 0;
            }
            throw std::runtime_error("Unknown mode: " + mode);
        } catch (const std::exception &e) {
            std::fprintf(stderr, "sea_chart_albedo_native: %s\n", e.what());
            return 1;
        }
    }
}
