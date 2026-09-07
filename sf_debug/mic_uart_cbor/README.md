# SF32 microphone UART/CBOR diagnostic

This standalone firmware separates microphone capture from UART transfer:

- the codec DMA callback only copies completed 10 ms blocks into a slab/FIFO;
- `mic_capture` consumes those blocks without ever waiting for UART;
- `mic_uart_tx` performs CBOR encoding and blocking UART output;
- `mic_protocol` polls and parses UART commands independently of capture.

USART2 is dedicated to the binary protocol at **1,000,000 baud**. This test
application routes its TX to PA24 and RX to PA36 via `app.overlay`. Connect PA24
to the CH343 RX, PA36 to the CH343 TX, and connect grounds. Use 3.3 V UART
levels. USART1 stays on PA19/PA18 for the CH340 Zephyr console, so text logs can
never corrupt the USART2 binary frames.

For a wiring-only check, send the raw byte `?` while the receiver is idle. The
firmware immediately returns `!`; this bypasses COBS, CRC, CBOR, and the codec.

## Wire format

Each packet is:

```text
COBS(CBOR payload || CRC32-IEEE little-endian) || 0x00
```

Commands are CBOR maps containing all of these keys:

```text
{"v": 1, "id": 1, "op": "mic.start", "duration_ms": 5000, "stream": false}
{"v": 1, "id": 2, "op": "mic.stop",  "duration_ms": 0,    "stream": false}
{"v": 1, "id": 3, "op": "mic.status","duration_ms": 0,    "stream": false}
```

`stream=false` captures into RAM and uploads after capture stops. This is the
default production-test mode. `stream=true` queues PCM blocks to the UART task
while capture continues. Any UART backpressure is reported as
`tx_dropped_blocks`; it does not block the DMA/capture path.

The maximum recording duration is 5000 ms. Audio is mono signed 16-bit
little-endian PCM at 16 kHz. The final `mic.end` packet reports length, peak,
RMS, clipping count, capture drops, transport drops, and a CRC32 over the full
PCM recording. `timed_out=true` indicates that the codec did not deliver the
requested amount of PCM within the recording deadline.

## Build

```powershell
. .\scripts\env.ps1
west build -b sf32lb52_devkit_nano sf_debug/mic_uart_cbor --pristine -d build_mic_uart_cbor
```

## Host tool

Install `pyserial` and `cbor2`, then run:

```powershell
python scripts/mic_uart_cbor.py COMx --duration 5 --output mic.wav
python scripts/mic_uart_cbor.py COMx --duration 5 --stream --output mic-stream.wav
```

`COMx` is the USB-UART adapter connected to PA24/PA25. It may differ from the
port used by `west flash`.
