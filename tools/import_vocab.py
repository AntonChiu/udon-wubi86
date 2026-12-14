#!/usr/bin/env python3
"""Extract high-frequency modern 2-6 char CJK phrases from Rime Pinyin dicts for 86 Wubi."""

from __future__ import annotations

import argparse
import os
import re
import sys

from compile_dict import encode_phrase_from_stems, parse_dict

CJK_WORD_RE = re.compile(r"^[\u4e00-\u9fff]{2,6}$")


def collect_existing_phrases(yaml_paths: list[str]) -> set[str]:
    existing: set[str] = set()
    for path in yaml_paths:
        if not os.path.exists(path):
            continue
        in_body = False
        with open(path, "r", encoding="utf-8", errors="ignore") as f:
            for raw in f:
                line = raw.rstrip("\r\n")
                if not in_body:
                    if line == "...":
                        in_body = True
                    continue
                if not line or line.startswith("#"):
                    continue
                word = line.split("\t", 1)[0].strip()
                if word:
                    existing.add(word)
    return existing


def parse_pinyin_dict(path: str, min_weight: int, max_items: int) -> list[tuple[str, int]]:
    items: list[tuple[str, int]] = []
    if not os.path.exists(path):
        return items
    in_body = False
    with open(path, "r", encoding="utf-8", errors="ignore") as f:
        for raw in f:
            line = raw.rstrip("\r\n")
            if not in_body:
                if line == "...":
                    in_body = True
                continue
            if not line or line.startswith("#"):
                continue
            parts = line.split("\t")
            word = parts[0].strip()
            if not CJK_WORD_RE.match(word):
                continue
            weight = 100
            if len(parts) >= 3 and parts[2].strip().isdigit():
                weight = int(parts[2].strip())
            elif len(parts) == 2 and parts[1].strip().isdigit():
                weight = int(parts[1].strip())
            if weight >= min_weight:
                items.append((word, weight))
    items.sort(key=lambda kv: (-kv[1], len(kv[0]), kv[0]))
    return items[:max_items]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--base-wubi", required=True)
    parser.add_argument("--jidian-wubi", default="")
    parser.add_argument("--rime-base", required=True)
    parser.add_argument("--rime-ext", default="")
    parser.add_argument("--out", required=True)
    args = parser.parse_args()

    _, stems_map = parse_dict(args.base_wubi)
    existing = collect_existing_phrases([args.base_wubi, args.jidian_wubi])

    merged: dict[str, int] = {}
    for word, w in parse_pinyin_dict(args.rime_base, min_weight=500, max_items=55000):
        if word not in existing and encode_phrase_from_stems(word, stems_map) is not None:
            merged[word] = max(merged.get(word, 0), w)

    if args.rime_ext:
        for word, w in parse_pinyin_dict(args.rime_ext, min_weight=50, max_items=40000):
            if word not in existing and encode_phrase_from_stems(word, stems_map) is not None:
                merged[word] = max(merged.get(word, 0), w)

    # Curated modern computing / daily terms as safety net
    curated = [
        ("状态栏", 5000),
        ("工具栏", 5000),
        ("任务栏", 5000),
        ("注册表", 5000),
        ("安装包", 5000),
        ("输入法", 5000),
        ("快捷键", 5000),
        ("人工智能", 5000),
        ("大模型", 5000),
        ("云服务器", 5000),
        ("开源", 5000),
        ("小程序", 5000),
        ("朋友圈", 5000),
        ("短视频", 5000),
        ("守护进程", 5000),
    ]
    for word, w in curated:
        if word not in existing and encode_phrase_from_stems(word, stems_map) is not None:
            merged[word] = max(merged.get(word, 0), w)

    sorted_items = sorted(merged.items(), key=lambda kv: (-kv[1], kv[0]))
    os.makedirs(os.path.dirname(os.path.abspath(args.out)), exist_ok=True)
    with open(args.out, "w", encoding="utf-8", newline="\n") as out:
        out.write("# Modern high-frequency Chinese phrases for MoYun Wubi86\n")
        out.write("# Format: phrase\\tsource_weight (auto-encoded to 86 Wubi at compile time)\n")
        for word, w in sorted_items:
            out.write(f"{word}\t{w}\n")

    print(f"Wrote {len(sorted_items)} modern phrases -> {args.out}")


if __name__ == "__main__":
    main()
