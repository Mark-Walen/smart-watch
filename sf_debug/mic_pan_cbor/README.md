# SF32 microphone over Bluetooth PAN

This diagnostic reuses the watch's existing BR/EDR PANU/BNEP implementation.
The phone remains the Bluetooth NAP. After DHCP completes, the watch connects
to the backend at `CONFIG_MIC_PAN_SERVER_IPV4:CONFIG_MIC_PAN_SERVER_PORT`.
The current cloud endpoint is `117.72.221.137:8765`.

The first device frame is a `device.hello` CBOR map containing a pre-shared
token. Keep the token only in `.tmp/mic_pan_cloud.conf`; that file is ignored
by Git and is automatically merged by this application's CMake file. The
backend reads the matching value from its private `MIC_DEVICE_TOKEN`
environment variable.

The TCP stream contains `uint32_be length || CBOR payload` frames. Commands and
responses use the same `mic.start`, `mic.ack`, `mic.data`, and `mic.end` maps as
the UART diagnostic. TCP supplies framing reliability, ordering, and retry; the
final PCM CRC32 is retained as an end-to-end integrity check.

Buffered captures are limited to 5 seconds. Streaming captures encode PCM as
stateful 4-bit IMA-ADPCM (predictor/index start at zero), use incremental CRC32
over the compressed byte stream, and support up to 60 seconds without
allocating a minute of audio in device RAM. The backend decodes the stream to
16-bit PCM before writing the WAV file.

Build and flash through the CH340 console/download port:

```powershell
. .\scripts\env.ps1
west build -b sf32lb52_devkit_nano sf_debug/mic_pan_cbor --pristine -d build_mic_pan_cbor
west flash -d build_mic_pan_cbor --no-rebuild --port COM8
```

Enable Bluetooth tethering on the phone and pair/connect the watch. The cloud
FastAPI process exposes its HTTP control plane only on `127.0.0.1:8000`; the
authenticated watch transport listens on `0.0.0.0:8765`.

```powershell
D:\env\zephyrproject\.venv\Scripts\python.exe -m pip install `
  -r scripts\requirements-mic-pan.txt
D:\env\zephyrproject\.venv\Scripts\python.exe scripts\mic_pan_fastapi.py
```

Reach the private OpenAPI UI through an SSH tunnel:

```powershell
ssh -i "$env:USERPROFILE\.ssh\id_ed25519_jd_blue" `
  -L 8000:127.0.0.1:8000 blue@117.72.221.137
```

Then open `http://127.0.0.1:8000/docs`.

Start a five-second recording after `/health` reports `watch_connected: true`:

```powershell
Invoke-RestMethod -Method Post -Uri http://127.0.0.1:8000/api/recordings `
  -ContentType application/json -Body '{"duration_ms":5000,"stream":false}'
```
