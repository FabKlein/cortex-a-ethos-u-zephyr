# mpipe face-camera implementation

This page describes the default camera/LCD build. The separate
[USB transport](usb-video.md) uses the same eight-element graph with USB source
and sink adapters, one raw frame in flight, non-leaky queues, and cancelable
exact-frame inference waits without the camera age cutoff. The runtime build
also supports switching routes through the shell. The prepared LCD paths have
their own buffer lifetimes and 416 × 416 caps. See the [A32 and M55 data path
diagram](images/lcd-data-path.svg) and the [runtime build options](runtime-modes.md).

## Build

Follow [setup](setup.md) for the pinned west workspace, APSS patches, Zephyr SDK
and matching editable ExecuTorch host installation. Create a dedicated face
exporter environment; keep the Zephyr environment separate. Install the
additional host packages with that environment's Python:

```sh
"$ET_PYTHON" -m pip install -r config/face-export-requirements.txt
sh scripts/export_face.sh
sh scripts/test_face_image.sh
sh scripts/build.sh
```

`FACE_MODEL_DIR` optionally selects a complete alternate generated face-model
directory.
`ET_PYTHON` must name the matching source installation; `scripts/build.sh`
puts that source's Python namespace first for code generation. If its
`executorch.codegen.tools.selective_build` binding is missing, build/install
that host target from the same checkout, with `sh scripts/build_face_codegen.sh`;
do not import a binding from a different source revision.

Follow [hardware](hardware.md) to package `build/` with the vendor inputs,
verify all three images, and reset. For debugging, configure the launch to use
`build/zephyr/zephyr.elf` as described in [debug setup](hardware.md#attach-the-matching-elf).
At boot, look for
`face fixture: ... PASS` and check the live LCD preview. Move the camera to
confirm that the image updates, then check that a detected face receives
pixelation, a yellow box and a confidence label.

## Source layout

| Source | Owns |
| --- | --- |
| [pipeline.c](../src/face/pipeline.c) | Graph wiring, input buffer pool, and inference result publication |
| [pipeline_control.c](../src/face/pipeline_control.c) | Graph state, runtime routes, and SDS session lifecycle |
| [pipeline_render.c](../src/face/pipeline_render.c) | Pixelation, overlays, and presentation to LCD, USB, or SDS |
| [pipeline_status.c](../src/face/pipeline_status.c) | Status counters, synchronized snapshots, and UART metrics |
| [detector.cpp](../src/face/detector.cpp) and [image.c](../src/face/image.c) | Model execution and image operations |

## Graph and ownership

Eight elements live inside a real `struct mpipe`. The pipeline source thread
runs at priority 7; the two queue workers use priorities 9 (inference) and 8
(preview). Each queue holds one frame and drops its oldest queued frame when
full. All queues, pads, caps, pool negotiation, state transitions and message
bus handling use the released Zephyr 4.5 framework.

The camera pool wraps two 640x480 RGB565 DMA buffers. A net_buf is an ownership
token with external data, zero 16-bit payload length, and a 32-bit
`mpipe_buffer_meta.bytes_used`. Both tee branches read the same immutable raw
frame. Only the last reference returns it to the camera. The detector copies
its crop into cacheable RGB staging, releases its raw reference, quantizes,
and executes U85. A per-capture context stores the result and signals the
preview branch. A sequence check rejects late results after a dropped capture.

The pixelation transform waits up to 250 ms for that capture's own result.
A dropped, missing or >500-ms-old result draws a black waiting frame. It never
uses a previous capture's boxes. Both preprocessing and LCD use the same 480px
centre crop and 2x2 sampling into 416x416. The image must be upright. Pixelation
expands face boxes by 20% per edge, clips them, and averages 16px mosaic blocks.
Undetected faces can remain visible; this is a demonstration, not a validated
privacy system.

The preview transform renders into a private full-panel back buffer. Its raw
pad token remains unchanged and carries the capture lifetime to the LCD sink;
the sink commits the private render. Between them a separate `face-overlay`
transform draws two-pixel yellow outlines and black-on-yellow `FACE xx%`
confidence labels. Pixelation and overlay use the same clipped, padded regions
and the same per-frame detection snapshot. Labels are clipped/repositioned
inside the preview, so edge detections do not overwrite the black borders.
Missing/stale results get no boxes or labels. The overlay touches border/label
pixels only; it adds neither a raw-frame scan nor another framebuffer.
The sink requests the CDC vertical-blank
reload, waits for the completion interrupt, and only then reuses the old front
buffer. Up to three bounded completion waits tolerate IRQ service delayed by a debugger
halt; an unconfirmed swap stops reuse of both buffers. Caps on all graph
links truthfully describe the raw RGB565 640x480 capture, not the private panel
side buffer. The app supplies its camera and LCD adapters. The general video
and display elements discussed in the [Zephyr 4.5 mpipe demo](https://www.zephyrproject.org/zephyr-rtos-4-5-now-available-two-new-architectures-multimedia-pipelines-sboms-and-more/#zp45-mpipe) were
outside the pinned release.

Every face inference must increase successful U85 completions. The startup face fixture
must match its quantized-host reference box at IoU >=0.5 before live streaming.

## Control and inspection

`face_status` exposes capture, inference, displayed, released, detected,
pixelated and overlaid counts, waiting frames, CPU load, detector time, result age and error.
The periodic `mpipe:` UART line reports these counters and successful U85
completions every five seconds. The known-face fixture runs once at startup. CPU0 load is a runtime-statistics window; other A32 cores remain parked.
Detector microseconds include CPU quantization, runtime/U85 wait and
box decode. FPS counters measure delivered frames, not the LCD scan frequency.

Set `face_requested_state` to 0 (READY), 1 (PAUSED), or 2 (PLAYING) in a stopped
matching-ELF debug session, then Continue. The controller consumes the request;
streaming callbacks never drive state changes. PAUSED keeps the pool/queued
frames; READY stops/flushes capture and joins workers. PLAYING after READY
renegotiates caps/pools. An acquisition counts completed empty waits instead of halted wall time, and
returns cleanly if the producer is paused. Fatal flow errors arrive through the mpipe bus and
drive READY, with an explicit error code.

## Memory

The camera/LCD build uses two capture buffers (1,228,800 bytes), two panels
(1,536,000 bytes), face planned memory (17,760 bytes), and allocated face
scratch (1,252,544 bytes) in 4 MiB of SRAM1. Check the build report for current
usage and keep the capture pool at two buffers.
Method allocators, RGB/int8 staging and mpipe metadata stay cacheable.
In the default build, the CPU reads the capture and writes the LCD buffers
through non-cacheable SRAM1. The prepared LCD builds keep their three resized
frames and RGB inputs in cacheable SRAM0.

## Camera/LCD acceptance

Check `face fixture: ... PASS` and rising capture, inference, display, release
and U85 completion counts on UART. Move the camera to check live preview.
Verify pixelation, yellow boxes, and confidence labels on detected faces.
For debug state control, exercise PAUSED/PLAYING and READY/PLAYING and confirm
that streaming resumes and held buffers are released.
