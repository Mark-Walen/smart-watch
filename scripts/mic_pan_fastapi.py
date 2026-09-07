#!/usr/bin/env python3
"""FastAPI control plane and TCP/CBOR transport for SF32 microphone tests."""

from __future__ import annotations

import argparse
import asyncio
import binascii
import contextlib
import hmac
import os
import struct
import time
import wave
from contextlib import asynccontextmanager
from dataclasses import dataclass, field
from pathlib import Path
from typing import Any

import cbor2
import uvicorn
from fastapi import FastAPI, HTTPException
from fastapi.responses import FileResponse
from pydantic import BaseModel, Field


MAX_FRAME_BYTES = 2048
SAMPLE_RATE_HZ = 16_000
RECORDINGS_DIR = Path(__file__).resolve().parents[1] / "recordings" / "mic_pan"
DEVICE_ID = os.environ.get("MIC_DEVICE_ID", "sf32-watch")
DEVICE_TOKEN = os.environ.get("MIC_DEVICE_TOKEN", "")

IMA_INDEX_TABLE = (-1, -1, -1, -1, 2, 4, 6, 8) * 2
IMA_STEP_TABLE = (
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130,
    143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449,
    494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411,
    1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026,
    4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442,
    11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
)


class ImaAdpcmDecoder:
    def __init__(self) -> None:
        self.predictor = 0
        self.index = 0

    def decode(self, encoded: bytes) -> bytes:
        pcm = bytearray(len(encoded) * 4)
        output_offset = 0
        for packed in encoded:
            for code in (packed & 0x0F, packed >> 4):
                step = IMA_STEP_TABLE[self.index]
                delta = step >> 3
                if code & 4:
                    delta += step
                if code & 2:
                    delta += step >> 1
                if code & 1:
                    delta += step >> 2
                self.predictor += -delta if code & 8 else delta
                self.predictor = max(-32768, min(32767, self.predictor))
                self.index = max(0, min(88, self.index + IMA_INDEX_TABLE[code]))
                struct.pack_into("<h", pcm, output_offset, self.predictor)
                output_offset += 2
        return bytes(pcm)


async def send_frame(writer: asyncio.StreamWriter, message: dict[str, Any]) -> None:
    payload = cbor2.dumps(message)
    writer.write(struct.pack(">I", len(payload)) + payload)
    await writer.drain()


async def read_frame(reader: asyncio.StreamReader) -> dict[str, Any]:
    length = struct.unpack(">I", await reader.readexactly(4))[0]
    if not 0 < length <= MAX_FRAME_BYTES:
        raise RuntimeError(f"invalid CBOR frame length {length}")
    message = cbor2.loads(await reader.readexactly(length))
    if not isinstance(message, dict):
        raise RuntimeError("CBOR frame is not a map")
    return message


class RecordRequest(BaseModel):
    duration_ms: int = Field(default=5_000, ge=100, le=60_000)
    stream: bool = False


@dataclass
class DeviceSession:
    reader: asyncio.StreamReader
    writer: asyncio.StreamWriter
    peer: str
    connected_at: float = field(default_factory=time.time)
    capture_lock: asyncio.Lock = field(default_factory=asyncio.Lock)
    closed: asyncio.Event = field(default_factory=asyncio.Event)

    async def close(self) -> None:
        if self.closed.is_set():
            return
        self.closed.set()
        self.writer.close()
        with contextlib.suppress(Exception):
            await self.writer.wait_closed()


