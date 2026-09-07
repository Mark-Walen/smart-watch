#!/usr/bin/env python3
"""Receive SF32 microphone PCM from the Bluetooth PAN and write a WAV."""

from __future__ import annotations

import argparse
import asyncio
import binascii
import struct
import time
import wave

import cbor2


async def send_frame(writer: asyncio.StreamWriter, message: dict) -> None:
    payload = cbor2.dumps(message)
    writer.write(struct.pack(">I", len(payload)) + payload)
    await writer.drain()


async def read_frame(reader: asyncio.StreamReader) -> dict:
    length = struct.unpack(">I", await reader.readexactly(4))[0]
    if not 0 < length <= 2048:
        raise RuntimeError(f"invalid CBOR frame length {length}")
    return cbor2.loads(await reader.readexactly(length))


async def run_capture(
    reader: asyncio.StreamReader,
    writer: asyncio.StreamWriter,
    duration: float,
    stream: bool,
    output: str,
) -> None:
    request_id = int(time.time()) & 0xFFFFFFFF
    await send_frame(writer, {
        "v": 1,
        "id": request_id,
        "op": "mic.start",
        "duration_ms": round(duration * 1000),
        "stream": stream,
    })
    pcm = bytearray()
    next_offset = 0
    final = None
    while final is None:
        message = await asyncio.wait_for(read_frame(reader), timeout=30)
        if message.get("id") != request_id:
            continue
        if message.get("op") == "mic.ack":
            if message.get("rc") != 0:
                raise RuntimeError(f"watch rejected capture: {message}")
            print("capture started")
        elif message.get("op") == "mic.data":
            if message["offset"] != next_offset:
                raise RuntimeError(
                    f"PCM discontinuity: expected {next_offset}, got {message['offset']}"
                )
            pcm.extend(message["data"])
            next_offset += len(message["data"])
        elif message.get("op") == "mic.end":
            final = message

    if len(pcm) != final["bytes"]:
        raise RuntimeError(f"length mismatch: host={len(pcm)} watch={final['bytes']}")
    crc = binascii.crc32(pcm) & 0xFFFFFFFF
    if crc != final["crc32"]:
        raise RuntimeError(f"CRC mismatch: host={crc:08x} watch={final['crc32']:08x}")
    with wave.open(output, "wb") as wav:
        wav.setnchannels(1)
        wav.setsampwidth(2)
        wav.setframerate(16000)
        wav.writeframes(pcm)
    print(
        f"wrote {output}: bytes={len(pcm)} peak={final['peak']} rms={final['rms']} "
        f"clipped={final['clip_count']} capture_drops={final['dropped_blocks']} "
        f"tx_drops={final['tx_dropped_blocks']} timed_out={final['timed_out']} "
        f"crc32={crc:08x}"
    )


async def main_async(args: argparse.Namespace) -> None:
    connected = asyncio.Event()
    completed = asyncio.Event()
    failure: list[BaseException] = []

    async def client(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
        peer = writer.get_extra_info("peername")
        print(f"watch connected from {peer}")
        connected.set()
        try:
            await run_capture(reader, writer, args.duration, args.stream, args.output)
        except BaseException as exc:
            failure.append(exc)
        finally:
            writer.close()
            await writer.wait_closed()
            completed.set()

    server = await asyncio.start_server(client, args.bind, args.port)
    addresses = ", ".join(str(sock.getsockname()) for sock in server.sockets or [])
    print(f"PAN backend listening on {addresses}")
    async with server:
        await asyncio.wait_for(connected.wait(), timeout=args.connect_timeout)
        await completed.wait()
    if failure:
        raise failure[0]


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--bind", default="0.0.0.0")
    parser.add_argument("--port", type=int, default=8765)
    parser.add_argument("--duration", type=float, default=5.0)
    parser.add_argument("--stream", action="store_true")
    parser.add_argument("--output", default="mic-pan.wav")
    parser.add_argument("--connect-timeout", type=float, default=120.0)
    args = parser.parse_args()
    if not 0 < args.duration <= 5:
        parser.error("duration must be > 0 and <= 5 seconds")
    asyncio.run(main_async(args))


if __name__ == "__main__":
    main()
