"""Spectra 6 Perceptual Color Palette Mapping, Auto-Rotation, and Dithering Pipeline."""

from __future__ import annotations

import io
from typing import List, Tuple
from PIL import Image, ImageEnhance, ImageOps

# Standard pure 6-color RGB palette written into output PNG files.
# Matches device-side `isPureSpectra6Color` (channel <= 16 or >= 239) and
# `epd_fastest` LUT so the ESP32 skips redundant double-dithering and renders 1:1.
SPECTRA_6_PALETTE_RGB: List[Tuple[int, int, int]] = [
    (0, 0, 0),        # 0: Black
    (255, 255, 255),  # 1: White
    (0, 255, 0),      # 2: Green
    (0, 0, 255),      # 3: Blue
    (255, 0, 0),      # 4: Red
    (255, 255, 0),    # 5: Yellow
]

# Calibrated physical reflectance RGB values for Spectra 6 E-Ink micro-cups.
# Used ONLY for perceptual color distance matching and error diffusion calculations.
SPECTRA_6_PHYSICAL_RGB: List[Tuple[int, int, int]] = [
    (20, 20, 22),     # 0: Black
    (246, 246, 242),  # 1: White
    (54, 138, 72),    # 2: Green
    (46, 86, 178),    # 3: Blue
    (195, 42, 42),    # 4: Red
    (238, 215, 48),   # 5: Yellow
]

_GAMMA_LUT_092: List[int] = [
    min(255, int(round(((i / 255.0) ** 0.92) * 255.0))) for i in range(256)
]
_GAMMA_LUT_RGB: List[int] = _GAMMA_LUT_092 * 3


def _rgb_to_lab(r: int, g: int, b: int) -> Tuple[float, float, float]:
    """Convert sRGB (0..255) to CIELAB for perceptually accurate neutral/color separation."""
    def _lin(c: int) -> float:
        cf = c / 255.0
        return ((cf + 0.055) / 1.055) ** 2.4 if cf > 0.04045 else cf / 12.92

    rl, gl, bl = _lin(r), _lin(g), _lin(b)
    x = (rl * 0.4124564 + gl * 0.3575761 + bl * 0.1804375) / 0.95047
    y = (rl * 0.2126729 + gl * 0.7151522 + bl * 0.0721750) / 1.00000
    z = (rl * 0.0193339 + gl * 0.1191920 + bl * 0.9503041) / 1.08883

    def _f(t: float) -> float:
        return t ** (1.0 / 3.0) if t > 0.008856 else 7.787 * t + 16.0 / 116.0

    fx, fy, fz = _f(x), _f(y), _f(z)
    return (116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz))


_PALETTE_LAB: List[Tuple[float, float, float]] = [
    _rgb_to_lab(r, g, b) for r, g, b in SPECTRA_6_PHYSICAL_RGB
]


def _build_spectra6_palette_bytes() -> List[int]:
    palette_data: List[int] = []
    for r, g, b in SPECTRA_6_PALETTE_RGB:
        palette_data.extend([r, g, b])
    palette_data.extend([0] * (768 - len(palette_data)))
    return palette_data


_SPECTRA6_PALETTE_BYTES: List[int] = _build_spectra6_palette_bytes()


def _nearest_spectra6_lab(r: int, g: int, b: int) -> int:
    """Find closest Spectra 6 physical color using chroma-weighted CIELAB distance.

    Weighting (a*, b*) by 1.8 prevents neutral grays, stone, and shadows from
    incorrectly snapping to Green/Red/Blue while preserving vivid real colors.
    """
    L, a, bb = _rgb_to_lab(r, g, b)
    best_idx = 0
    best_dist = 1e18
    for idx, (pL, pa, pb) in enumerate(_PALETTE_LAB):
        dL = L - pL
        da = a - pa
        db = bb - pb
        dist = dL * dL + 1.8 * (da * da + db * db)
        if dist < best_dist:
            best_dist = dist
            best_idx = idx
    return best_idx


def _build_5bit_color_lut() -> bytes:
    """Precompute 32x32x32 RGB -> Spectra 6 palette index lookup table."""
    lut = bytearray(32 * 32 * 32)
    pos = 0
    for ri in range(32):
        r = (ri << 3) | (ri >> 2)
        for gi in range(32):
            g = (gi << 3) | (gi >> 2)
            for bi in range(32):
                b = (bi << 3) | (bi >> 2)
                lut[pos] = _nearest_spectra6_lab(r, g, b)
                pos += 1
    return bytes(lut)


