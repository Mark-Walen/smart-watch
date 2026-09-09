# Assistant keyword spotting

The product wake phrase is **Hey Blue**.  Keyword spotting (KWS) runs locally;
audio must not be sent to the backend until the wake decision has been made.

## Current decision

Do not use the Anyka audio-filter declaration as the KWS implementation.  The
installed SDK only exposes an `AI_KEYWORD_SPOTTING` filter identifier and a
prebuilt Anyka audio-filter archive for the RT-Thread package path.  It does not
contain a usable model, training flow, example, or Zephyr integration.

Two SF32LB52 implementations were evaluated:

1. [Kws_for_sf32lb525](https://gitee.com/tao2481278/Kws_for_sf32lb525)
   demonstrates CPU inference with CMSIS-DSP/CMSIS-NN and a DNN or DS-CNN.  It
   is useful evidence that KWS is practical on the chip, but the repository is
   AGPL-3.0 and its bundled English command model is not a Hey Blue model.  Do
   not copy its application code into product firmware.
2. [xiaozhi-sf32](https://github.com/78/xiaozhi-sf32) contains the KWS used by
   the SiFli Xiaozhi demo.  It uses a precompiled ET-ASR library, a roughly
   622-KiB acoustic-model array, and configurable phoneme sequences such as
   `x iao zh ix x iao zh ix`.  The library is a Cortex-M33 hard-float archive
   and has a small OS-independent callback surface, so a Zephyr adapter appears
   technically feasible.  However, the included acoustic model is Mandarin,
   the ET-ASR source is not present, and no separate redistribution/commercial
   licence for that binary and model is stated.  It must not enter the product
   tree until SiFli or the algorithm supplier confirms the licence and provides
   an English or bilingual model/tooling.

The product path is therefore a clean, trainable int8 KWS implementation using
CMSIS-NN, with an owned Hey Blue dataset and model.  The Apache-2.0
[ARM ML-KWS-for-MCU](https://github.com/ARM-software/ML-KWS-for-MCU) project can
be used as an architecture and deployment reference.  The ET-ASR demo remains
a useful, separately downloaded performance benchmark if its licence is
clarified.

## Wake phrase model

Treat `Hey Blue` as one phrase class, not independent `hey` and `blue`
detectors.  A single phrase model learns timing and greatly reduces triggers
from sentences that contain only one word.

Start with a small int8 DS-CNN and a 16-kHz mono frontend:

- 25-ms analysis window, 10-ms hop;
- approximately 1.0 to 1.5 seconds of log-mel or MFCC context;
- `hey_blue`, `unknown speech`, and `silence/noise` output classes;
- score smoothing, consecutive-hit confirmation, and a post-trigger cooldown;
- a 1.5-second PCM pre-roll ring so the command following the wake phrase is
  not clipped.

The dataset must cover English and the pronunciations expected from Chinese
users.  Synthetic speech is acceptable for bootstrapping only.  The validation
set must contain real voices, watch microphones, distance, room reverberation,
music/TV, and hard negatives including `hey`, `blue`, `hey you`, and similar
names.  Speaker identities must not overlap between training and validation.

## Runtime audio path

Feed the detector 16-kHz signed PCM in 10-ms blocks:

```text
microphone -> capture queue -> AEC output when speaker is active -> KWS
                           \-> raw microphone when speaker is inactive

KWS trigger -> freeze/copy pre-roll -> assistant session -> streamed ASR
```

The capture callback must only enqueue audio.  Feature extraction and inference
belong in a lower-priority worker task so they cannot cause microphone DMA
overruns.  During assistant playback the existing AEC output is the KWS input;
this is required later for playback interruption.

## Verification gates

### Functional prototype

- Detect locally recorded Hey Blue utterances without network connectivity.
- No capture drops while KWS, AEC, PAN, and playback tasks are enabled.
- Report inference count, average/max inference time, missed input blocks,
  trigger score, and trigger timestamp.
- Inference must finish comfortably inside its audio hop interval on the final
  release clock configuration.

### Accuracy

- Measure true accepts by speaker, distance, noise condition, and whether the
  speaker is playing audio.
- Measure false rejects on a held-out positive corpus.
- Measure false accepts in hours of unrelated conversation, music, TV, and
  environmental recordings; do not report only per-clip classifier accuracy.
- Tune the threshold on validation data, then freeze it before the final test.

The first engineering gate is at least 95% true accepts for normal worn-use
utterances and no more than one false accept per 24 hours of representative
negative audio.  This is a development gate, not a claim of Siri-equivalent
field performance.

### Continuous-listening power

Measure on the final board with a power analyser or source meter at the battery
input.  Use the same screen, Bluetooth, clock, and logging state for each run:

1. idle baseline with microphone and KWS off;
2. microphone capture on, KWS off;
3. microphone capture and KWS on;
4. microphone, KWS, and periodic PAN traffic on.

Record at least ten minutes per state and report average current, peak current,
energy, CPU active percentage, and the projected battery-life delta.  UART log
traffic must be disabled for the final current numbers.  The acceptable current
budget must be derived from the selected battery capacity and target standby
time rather than guessed from desktop inference timing.

## Next implementation checkpoint

Before importing a runtime, obtain one of these inputs:

- written confirmation that the Xiaozhi ET-ASR library/model may be redistributed
  commercially plus an English/bilingual Hey Blue model or model-generation
  tool; or
- an owned Hey Blue model exported as int8 weights with a documented frontend.

Then add the runtime behind a Kconfig option, replay labelled WAV/PCM fixtures
on the host, run the same fixtures through the board, and perform the power
matrix above.  Roadmap item 4 is complete only after accuracy, timing, memory,
and board-current results are recorded.
