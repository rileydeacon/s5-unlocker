#!/usr/bin/env python3
"""Compile an ARMv7-R Thumb-2 C plugin and pack it into a relocatable .S5P file.

Offline only. Zero camera I/O, zero flash writes, zero Panasonic firmware bytes.
Uses two-base static linking (0x10000000 vs 0x20000000) to extract exact 32-bit
word relocations cleanly with stock macOS Xcode CLT (xcrun clang + xcrun ld).
"""
from __future__ import annotations

import argparse
import pathlib
import re
import struct
import subprocess
import tempfile
import zlib

HERE = pathlib.Path(__file__).resolve().parent
BUILD_PLUGINS = HERE.parents[2] / ".build" / "v3" / "plugins"

S5P_MAGIC = 0x31503553  # "S5P1"
S5P_ABI_VER = 1
S5P_HDR_FMT = "<IHHIIIII16s"
S5P_HDR_SIZE = struct.calcsize(S5P_HDR_FMT)
assert S5P_HDR_SIZE == 44

BASE_A = 0x10000000
BASE_B = 0x20000000
BASE_DELTA = BASE_B - BASE_A

ARM_FLAGS = (
    "-target", "armv7-apple-ios10.0",
    "-march=armv7-r",
    "-mthumb",
    "-mfloat-abi=soft",
    "-mabi=aapcs",
    "-mstack-alignment=8",
    "-ffixed-r9",
    "-mno-unaligned-access",
    "-Wno-incompatible-sysroot",
    "-mno-movt",
)
C_FLAGS = ("-std=c11", "-Wall", "-Wextra", "-Werror", "-Wframe-larger-than=384", "-Os")
BARE_FLAGS = (
    "-ffreestanding",
    "-fno-builtin",
    "-mdynamic-no-pic",
    "-fno-stack-protector",
    "-fno-unwind-tables",
    "-fno-asynchronous-unwind-tables",
    "-fno-jump-tables",
    "-fno-zero-initialized-in-bss",
    "-fno-common",
)


def extract_macho_flat(blob: bytes, base: int) -> tuple[int, bytes, int]:
    """Flatten __TEXT/__DATA file-backed sections and measure __bss."""
    magic, cpu, _, filetype, ncmds, _, flags = struct.unpack_from("<7I", blob)
    if (magic, cpu, filetype) != (0xFEEDFACE, 12, 2) or (flags & 0x200000):
        raise ValueError("expected static non-PIE ARM32 Mach-O")

    file_sections: list[tuple[int, bytes]] = []
    bss_start: int | None = None
    bss_end: int = base
    cur = 28
    for _ in range(ncmds):
        cmd, cmdsize = struct.unpack_from("<2I", blob, cur)
        if cmd == 0x01:
            nsects = struct.unpack_from("<I", blob, cur + 48)[0]
            soff = cur + 56
            for _ in range(nsects):
                name, seg, addr, size, off, _, _, relocs, kind, _, _ = struct.unpack_from(
                    "<16s16s9I", blob, soff
                )
                soff += 68
                if size == 0:
                    continue
                name = name.rstrip(b"\0")
                seg = seg.rstrip(b"\0")
                if seg not in (b"__TEXT", b"__DATA"):
                    raise ValueError(f"unexpected segment {seg!r}/{name!r}")
                sec_type = kind & 0xFF
                if relocs:
                    raise ValueError(f"unresolved Mach-O relocs in {name!r}")
                if sec_type == 0x01:  # S_ZEROFILL (__bss / __common)
                    if bss_start is None or addr < bss_start:
                        bss_start = addr
                    bss_end = max(bss_end, addr + size)
                else:
                    if off + size > len(blob):
                        raise ValueError(f"section {name!r} not file-backed")
                    file_sections.append((addr, blob[off : off + size]))
        cur += cmdsize

    if not file_sections:
        raise ValueError("no __TEXT/__DATA file-backed sections found")
    file_sections.sort(key=lambda x: x[0])
    origin = file_sections[0][0]
    if origin < base or (origin & 3) != 0:
        raise ValueError(f"invalid first section address 0x{origin:08X} for base 0x{base:08X}")

    image = bytearray()
    end = origin
    for addr, data in file_sections:
        if addr < end:
            raise ValueError("overlapping sections")
        image.extend(bytes(addr - end))
        image.extend(data)
        end = addr + len(data)

    while len(image) % 4:
        image.append(0)
    end = origin + len(image)

    bss_size = 0
    if bss_start is not None:
        if bss_start < end:
            raise ValueError("BSS overlaps file-backed payload")
        bss_size = ((bss_end - end) + 3) & ~3
    return origin, bytes(image), bss_size


def find_entry_offset(macho: pathlib.Path, origin: int) -> int:
    nm = subprocess.check_output(["xcrun", "nm", "-n", str(macho)], text=True)
    matches = re.findall(r"^([0-9a-fA-F]+) [TtSs] _s5p_plugin_init$", nm, re.M)
    if len(matches) != 1:
        raise ValueError(f"expected exactly one _s5p_plugin_init symbol, found {len(matches)}")
    addr = int(matches[0], 16) & ~1
    if addr < origin:
        raise ValueError(f"_s5p_plugin_init (0x{addr:08X}) below origin 0x{origin:08X}")
    return addr - origin


