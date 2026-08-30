# SF32LB52J application hardware ABI

The GUI and application code should use the public headers in `include/watch/`.
It should not access Zephyr sensor, GPIO, codec, or filesystem devices directly.

## Recording and buttons

- A short KEY1 release calls `watch_recorder_toggle()`.
- Recording is asynchronous. The GUI reads `watch_recorder_get_status()` to show
  `STARTING`, `RECORDING`, `STOPPING`, `IDLE`, `ERROR`, or `UNAVAILABLE`.
- Files are 16 kHz, mono, signed 16-bit WAV files named `/SD:/MIC_NNN.WAV`.
- A KEY1 hold of 10 seconds is not interpreted as a recording toggle, leaving the
  board reset behavior independent.

## Sensors and vibration

- `watch_imu_read()` and `watch_magnetometer_read()` return both the raw sample
  and a low-pass filtered sample.
- Samples taken while the motor is active, and for 150 ms after it stops, carry
  `WATCH_SAMPLE_HAPTIC_CONTAMINATED`.
- The recorder writes silence for microphone blocks contaminated by the motor
  and counts them in `suppressed_blocks`. This avoids presenting motor noise as
  valid audio; it does not reconstruct speech hidden by the vibration.
- `watch_haptics_init()` drives PA41 low before the haptic motor can be started.

## Speaker and acoustic echo cancellation

- AEC is enabled by default. With AEC enabled, microphone capture and speaker
  playback may run at the same time. With AEC disabled, the audio-session layer
  enforces half duplex and returns `-EBUSY` to the second owner.
- Speaker playback must pass the exact signed 16-bit, 16 kHz mono PCM samples
  sent to the DAC to `watch_speaker_feed_aec_reference()`. Without this reference,
  the canceller cannot identify the speaker echo.
- The current canceller is a 64-tap NLMS software baseline. Hardware testing must
  measure and compensate the playback-to-capture delay before judging echo
  suppression quality. `watch_aec_get_status()` exposes processed samples and
  reference underruns for the GUI or diagnostics.

## Storage

- `watch_storage_init()` mounts `/SD:` and `watch_storage_self_test()` verifies a
  write/read cycle before recording is enabled.
- The replacement test card should preferably contain one primary FAT32
  partition. The current card's failure occurs during card initialization, before
  filesystem partition selection.

