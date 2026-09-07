#!/usr/bin/env python3
"""Capture SF32 microphone PCM over COBS-framed CBOR and write a WAV file."""

from __future__ import annotations

import argparse
import binascii
import struct
import sys
import time
import wave

try:
    import cbor2
    import serial
except ImportError as exc:
    raise SystemExit("Install dependencies with: pip install cbor2 pyserial") from exc


def cobs_encode(data: bytes) -> bytes:
    output = bytearray(b"\x00")
    code_index = 0
    code = 1
    for byte in data:
        if byte == 0:
            output[code_index] = code
            code_index = len(output)
            output.append(0)
            code = 1
        else:
            output.append(byte)
            code += 1
            if code == 0xFF:
                output[code_index] = code
                code_index = len(output)
                output.append(0)
                code = 1
    output[code_index] = code
    return bytes(output)


def cobs_decode(data: bytes) -> bytes:
    output = bytearray()
    index = 0
    while index < len(data):
        code = data[index]
        if code == 0 or index + code > len(data):
            raise ValueError("invalid COBS frame")
        index += 1
        output.extend(data[index:index + code - 1])
        index += code - 1
        if code != 0xFF and index < len(data):
            output.append(0)
    return bytes(output)


def send_packet(port: serial.Serial, message: dict) -> None:
    payload = cbor2.dumps(message)
    crc = binascii.crc32(payload) & 0xFFFFFFFF
    port.write(cobs_encode(payload + struct.pack("<I", crc)) + b"\x00")
    port.flush()


def read_packet(port: serial.Serial, deadline: float) -> dict:
    encoded = bytearray()
    while time.monotonic() < deadline:
        byte = port.read(1)
        if not byte:
            continue
        if byte != b"\x00":
            encoded += byte
            continue
        if not encoded:
            continue
        raw = cobs_decode(bytes(encoded))
        encoded.clear()
        if len(raw) < 4:
            continue
        payload, crc_bytes = raw[:-4], raw[-4:]
        expected = struct.unpack("<I", crc_bytes)[0]
        actual = binascii.crc32(payload) & 0xFFFFFFFF
        if actual != expected:
            raise RuntimeError(f"frame CRC mismatch: {actual:08x} != {expected:08x}")
        return cbor2.loads(payload)
    raise TimeoutError("timed out waiting for device")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("port", help="serial port, for example COM7")
    parser.add_argument("--baud", type=int, default=1_000_000)
    parser.add_argument("--duration", type=float, default=5.0)
    parser.add_argument("--stream", action="store_true")
    parser.add_argument("--output", default="mic-capture.wav")
    parser.add_argument("--timeout", type=float, default=30.0)
    args = parser.parse_args()

    duration_ms = round(args.duration * 1000)
    if not 1 <= duration_ms <= 5000:
        parser.error("duration must be between 0.001 and 5 seconds")

    request_id = int(time.time()) & 0xFFFFFFFF
    pcm = bytearray()
    next_offset = 0
    deadline = time.monotonic() + args.timeout
    port = serial.Serial()
    port.port = args.port
    port.baudrate = args.baud
    port.timeout = 0.1
    port.dtr = False
    port.rts = False
    with port:
        port.reset_input_buffer()
        send_packet(port, {
            "v": 1,
            "id": request_id,
            "op": "mic.start",
            "duration_ms": duration_ms,
            "stream": args.stream,
        })
        final = None
        while final is None:
            message = read_packet(port, deadline)
            if message.get("id") != request_id:
                continue
            op = message.get("op")
            if op == "mic.ack":
                if message.get("rc", -1) != 0:
                    raise RuntimeError(f"device rejected command: {message}")
                print(f"capture started ({'streaming' if args.stream else 'store then upload'})")
            elif op == "mic.data":
                offset = message["offset"]
                data = message["data"]
                if offset != next_offset:
                    raise RuntimeError(f"PCM discontinuity: expected {next_offset}, got {offset}")
                pcm.extend(data)
                next_offset += len(data)
            elif op == "mic.end":
                final = message

    if len(pcm) != final["bytes"]:
        raise RuntimeError(f"PCM length mismatch: host={len(pcm)} device={final['bytes']}")
    actual_crc = binascii.crc32(pcm) & 0xFFFFFFFF
    if actual_crc != final["crc32"]:
        raise RuntimeError(f"PCM CRC mismatch: {actual_crc:08x} != {final['crc32']:08x}")
    with wave.open(args.output, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(16000)
        wav.writeframes(pcm)

    print(f"wrote {args.output}: {len(pcm)} bytes, peak={final['peak']}, "
          f"rms={final['rms']}, clipped={final['clip_count']}, "
          f"capture_drops={final['dropped_blocks']}, "
          f"tx_drops={final['tx_dropped_blocks']}, timed_out={final['timed_out']}, "
          f"crc32={actual_crc:08x}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
