#!/usr/bin/env python3
"""Build deterministic SeamlessSea parchment paper map and missile marker UI textures."""
from __future__ import annotations

import hashlib
import json
import math
from pathlib import Path
import re
import struct
import sys

import numpy as np
from PIL import Image, ImageChops, ImageDraw, ImageFilter, ImageFont

UI_DIR = Path(__file__).resolve().parent
ROOT = UI_DIR.parents[2]
sys.path.insert(0, str(ROOT / "tools"))

from patch_metal_portobello_ground import parse_gm, _name
from prepare_puerto_rico_city import clip, vertices
from prepare_seamless_sea_assets import labels, source

RUNTIME = ROOT / "experiments/native-metal/.cache/runtime"
SS_OUT = ROOT / "experiments/native-metal/.cache/seamless-sea"

# SeamlessSea paper-map coordinate domain in atlas map units (1 unit = 50 m).
MAP_MIN_X = -1150.0
MAP_MAX_X = 1150.0
MAP_MIN_Z = -1150.0
MAP_MAX_Z = 1150.0
MAP_SPAN_X = MAP_MAX_X - MAP_MIN_X  # 2300.0
MAP_SPAN_Z = MAP_MAX_Z - MAP_MIN_Z  # 2300.0

# Exact screen-space alignment between MAIN_BACK (0,35,799,595 -> 799x560)
# and SCROLLEDPICTURE MAP (19,55,789,585 -> 770x530 at offset 19,20).
UI_BACK_W, UI_BACK_H = 799, 560
UI_MAP_X0, UI_MAP_Y0 = 19, 20
UI_MAP_W, UI_MAP_H = 770, 530
SCALE = 3  # 2397 x 1680 isotropic screen-pixel canvas before 2048x2048 texture pack
CANVAS_W, CANVAS_H = UI_BACK_W * SCALE, UI_BACK_H * SCALE


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def encode_bgra_mips(image: Image.Image) -> bytes:
    mip = image.convert("RGBA")
    levels = []
    while True:
        levels.append(mip.tobytes("raw", "BGRA"))
        if mip.size == (1, 1):
            break
        mip = mip.resize((max(1, mip.width // 2), max(1, mip.height // 2)), Image.Resampling.LANCZOS)
    return struct.pack("<6I", 0, image.width, image.height, len(levels), 21, len(levels[0])) + b"".join(levels)


def decode_a1r5g5b5_tx(data: bytes) -> Image.Image:
    _, w, h, _, fmt, mip0 = struct.unpack_from("<6I", data, 0)
    if fmt != 25:
        raise ValueError(f"Expected A1R5G5B5 (25), got {fmt}")
    arr = np.frombuffer(data, dtype="<u2", count=w * h, offset=24).reshape((h, w))
    r = (((arr >> 10) & 31).astype(np.uint16) * 255 // 31).astype(np.uint8)
    g = (((arr >> 5) & 31).astype(np.uint16) * 255 // 31).astype(np.uint8)
    b = ((arr & 31).astype(np.uint16) * 255 // 31).astype(np.uint8)
    return Image.fromarray(np.dstack([r, g, b]), "RGB")


def map_to_canvas(mx: float, mz: float) -> tuple[float, float]:
    u = (mx - MAP_MIN_X) / MAP_SPAN_X
    v = (MAP_MAX_Z - mz) / MAP_SPAN_Z
    return (UI_MAP_X0 + u * UI_MAP_W) * SCALE, (UI_MAP_Y0 + v * UI_MAP_H) * SCALE


def build_parchment_canvas(stock_1024: Image.Image) -> tuple[Image.Image, Image.Image]:
    """Synthesize clean grain-matched parchment background + extract border & ornaments."""
    stock_screen = stock_1024.resize((CANVAS_W, CANVAS_H), Image.Resampling.LANCZOS)
    arr = np.array(stock_screen, dtype=np.float32)

    # Sample a clean open-water parchment patch from stock map_good (eastern central sea: x=540..660, y=380..470 in 1024)
    patch = np.array(stock_1024.crop((545, 385, 655, 465)), dtype=np.float32)
    # Tile smoothly via mirror reflection so grain has zero seams
    tile_v = np.concatenate([patch, patch[::-1, :, :]], axis=0)
    tile_hv = np.concatenate([tile_v, tile_v[:, ::-1, :]], axis=1)
    th, tw, _ = tile_hv.shape
    reps_y = math.ceil(CANVAS_H / th) + 1
    reps_x = math.ceil(CANVAS_W / tw) + 1
    grain = np.tile(tile_hv, (reps_y, reps_x, 1))[:CANVAS_H, :CANVAS_W, :]
    grain_mean = grain.mean(axis=(0, 1), keepdims=True)
    grain_detail = grain - grain_mean

    # Warm antique parchment radial vignette matching Sea Dogs paper charts
    yy, xx = np.mgrid[0:CANVAS_H, 0:CANVAS_W].astype(np.float32)
    nx = (xx / CANVAS_W - 0.5) * 2.0
    ny = (yy / CANVAS_H - 0.5) * 2.0
    vignette = np.clip(0.55 * (nx * nx + ny * ny), 0.0, 1.2)
    # Subtle large-scale age mottling
    mottle = (
        6.0 * np.sin(nx * 3.1 + ny * 2.2) * np.cos(nx * 1.9 - ny * 2.7)
        + 4.0 * np.cos(nx * 5.7 - ny * 4.3 + 0.8)
    )
    base_rgb = np.zeros((CANVAS_H, CANVAS_W, 3), dtype=np.float32)
    base_rgb[:, :, 0] = 224.0 - 28.0 * vignette + mottle
    base_rgb[:, :, 1] = 197.0 - 31.0 * vignette + mottle * 0.88
    base_rgb[:, :, 2] = 150.0 - 34.0 * vignette + mottle * 0.68

    parchment = np.clip(base_rgb + grain_detail * 0.85, 0, 255).astype(np.uint8)
    canvas = Image.fromarray(parchment, "RGB").convert("RGBA")
    return canvas, stock_screen


def draw_graticule_and_rhumbs(canvas: Image.Image, rose_center: tuple[float, float]) -> None:
    overlay = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(overlay)
    rx, ry = rose_center
    # 16 compass rhumb lines radiating from compass rose
    for k in range(32):
        ang = k * math.pi / 16.0
        col = (92, 64, 36, 58 if k % 2 == 0 else 32)
        w = 2 if k % 4 == 0 else 1
        d.line([(rx, ry), (rx + math.cos(ang) * 3200, ry + math.sin(ang) * 3200)], fill=col, width=w)

    # Geographic degree grid inside map frame
    x0, y0 = UI_MAP_X0 * SCALE, UI_MAP_Y0 * SCALE
    x1, y1 = (UI_MAP_X0 + UI_MAP_W) * SCALE, (UI_MAP_Y0 + UI_MAP_H) * SCALE
    for gx in range(1, 10):
        px = x0 + (x1 - x0) * gx / 10.0
        d.line([(px, y0), (px, y1)], fill=(86, 58, 32, 48), width=1)
    for gy in range(1, 8):
        py = y0 + (y1 - y0) * gy / 8.0
        d.line([(x0, py), (x1, py)], fill=(86, 58, 32, 48), width=1)

    canvas.alpha_composite(overlay)


def paste_stock_ornaments(canvas: Image.Image, stock_1024: Image.Image) -> tuple[float, float]:
    """Composite the authentic compass rose and twin-galleon engraving into open-sea basins."""
    # 1. Twin-galleon engraving from stock_1024 (x=256..512, y=645..850) into central-west open sea (X=-420, Z=-560 -> open water!)
    ships_crop = stock_1024.crop((258, 646, 510, 848)).convert("RGBA")
    s_arr = np.array(ships_crop, dtype=np.float32)
    # Ink darkness relative to local parchment (~218, 191, 145)
    lum = 0.299 * s_arr[:, :, 0] + 0.587 * s_arr[:, :, 1] + 0.114 * s_arr[:, :, 2]
    ink_alpha = np.clip((188.0 - lum) * 2.35, 0.0, 235.0)
    # Soft radial feather at crop borders
    sh, sw, _ = s_arr.shape
    sy, sx = np.mgrid[0:sh, 0:sw].astype(np.float32)
    feather_x = np.minimum(sx / 26.0, (sw - 1 - sx) / 26.0)
    feather_y = np.minimum(sy / 26.0, (sh - 1 - sy) / 26.0)
    feather = np.clip(np.minimum(feather_x, feather_y), 0.0, 1.0)
    s_arr[:, :, 3] = ink_alpha * feather
    ships_img = Image.fromarray(s_arr.astype(np.uint8), "RGBA")
    ships_scaled = ships_img.resize((round(sw * 1.45), round(sh * 1.15)), Image.Resampling.LANCZOS)
    gx, gy = map_to_canvas(-215.0, -565.0)
    canvas.alpha_composite(ships_scaled, (round(gx - ships_scaled.width / 2), round(gy - ships_scaled.height / 2)))

    # 2. Wheel cartouche from stock_1024 (x=715..835, y=135..252) into NE open Atlantic (X=+645, Z=+760)
    cart_crop = stock_1024.crop((715, 135, 835, 252)).convert("RGBA")
    c_arr = np.array(cart_crop, dtype=np.float32)
    c_lum = 0.299 * c_arr[:, :, 0] + 0.587 * c_arr[:, :, 1] + 0.114 * c_arr[:, :, 2]
    ch, cw, _ = c_arr.shape
    cy, cx = np.mgrid[0:ch, 0:cw].astype(np.float32)
    cf = np.clip(np.minimum(np.minimum(cx / 14.0, (cw - 1 - cx) / 14.0), np.minimum(cy / 14.0, (ch - 1 - cy) / 14.0)), 0.0, 1.0)
    c_arr[:, :, 3] = np.clip((186.0 - c_lum) * 2.5, 0.0, 240.0) * cf
    cart_img = Image.fromarray(c_arr.astype(np.uint8), "RGBA").resize((round(cw * 1.55), round(ch * 1.25)), Image.Resampling.LANCZOS)
    wx, wy = map_to_canvas(655.0, 745.0)
    canvas.alpha_composite(cart_img, (round(wx - cart_img.width / 2), round(wy - cart_img.height / 2)))

    # 3. Compass rose from stock_1024 (x=90..236, y=374..544) placed in open Western Caribbean / Yucatan Basin (X=-835, Z=+115)
    rose_crop = stock_1024.crop((92, 376, 236, 544)).convert("RGBA")
    r_arr = np.array(rose_crop, dtype=np.float32)
    rh, rw, _ = r_arr.shape
    ry_g, rx_g = np.mgrid[0:rh, 0:rw].astype(np.float32)
    rad = np.hypot((rx_g - rw * 0.5) / (rw * 0.48), (ry_g - rh * 0.5) / (rh * 0.48))
    # Keep colored star & dark ink; suppress pale parchment background
    r_lum = 0.299 * r_arr[:, :, 0] + 0.587 * r_arr[:, :, 1] + 0.114 * r_arr[:, :, 2]
    sat = np.max(r_arr[:, :, :3], axis=2) - np.min(r_arr[:, :, :3], axis=2)
    r_alpha = np.clip(np.maximum((192.0 - r_lum) * 3.0, (sat - 36.0) * 3.2), 0.0, 250.0)
    r_alpha *= np.clip((1.04 - rad) * 5.0, 0.0, 1.0)
    r_arr[:, :, 3] = r_alpha
    rose_img = Image.fromarray(r_arr.astype(np.uint8), "RGBA").resize((round(rw * 1.55), round(rh * 1.22)), Image.Resampling.LANCZOS)
    rcx, rcy = map_to_canvas(-815.0, 115.0)
    return rose_img, (rcx, rcy)


def rasterize_seamless_land(canvas: Image.Image) -> None:
    """Rasterize 100% exact SeamlessSeaChart land bodies with engraved sepia coastlines & relief."""
    ss_manifest = json.loads((SS_OUT / "manifest.json").read_text())
    land_mask = Image.new("L", (CANVAS_W, CANVAS_H), 0)
    high_mask = Image.new("L", (CANVAS_W, CANVAS_H), 0)
    mid_mask = Image.new("L", (CANVAS_W, CANVAS_H), 0)
    draw_land = ImageDraw.Draw(land_mask)
    draw_mid = ImageDraw.Draw(mid_mask)
    draw_high = ImageDraw.Draw(high_mask)

    for body, binfo in ss_manifest["atlas_frames"]["bodies"].items():
        tx_map = binfo["body_to_atlas"][4] / 50.0
        tz_map = binfo["body_to_atlas"][5] / 50.0
        root_path = SS_OUT / f"RESOURCE/MODELS/SeamlessSeaChart/{body}.gm"
        queue = [(root_path, [1.0, 0.0, 0.0, 1.0, 0.0, 0.0])]
        seen = set()
        while queue:
            gpath, l2p = queue.pop(0)
            if gpath in seen or not gpath.is_file():
                continue
            seen.add(gpath)
            if "seabed" in gpath.name.casefold():
                continue
            data = gpath.read_bytes()
            g = parse_gm(data)
            sa, sb, sc, sd, stx, stz = l2p
            for o in g["objects"]:
                if not (o[2] & 1) or o[8] == 0:
                    continue
                if _name(g["strings"], o[1]).casefold() == "seabed":
                    continue
                for tri in vertices(g, o):
                    poly = clip(list(tri), 1, 0.0, True)
                    if len(poly) < 3:
                        continue
                    pts = []
                    max_y_map = 0.0
                    in_frame = False
                    for v in poly:
                        mx = sa * v[0] + sb * v[2] + stx + tx_map
                        mz = sc * v[0] + sd * v[2] + stz + tz_map
                        if MAP_MIN_X - 40 <= mx <= MAP_MAX_X + 40 and MAP_MIN_Z - 40 <= mz <= MAP_MAX_Z + 40:
                            in_frame = True
                        pts.append(map_to_canvas(mx, mz))
                        if v[1] > max_y_map:
                            max_y_map = v[1]
                    if not in_frame:
                        continue
                    draw_land.polygon(pts, fill=255)
                    if max_y_map > 1.3:
                        draw_mid.polygon(pts, fill=255)
                    if max_y_map > 3.8:
                        draw_high.polygon(pts, fill=255)
            stem = gpath.stem
            for row in labels(data):
                if row["group"].casefold() == "geometry":
                    child_path = gpath.with_name(f"{stem}_{row['name']}.gm")
                    m = row["matrix"]
                    cl2p = [
                        sa * m[0] + sb * m[2],
                        sa * m[8] + sb * m[10],
                        sc * m[0] + sd * m[2],
                        sc * m[8] + sd * m[10],
                        sa * m[12] + sb * m[14] + stx,
                        sc * m[12] + sd * m[14] + stz,
                    ]
                    queue.append((child_path, cl2p))

    # Clip strictly to inner map rectangle so decorative outer frame stays pristine
    frame_clip = Image.new("L", (CANVAS_W, CANVAS_H), 0)
    ImageDraw.Draw(frame_clip).rectangle(
        [
            UI_MAP_X0 * SCALE,
            UI_MAP_Y0 * SCALE,
            (UI_MAP_X0 + UI_MAP_W) * SCALE,
            (UI_MAP_Y0 + UI_MAP_H) * SCALE,
        ],
        fill=255,
    )
    land_mask = ImageChops.multiply(land_mask, frame_clip)
    mid_mask = ImageChops.multiply(mid_mask.filter(ImageFilter.GaussianBlur(4.0)), land_mask)
    high_mask = ImageChops.multiply(high_mask.filter(ImageFilter.GaussianBlur(7.0)), land_mask)

    land_np = np.array(land_mask, dtype=np.float32) / 255.0
    mid_np = np.array(mid_mask, dtype=np.float32) / 255.0
    high_np = np.array(high_mask, dtype=np.float32) / 255.0

    # Coastal shoal rings outside land & inner bevel inside land
    dil_outer1 = np.array(land_mask.filter(ImageFilter.MaxFilter(9)), dtype=np.float32) / 255.0
    dil_outer2 = np.array(land_mask.filter(ImageFilter.MaxFilter(19)), dtype=np.float32) / 255.0
    ero_inner1 = np.array(land_mask.filter(ImageFilter.MinFilter(5)), dtype=np.float32) / 255.0
    ero_inner2 = np.array(land_mask.filter(ImageFilter.MinFilter(13)), dtype=np.float32) / 255.0
    coast_ink = np.clip(land_np - ero_inner1, 0.0, 1.0)
    inner_shade = np.clip(ero_inner1 - ero_inner2, 0.0, 1.0)
    shoal_ring1 = np.clip(dil_outer1 - land_np, 0.0, 1.0)
    shoal_ring2 = np.clip(dil_outer2 - dil_outer1, 0.0, 1.0)

    # NW hillshade from blurred elevation field
    elev = 0.45 * land_np + 0.35 * mid_np + 0.55 * high_np
    gy, gx = np.gradient(elev)
    hillshade = np.clip((-gx * 0.72 - gy * 0.69) * 3.0, -0.35, 0.35)

    c_arr = np.array(canvas, dtype=np.float32)
    # 1. Subtle coastal shoal tint in water around islands
    shoal_w = 0.22 * shoal_ring1 + 0.09 * shoal_ring2
    for ch, target in ((0, 178.0), (1, 152.0), (2, 112.0)):
        c_arr[:, :, ch] = c_arr[:, :, ch] * (1.0 - shoal_w) + target * shoal_w

    # 2. Sepia/ochre cartographic land fill preserving underlying parchment grain
    land_r = np.clip(174.0 - 16.0 * mid_np - 22.0 * high_np + 34.0 * hillshade, 95.0, 210.0)
    land_g = np.clip(142.0 - 16.0 * mid_np - 22.0 * high_np + 28.0 * hillshade, 75.0, 180.0)
    land_b = np.clip(97.0 - 14.0 * mid_np - 18.0 * high_np + 20.0 * hillshade, 46.0, 136.0)
    # Blend 76% land tone + 24% underlying parchment texture for hand-painted feel
    lw = land_np * 0.78
    c_arr[:, :, 0] = c_arr[:, :, 0] * (1.0 - lw) + land_r * lw
    c_arr[:, :, 1] = c_arr[:, :, 1] * (1.0 - lw) + land_g * lw
    c_arr[:, :, 2] = c_arr[:, :, 2] * (1.0 - lw) + land_b * lw

    # 3. Warm inner coastal hatch band + crisp dark-sepia ink coastline
    iw = inner_shade * 0.42
    for ch, target in ((0, 118.0), (1, 84.0), (2, 48.0)):
        c_arr[:, :, ch] = c_arr[:, :, ch] * (1.0 - iw) + target * iw

    cw_ink = np.clip(coast_ink * 0.94, 0.0, 0.95)
    for ch, target in ((0, 62.0), (1, 37.0), (2, 18.0)):
        c_arr[:, :, ch] = c_arr[:, :, ch] * (1.0 - cw_ink) + target * cw_ink

    canvas.paste(Image.fromarray(np.clip(c_arr, 0, 255).astype(np.uint8), "RGBA"))


def paste_stock_border_frame(canvas: Image.Image, stock_screen: Image.Image) -> None:
    """Preserve the original decorative degree border around MAIN_BACK edges."""
    b_arr = np.array(stock_screen.convert("RGBA"), dtype=np.float32)
    mask = np.zeros((CANVAS_H, CANVAS_W), dtype=np.float32)
    left_w = UI_MAP_X0 * SCALE          # 57 px
    right_x = (UI_MAP_X0 + UI_MAP_W) * SCALE  # 2367 px (30 px right border; mirror left border thickness cleanly)
    top_h = UI_MAP_Y0 * SCALE           # 60 px
    bot_y = (UI_MAP_Y0 + UI_MAP_H) * SCALE    # 1650 px

    yy, xx = np.mgrid[0:CANVAS_H, 0:CANVAS_W].astype(np.float32)
    d_edge = np.minimum(
        np.minimum(xx / max(1.0, left_w), (CANVAS_W - 1 - xx) / max(1.0, CANVAS_W - right_x + 18.0)),
        np.minimum(yy / max(1.0, top_h), (CANVAS_H - 1 - yy) / max(1.0, CANVAS_H - bot_y + 18.0)),
    )
    # 1.0 outside inner map frame, feathering smoothly to 0 inside 12px
    mask = np.clip((1.05 - d_edge) * 5.0, 0.0, 1.0)
    b_arr[:, :, 3] = mask * 255.0
    canvas.alpha_composite(Image.fromarray(b_arr.astype(np.uint8), "RGBA"))


def draw_labels_and_ports(canvas: Image.Image) -> None:
    """Draw calligraphic Cyrillic island, sea, and colony labels at exact SeamlessSea coordinates."""
    font_italic = "/System/Library/Fonts/Supplemental/Georgia Italic.ttf"
    font_bold_it = "/System/Library/Fonts/Supplemental/Georgia Bold Italic.ttf"
    f_sea = ImageFont.truetype(font_bold_it, 52)
    f_region = ImageFont.truetype(font_bold_it, 34)
    f_island = ImageFont.truetype(font_italic, 27)
    f_town = ImageFont.truetype(font_italic, 21)

    ports = {p["id"].casefold(): p["map_xz"] for p in json.loads((SS_OUT / "navigation/port-targets.json").read_text())}
    ss_manifest = json.loads((SS_OUT / "manifest.json").read_text())
    regions = ss_manifest["atlas_frames"]["regions"]

    overlay = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(overlay)

    def draw_text(mx: float, mz: float, text: str, font, color, dx_px: int = 0, dy_px: int = 0):
        px, py = map_to_canvas(mx, mz)
        px += dx_px
        py += dy_px
        bbox = d.textbbox((0, 0), text, font=font)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        tx = round(px - tw / 2)
        ty = round(py - th / 2)
        # Subtle warm parchment halo for crisp legibility over coastlines
        for ox, oy in ((-2, 0), (2, 0), (0, -2), (0, 2), (-1, -1), (1, 1)):
            d.text((tx + ox, ty + oy), text, font=font, fill=(224, 199, 154, 165))
        d.text((tx, ty), text, font=font, fill=color)

    ink_blue = (34, 48, 124, 228)
    ink_town = (42, 24, 12, 242)

    # Sea & Continental titles
    draw_text(-75.0, 90.0, "Карибское море", f_sea, (30, 56, 132, 210))
    draw_text(-835.0, -540.0, "М Э Й Н", f_region, ink_blue)
    draw_text(-925.0, 390.0, "Юкатан", f_island, ink_blue)

    # Island titles positioned cleanly near their SeamlessSea bodies
    island_labels = [
        ("Куба", -505.0, 785.0, f_region),
        ("Эспаньола", 85.0, 725.0, f_region),
        ("Ямайка", -325.0, -48.0, f_region),
        ("Пуэрто-Рико", 505.0, 388.0, f_island),
        ("Тортуга", 105.0, 915.0, f_island),
        ("Теркс", 443.0, 875.0, f_island),
        ("Бермуды", 920.0, 815.0, f_island),
        ("Кайман", -485.0, 425.0, f_island),
        ("Провиденс", -515.0, -335.0, f_island),
        ("Сен-Мартин", 830.0, 560.0, f_island),
        ("Невис", 755.0, 275.0, f_island),
        ("Антигуа", 905.0, 195.0, f_island),
        ("Гваделупа", 540.0, 75.0, f_island),
        ("Доминика", 785.0, -195.0, f_island),
        ("Мартиника", 535.0, -305.0, f_island),
        ("Барбадос", 925.0, -405.0, f_island),
        ("Кюрасао", 395.0, -630.0, f_island),
        ("Тринидад", 855.0, -695.0, f_island),
    ]
    for title, mx, mz, fnt in island_labels:
        draw_text(mx, mz, title, fnt, ink_blue)

    # Exact SeamlessSea colony town labels (offset slightly from icon center so flag icon & name both read cleanly)
    town_specs = [
        ("beliz", "Белиз", -54, -8),
        ("santacatalina", "Санта-Каталина", -88, 6),
        ("portobello", "Порто-Белло", -6, -26),
        ("cartahena", "Картахена", 0, -26),
        ("maracaibo", "Маракайбо", 0, 26),
        ("caracas", "Каракас", 0, 26),
        ("cumana", "Кумана", 8, -26),
        ("havana", "Гавана", -52, -14),
        ("santiago", "Сантьяго", 0, 26),
        ("puertoprincipe", "Пуэрто-Принсипе", 18, -26),
        ("tortuga", "Тортуга", 46, 8),
        ("portpax", "Порт-о-Принс", -68, -14),
        ("santodomingo", "Санто-Доминго", 16, 26),
        ("portroyal", "Порт-Рояль", 12, 26),
        ("sanjuan", "Сан-Хуан", 0, -24),
        ("marigo", "Мариго", -48, -6),
        ("charles", "Чарлстаун", -62, 4),
        ("sentjons", "Сент-Джонс", -62, 6),
        ("baster", "Бас-Тер", -54, 8),
        ("fortfrance", "Форт-де-Франс", -74, 8),
        ("lefransua", "Ле-Франсуа", 62, -6),
        ("bridgetown", "Бриджтаун", -66, 6),
        ("villemstad", "Виллемстад", 0, 25),
        ("portspein", "Порт-оф-Спейн", -74, 6),
        ("pirates", "Пиратское пос.", -78, -10),
        ("providencia", "Провиденсия", 68, 8),
    ]
    for key, label_ru, ox, oy in town_specs:
        if key not in ports:
            continue
        mx, mz = ports[key]
        px, py = map_to_canvas(mx, mz)
        d.ellipse([px - 4, py - 4, px + 4, py + 4], fill=(54, 28, 12, 235))
        draw_text(mx, mz, label_ru, f_town, ink_town, ox, oy)

    # Also mark Panama & La Vega & Fort Orange from SeamlessSeaChart labels
    chart_gm = (SS_OUT / "RESOURCE/MODELS/SeamlessSeaChart/islands.gm").read_bytes()
    lbl_map = {r["name"].casefold(): (r["matrix"][12], r["matrix"][14]) for r in labels(chart_gm) if r["group"].casefold() == "labels"}
    for lkey, label_ru, ox, oy in [
        ("panama_town", "Панама", 0, 22),
        ("lavega_town", "Ла-Вега", 48, -16),
        ("shore35", "Форт-Оранж", -58, -14),
    ]:
        if lkey in lbl_map:
            mx, mz = lbl_map[lkey]
            draw_text(mx, mz, label_ru, f_town, ink_town, ox, oy)

    canvas.alpha_composite(overlay)


def update_manifest(entries: dict[str, dict]) -> None:
    manifest_path = UI_DIR / "manifest.json"
    manifest_text = manifest_path.read_text()
    manifest = json.loads(manifest_text)
    for target, row in entries.items():
        manifest["files"][target] = row
        marker = "    " + json.dumps(target) + ": "
        entry = json.dumps(row, ensure_ascii=False, indent=2)
        entry = re.sub(r"\[\n\s+(\d+),\n\s+(\d+)\n\s+\]", r"[\1, \2]", entry)
        entry = marker + entry.replace("\n", "\n    ")
        start = manifest_text.find(marker)
        if start < 0:
            suffix = "\n  }\n}\n"
            assert manifest_text.endswith(suffix)
            manifest_text = manifest_text[:-len(suffix)] + ",\n" + entry + suffix
        else:
            end = manifest_text.index("\n    }", start) + len("\n    }")
            manifest_text = manifest_text[:start] + entry + manifest_text[end:]
    assert json.loads(manifest_text) == manifest
    manifest_path.write_text(manifest_text)


def main() -> None:
    # 1. Missile marker icon (128x128 RGBA -> BGRA A8R8G8B8 .tga.tx)
    missile_png_path = UI_DIR / "phonk-map-missile.png"
    missile_img = Image.open(missile_png_path).convert("RGBA")
    assert missile_img.size == (128, 128)
    missile_tx = encode_bgra_mips(missile_img)
    missile_tx_path = UI_DIR / "phonk-map-missile.tga.tx"
    missile_tx_path.write_bytes(missile_tx)

    # 2. SeamlessSea parchment paper map (2397x1680 screen-isotropic -> 2048x2048 RGBA -> BGRA A8R8G8B8 .tga.tx)
    stock_tx_path = source(RUNTIME, "RESOURCE/Textures/INTERFACES/Maps/map_good.tga.tx")
    stock_1024 = decode_a1r5g5b5_tx(stock_tx_path.read_bytes())
    canvas, stock_screen = build_parchment_canvas(stock_1024)
    rose_img, rose_center = paste_stock_ornaments(canvas, stock_1024)
    draw_graticule_and_rhumbs(canvas, rose_center)
    rasterize_seamless_land(canvas)
    canvas.alpha_composite(rose_img, (round(rose_center[0] - rose_img.width / 2), round(rose_center[1] - rose_img.height / 2)))
    draw_labels_and_ports(canvas)
    paste_stock_border_frame(canvas, stock_screen)

    final_2048 = canvas.resize((2048, 2048), Image.Resampling.LANCZOS).convert("RGBA")
    # Ensure opaque alpha across paper map
    r, g, b, _ = final_2048.split()
    final_2048 = Image.merge("RGBA", (r, g, b, Image.new("L", (2048, 2048), 255)))

    map_png_path = UI_DIR / "map-seamless.png"
    final_2048.save(map_png_path)
    map_tx = encode_bgra_mips(final_2048)
    map_tx_path = UI_DIR / "map-seamless.tga.tx"
    map_tx_path.write_bytes(map_tx)

    update_manifest({
        "RESOURCE/Textures/INTERFACES/Maps/missile_marker.tga.tx": {
            "source": "phonk-map-missile.png",
            "source_sha256": sha(missile_png_path.read_bytes()),
            "prepared": "phonk-map-missile.tga.tx",
            "sha256": sha(missile_tx),
            "dimensions": [128, 128],
            "source_dimensions": [128, 128],
            "format": "A8R8G8B8",
            "consumer": "MapBest.c PMissile live ballistic missile chart marker on N paper map",
            "generation": "built-in imagegen; Corsairs dark forged-iron and antique-brass vertical rocket marker",
            "preparation": "python3 src/assets/ui/prepare_seamless_map.py; centered 104px rocket inside transparent 128x128 RGBA for clip-free 360 rotation; BGRA A8R8G8B8 with 8 LANCZOS mips."
        },
        "RESOURCE/Textures/INTERFACES/Maps/map_seamless.tga.tx": {
            "source": "map-seamless.png",
            "source_sha256": sha(map_png_path.read_bytes()),
            "prepared": "map-seamless.tga.tx",
            "sha256": sha(map_tx),
            "dimensions": [2048, 2048],
            "source_dimensions": [2048, 2048],
            "format": "A8R8G8B8",
            "consumer": "MapBest.c MAIN_BACK paper chart synchronized 1:1 with SeamlessSea [-1150..1150] world coordinates",
            "generation": "deterministic cartographic projection from SeamlessSeaChart geometry + stock map_good parchment/ornaments",
            "preparation": "python3 src/assets/ui/prepare_seamless_map.py; project all 19 SeamlessSeaChart bodies onto screen-aligned [19..789]/799 x [20..550]/560 frame; encode BGRA A8R8G8B8 2048x2048 with 12 LANCZOS mips."
        },
    })
    print("Prepared map-seamless.tga.tx and phonk-map-missile.tga.tx successfully.")


if __name__ == "__main__":
    main()
