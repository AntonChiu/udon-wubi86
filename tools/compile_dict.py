#!/usr/bin/env python3
"""Compile Rime wubi86.dict.yaml into a zero-copy O(1) 25-base binary dictionary (.wbdic)."""

from __future__ import annotations

import os
import re
import struct
import sys
from collections import defaultdict

MAGIC = b"WBDIC86\x00"
VERSION = 1
SLOT_OFFSETS = (0, 0, 25, 650, 16275)
TOTAL_SLOTS = 406900  # 25 + 625 + 15625 + 390625
VALID_CODE_RE = re.compile(r"^[a-y]{1,4}$")
UINT32_MAX = 0xFFFFFFFF


def code_to_slot(code: str) -> int:
    length = len(code)
    val = 0
    for ch in code:
        val = val * 25 + (ord(ch) - ord("a"))
    return SLOT_OFFSETS[length] + val


def align8(value: int) -> int:
    return (value + 7) & ~7


def first2(stem: str) -> str:
    if len(stem) >= 2:
        return stem[:2]
    return stem[0] * 2


def encode_phrase_from_stems(phrase: str, stems_map: dict[int, str]) -> str | None:
    cps = [ord(c) for c in phrase if not c.isspace()]
    if not cps:
        return None
    char_stems: list[str] = []
    for cp in cps:
        s = stems_map.get(cp)
        if not s:
            return None
        char_stems.append(s)
    n = len(char_stems)
    if n == 1:
        return char_stems[0]
    if n == 2:
        return first2(char_stems[0]) + first2(char_stems[1])
    if n == 3:
        return char_stems[0][0] + char_stems[1][0] + first2(char_stems[2])
    return char_stems[0][0] + char_stems[1][0] + char_stems[2][0] + char_stems[-1][0]


def parse_dict(yaml_path: str):
    # slot -> { text -> (max_weight, is_single_char) }
    slot_buckets: dict[int, dict[str, tuple[int, bool]]] = defaultdict(dict)
    # codepoint -> list of (code, weight)
    char_codes: dict[int, list[tuple[str, int]]] = defaultdict(list)
    explicit_stems: dict[int, str] = {}

    in_body = False
    with open(yaml_path, "r", encoding="utf-8") as f:
        for raw_line in f:
            line = raw_line.rstrip("\r\n")
            if not in_body:
                if line == "...":
                    in_body = True
                continue
            if not line or line.startswith("#"):
                continue

            parts = line.split("\t")
            if len(parts) < 2:
                continue

            text = parts[0]
            code = parts[1].strip().lower()
            if not text or not VALID_CODE_RE.match(code):
                continue

            weight = 0
            if len(parts) >= 3 and parts[2].strip():
                try:
                    weight = max(0, min(UINT32_MAX, int(parts[2].strip())))
                except ValueError:
                    weight = 0

            is_single = len(text) == 1
            slot = code_to_slot(code)
            bucket = slot_buckets[slot]
            prev = bucket.get(text)
            if prev is None or weight > prev[0]:
                bucket[text] = (weight, is_single)

            if is_single:
                cp = ord(text)
                char_codes[cp].append((code, weight))
                if len(parts) >= 4 and parts[3].strip():
                    stem = parts[3].strip().lower()
                    if VALID_CODE_RE.match(stem):
                        explicit_stems[cp] = stem

    # Resolve final stem for every single character
    stems_map: dict[int, str] = {}
    for cp, entries in char_codes.items():
        # Pick longest valid code, tie-breaking by highest weight
        best_code, _ = max(entries, key=lambda item: (len(item[0]), item[1]))
        exp = explicit_stems.get(cp)
        if exp and (not best_code.startswith(exp) or len(best_code) < len(exp)):
            stems_map[cp] = exp
        else:
            stems_map[cp] = best_code

    return slot_buckets, stems_map


NOISY_LEGACY_SUBSTRINGS = (
    "本帖",
    "版主",
    "发帖",
    "回帖",
    "原帖",
    "阅读权限",
    "在线时间",
    "注册时间",
    "最后发表",
    "此主题",
    "收藏本页",
    "本论坛",
    "本站",
    "灌水",
    "贡献值",
    "经验值",
    "下载次数",
    "浏览次数",
    "文章来源",
    "相关图片",
    "友情链接",
    "版权归",
    "软件类别",
    "免费版",
    "江泽民",
    "邓小平",
    "三个代表",
    "十一五",
)


def is_noisy_legacy_phrase(text: str) -> bool:
    if len(text) == 2 and (text[0] in "的了" or text[1] in "的了"):
        return True
    return any(sub in text for sub in NOISY_LEGACY_SUBSTRINGS)


