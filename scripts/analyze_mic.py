"""Analyze and filter a 16-bit mono WAV captured by the watch microphone."""

from __future__ import annotations

import argparse
import math
import struct
import wave
from pathlib import Path


def clamp_i16(value: float) -> int:
    return max(-32768, min(32767, round(value)))


def read_pcm(path: Path) -> tuple[int, list[int]]:
    with wave.open(str(path), "rb") as source:
        if source.getnchannels() != 1:
            raise ValueError("expected a mono WAV file")
        if source.getsampwidth() != 2:
            raise ValueError("expected 16-bit PCM")
        rate = source.getframerate()
        frames = source.readframes(source.getnframes())
    return rate, list(struct.unpack(f"<{len(frames) // 2}h", frames))


def one_pole_bandpass(
    samples: list[int], rate: int, high_pass_hz: float, low_pass_hz: float
) -> list[int]:
    dt = 1.0 / rate
    hp_rc = 1.0 / (2.0 * math.pi * high_pass_hz)
    hp_alpha = hp_rc / (hp_rc + dt)
    lp_rc = 1.0 / (2.0 * math.pi * low_pass_hz)
    lp_alpha = dt / (lp_rc + dt)

    previous_input = float(samples[0]) if samples else 0.0
    high_passed = 0.0
    low_passed = 0.0
    output: list[int] = []
    for sample in samples:
        current = float(sample)
        high_passed = hp_alpha * (high_passed + current - previous_input)
        previous_input = current
        low_passed += lp_alpha * (high_passed - low_passed)
        output.append(clamp_i16(low_passed))
    return output


def describe(samples: list[int], rate: int) -> dict[str, float | int]:
    if not samples:
        return {"samples": 0, "duration": 0.0, "dc": 0.0, "rms": 0.0,
                "peak": 0, "clipped": 0}
    dc = sum(samples) / len(samples)
    rms = math.sqrt(sum((sample - dc) ** 2 for sample in samples) / len(samples))
    return {
        "samples": len(samples),
        "duration": len(samples) / rate,
        "dc": dc,
        "rms": rms,
        "peak": max(abs(sample) for sample in samples),
        "clipped": sum(abs(sample) >= 32760 for sample in samples),
    }


def write_pcm(path: Path, rate: int, samples: list[int]) -> None:
    payload = struct.pack(f"<{len(samples)}h", *samples)
    with wave.open(str(path), "wb") as destination:
        destination.setnchannels(1)
        destination.setsampwidth(2)
        destination.setframerate(rate)
        destination.writeframes(payload)


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("input", type=Path, help="MIC_xxx.WAV copied from the SD card")
    parser.add_argument("-o", "--output", type=Path,
                        help="filtered WAV path (default: <input>_filtered.wav)")
    parser.add_argument("--high-pass", type=float, default=80.0)
    parser.add_argument("--low-pass", type=float, default=7000.0)
    args = parser.parse_args()

    rate, samples = read_pcm(args.input)
    if not 0.0 < args.high_pass < args.low_pass < rate / 2.0:
        raise ValueError("filter cutoffs must satisfy 0 < high-pass < low-pass < Nyquist")

    filtered = one_pole_bandpass(samples, rate, args.high_pass, args.low_pass)
    output = args.output or args.input.with_name(f"{args.input.stem}_filtered.wav")
    write_pcm(output, rate, filtered)

    for label, values in (("raw", describe(samples, rate)),
                          ("filtered", describe(filtered, rate))):
        print(
            f"{label}: samples={values['samples']} duration={values['duration']:.3f}s "
            f"dc={values['dc']:.2f} rms={values['rms']:.2f} "
            f"peak={values['peak']} clipped={values['clipped']}"
        )
    print(f"filtered WAV: {output}")


if __name__ == "__main__":
    main()
