"""Spectra 6 Color Palette Mapping and Floyd-Steinberg Error Diffusion Dithering."""

from __future__ import annotations

import io
from typing import Literal, Optional, Tuple
from PIL import Image, ImageEnhance, ImageOps

# Spectra 6 Color Palette (Black, White, Green, Blue, Red, Yellow)
# Calibrated RGB coordinates tailored for E-Ink Spectra 6 color micro-cups
SPECTRA_6_PALETTE_RGB = [
    (0, 0, 0),        # 0: Black
    (255, 255, 255),  # 1: White
    (17, 136, 51),    # 2: Green
    (34, 68, 204),    # 3: Blue
    (204, 34, 34),    # 4: Red
    (238, 204, 17),   # 5: Yellow
]


def _build_spectra6_palette_image() -> Image.Image:
    """Create a 1x1 palette template image containing the 6 Spectra 6 colors."""
    palette_data = []
    for r, g, b in SPECTRA_6_PALETTE_RGB:
        palette_data.extend([r, g, b])
    # Pad to 256 colors (768 bytes total)
    palette_data.extend([0] * (768 - len(palette_data)))

    pal_img = Image.new("P", (1, 1))
    pal_img.putpalette(palette_data)
    return pal_img


SPECTRA6_PALETTE_IMG = _build_spectra6_palette_image()


def prepare_and_dither_image(
    image_bytes: bytes,
    max_width: int = 400,
    max_height: int = 600,
    enhance_contrast: bool = True,
    dither_algorithm: str = "floyd_steinberg",
) -> Tuple[bytes, int, int]:
    """Process, resize, and convert arbitrary image to Spectra 6 color-dithered PNG.

    Returns:
        (output_png_bytes, final_width, final_height)
    """
    with Image.open(io.BytesIO(image_bytes)) as img:
        # 1. If it's animated (like GIF), seek to the first frame
        if getattr(img, "is_animated", False):
            img.seek(0)

        # 2. Transpose according to EXIF orientation
        img = ImageOps.exif_transpose(img)

        # 3. Convert RGBA / CMYK / P to RGB with white background
        if img.mode in ("RGBA", "LA") or (img.mode == "P" and "transparency" in img.info):
            background = Image.new("RGB", img.size, (255, 255, 255))
            if img.mode != "RGBA":
                img = img.convert("RGBA")
            background.paste(img, mask=img.split()[-1])
            img = background
        else:
            img = img.convert("RGB")

        # 4. Proportional scaling to fit within (max_width, max_height)
        img.thumbnail((max_width, max_height), Image.Resampling.LANCZOS)
        width, height = img.size

        # 5. Mild contrast enhancement to keep text & fine lines legible after dithering
        if enhance_contrast:
            enhancer = ImageEnhance.Contrast(img)
            img = enhancer.enhance(1.15)
            sharpener = ImageEnhance.Sharpness(img)
            img = sharpener.enhance(1.2)

        # 6. Quantize to Spectra 6 palette with Floyd-Steinberg error diffusion
        dither_flag = Image.Dither.FLOYDSTEINBERG if dither_algorithm == "floyd_steinberg" else Image.Dither.NONE
        dithered = img.quantize(palette=SPECTRA6_PALETTE_IMG, dither=dither_flag)

        # 7. Save to optimized clean PNG without metadata
        out_buf = io.BytesIO()
        dithered.save(out_buf, format="PNG", optimize=True)
        return out_buf.getvalue(), width, height

