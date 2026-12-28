#!/usr/bin/env python3
"""
Merge ESP32-S3 PlatformIO build artifacts into a single 0x0000-flashable
firmware image for M5Burner release (M5Stack PaperColor).

Layout (ESP32-S3, 16MB Flash, QIO/OPI):
  0x00000  bootloader.bin
  0x08000  partitions.bin
  0x0E000  boot_app0.bin
  0x10000  firmware.bin

Usage:
  python scripts/merge_firmware.py
  python scripts/merge_firmware.py --version v1.1.0
  python scripts/merge_firmware.py --out release/custom_name.bin
"""

from __future__ import annotations

import argparse
import hashlib
import os
import sys
from pathlib import Path

ROOT_DIR = Path(__file__).resolve().parent.parent
DEFAULT_BUILD_DIR = ROOT_DIR / ".pio" / "build" / "m5stack-papercolor"
DEFAULT_RELEASE_DIR = ROOT_DIR / "release"

SEGMENTS = [
    (0x00000, "bootloader.bin"),
    (0x08000, "partitions.bin"),
    (0x0E000, "boot_app0.bin"),
    (0x10000, "firmware.bin"),
]


def find_boot_app0(build_dir: Path) -> Path | None:
    """Locate boot_app0.bin in build dir or PlatformIO packages."""
    candidates: list[Path] = [
        build_dir / "boot_app0.bin",
    ]

    pio_home = Path(os.environ.get("PLATFORMIO_CORE_DIR", Path.home() / ".platformio"))
    pkg_dir = pio_home / "packages"
    if pkg_dir.exists():
        for pattern in (
            "framework-arduinoespressif32/tools/partitions/boot_app0.bin",
            "framework-arduinoespressif32*/tools/partitions/boot_app0.bin",
        ):
            candidates.extend(sorted(pkg_dir.glob(pattern)))

    for p in candidates:
        if p.is_file():
            return p
    return None


def merge_bins(build_dir: Path, out_path: Path) -> None:
    resolved: list[tuple[int, str, Path]] = []
    for offset, name in SEGMENTS:
        if name == "boot_app0.bin":
            p = find_boot_app0(build_dir)
        else:
            p = build_dir / name

        if p is None or not p.is_file():
            raise FileNotFoundError(
                f"Missing required binary '{name}'. Please run `pio run` first. "
                f"(searched in {build_dir})"
            )
        resolved.append((offset, name, p))

    # Compute total image size and verify no overlapping segments
    total_size = 0
    for idx, (offset, name, path) in enumerate(resolved):
        size = path.stat().st_size
        end = offset + size
        if idx + 1 < len(resolved):
            next_offset, next_name, _ = resolved[idx + 1]
            if end > next_offset:
                raise ValueError(
                    f"Segment overlap: {name} ends at 0x{end:X}, "
                    f"exceeds {next_name} start 0x{next_offset:X}"
                )
        if end > total_size:
            total_size = end

    # Fill gaps with 0xFF (NOR Flash erased state)
    merged = bytearray(b"\xFF" * total_size)
    print("\n=== PaperFeed M5Burner Firmware Merge ===")
    print(f"Build dir : {build_dir}")
    print("Segments  :")
    for offset, name, path in resolved:
        data = path.read_bytes()
        merged[offset : offset + len(data)] = data
        print(f"  0x{offset:05X}  {len(data):>9,d} bytes  <- {path}")

    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_bytes(merged)

    sha256 = hashlib.sha256(merged).hexdigest()

    # Cross-check against PlatformIO's firmware.factory.bin if present
    factory_bin = build_dir / "firmware.factory.bin"
    match_note = ""
    if factory_bin.is_file():
        factory_bytes = factory_bin.read_bytes()
        if factory_bytes == bytes(merged):
            match_note = " (byte-for-byte identical to firmware.factory.bin)"

    print("-----------------------------------------")
    print(f"Output    : {out_path}")
    print(f"Size      : {len(merged):,d} bytes ({len(merged) / 1024 / 1024:.2f} MB){match_note}")
    print(f"SHA-256   : {sha256}")
    print("M5Burner  : Chip=ESP32-S3 | Flash Offset=0x0000 | Flash Size=16MB")
    print("=========================================\n")


def main() -> int:
    parser = argparse.ArgumentParser(description="Merge M5PaperColor firmware for M5Burner.")
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=DEFAULT_BUILD_DIR,
        help="PlatformIO build directory (default: .pio/build/m5stack-papercolor)",
    )
    parser.add_argument(
        "--version",
        type=str,
        default="v1.0.0",
        help="Version tag used in default output filename (default: v1.0.0)",
    )
    parser.add_argument(
        "--out",
        type=Path,
        default=None,
        help="Explicit output .bin file path",
    )
    args = parser.parse_args()

    out_path = args.out or (
        DEFAULT_RELEASE_DIR / f"PaperFeed_PaperColor_{args.version}_merged.bin"
    )

    try:
        merge_bins(args.build_dir, out_path)
    except Exception as exc:
        print(f"[ERROR] {exc}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
