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

All captures are streamed as stateful 4-bit IMA-ADPCM (predictor/index start at
zero), use incremental CRC32 over the compressed byte stream, and support up
to 60 seconds without retaining the complete recording in device RAM. The
backend decodes the stream to 16-bit PCM before writing the WAV file. The
legacy request `stream` field is accepted but no longer changes this behavior.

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

Collect a labelled local-wake-word sample using one of `hey_blue`, `hi_blue`,
`xiaolan_xiaolan`, or `nihao_xiaolan`:

```powershell
Invoke-RestMethod -Method Post -Uri http://127.0.0.1:8000/api/kws/captures `
  -ContentType application/json `
  -Body '{"phrase":"hey_blue","speaker_id":"vincent","split":"train","condition":"quiet","distance_cm":30}'
```

The endpoint uses button-triggered three-second capture by default and writes a
16-kHz mono WAV plus a JSON sidecar under `recordings/kws`.  Validate dataset
format, class counts, and speaker-disjoint splits with:

```powershell
python scripts/kws_dataset.py
```

Start a five-second recording after `/health` reports `watch_connected: true`:

```powershell
Invoke-RestMethod -Method Post -Uri http://127.0.0.1:8000/api/recordings `
  -ContentType application/json -Body '{"duration_ms":5000,"stream":false}'
```

For a repeatable acoustic test, arm the watch and start capture with KEY1:

```powershell
Invoke-RestMethod -Method Post -Uri http://127.0.0.1:8000/api/recordings `
  -ContentType application/json `
  -Body '{"duration_ms":5000,"stream":false,"button_trigger":true}'
```

The watch waits up to 30 seconds for KEY1 and then waits another 500 ms so the
button click is not included in the recording. This diagnostic sets the ADC
capture gain to +24 dB.

Stream a generated 1 kHz PCM tone from FastAPI to the watch speaker:

```powershell
Invoke-RestMethod -Method Post -Uri http://127.0.0.1:8000/api/speaker/tone `
  -ContentType application/json `
  -Body '{"duration_ms":3000,"frequency_hz":1000,"amplitude_percent":35}'
```

The backend generates mono 16-bit PCM at 16 kHz with a 20 ms fade-in/fade-out.
By default it encodes each 20 ms frame as one Opus packet at a target rate of
16 kbit/s; the watch decodes each packet back to PCM for the DAC. The backend
paces packets in real time after a 400 ms prebuffer, while device-side
backpressure absorbs short PAN stalls. The response reports the watch's
playback underrun, overflow, callback, elapsed-time, and buffer-wait counters.
Ordinary microphone capture and speaker playback remain mutually exclusive;
the AEC diagnostic below starts codec RX and TX together on their shared clock.

IMA-ADPCM remains available as a diagnostic fallback by adding
`"encoding":"ima_adpcm"` to the request. It uses roughly 64 kbit/s compared
with the default Opus stream's roughly 16 kbit/s.

The public-server-to-phone PAN path has shown stalls longer than 300 ms. The
400 ms decoded-PCM jitter buffer and device-side backpressure make Opus usable
on this link. PCM would require 256 kbit/s and IMA-ADPCM about 64 kbit/s, so
Opus is the product-path baseline for streamed TTS and assistant audio.

The firmware also builds SiFli's fixed-point WebRTC AECM implementation and
runs a 16 kHz/160-sample self-test at boot. `/health` reports the result as
`watch_aecm_ready`.

Run a controlled full-duplex AEC test with a generated far-end tone:

```powershell
Invoke-RestMethod -Method Post -Uri http://127.0.0.1:8000/api/aec/test `
  -ContentType application/json `
  -Body '{"duration_ms":3000,"frequency_hz":1000,"amplitude_percent":25}'
```

AECM continues to process 16 kHz, 10 ms frames on the watch. For diagnostics,
the actual DAC reference, raw microphone, and AEC output are independently
downsampled to 8 kHz and IMA-ADPCM encoded. This keeps the three-track uplink
at 96 kbit/s so it fits through the measured phone PAN uplink without dropping
audio. The response links all three WAV files and reports CRC integrity, DMA
and transport drops, AEC processing time, far-reference misses, signal levels,
and estimated echo attenuation. The attenuation estimate ignores the first
second of AEC adaptation and is meaningful only for a controlled test with no
near-end speech.