def diff_relocations(origin_a: int, buf_a: bytes, buf_b: bytes) -> tuple[bytes, list[int]]:
    """Extract exact 32-bit word relocations by comparing BASE_A and BASE_B links."""
    if len(buf_a) != len(buf_b) or (len(buf_a) % 4) != 0:
        raise ValueError("two-base link sizes diverged or unaligned")
    payload = bytearray(buf_a)
    relocs: list[int] = []
    for word_idx in range(len(buf_a) // 4):
        off = word_idx * 4
        wa = struct.unpack_from("<I", buf_a, off)[0]
        wb = struct.unpack_from("<I", buf_b, off)[0]
        if wa == wb:
            continue
        if ((wb - wa) & 0xFFFFFFFF) == BASE_DELTA:
            if word_idx > 0xFFFF:
                raise ValueError(f"reloc word index {word_idx} exceeds uint16_t")
            struct.pack_into("<I", payload, off, (wa - origin_a) & 0xFFFFFFFF)
            relocs.append(word_idx)
        else:
            raise ValueError(
                f"non-word relocation at +0x{off:X}: A=0x{wa:08X}, B=0x{wb:08X} "
                "(check for split MOVW/MOVT or PC-out-of-range)"
            )
    return bytes(payload), relocs


def build_plugin(
    src_c: pathlib.Path,
    out_s5p: pathlib.Path,
    name: str,
    flags: int,
) -> dict:
    if not (1 <= len(name) < 16):
        raise ValueError("plugin name must be 1..15 ASCII chars")
    out_s5p.parent.mkdir(parents=True, exist_ok=True)

    with tempfile.TemporaryDirectory(prefix="s5p-build-") as td:
        work = pathlib.Path(td)
        obj = work / "plugin.o"
        subprocess.run(
            [
                "xcrun", "clang",
                *ARM_FLAGS, *C_FLAGS, *BARE_FLAGS,
                "-DS5U_CAMERA",
                f"-I{HERE}",
                "-c", str(src_c),
                "-o", str(obj),
            ],
            check=True,
        )

        def link_at(base: int, out_name: str) -> pathlib.Path:
            macho = work / out_name
            subprocess.run(
                [
                    "xcrun", "ld", "-arch", "armv7", "-static", "-no_pie", "-no_uuid",
                    "-pagezero_size", "0",
                    "-segalign", "0x10",
                    "-segaddr", "__TEXT", hex(base),
                    "-e", "_s5p_plugin_init",
                    "-o", str(macho), str(obj),
                ],
                check=True,
            )
            return macho

        macho_a = link_at(BASE_A, "a.macho")
        macho_b = link_at(BASE_B, "b.macho")

        origin_a, buf_a, bss_a = extract_macho_flat(macho_a.read_bytes(), BASE_A)
        origin_b, buf_b, bss_b = extract_macho_flat(macho_b.read_bytes(), BASE_B)
        if bss_a != bss_b or ((origin_b - origin_a) & 0xFFFFFFFF) != BASE_DELTA:
            raise ValueError(f"two-base layout diverged: bss={bss_a}/{bss_b}, origin=0x{origin_a:X}/0x{origin_b:X}")

        entry_off = find_entry_offset(macho_a, origin_a)
        payload, relocs = diff_relocations(origin_a, buf_a, buf_b)

    reloc_bytes = b"".join(struct.pack("<H", r) for r in relocs)
    body = reloc_bytes + payload
    crc = zlib.crc32(body) & 0xFFFFFFFF
    name_bytes = name.encode("ascii").ljust(16, b"\0")
    hdr = struct.pack(
        S5P_HDR_FMT,
        S5P_MAGIC,
        S5P_ABI_VER,
        flags,
        len(payload),
        bss_a,
        entry_off,
        len(relocs),
        crc,
        name_bytes,
    )
    blob = hdr + body
    out_s5p.write_bytes(blob)
    return {
        "out": str(out_s5p),
        "total_bytes": len(blob),
        "payload_size": len(payload),
        "bss_size": bss_a,
        "entry_off": entry_off,
        "reloc_count": len(relocs),
        "crc32": crc,
        "flags": flags,
        "name": name,
    }


def main() -> int:
    ap = argparse.ArgumentParser(description="Compile and pack an ARMv7-R .S5P plugin")
    ap.add_argument("source", type=pathlib.Path)
    ap.add_argument("--name", required=True, help="Short plugin ID (1..15 ASCII chars)")
    ap.add_argument("--flags", type=lambda s: int(s, 0), default=0, help="S5P_CAP_* bitmask")
    ap.add_argument("--out", type=pathlib.Path, default=None)
    args = ap.parse_args()
    out = args.out or (BUILD_PLUGINS / f"{args.name.upper()}.S5P")
    info = build_plugin(args.source, out, args.name, args.flags)
    print(
        f"Packed {out.name}: {info['total_bytes']} B "
        f"(payload={info['payload_size']} B, bss={info['bss_size']} B, "
        f"relocs={info['reloc_count']}, entry=+0x{info['entry_off']:X}, "
        f"crc32=0x{info['crc32']:08X})"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
