#!/usr/bin/env python3
"""Fetch and verify upstream ESP firmware binaries for ESP ToyBox (/hub/).

Keeps zero third-party .bin files in Git: run locally before previewing or
inside GitHub Actions Pages builds.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import pathlib
import struct
import sys
import urllib.request

NAT_RAW = "https://raw.githubusercontent.com/martin-ger/esp32_nat_router/master"
WLED_BOOT_RAW = "https://raw.githubusercontent.com/wled/WLED-WebInstaller/master/bin/boot"
WLED_REL = "https://github.com/wled/WLED/releases/download/v16.1.0"

FLASH_SIZE_NIBBLE = {4: 2, 8: 3, 16: 4, 32: 5}


def fetch_bytes(url: str) -> bytes:
    req = urllib.request.Request(url, headers={"User-Agent": "RoomGuard-ToyBox/1.0"})
    with urllib.request.urlopen(req, timeout=60) as resp:
        data = resp.read()
    if not data:
        raise RuntimeError(f"Empty response from {url}")
    return data


def patch_bootloader_flash_size(raw: bytes, size_mb: int) -> bytes:
    """Re-flag an ESP32-family bootloader image header for a target flash size.

    Mirrors wled/WLED-WebInstaller's patchBootloaderFlashSize:
      - byte 3 upper nibble stores flash size code (4MB=2, 8MB=3, 16MB=4, 32MB=5)
      - byte 23 == 1 means a 32-byte SHA-256 digest is appended at the end
    """
    if size_mb not in FLASH_SIZE_NIBBLE:
        raise ValueError(f"Unsupported flash size: {size_mb}MB")
    if len(raw) < 32 or raw[0] != 0xE9:
        raise ValueError("Not a valid ESP bootloader image (bad magic byte)")

    data = bytearray(raw)
    nibble = FLASH_SIZE_NIBBLE[size_mb]
    data[3] = (data[3] & 0x0F) | (nibble << 4)

    num_segments = data[1]
    append_digest = data[23]
    pos = 24
    for _ in range(num_segments):
        seg_len = struct.unpack_from("<I", data, pos + 4)[0]
        pos += 8 + seg_len
        if pos > len(data):
            raise ValueError("Truncated bootloader segment data")

    # Align to 16-byte boundary including checksum byte
    rem = (pos + 1) % 16
    if rem != 0:
        pos += 16 - rem
    checksum_end = pos + 1  # byte at `pos` is the XOR checksum (covers segments only)

    if append_digest == 1:
        expected_len = checksum_end + 32
        if len(data) != expected_len:
            raise ValueError(
                f"Unexpected bootloader digest layout: len={len(data)}, expected={expected_len}"
            )
        digest = hashlib.sha256(bytes(data[:checksum_end])).digest()
        data[checksum_end:expected_len] = digest

    return bytes(data)


def parse_partition_table(raw: bytes) -> dict[str, int]:
    """Parse standard ESP-IDF 32-byte partition table entries."""
    entries: dict[str, int] = {}
    for off in range(0, len(raw) - 31, 32):
        magic = raw[off : off + 2]
        if magic == b"\xff\xff":
            break
        if magic == b"\xeb\xeb":
            continue  # MD5 record
        if magic != b"\xaa\x50":
            continue
        _ptype, subtype, addr, _size = struct.unpack_from("<BBII", raw, off + 2)
        name_raw = raw[off + 12 : off + 28].split(b"\x00", 1)[0]
        name = name_raw.decode("ascii", errors="ignore").strip()
        if name:
            entries[name] = addr
        elif _ptype == 1 and subtype == 0:
            entries["otadata"] = addr
    return entries


def write_file(path: pathlib.Path, data: bytes) -> dict[str, object]:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    return {
        "sizeBytes": len(data),
        "sha256": hashlib.sha256(data).hexdigest(),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Fetch verified firmware binaries for ESP ToyBox.")
    parser.add_argument(
        "--out",
        default=str(pathlib.Path(__file__).resolve().parent.parent / "web" / "hub" / "firmware"),
        help="Output directory (default: web/hub/firmware)",
    )
    args = parser.parse_args()
    out_dir = pathlib.Path(args.out).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    checksums: dict[str, dict[str, object]] = {}

    # 1. martin-ger/esp32_nat_router (v2.5.0, master pre-built targets)
    nat_targets = {
        "esp32c5": "firmware_esp32c5",
        "esp32s3": "firmware_esp32s3",
        "esp32c3": "firmware_esp32c3",
        "esp32": "firmware_esp32",
    }
    nat_files = [
        "bootloader.bin",
        "partition-table.bin",
        "ota_data_initial.bin",
        "esp32_nat_router.bin",
    ]
    for chip, remote_dir in nat_targets.items():
        pt_bytes = None
        for fname in nat_files:
            url = f"{NAT_RAW}/{remote_dir}/{fname}"
            rel = f"nat-router/{chip}/{fname}"
            print(f"Fetching {rel} ...")
            data = fetch_bytes(url)
            checksums[rel] = write_file(out_dir / rel, data)
            if fname == "partition-table.bin":
                pt_bytes = data
        parts = parse_partition_table(pt_bytes or b"")
        otadata_off = parts.get("otadata")
        app_off = parts.get("ota_0") or parts.get("factory")
        if otadata_off != 0xF000 or app_off != 0x20000:
            raise RuntimeError(
                f"NAT Router {chip} partition mismatch: parsed={parts} (expected otadata=0xf000, ota_0=0x20000)"
            )
        print(f"  [OK] nat-router/{chip} offsets verified: otadata=0x{otadata_off:x}, app=0x{app_off:x}")

    # 2. wled/WLED v16.1.0 + wled/WLED-WebInstaller canonical bootloaders
    print("Fetching wled/common/boot_app0.bin ...")
    boot_app0 = fetch_bytes(f"{WLED_BOOT_RAW}/boot_app0.bin")
    checksums["wled/common/boot_app0.bin"] = write_file(out_dir / "wled/common/boot_app0.bin", boot_app0)

    wled_specs = [
        {
            "chip": "esp32s3",
            "bootloader_url": f"{WLED_BOOT_RAW}/bootloaders/esp32-s3/bootloader_s3.bin",
            "bootloader_out": "bootloader.bin",
            "patch_mb": None,
            "part_url": f"{WLED_BOOT_RAW}/partitions/partitions_s3_8m.bin",
            "part_out": "partitions_s3_8m.bin",
            "fw_url": f"{WLED_REL}/WLED_16.1.0_ESP32-S3_8MB_none.bin",
            "fw_out": "WLED_16.1.0_ESP32-S3_8MB_none.bin",
        },
        {
            "chip": "esp32c3",
            "bootloader_url": f"{WLED_BOOT_RAW}/bootloaders/esp32-c3/bootloader_c3_8m.bin",
            "bootloader_out": "bootloader_4m.bin",
            "patch_mb": 4,
            "part_url": f"{WLED_BOOT_RAW}/partitions/partitions_c3_4m.bin",
            "part_out": "partitions_c3_4m.bin",
            "fw_url": f"{WLED_REL}/WLED_16.1.0_ESP32-C3.bin",
            "fw_out": "WLED_16.1.0_ESP32-C3.bin",
        },
        {
            "chip": "esp32",
            "bootloader_url": f"{WLED_BOOT_RAW}/bootloaders/esp32/bootloader_esp32_8m.bin",
            "bootloader_out": "bootloader_4m.bin",
            "patch_mb": 4,
            "part_url": f"{WLED_BOOT_RAW}/partitions/partitions_c3_4m.bin",
            "part_out": "partitions_c3_4m.bin",
            "fw_url": f"{WLED_REL}/WLED_16.1.0_ESP32.bin",
            "fw_out": "WLED_16.1.0_ESP32.bin",
        },
    ]

    for spec in wled_specs:
        chip = spec["chip"]
        bl_rel = f"wled/{chip}/{spec['bootloader_out']}"
        print(f"Fetching {bl_rel} ...")
        bl_data = fetch_bytes(spec["bootloader_url"])
        if spec["patch_mb"] is not None:
            bl_data = patch_bootloader_flash_size(bl_data, spec["patch_mb"])
            print(f"  patched flash size nibble -> {spec['patch_mb']}MB (SHA-256 recomputed)")
        checksums[bl_rel] = write_file(out_dir / bl_rel, bl_data)

        pt_rel = f"wled/{chip}/{spec['part_out']}"
        print(f"Fetching {pt_rel} ...")
        pt_data = fetch_bytes(spec["part_url"])
        checksums[pt_rel] = write_file(out_dir / pt_rel, pt_data)

        fw_rel = f"wled/{chip}/{spec['fw_out']}"
        print(f"Fetching {fw_rel} ...")
        fw_data = fetch_bytes(spec["fw_url"])
        checksums[fw_rel] = write_file(out_dir / fw_rel, fw_data)

        parts = parse_partition_table(pt_data)
        otadata_off = parts.get("otadata")
        app_off = parts.get("app0") or parts.get("ota_0")
        if otadata_off != 0xE000 or app_off != 0x10000:
            raise RuntimeError(
                f"WLED {chip} partition mismatch: parsed={parts} (expected otadata=0xe000, app0=0x10000)"
            )
        print(f"  [OK] wled/{chip} offsets verified: otadata=0x{otadata_off:x}, app=0x{app_off:x}")

    (out_dir / "checksums.json").write_text(
        json.dumps(checksums, indent=2, sort_keys=True) + "\n", encoding="utf-8"
    )
    total_bytes = sum(int(v["sizeBytes"]) for v in checksums.values())
    print(f"DONE: {len(checksums)} files verified ({total_bytes / (1024 * 1024):.2f} MB) -> {out_dir}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
