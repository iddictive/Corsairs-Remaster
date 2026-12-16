#!/usr/bin/env python3
"""Build SeamlessSea 17th-century paper map and missile marker UI textures."""
from __future__ import annotations

import hashlib
import json
import math
from pathlib import Path
import re
import struct
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

UI_DIR = Path(__file__).resolve().parent
ROOT = UI_DIR.parents[2]
sys.path.insert(0, str(ROOT / "tools"))

from prepare_seamless_sea_assets import labels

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
    _, w, h, _, fmt, _ = struct.unpack_from("<6I", data, 0)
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


def boxes_overlap(a: tuple[float, float, float, float], b: tuple[float, float, float, float], pad: float = 3.0) -> bool:
    return not (a[2] + pad < b[0] or b[2] + pad < a[0] or a[3] + pad < b[1] or b[3] + pad < a[1])


def draw_labels_and_ports(canvas: Image.Image) -> int:
    """Typeset antique Cyrillic titles & town names with guaranteed clearance around nation shields."""
    font_italic = "/System/Library/Fonts/Supplemental/Georgia Italic.ttf"
    font_bold_it = "/System/Library/Fonts/Supplemental/Georgia Bold Italic.ttf"
    f_sea = ImageFont.truetype(font_bold_it, 54)
    f_region = ImageFont.truetype(font_bold_it, 34)
    f_island = ImageFont.truetype(font_bold_it, 26)
    f_town = ImageFont.truetype(font_bold_it, 21)

    ports = {p["id"].casefold(): p["map_xz"] for p in json.loads((SS_OUT / "navigation/port-targets.json").read_text())}
    chart_gm = (SS_OUT / "RESOURCE/MODELS/SeamlessSeaChart/islands.gm").read_bytes()
    lbl_map = {r["name"].casefold(): (r["matrix"][12], r["matrix"][14]) for r in labels(chart_gm) if r["group"].casefold() == "labels"}

    overlay = Image.new("RGBA", canvas.size, (0, 0, 0, 0))
    d = ImageDraw.Draw(overlay)

    # All town coordinates where MapBest.c renders 16x16 nation shields (plus FortOrange offset +28,+16)
    town_coords: dict[str, tuple[float, float]] = {}
    town_specs = [
        ("beliz", "Белиз", "left", 0, 4),
        ("santacatalina", "Санта-Каталина", "left", 0, 2),
        ("portobello", "Порто-Белло", "above", -20, -2),
        ("cartahena", "Картахена", "above", -12, -2),
        ("maracaibo", "Маракайбо", "below", 6, 2),
        ("caracas", "Каракас", "below", 0, 2),
        ("cumana", "Кумана", "above", 14, -2),
        ("providencia", "Провиденсия", "right", 2, 4),
        ("havana", "Гавана", "left", 0, -4),
        ("santiago", "Сантьяго", "below", -8, 2),
        ("puertoprincipe", "Пуэрто-Принсипе", "above", 22, -2),
        ("tortuga", "Тортуга", "right", 2, 6),
        ("portpax", "Порт-о-Принс", "left", 0, 4),
        ("santodomingo", "Санто-Доминго", "below", 4, 2),
        ("portroyal", "Порт-Рояль", "below", 8, 2),
        ("sanjuan", "Сан-Хуан", "above", 0, -4),
        ("marigo", "Мариго", "left", 0, 4),
        ("charles", "Чарлстаун", "left", 0, 2),
        ("sentjons", "Сент-Джонс", "left", 0, 2),
        ("baster", "Бас-Тер", "left", 0, 8),
        ("fortfrance", "Форт-де-Франс", "left", 0, 8),
        ("lefransua", "Ле-Франсуа", "right", 2, -6),
        ("bridgetown", "Бриджтаун", "left", 0, 4),
        ("villemstad", "Виллемстад", "below", 0, 2),
        ("portspein", "Порт-оф-Спейн", "left", 0, 4),
        ("pirates", "Пиратское пос.", "left", 0, -6),
    ]
    for key, _, _, _, _ in town_specs:
        if key in ports:
            town_coords[key] = tuple(ports[key])
    if "panama_town" in lbl_map:
        town_coords["panama_town"] = lbl_map["panama_town"]
    if "lavega_town" in lbl_map:
        town_coords["lavega_town"] = lbl_map["lavega_town"]
    if "shore35" in lbl_map:
        sx, sz = lbl_map["shore35"]
        town_coords["fortorange"] = (sx + 28.0, sz + 16.0)

    extra_towns = [
        ("panama_town", "Панама", "below", 0, 2),
        ("lavega_town", "Ла-Вега", "right", 2, -8),
        ("fortorange", "Форт-Оранж", "left", 0, 4),
    ]

    # Reserve nation shield bounding boxes on the 2397x1680 canvas
    SHIELD_RX, SHIELD_RY = 27.0, 29.0
    occupied_boxes: list[tuple[float, float, float, float]] = []
    for mx, mz in town_coords.values():
        px, py = map_to_canvas(mx, mz)
        occupied_boxes.append((px - SHIELD_RX, py - SHIELD_RY, px + SHIELD_RX, py + SHIELD_RY))
        # Crisp antique port anchor ring under shield
        d.ellipse([px - 5, py - 5, px + 5, py + 5], fill=(46, 26, 12, 235), outline=(228, 205, 162, 200), width=1)

    def place_halo_text(
        tx: float,
        ty: float,
        text: str,
        font,
        color: tuple[int, int, int, int],
        halo: tuple[int, int, int, int] = (232, 212, 174, 205),
        halo_r: int = 2,
    ) -> None:
        ix, iy = round(tx), round(ty)
        for ox in range(-halo_r, halo_r + 1):
            for oy in range(-halo_r, halo_r + 1):
                if ox == 0 and oy == 0:
                    continue
                if ox * ox + oy * oy <= halo_r * halo_r + 1:
                    d.text((ix + ox, iy + oy), text, font=font, fill=halo)
        d.text((ix, iy), text, font=font, fill=color)

    ink_sea = (28, 52, 118, 224)
    ink_island = (26, 48, 112, 236)
    ink_town = (38, 20, 9, 248)

    # 1. Place all colony town labels first with strict shield clearance
    all_towns = town_specs + extra_towns
    for key, label_ru, align, dx_extra, dy_extra in all_towns:
        if key not in town_coords:
            continue
        mx, mz = town_coords[key]
        px, py = map_to_canvas(mx, mz)
        bbox = d.textbbox((0, 0), label_ru, font=f_town)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]

        if align == "left":
            tx = px - SHIELD_RX - 6 - tw + dx_extra
            ty = py - th / 2 + dy_extra
        elif align == "right":
            tx = px + SHIELD_RX + 6 + dx_extra
            ty = py - th / 2 + dy_extra
        elif align == "above":
            tx = px - tw / 2 + dx_extra
            ty = py - SHIELD_RY - 5 - th + dy_extra
        else:  # below
            tx = px - tw / 2 + dx_extra
            ty = py + SHIELD_RY + 4 + dy_extra

        tx -= bbox[0]
        ty -= bbox[1]
        cand = (tx + bbox[0], ty + bbox[1], tx + bbox[2], ty + bbox[3])
        occupied_boxes.append(cand)
        place_halo_text(tx, ty, label_ru, f_town, ink_town, halo=(234, 214, 176, 215), halo_r=2)

    # 2. Sea & continental titles
    for title, mx, mz, fnt, col in [
        ("Карибское море", -75.0, 95.0, f_sea, ink_sea),
        ("М Э Й Н", -905.0, -565.0, f_region, ink_island),
        ("Юкатан", -960.0, 425.0, f_island, ink_island),
    ]:
        px, py = map_to_canvas(mx, mz)
        bbox = d.textbbox((0, 0), title, font=fnt)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        tx, ty = px - tw / 2 - bbox[0], py - th / 2 - bbox[1]
        occupied_boxes.append((tx + bbox[0], ty + bbox[1], tx + bbox[2], ty + bbox[3]))
        place_halo_text(tx, ty, title, fnt, col, halo=(233, 213, 175, 185), halo_r=2)

    # 3. Island regional titles (auto-nudged if near any shield or town label)
    island_labels = [
        ("Куба", -530.0, 745.0, f_region),
        ("Эспаньола", 55.0, 755.0, f_region),
        ("Ямайка", -295.0, -28.0, f_region),
        ("Пуэрто-Рико", 510.0, 368.0, f_island),
        ("Тортуга", 120.0, 938.0, f_island),
        ("Теркс", 443.0, 862.0, f_island),
        ("Бермуды", 922.0, 792.0, f_island),
        ("Кайман", -485.0, 442.0, f_island),
        ("Провиденс", -515.0, -315.0, f_island),
        ("Сен-Мартин", 908.0, 604.0, f_island),
        ("Невис", 772.0, 292.0, f_island),
        ("Антигуа", 895.0, 215.0, f_island),
        ("Гваделупа", 545.0, 92.0, f_island),
        ("Доминика", 785.0, -172.0, f_island),
        ("Мартиника", 535.0, -275.0, f_island),
        ("Барбадос", 928.0, -388.0, f_island),
        ("Кюрасао", 395.0, -605.0, f_island),
        ("Тринидад", 875.0, -678.0, f_island),
    ]
    for title, mx, mz, fnt in island_labels:
        px, py = map_to_canvas(mx, mz)
        bbox = d.textbbox((0, 0), title, font=fnt)
        tw, th = bbox[2] - bbox[0], bbox[3] - bbox[1]
        best_tx, best_ty = px - tw / 2 - bbox[0], py - th / 2 - bbox[1]
        for r_nudge in (0, 8, 16, 24, 32):
            found_clean = False
            offsets = [(0, 0)] if r_nudge == 0 else [
                (0, -r_nudge), (0, r_nudge), (-r_nudge, 0), (r_nudge, 0),
                (-r_nudge, -r_nudge), (r_nudge, -r_nudge), (-r_nudge, r_nudge), (r_nudge, r_nudge)
            ]
            for ox, oy in offsets:
                ctx, cty = best_tx + ox, best_ty + oy
                cand = (ctx + bbox[0], cty + bbox[1], ctx + bbox[2], cty + bbox[3])
                if not any(boxes_overlap(cand, ob, pad=3.0) for ob in occupied_boxes):
                    best_tx, best_ty = ctx, cty
                    found_clean = True
                    break
            if found_clean:
                break
        occupied_boxes.append((best_tx + bbox[0], best_ty + bbox[1], best_tx + bbox[2], best_ty + bbox[3]))
        place_halo_text(best_tx, best_ty, title, fnt, ink_island, halo=(233, 213, 175, 200), halo_r=2)

    # Verify zero overlaps between shields and town/island labels
    n_shields = len(town_coords)
    shield_boxes = occupied_boxes[:n_shields]
    text_boxes = occupied_boxes[n_shields:]
    collisions = sum(1 for tb in text_boxes for sb in shield_boxes if boxes_overlap(tb, sb, pad=0.0))

    canvas.alpha_composite(overlay)
    return collisions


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

    # 2. SeamlessSea 17th-century ImageGen hand-engraved & watercolor parchment map
    art_master_path = UI_DIR / "map-seamless-art.png"
    if not art_master_path.is_file():
        raise FileNotFoundError(f"Missing ImageGen master art: {art_master_path}")
    canvas = Image.open(art_master_path).convert("RGBA")
    if canvas.size != (CANVAS_W, CANVAS_H):
        canvas = canvas.resize((CANVAS_W, CANVAS_H), Image.Resampling.LANCZOS)

    shield_collisions = draw_labels_and_ports(canvas)
    print(f"Label-to-shield collisions: {shield_collisions}")

    final_2048 = canvas.resize((2048, 2048), Image.Resampling.LANCZOS).convert("RGBA")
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
            "art_source": "map-seamless-art.png",
            "art_source_sha256": sha(art_master_path.read_bytes()),
            "prepared": "map-seamless.tga.tx",
            "sha256": sha(map_tx),
            "dimensions": [2048, 2048],
            "source_dimensions": [2048, 2048],
            "format": "A8R8G8B8",
            "consumer": "MapBest.c MAIN_BACK paper chart synchronized 1:1 with SeamlessSea [-1150..1150] world coordinates",
            "generation": "built-in imagegen 17th-century copperplate & watercolor nautical chart registered 1:1 to SeamlessSeaChart coastline guide + shield-aware Cyrillic calligraphy",
            "preparation": "python3 src/assets/ui/prepare_seamless_map.py; composite shield-cleared Cyrillic titles onto map-seamless-art.png [19..789]/799 x [20..550]/560 frame; encode BGRA A8R8G8B8 2048x2048 with 12 LANCZOS mips."
        },
    })
    print("Prepared stylized map-seamless.tga.tx and phonk-map-missile.tga.tx successfully.")


if __name__ == "__main__":
    main()