def _build_5bit_bw_lut() -> bytes:
    """Precompute 32x32x32 RGB -> Black(0) / White(1) lookup table."""
    lut = bytearray(32 * 32 * 32)
    pos = 0
    for ri in range(32):
        r = (ri << 3) | (ri >> 2)
        for gi in range(32):
            g = (gi << 3) | (gi >> 2)
            for bi in range(32):
                b = (bi << 3) | (bi >> 2)
                luma = (299 * r + 587 * g + 114 * b) // 1000
                lut[pos] = 1 if luma >= 128 else 0
                pos += 1
    return bytes(lut)


_COLOR_LUT: bytes = _build_5bit_color_lut()
_BW_LUT: bytes = _build_5bit_bw_lut()


def _fit_size(w: int, h: int, max_w: int, max_h: int) -> Tuple[int, int]:
    scale = min(1.0, min(max_w / max(1, w), max_h / max(1, h)))
    return max(1, int(round(w * scale))), max(1, int(round(h * scale)))


def _is_mostly_grayscale(img: Image.Image) -> bool:
    """Detect grayscale/table/diagram images so we can route them to clean B&W Atkinson."""
    w, h = img.size
    px = img.load()
    step_x = max(1, w // 32)
    step_y = max(1, h // 32)
    total = 0
    colorful = 0
    for y in range(0, h, step_y):
        for x in range(0, w, step_x):
            r, g, b = px[x, y]
            mx = r if r >= g else g
            if b > mx:
                mx = b
            mn = r if r <= g else g
            if b < mn:
                mn = b
            total += 1
            if mx - mn > 36:
                colorful += 1
    if total == 0:
        return False
    return (colorful / total) < 0.03


def _dither_serpentine_fs(img: Image.Image, lut: bytes) -> bytes:
    """Serpentine Floyd-Steinberg error diffusion with 85% damping and white protection."""
    w, h = img.size
    raw = img.tobytes()
    out = bytearray(w * h)
    pal = SPECTRA_6_PHYSICAL_RGB

    stride = (w + 2) * 3
    err_cur = [0] * stride
    err_nxt = [0] * stride

    for y in range(h):
        err_nxt = [0] * stride
        row_base = y * w
        left_to_right = (y & 1) == 0
        if left_to_right:
            x_range = range(w)
            x_step = 1
        else:
            x_range = range(w - 1, -1, -1)
            x_step = -1

        for x in x_range:
            p = (row_base + x) * 3
            sr = raw[p]
            sg = raw[p + 1]
            sb = raw[p + 2]

            # White background protection: avoid speckle noise on crisp white areas
            if sr >= 245 and sg >= 245 and sb >= 245:
                out[row_base + x] = 1
                continue

            ei = (x + 1) * 3
            r = sr + (err_cur[ei] >> 4)
            g = sg + (err_cur[ei + 1] >> 4)
            b = sb + (err_cur[ei + 2] >> 4)
            if r < 0:
                r = 0
            elif r > 255:
                r = 255
            if g < 0:
                g = 0
            elif g > 255:
                g = 255
            if b < 0:
                b = 0
            elif b > 255:
                b = 255

            idx = lut[((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3)]
            out[row_base + x] = idx

            pr, pg, pb = pal[idx]
            # 85% damping (14/16 = 0.875) keeps flat tones and skin areas clean
            er = ((r - pr) * 14) >> 4
            eg = ((g - pg) * 14) >> 4
            eb = ((b - pb) * 14) >> 4

            e_fwd = (x + 1 + x_step) * 3
            e_back = (x + 1 - x_step) * 3

            err_cur[e_fwd] += er * 7
            err_cur[e_fwd + 1] += eg * 7
            err_cur[e_fwd + 2] += eb * 7

            err_nxt[e_back] += er * 3
            err_nxt[e_back + 1] += eg * 3
            err_nxt[e_back + 2] += eb * 3

            err_nxt[ei] += er * 5
            err_nxt[ei + 1] += eg * 5
            err_nxt[ei + 2] += eb * 5

            err_nxt[e_fwd] += er
            err_nxt[e_fwd + 1] += eg
            err_nxt[e_fwd + 2] += eb

        err_cur = err_nxt

    return bytes(out)


def _dither_atkinson_bw(img: Image.Image) -> bytes:
    """Clean Atkinson dithering (6/8 error diffusion) tuned for B&W text/tables/diagrams."""
    w, h = img.size
    gray = img.convert("L").tobytes()
    out = bytearray(w * h)

    pad = w + 4
    err0 = [0] * pad
    err1 = [0] * pad
    err2 = [0] * pad

    for y in range(h):
        err2 = [0] * pad
        row_base = y * w
        for x in range(w):
            sv = gray[row_base + x]
            if sv >= 242:
                out[row_base + x] = 1
                continue

            xi = x + 2
            v = sv + (err0[xi] >> 3)
            if v < 0:
                v = 0
            elif v > 255:
                v = 255

            if v >= 135:
                out[row_base + x] = 1
                e = v - 255
            else:
                out[row_base + x] = 0
                e = v

            # Distribute 1/8 to each of the 6 Atkinson neighbors (total 6/8)
            err0[xi + 1] += e
            err0[xi + 2] += e
            err1[xi - 1] += e
            err1[xi] += e
            err1[xi + 1] += e
            err2[xi] += e

        err0 = err1
        err1 = err2

    return bytes(out)


def prepare_and_dither_image(
    image_bytes: bytes,
    max_width: int = 400,
    max_height: int = 600,
    enhance_contrast: bool = True,
    dither_algorithm: str = "floyd_steinberg",
    auto_rotate_landscape: bool = False,
) -> Tuple[bytes, int, int]:
    """Process, optionally rotate landscape images, and dither to pure Spectra 6 PNG.

    Returns:
        (output_png_bytes, final_width, final_height)
    """
    with Image.open(io.BytesIO(image_bytes)) as img:
        # 1. If animated (like GIF), seek to the first frame
        if getattr(img, "is_animated", False):
            img.seek(0)

        # 2. Transpose according to EXIF orientation
        img = ImageOps.exif_transpose(img)

        # 3. Convert RGBA / CMYK / P to RGB over white background
        if img.mode in ("RGBA", "LA") or (img.mode == "P" and "transparency" in img.info):
            background = Image.new("RGB", img.size, (255, 255, 255))
            if img.mode != "RGBA":
                img = img.convert("RGBA")
            background.paste(img, mask=img.split()[-1])
            img = background
        else:
            img = img.convert("RGB")

        # 4. Smart clockwise 90° rotation for landscape photos when it substantially enlarges display area
        orig_w, orig_h = img.size
        if auto_rotate_landscape and orig_w > orig_h and orig_w >= 260 and orig_h >= 120:
            nw, nh = _fit_size(orig_w, orig_h, max_width, max_height)
            rw, rh = _fit_size(orig_h, orig_w, max_width, max_height)
            if (rw * rh) > (nw * nh) * 1.15:
                img = img.rotate(-90, expand=True)

        # 5. Proportional scaling to fit within (max_width, max_height)
        img.thumbnail((max_width, max_height), Image.Resampling.LANCZOS)
        width, height = img.size

        # 6. Auto-detect grayscale/table/diagram images
        is_bw = enhance_contrast and _is_mostly_grayscale(img)

        # 7. E-Ink pre-processing (shadow lift + saturation boost + mild contrast/sharpness)
        if enhance_contrast:
            img = img.point(_GAMMA_LUT_RGB)
            if not is_bw:
                img = ImageEnhance.Color(img).enhance(1.18)
            img = ImageEnhance.Contrast(img).enhance(1.12)
            img = ImageEnhance.Sharpness(img).enhance(1.25)

        # 8. Dither to pure 6-color Spectra 6 palette indices
        if dither_algorithm == "none":
            raw = img.tobytes()
            out_indices = bytearray(width * height)
            lut = _BW_LUT if is_bw else _COLOR_LUT
            for i in range(width * height):
                p = i * 3
                out_indices[i] = lut[((raw[p] >> 3) << 10) | ((raw[p + 1] >> 3) << 5) | (raw[p + 2] >> 3)]
            indices = bytes(out_indices)
        elif is_bw:
            indices = _dither_atkinson_bw(img)
        else:
            indices = _dither_serpentine_fs(img, _COLOR_LUT)

        # 9. Pack into palette mode "P" PNG with pure Spectra 6 RGB palette
        dithered = Image.frombytes("P", (width, height), indices)
        dithered.putpalette(_SPECTRA6_PALETTE_BYTES)

        out_buf = io.BytesIO()
        dithered.save(out_buf, format="PNG", optimize=True)
        return out_buf.getvalue(), width, height
