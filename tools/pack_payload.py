#!/usr/bin/env python3
"""Pack Udon Wubi86 runtime artifacts into an LZMS-compressed resource payload."""

from __future__ import annotations

import argparse
import ctypes
from ctypes import wintypes
import os
import struct

COMPRESS_ALGORITHM_LZMS = 5
MAGIC = b"UDPAK01\x00"


def compress_lzms(raw: bytes) -> bytes:
    cabinet = ctypes.WinDLL("cabinet", use_last_error=True)

    CreateCompressor = cabinet.CreateCompressor
    CreateCompressor.argtypes = [wintypes.DWORD, ctypes.c_void_p, ctypes.POINTER(ctypes.c_void_p)]
    CreateCompressor.restype = wintypes.BOOL

    Compress = cabinet.Compress
    Compress.argtypes = [
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.POINTER(ctypes.c_size_t),
    ]
    Compress.restype = wintypes.BOOL

    CloseCompressor = cabinet.CloseCompressor
    CloseCompressor.argtypes = [ctypes.c_void_p]
    CloseCompressor.restype = wintypes.BOOL

    handle = ctypes.c_void_p()
    if not CreateCompressor(COMPRESS_ALGORITHM_LZMS, None, ctypes.byref(handle)):
        raise ctypes.WinError(ctypes.get_last_error())

    try:
        needed = ctypes.c_size_t(0)
        Compress(handle, raw, len(raw), None, 0, ctypes.byref(needed))
        out_buf = (ctypes.c_ubyte * needed.value)()
        written = ctypes.c_size_t(0)
        if not Compress(handle, raw, len(raw), out_buf, needed.value, ctypes.byref(written)):
            raise ctypes.WinError(ctypes.get_last_error())
        return bytes(out_buf[: written.value])
    finally:
        CloseCompressor(handle)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--dist-dir", required=True)
    parser.add_argument("--out-bin", required=True)
    parser.add_argument("--out-rc", required=True)
    args = parser.parse_args()

    entries = [
        ("Wubi86Daemon.exe", os.path.join(args.dist_dir, "Wubi86Daemon.exe")),
        ("Wubi86TSF_x64.dll", os.path.join(args.dist_dir, "Wubi86TSF_x64.dll")),
        ("Wubi86TSF_x86.dll", os.path.join(args.dist_dir, "Wubi86TSF_x86.dll")),
        ("data\\wubi86.wbdic", os.path.join(args.dist_dir, "data", "wubi86.wbdic")),
        ("data\\pinyin.txt", os.path.join(args.dist_dir, "data", "pinyin.txt")),
        ("data\\emoji.txt", os.path.join(args.dist_dir, "data", "emoji.txt")),
    ]

    archive = bytearray()
    archive.extend(MAGIC)
    archive.extend(struct.pack("<I", len(entries)))
    for rel_path, full_path in entries:
        with open(full_path, "rb") as f:
            data = f.read()
        rel_bytes = rel_path.encode("utf-8")
        archive.extend(struct.pack("<I", len(rel_bytes)))
        archive.extend(rel_bytes)
        archive.extend(struct.pack("<Q", len(data)))
        archive.extend(data)

    raw_bytes = bytes(archive)
    compressed = compress_lzms(raw_bytes)

    os.makedirs(os.path.dirname(os.path.abspath(args.out_bin)), exist_ok=True)
    with open(args.out_bin, "wb") as f:
        f.write(struct.pack("<Q", len(raw_bytes)))
        f.write(compressed)

    rc_dir = os.path.dirname(os.path.abspath(args.out_rc))
    os.makedirs(rc_dir, exist_ok=True)
    rel_bin = os.path.relpath(args.out_bin, rc_dir).replace("\\", "/")
    root_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    ico_path = os.path.join(root_dir, "assets", "udon.ico")
    rel_ico = os.path.relpath(ico_path, rc_dir).replace("\\", "/")
    with open(args.out_rc, "w", encoding="utf-8", newline="\n") as rc:
        if os.path.exists(ico_path):
            rc.write(f'100 ICON "{rel_ico}"\n')
        rc.write(f'101 RCDATA "{rel_bin}"\n')

    ratio = (len(compressed) * 100.0) / max(1, len(raw_bytes))
    print(
        f"Packed {len(entries)} files: {len(raw_bytes) / (1024*1024):.2f} MB -> "
        f"{len(compressed) / (1024*1024):.2f} MB LZMS ({ratio:.1f}%)"
    )


if __name__ == "__main__":
    main()
