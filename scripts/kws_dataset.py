#!/usr/bin/env python3
"""Validate and summarize labelled Hey Blue KWS capture datasets."""

from __future__ import annotations

import argparse
import json
import sys
import wave
from collections import Counter, defaultdict
from pathlib import Path
from typing import Any


PHRASE_CLASSES = {
    "hey_blue",
    "hi_blue",
    "xiaolan_xiaolan",
    "nihao_xiaolan",
}
SPLITS = {"train", "validation", "test"}
SAMPLE_RATE_HZ = 16_000


def validate_item(metadata_path: Path) -> tuple[dict[str, Any] | None, list[str]]:
    errors: list[str] = []
    try:
        metadata = json.loads(metadata_path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as error:
        return None, [f"{metadata_path}: cannot read metadata: {error}"]

    phrase = metadata.get("phrase_class")
    split = metadata.get("split")
    speaker = metadata.get("speaker_id")
    if phrase not in PHRASE_CLASSES:
        errors.append(f"{metadata_path}: invalid phrase_class {phrase!r}")
    if split not in SPLITS:
        errors.append(f"{metadata_path}: invalid split {split!r}")
    if not isinstance(speaker, str) or not speaker:
        errors.append(f"{metadata_path}: missing speaker_id")
    elif len(metadata_path.parts) >= 4:
        path_split, path_phrase, path_speaker = metadata_path.parts[-4:-1]
        expected = (split, phrase, speaker)
        actual = (path_split, path_phrase, path_speaker)
        if actual != expected:
            errors.append(
                f"{metadata_path}: directory labels {actual!r} do not match metadata "
                f"{expected!r}"
            )

    metrics = metadata.get("capture_metrics")
    if not isinstance(metrics, dict):
        errors.append(f"{metadata_path}: missing capture_metrics")
    else:
        for key in ("dropped_blocks", "tx_dropped_blocks"):
            if metrics.get(key) != 0:
                errors.append(f"{metadata_path}: {key}={metrics.get(key)!r}")
        if metrics.get("timed_out") is not False:
            errors.append(f"{metadata_path}: timed_out={metrics.get('timed_out')!r}")
        if not isinstance(metrics.get("crc32"), str):
            errors.append(f"{metadata_path}: missing capture CRC32")

    wav_name = metadata.get("wav")
    if not isinstance(wav_name, str) or Path(wav_name).name != wav_name:
        errors.append(f"{metadata_path}: invalid wav name {wav_name!r}")
        return metadata, errors
    wav_path = metadata_path.with_name(wav_name)
    if not wav_path.is_file():
        errors.append(f"{metadata_path}: missing WAV {wav_path.name}")
        return metadata, errors

    try:
        with wave.open(str(wav_path), "rb") as wav:
            if wav.getnchannels() != 1:
                errors.append(f"{wav_path}: expected mono, got {wav.getnchannels()} channels")
            if wav.getsampwidth() != 2:
                errors.append(
                    f"{wav_path}: expected 16-bit PCM, got {wav.getsampwidth() * 8} bits"
                )
            if wav.getframerate() != SAMPLE_RATE_HZ:
                errors.append(
                    f"{wav_path}: expected {SAMPLE_RATE_HZ} Hz, got {wav.getframerate()} Hz"
                )
            metadata["validated_duration_ms"] = round(
                wav.getnframes() * 1_000 / wav.getframerate()
            )
            declared_duration = metadata.get("duration_ms")
            if (
                isinstance(declared_duration, int)
                and abs(metadata["validated_duration_ms"] - declared_duration) > 20
            ):
                errors.append(
                    f"{wav_path}: duration {metadata['validated_duration_ms']} ms does not "
                    f"match metadata {declared_duration} ms"
                )
    except (OSError, wave.Error) as error:
        errors.append(f"{wav_path}: invalid WAV: {error}")
    return metadata, errors


def summarize(root: Path) -> int:
    metadata_files = sorted(root.rglob("*.json")) if root.is_dir() else []
    if not metadata_files:
        print(f"no KWS metadata found under {root}", file=sys.stderr)
        return 2

    counts: Counter[tuple[str, str]] = Counter()
    speakers_by_split: dict[str, set[str]] = defaultdict(set)
    speakers_by_class: dict[tuple[str, str], set[str]] = defaultdict(set)
    durations_ms: Counter[tuple[str, str]] = Counter()
    all_errors: list[str] = []
    for metadata_path in metadata_files:
        metadata, errors = validate_item(metadata_path)
        all_errors.extend(errors)
        if metadata is None:
            continue
        phrase = str(metadata.get("phrase_class"))
        split = str(metadata.get("split"))
        speaker = metadata.get("speaker_id")
        counts[(split, phrase)] += 1
        if isinstance(speaker, str):
            speakers_by_split[split].add(speaker)
            speakers_by_class[(split, phrase)].add(speaker)
        duration = metadata.get("validated_duration_ms")
        if isinstance(duration, int):
            durations_ms[(split, phrase)] += duration

    print("split       phrase                 clips  speakers  duration_s")
    for split in ("train", "validation", "test"):
        for phrase in sorted(PHRASE_CLASSES):
            print(
                f"{split:<11} {phrase:<22} {counts[(split, phrase)]:>5}  "
                f"{len(speakers_by_class[(split, phrase)]):>8}  "
                f"{durations_ms[(split, phrase)] / 1000:>10.1f}"
            )

    for left, right in (("train", "validation"), ("train", "test"), ("validation", "test")):
        overlap = speakers_by_split[left] & speakers_by_split[right]
        if overlap:
            all_errors.append(
                f"speaker leakage between {left} and {right}: {', '.join(sorted(overlap))}"
            )

    if all_errors:
        print("\nvalidation errors:", file=sys.stderr)
        for error in all_errors:
            print(f"- {error}", file=sys.stderr)
        return 1
    print(f"\nvalidated {len(metadata_files)} labelled captures")
    return 0


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "root",
        nargs="?",
        type=Path,
        default=Path(__file__).resolve().parents[1] / "recordings" / "kws",
    )
    args = parser.parse_args()
    raise SystemExit(summarize(args.root))


if __name__ == "__main__":
    main()