def merge_extra_dir(
    extra_dir: str,
    slot_buckets: dict[int, dict[str, tuple[int, bool]]],
    stems_map: dict[int, str],
) -> int:
    if not extra_dir or not os.path.isdir(extra_dir):
        return 0

    all_files = sorted(
        f for f in os.listdir(extra_dir)
        if f.endswith(".yaml") or f.endswith(".txt")
    )
    jidian_files = [f for f in all_files if f.startswith("wubi86_jidian") and f.endswith(".yaml")]
    legacy_files = [f for f in all_files if f == "modern_phrases.txt"]
    curated_files = [f for f in all_files if f == "modern_curated.txt"]
    other_files = [
        f for f in all_files
        if f not in jidian_files and f not in legacy_files and f not in curated_files
    ]

    ordered_files = (
        [(f, "jidian") for f in jidian_files]
        + [(f, "legacy") for f in legacy_files]
        + [(f, "other") for f in other_files]
        + [(f, "curated") for f in curated_files]
    )

    added = 0
    for fname, tier in ordered_files:
        fpath = os.path.join(extra_dir, fname)
        is_yaml = fname.endswith(".yaml")
        in_body = not is_yaml
        with open(fpath, "r", encoding="utf-8-sig") as f:
            for raw in f:
                line = raw.rstrip("\r\n")
                if not in_body:
                    if line == "...":
                        in_body = True
                    continue
                if not line or line.startswith("#"):
                    continue

                parts = line.split("\t")
                text = parts[0].strip()
                # Never inject single-character entries so 1/2/3-code JianMa stays intact
                if len(text) < 2:
                    continue

                code = ""
                raw_weight = 100
                if len(parts) >= 2 and VALID_CODE_RE.match(parts[1].strip().lower()):
                    code = parts[1].strip().lower()
                    if len(parts) >= 3 and parts[2].strip().isdigit():
                        raw_weight = int(parts[2].strip())
                else:
                    code = encode_phrase_from_stems(text, stems_map) or ""
                    if len(parts) >= 2 and parts[1].strip().isdigit():
                        raw_weight = int(parts[1].strip())

                # Only insert multi-char extra phrases into 4-code slots
                if len(code) != 4 or not VALID_CODE_RE.match(code):
                    continue

                if tier == "legacy":
                    if raw_weight < 1000 or is_noisy_legacy_phrase(text):
                        continue
                    scaled_weight = max(50_000, min(400_000, raw_weight // 2))
                elif tier == "jidian":
                    scaled_weight = max(120_000, min(2_000_000, raw_weight * 15_000))
                elif tier == "curated":
                    scaled_weight = max(15_000_000, min(35_000_000, raw_weight * 100_000))
                else:
                    scaled_weight = max(50_000, min(3_000_000, raw_weight * 500))

                slot = code_to_slot(code)
                bucket = slot_buckets[slot]
                if text not in bucket:
                    bucket[text] = (scaled_weight, False)
                    added += 1
                elif tier == "curated":
                    prev_w, _ = bucket[text]
                    if scaled_weight > prev_w:
                        bucket[text] = (scaled_weight, False)
    return added


def compile_wbdic(yaml_path: str, out_path: str, extra_dir: str | None = None) -> None:
    slot_buckets, stems_map = parse_dict(yaml_path)
    if extra_dir is None:
        candidate_extra = os.path.join(os.path.dirname(os.path.abspath(yaml_path)), "extra")
        if os.path.isdir(candidate_extra):
            extra_dir = candidate_extra
    extra_added = merge_extra_dir(extra_dir or "", slot_buckets, stems_map)

    # Deduplicated UTF-8 string pool
    string_pool = bytearray()
    string_cache: dict[str, tuple[int, int]] = {}

    def intern_str(s: str) -> tuple[int, int]:
        cached = string_cache.get(s)
        if cached is not None:
            return cached
        raw = s.encode("utf-8")
        offset = len(string_pool)
        string_pool.extend(raw)
        entry = (offset, len(raw))
        string_cache[s] = entry
        return entry

    slots_data = bytearray(TOTAL_SLOTS * 8)
    candidates_list: list[tuple[int, int, int, int]] = []

    populated_slots = 0
    for slot_idx, bucket in slot_buckets.items():
        if not bucket:
            continue
        populated_slots += 1
        # Sort by weight descending, then single char first, then text
        sorted_items = sorted(
            bucket.items(),
            key=lambda kv: (-kv[1][0], 0 if kv[1][1] else 1, kv[0]),
        )
        entry_offset = len(candidates_list)
        entry_count = len(sorted_items)
        struct.pack_into("<II", slots_data, slot_idx * 8, entry_offset, entry_count)

        for text, (weight, is_single) in sorted_items:
            str_off, str_len = intern_str(text)
            if str_len > 0xFFFF:
                raise ValueError(f"Text too long: {text!r}")
            flags = 1 if is_single else 0
            candidates_list.append((str_off, str_len, flags, weight))

    sorted_stems = sorted(stems_map.items(), key=lambda kv: kv[0])

    header_size = 72
    slots_offset = align8(header_size)
    candidates_offset = align8(slots_offset + len(slots_data))
    stems_offset = align8(candidates_offset + len(candidates_list) * 12)
    string_pool_offset = align8(stems_offset + len(sorted_stems) * 8)

    header = struct.pack(
        "<8sIIIII4xQQQQQ",
        MAGIC,
        VERSION,
        TOTAL_SLOTS,
        len(candidates_list),
        len(sorted_stems),
        len(string_pool),
        slots_offset,
        candidates_offset,
        stems_offset,
        string_pool_offset,
        0,
    )
    assert len(header) == header_size

    candidates_buf = bytearray(len(candidates_list) * 12)
    for i, (str_off, str_len, flags, weight) in enumerate(candidates_list):
        struct.pack_into("<IHHI", candidates_buf, i * 12, str_off, str_len, flags, weight)

    stems_buf = bytearray(len(sorted_stems) * 8)
    for i, (cp, stem) in enumerate(sorted_stems):
        stem_bytes = stem.encode("ascii")[:4].ljust(4, b"\x00")
        struct.pack_into("<I4s", stems_buf, i * 8, cp, stem_bytes)

    os.makedirs(os.path.dirname(os.path.abspath(out_path)), exist_ok=True)
    with open(out_path, "wb") as out:
        out.write(header)
        out.write(b"\x00" * (slots_offset - len(header)))
        out.write(slots_data)
        out.write(b"\x00" * (candidates_offset - (slots_offset + len(slots_data))))
        out.write(candidates_buf)
        out.write(b"\x00" * (stems_offset - (candidates_offset + len(candidates_buf))))
        out.write(stems_buf)
        out.write(b"\x00" * (string_pool_offset - (stems_offset + len(stems_buf))))
        out.write(string_pool)

    file_size = os.path.getsize(out_path)
    print(f"Compiled {out_path} ({file_size / (1024 * 1024):.2f} MB)")
    print(f"  Populated slots : {populated_slots} / {TOTAL_SLOTS}")
    print(f"  Candidates      : {len(candidates_list)} (+{extra_added} from extra vocab)")
    print(f"  Character stems : {len(sorted_stems)}")
    print(f"  String pool     : {len(string_pool)} bytes")

    # Self-checks
    checks = {
        "哈基米": "kaoy",
        "乌冬五笔": "qtgt",
        "乌冬小助手": "qtir",
        "中国": "khlg",
        "计算机": "ytsm",
        "状态栏": "udsu",
    }
    for phrase, expected in checks.items():
        got = encode_phrase_from_stems(phrase, stems_map)
        print(f"  Self-check '{phrase}' -> {got} (expected {expected})")
        if got != expected:
            raise RuntimeError(f"Self-check failed for {phrase}: got {got}, expected {expected}")

    # Verify curated modern phrases are present and rank #1 in their slots
    for phrase in ("状态栏", "点赞", "公众号", "弹幕", "笑死", "提示词"):
        code = encode_phrase_from_stems(phrase, stems_map)
        if not code:
            raise RuntimeError(f"Failed to encode self-check phrase '{phrase}'")
        bucket = slot_buckets.get(code_to_slot(code), {})
        if phrase not in bucket:
            raise RuntimeError(f"Missing '{phrase}' in slot '{code}'")
        sorted_bucket = sorted(
            bucket.items(),
            key=lambda kv: (-kv[1][0], 0 if kv[1][1] else 1, kv[0]),
        )
        if sorted_bucket[0][0] != phrase:
            raise RuntimeError(
                f"Expected '{phrase}' to rank #1 in '{code}', got '{sorted_bucket[0][0]}'"
            )


if __name__ == "__main__":
    import argparse

    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    if hasattr(sys.stderr, "reconfigure"):
        sys.stderr.reconfigure(encoding="utf-8", errors="replace")

    parser = argparse.ArgumentParser()
    parser.add_argument("yaml_path")
    parser.add_argument("out_path")
    parser.add_argument("--extra-dir", default=None)
    args = parser.parse_args()
    compile_wbdic(args.yaml_path, args.out_path, args.extra_dir)
