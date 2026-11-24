"""Deterministically extend the three stock VANT TX textures in memory."""
from array import array
from functools import lru_cache
from hashlib import sha256
from pathlib import Path
import json
import struct


MANIFEST = Path(__file__).resolve().parents[1] / "src/assets/rigging/vant-mips.json"
PATHS = tuple(f"RESOURCE/Textures/{name}.tga.tx" for name in ("vant", "vanx", "vanz"))
BGRA8, BC3 = 21, 0x35545844
HEADER = struct.Struct("<6I")
BLOCK = struct.Struct("<BB6sHHI")


def mip_size(fmt, width, height):
    return 4 * width * height if fmt == BGRA8 else 16 * ((width + 3) // 4) * ((height + 3) // 4)


def alpha_palette(a, b):
    if a > b:
        return (a, b, *(((7 - i) * a + i * b) // 7 for i in range(1, 7)))
    return (a, b, *(((5 - i) * a + i * b) // 5 for i in range(1, 5)), 0, 255)


def bgr565(c):
    b, g, r = c & 31, (c >> 5) & 63, c >> 11
    return b * 255 // 31, g * 255 // 63, r * 255 // 31


def pack565(bgr):
    b, g, r = bgr
    return ((r * 31 + 127) // 255 << 11) | ((g * 63 + 127) // 255 << 5) | ((b * 31 + 127) // 255)


def color_palette(a, b):
    p, q = bgr565(a), bgr565(b)
    # BC3 always uses four colors, regardless of the endpoint ordering.
    return p, q, tuple((2 * x + y) // 3 for x, y in zip(p, q)), tuple((x + 2 * y) // 3 for x, y in zip(p, q))


def decode_bc3(payload, width, height):
    pixels = bytearray(width * height * 4)
    offset = 0
    for y in range(0, height, 4):
        for x in range(0, width, 4):
            a, b, indices, c, d, colors = BLOCK.unpack_from(payload, offset)
            offset += BLOCK.size
            alpha, color = alpha_palette(a, b), color_palette(c, d)
            mask = int.from_bytes(indices, "little")
            for i in range(16):
                xx, yy = x + i % 4, y + i // 4
                if xx < width and yy < height:
                    at = (yy * width + xx) * 4
                    pixels[at:at + 4] = bytes((*color[(colors >> (2 * i)) & 3], alpha[(mask >> (3 * i)) & 7]))
    return pixels


def encode_block(pixels):
    alphas = [p[3] for p in pixels]
    lo, hi = min(alphas), max(alphas)
    middle = [v for v in alphas if v not in (0, 255)]
    endpoints = [(hi, lo)]
    if middle:
        endpoints.append((min(middle), max(middle)))

    def alpha_fit(pair):
        table = alpha_palette(*pair)
        indices = [min(range(8), key=lambda i: abs(table[i] - v)) for v in alphas]
        errors = [table[i] - v for i, v in zip(indices, alphas)]
        # Penalize systematic opacity drift as well as local quantization.
        score = 16 * sum(e * e for e in errors) + sum(errors) ** 2
        return score, pair, sum(i << (j * 3) for j, i in enumerate(indices))

    _, (a, b), mask = min(map(alpha_fit, endpoints))
    valid = [p[:3] for p in pixels if any(p)] or [(0, 0, 0)]
    luma = lambda c: 18 * c[0] + 183 * c[1] + 55 * c[2]
    c, d = pack565(max(valid, key=luma)), pack565(min(valid, key=luma))
    table = color_palette(c, d)
    colors = sum(min(range(4), key=lambda i: sum((x - y) ** 2 for x, y in zip(table[i], p))) << (j * 2)
                 for j, p in enumerate(pixels))
    return BLOCK.pack(a, b, mask.to_bytes(6, "little"), c, d, colors)


def encode_bc3(pixels, width, height):
    blocks = bytearray()
    for y in range(0, height, 4):
        for x in range(0, width, 4):
            offsets = ((min(height - 1, y + j) * width + min(width - 1, x + i)) * 4
                       for j in range(4) for i in range(4))
            blocks.extend(encode_block([pixels[k:k + 4] for k in offsets]))
    return blocks


def prefiltered_levels(pixels, width, height):
    # Accumulate source alpha and alpha-weighted color without re-quantizing
    # the previous mip. This preserves faint integrated rung opacity instead
    # of promoting any partly covered cells to opaque or bleeding black RGB.
    plane = array("Q", (v for b, g, r, a in zip(*[iter(pixels)] * 4)
                        for v in (b * a, g * a, r * a, a)))
    total = width * height
    while width > 1 or height > 1:
        w, h = max(1, width // 2), max(1, height // 2)
        sums = array("Q")
        level = bytearray(w * h * 4)
        area = total // (w * h)
        for y in range(h):
            for x in range(w):
                block = tuple((yy * width + xx) * 4
                              for yy in range(y * 2, min(y * 2 + 2, height))
                              for xx in range(x * 2, min(x * 2 + 2, width)))
                b, g, r, a = (sum(plane[k + c] for k in block) for c in range(4))
                sums.extend((b, g, r, a))
                if a:
                    offset = (y * w + x) * 4
                    level[offset:offset + 4] = bytes(((b + a // 2) // a, (g + a // 2) // a,
                                                      (r + a // 2) // a, (a + area // 2) // area))
        # One texel of color bleed (alpha remains zero) protects hardware's
        # straight-alpha bilinear taps on either side of a filtered rung.
        bled = bytearray(level)
        for y in range(h):
            for x in range(w):
                i = (y * w + x) * 4
                if not level[i + 3]:
                    adjacent = ((yy * w + xx) * 4
                                for yy in range(max(0, y - 1), min(h, y + 2))
                                for xx in range(max(0, x - 1), min(w, x + 2)))
                    k = max(adjacent, key=lambda p: level[p + 3])
                    if level[k + 3]:
                        bled[i:i + 3] = level[k:k + 3]
        yield w, h, bled
        width, height, plane = w, h, sums


@lru_cache(maxsize=len(PATHS))
def generate(stock):
    flags, width, height, levels, fmt, top_size = HEADER.unpack_from(stock)
    if (flags, width, height, levels) != (0, 512, 256, 1) or fmt not in (BGRA8, BC3):
        raise RuntimeError("Unexpected stock rigging texture")
    if len(stock) != HEADER.size + top_size or top_size != mip_size(fmt, width, height):
        raise RuntimeError("Incomplete stock rigging texture")
    top = stock[HEADER.size:]
    pixels = decode_bc3(top, width, height) if fmt == BC3 else top
    out = bytearray(HEADER.pack(flags, width, height, max(width, height).bit_length(), fmt, top_size))
    out.extend(top)  # preserve exact original level 0 bytes and format
    for w, h, mip in prefiltered_levels(pixels, width, height):
        out.extend(encode_bc3(mip, w, h) if fmt == BC3 else mip)
    return bytes(out)


def specs(raw):
    data = json.loads(raw)
    if set(data) != {"version", "files"} or data["version"] != 1 or set(data["files"]) != set(PATHS):
        raise RuntimeError("Invalid rigging mip manifest")
    for row in data["files"].values():
        if not isinstance(row, dict) or set(row) != {"source_sha256", "sha256"} or any(
                not isinstance(key, str) or len(key) != 64 or any(c not in "0123456789abcdef" for c in key)
                for key in row.values()):
            raise RuntimeError("Invalid rigging mip receipt")
    return data["files"]


def repair(relative, current, spec):
    """Accept only the exact stock input or already generated canonical output."""
    if relative not in PATHS or current is None:
        raise RuntimeError(f"Missing reviewed stock rigging texture: {relative}")
    current_hash = sha256(current).hexdigest()
    if current_hash == spec["sha256"]:
        return current
    if current_hash != spec["source_sha256"]:
        raise RuntimeError(f"Unrecognized rigging texture: {relative}; no files changed")
    incoming = generate(current)
    if sha256(incoming).hexdigest() != spec["sha256"]:
        raise RuntimeError(f"Rigging mip recipe changed: {relative}; no files changed")
    return incoming