class DeviceHub:
    def __init__(self) -> None:
        self._session: DeviceSession | None = None
        self._session_lock = asyncio.Lock()
        self._next_id = int(time.time()) & 0xFFFFFFFF
        self.recordings: dict[str, Path] = {}

    @property
    def session(self) -> DeviceSession | None:
        session = self._session
        return session if session is not None and not session.closed.is_set() else None

    async def attach(self, reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> DeviceSession:
        peer_info = writer.get_extra_info("peername")
        peer = str(peer_info)
        session = DeviceSession(reader=reader, writer=writer, peer=peer)
        async with self._session_lock:
            previous = self._session
            self._session = session
        if previous is not None:
            await previous.close()
        print(f"watch connected from {peer}")
        return session

    async def detach(self, session: DeviceSession) -> None:
        async with self._session_lock:
            if self._session is session:
                self._session = None
        await session.close()
        print(f"watch disconnected: {session.peer}")

    async def record(self, request: RecordRequest) -> dict[str, Any]:
        session = self.session
        if session is None:
            raise ConnectionError("watch is not connected")

        async with session.capture_lock:
            self._next_id = (self._next_id + 1) & 0xFFFFFFFF
            request_id = self._next_id
            pcm = bytearray()
            wire_data = bytearray()
            next_offset = 0
            final: dict[str, Any] | None = None
            decoder = ImaAdpcmDecoder() if request.stream else None
            try:
                await send_frame(
                    session.writer,
                    {
                        "v": 1,
                        "id": request_id,
                        "op": "mic.start",
                        "duration_ms": request.duration_ms,
                        "stream": request.stream,
                    },
                )
                while final is None:
                    message = await asyncio.wait_for(read_frame(session.reader), timeout=30)
                    if message.get("id") != request_id:
                        continue
                    operation = message.get("op")
                    if operation == "mic.ack":
                        if message.get("rc") != 0:
                            raise RuntimeError(f"watch rejected capture: {message}")
                    elif operation == "mic.data":
                        offset = message.get("offset")
                        data = message.get("data")
                        expected_encoding = "ima_adpcm" if request.stream else "pcm_s16le"
                        if message.get("encoding") != expected_encoding:
                            raise RuntimeError(f"unexpected encoding: {message.get('encoding')}")
                        if offset != next_offset or not isinstance(data, bytes):
                            raise RuntimeError(
                                f"PCM discontinuity: expected {next_offset}, got {offset}"
                            )
                        wire_data.extend(data)
                        decoded = decoder.decode(data) if decoder is not None else data
                        pcm.extend(decoded)
                        next_offset += len(decoded)
                    elif operation == "mic.end":
                        final = message
            except asyncio.TimeoutError as error:
                await self.detach(session)
                raise RuntimeError(
                    f"timed out after receiving {len(pcm)} PCM bytes"
                ) from error
            except Exception:
                await self.detach(session)
                raise

            if len(pcm) != final.get("bytes"):
                raise RuntimeError(
                    f"length mismatch: backend={len(pcm)} watch={final.get('bytes')}"
                )
            if len(wire_data) != final.get("wire_bytes"):
                raise RuntimeError(
                    f"wire length mismatch: backend={len(wire_data)} "
                    f"watch={final.get('wire_bytes')}"
                )
            crc = binascii.crc32(wire_data) & 0xFFFFFFFF
            if crc != final.get("crc32"):
                raise RuntimeError(
                    f"CRC mismatch: backend={crc:08x} watch={final.get('crc32', 0):08x}"
                )

            RECORDINGS_DIR.mkdir(parents=True, exist_ok=True)
            filename = f"mic-{request_id:08x}.wav"
            output = RECORDINGS_DIR / filename
            with wave.open(str(output), "wb") as wav:
                wav.setnchannels(1)
                wav.setsampwidth(2)
                wav.setframerate(SAMPLE_RATE_HZ)
                wav.writeframes(pcm)
            self.recordings[filename] = output

            return {
                "id": request_id,
                "filename": filename,
                "download_url": f"/api/recordings/{filename}",
                "sample_rate_hz": SAMPLE_RATE_HZ,
                "channels": 1,
                "sample_width_bytes": 2,
                "bytes": len(pcm),
                "wire_bytes": len(wire_data),
                "encoding": final.get("encoding"),
                "crc32": f"{crc:08x}",
                "peak": final.get("peak"),
                "rms": final.get("rms"),
                "clip_count": final.get("clip_count"),
                "dropped_blocks": final.get("dropped_blocks"),
                "tx_dropped_blocks": final.get("tx_dropped_blocks"),
                "timed_out": final.get("timed_out"),
            }


hub = DeviceHub()
tcp_server: asyncio.AbstractServer | None = None
tcp_bind = "0.0.0.0"
tcp_port = 8765


async def device_client(reader: asyncio.StreamReader, writer: asyncio.StreamWriter) -> None:
    peer = str(writer.get_extra_info("peername"))
    try:
        hello = await asyncio.wait_for(read_frame(reader), timeout=10)
        token = hello.get("token")
        authenticated = (
            hello.get("v") == 1
            and hello.get("op") == "device.hello"
            and hello.get("device_id") == DEVICE_ID
            and isinstance(token, str)
            and hmac.compare_digest(token, DEVICE_TOKEN)
        )
        if not authenticated:
            raise RuntimeError("invalid device hello")
        session = await hub.attach(reader, writer)
        await session.closed.wait()
    except (RuntimeError, asyncio.TimeoutError, asyncio.IncompleteReadError) as error:
        print(f"rejected watch connection from {peer}: {error}")
        writer.close()
        with contextlib.suppress(Exception):
            await writer.wait_closed()


@asynccontextmanager
async def lifespan(_: FastAPI):
    global tcp_server
    if not DEVICE_TOKEN:
        raise RuntimeError("MIC_DEVICE_TOKEN must be set")
    tcp_server = await asyncio.start_server(device_client, tcp_bind, tcp_port)
    addresses = ", ".join(str(sock.getsockname()) for sock in tcp_server.sockets or [])
    print(f"watch TCP/CBOR transport listening on {addresses}")
    async with tcp_server:
        yield
    if hub.session is not None:
        await hub.session.close()


app = FastAPI(title="SF32 Microphone PAN Backend", version="1.0.0", lifespan=lifespan)


@app.get("/health")
async def health() -> dict[str, Any]:
    session = hub.session
    return {
        "ok": True,
        "watch_connected": session is not None,
        "watch_peer": session.peer if session else None,
        "watch_connected_at": session.connected_at if session else None,
        "tcp_port": tcp_port,
    }


@app.post("/api/recordings")
async def create_recording(request: RecordRequest) -> dict[str, Any]:
    if not request.stream and request.duration_ms > 5_000:
        raise HTTPException(
            status_code=422,
            detail="recordings longer than 5000 ms require stream=true",
        )
    try:
        return await hub.record(request)
    except ConnectionError as error:
        raise HTTPException(status_code=503, detail=str(error)) from error
    except (RuntimeError, asyncio.TimeoutError, asyncio.IncompleteReadError) as error:
        raise HTTPException(status_code=502, detail=str(error)) from error


@app.get("/api/recordings/{filename}", response_class=FileResponse)
async def get_recording(filename: str) -> FileResponse:
    path = hub.recordings.get(filename)
    if path is None or not path.is_file():
        raise HTTPException(status_code=404, detail="recording not found")
    return FileResponse(path, media_type="audio/wav", filename=filename)


def main() -> None:
    global tcp_bind, tcp_port
    parser = argparse.ArgumentParser()
    parser.add_argument("--http-bind", default="0.0.0.0")
    parser.add_argument("--http-port", type=int, default=8000)
    parser.add_argument("--tcp-bind", default="0.0.0.0")
    parser.add_argument("--tcp-port", type=int, default=8765)
    args = parser.parse_args()
    tcp_bind = args.tcp_bind
    tcp_port = args.tcp_port
    uvicorn.run(
        app,
        host=args.http_bind,
        port=args.http_port,
    )


if __name__ == "__main__":
    main()
