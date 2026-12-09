# Arm SDS on the Alif E8

The `FACE_SDS` build uses the Arm SDS extension for Record, Play, Stop, and
inspection. Record captures the MT9M114 camera and writes the raw input,
rendered panel, boxes, and metrics. Play reads a selected SDS Input file,
processes it through the same mpipe/U85 graph, and writes fresh results.
The camera/LCD and E8VP USB images remain available as separate builds.

## Firmware and host data flow

This is the SDS route in both the standalone and runtime builds. USB **IN**
and **OUT** are named from the host's perspective.

[![Arm SDS Record and Play on Alif E8, from VS Code through firmware to stream files](images/sds-firmware-host-flow.svg)](images/sds-firmware-host-flow.svg)

```mermaid
flowchart LR
    subgraph Host["Host · Arm SDS in VS Code"]
        UI["Arm SDS extension<br/>Record · Play · Stop"]
        CFG["config/sds/e8.sdsio.yml<br/>USB · workdir · stream names · view types<br/>play.labels chooses the input file suffix"]
        SERVER["Stock SDSIO-Server<br/>Opens files by stream name and run label"]
        LIVEIN["Input.0.sds<br/>Raw camera recording · 640 × 480 RGB565LE"]
        LIVEOUT["Live recording · .cache/sds/<br/>Panel.0.sds · Detections.0.sds · Metrics.0.sds"]
        PLAYOUT["Replay results · .cache/sds/<br/>Panel.0.p.sds · Detections.0.p.sds · Metrics.0.p.sds"]
        META["config/sds/*.sds.yml<br/>Input and Panel: pixel format, dimensions, stride<br/>Detections and Metrics: field names, types, units"]
        VIEW["SDS viewers<br/>Input / Panel: image · Detections: CSV · Metrics: signal"]
        CFG --> UI
        CFG --> SERVER
        UI <-->|"Monitor controls and status"| SERVER
        SERVER -->|"Record: create raw input file"| LIVEIN
        LIVEIN -->|"Play: read when label is 0"| SERVER
        SERVER -->|"Record: write results"| LIVEOUT
        SERVER -->|"Play: write new results"| PLAYOUT
        LIVEIN --> VIEW
        LIVEOUT --> VIEW
        PLAYOUT --> VIEW
        CFG -->|"Select view type"| VIEW
        META -->|"Decode payloads and timestamps"| VIEW
    end

    subgraph E8["Alif E8 · Zephyr firmware"]
        USB["src/sds/usb.c · native USB class<br/>SDSIO-Client · bulk EP1 · DMA bounce buffers"]
        CLIENT["src/sds/client.c · SDS worker<br/>INPUT maps to Input, PANEL to Panel<br/>DETECTIONS to Detections, METRICS to Metrics"]
        CTRL["src/face/pipeline.c · controller<br/>Open streams → PLAYING<br/>Stop or EOF → drain → READY → close streams"]
        CAM["MT9M114 camera DMA buffers"]
        SOURCE["pipeline.c · mpipe source<br/>Frame context holds raw buffer, sequence and timeslot"]
        TEE["mpipe tee · shared raw buffer"]
        INFER["Inference queue → detector.cpp<br/>Crop / quantize → ExecuTorch U85 → decode boxes"]
        PIX["Preview queue → pixelation<br/>Wait for the result for this exact frame"]
        OVER["pipeline.c · overlay into back buffer<br/>Yellow boxes, confidence labels and status"]
        SINK["pipeline.c · SDS sink<br/>sds_write_frame(raw, panel, timeslot, result)"]

        USB <-->|"Send and receive SDSIO messages"| CLIENT
        CLIENT -->|"Requested mode from FLAGS"| CTRL
        CTRL -->|"Open and close session"| CLIENT
        CTRL -.->|"Select source and control graph state"| SOURCE
        CAM -->|"Record: dequeue raw camera frame"| SOURCE
        CLIENT -->|"Play: sds_read_frame fills capture buffer and returns original timeslot"| SOURCE
        SOURCE --> TEE
        TEE --> INFER
        TEE --> PIX
        INFER -->|"Same-frame boxes, confidence, sequence and detector time"| PIX
        PIX --> OVER --> SINK
        SINK -->|"Record: Input + three outputs<br/>Play: three outputs"| CLIENT
    end

    SERVER -->|"Bulk OUT 0x01 · replay input and server replies"| USB
    USB -->|"Bulk IN 0x81 · file requests and captured data"| SERVER
```

The firmware opens the stream by its literal name. For example,
`client.c` maps `INPUT` to `"Input"`. SDSIO-Server uses that name and
the selected label to open a file in the configured `workdir`.
`Input.sds.yml` describes the payload to the viewer. It specifies
640 × 480 RGB565 with a 1,280-byte row stride. The firmware supplies the
actual bytes.

### One frame from source to disk

```mermaid
sequenceDiagram
    participant UI as VS Code Arm SDS
    participant Host as SDSIO-Server
    participant SDS as client.c · SDS worker
    participant Pipe as pipeline.c · controller and mpipe
    participant NPU as detector.cpp · ExecuTorch / U85

    UI->>Host: Record or Play (choose label for Play)
    Host-->>SDS: Report requested mode in FLAGS reply
    SDS-->>Pipe: Publish requested mode
    Pipe->>SDS: sds_session_open(mode)
    alt Record
        SDS->>Host: Open Input, Panel, Detections, Metrics for write
    else Play label 0
        SDS->>Host: Open named Input stream for read and three result streams for write
        Note over Host: Resolve the names to Input.0.sds and the three .0.p.sds files
    end
    SDS-->>Pipe: Streams opened
    Note over Pipe: Controller puts mpipe in PLAYING
    loop Each admitted frame
        alt Record
            Note over Pipe: Dequeue camera frame and set timeslot relative to first capture
        else Play
            Pipe->>SDS: sds_read_frame(capture buffer)
            SDS->>Host: Request next Input block in chunks
            Host-->>SDS: Timeslot, payload length and raw pixels
            SDS-->>Pipe: Fill capture buffer and preserve input timeslot
        end
        Pipe->>NPU: Infer from the raw frame
        NPU-->>Pipe: Face result for this frame
        Note over Pipe: Pixelate and draw overlay into the render panel
        Pipe->>SDS: sds_write_frame(raw, panel, timeslot, result)
        opt Record only
            SDS->>Host: Write Input block with raw pixels
        end
        SDS->>Host: Write Panel block with rendered pixels
        SDS->>Host: Write Detections block with decoded face boxes
        SDS->>Host: Write Metrics block with sequence, face count and detector time
        Note over Host,SDS: All blocks for this frame use the same timeslot
        SDS-->>Pipe: Write job complete
        Note over Pipe: Release frame and panel for reuse
    end
    Note over Host,Pipe: Stop or input EOF ends the session
    Pipe->>Pipe: Stop admitting frames, drain and enter READY
    Pipe->>SDS: sds_session_close()
    SDS->>Host: Close open streams
```

Each SDS block starts with a 32-bit little-endian millisecond timeslot and a
32-bit little-endian payload length. Record writes four blocks per frame.
Play reads the original Input block and writes three result blocks. The
pipeline holds one frame in flight and keeps the raw frame and render panel
available until the write job completes or is cancelled.

See [pipeline source](../src/face/pipeline.c), [detector](../src/face/detector.cpp),
[SDSIO worker](../src/sds/client.c), and [USB transport](../src/sds/usb.c).

## Prepare the firmware and workspace

1. Follow [setup](setup.md) for the pinned models, exporter, and Zephyr tools.
   Run `sh scripts/build_sds.sh` to build `build-sds/zephyr/zephyr.elf`. When
   deploying, follow [hardware](hardware.md) with `BUILD_DIR="$PWD/build-sds"`,
   preserve the previous matching package, and complete the three MRAM
   readbacks before resetting. For debugging, configure the launch to use
   `build-sds/zephyr/zephyr.elf` as described in [debug setup](hardware.md#attach-the-matching-elf).
2. Install the **Arm SDS** extension (`Arm.cmsis-sds`) in VS Code. It uses its
   bundled SDSIO-Server. The firmware implements the published SDSIO 3.1.0
   protocol. The local extension 1.0.0 bundles SDSIO-Server 3.1.5.
3. Prepare the reference and create the SDS working directory. Install FFmpeg
   (including `ffprobe`) if you need to generate the RGB565 clip. Run these
   from the app folder. The first command can be skipped if the prepared RGB565
   reference already exists.

   ```sh
   python scripts/prepare_usb_video.py
   python scripts/prepare_sds_reference.py
   ```

   For live capture alone, `mkdir -p .cache/sds` is sufficient. Save any replay
   outputs you want to keep before repeating the same playback step.
4. Connect native USB for SDS data and the PRG cable for debug/UART. Open the
   application directory in VS Code. In the Arm SDS view, use **Open
   Configuration in Workspace…** to select
   [config/sds/e8.sdsio.yml](../config/sds/e8.sdsio.yml). This keeps SDS and
   the launch configurations in the same VS Code window. You can also set
   `"cmsis-sds.sdsio.configFile": "config/sds/e8.sdsio.yml"` in the app's
   local `.vscode/settings.json`. Select **Connect SDSIO Monitor**.
   The USB product is `SDSIO-Client`. Use one server and connect
   one SDS board at a time so USB product discovery selects the intended
   interface. If debugging, resume the target before connecting.

## Record, replay, and inspect

- Select **Record**, then **Stop**. Files are written under the app's
  `.cache/sds/` with
  a common numeric label such as `Input.0.sds` and `Panel.0.sds`.
- Select **Play** with the reference step selected. Expect
  `Panel.reference.0.p.sds`, `Detections.reference.0.p.sds`, and
  `Metrics.reference.0.p.sds`. EOF returns the pipeline to READY. Playback runs
  at the processing rate and preserves the recorded input timeslots.
- In the SDS view, expand **Panel** and click the replay file to open the
  media viewer. Use **SDS Tools: Refresh** if the file is not listed yet.
  Open Input in the media viewer, Metrics in the
  signal viewer, and Detections in the data viewer or export it to CSV. Run
  **Check Data File** on each file. An empty detection block is a valid
  result for a frame with no faces. The v3.1.0 metadata omits
  `sample-frequency` for per-frame records. Extension 1.0.0's bundled editor
  schema may flag the omission. Its viewers infer a rate from recording
  timestamps when opening a file.
- If a run is interrupted, inspect the files for a trailing stream mismatch.
  A USB disconnect can happen between streams being written for one frame.
  For a recoverable transport error the target re-enumerates. If the server
  stays disconnected, reconnect the monitor after the device returns. A
  target log that reports a cleanup failure requires a board reset.

Each frame has the same millisecond timeslot across its streams. Recording
starts at zero. Replay preserves the timeslots from the input file.

| Stream | Per-frame data |
| --- | --- |
| `Input` | Raw 640×480 RGB565 camera frame, before pixelation |
| `Panel` | Composed 480×800 RGB565 image with pixelation and overlay |
| `Detections` | Up to 16 boxes in 416×416 detector coordinates. Each box has four coordinates and a confidence, all float32. The viewer displays confidence as a percentage. |
| `Metrics` | Frame number, face count, and detector wall time, all uint32. The file stores microseconds, and the viewer displays milliseconds. The timer runs from input quantization through model execution and box decoding. |

To select a captured input such as `Input.2.sds` for replay, stop the session,
disconnect the monitor, and add a step under `play:` in `e8.sdsio.yml`:

```yaml
    - step: Camera recording 2
      labels: ["2"]
```

Reconnect the monitor, then select that step under **Play**. Keep the final
component of the label numeric so the sidebar lists the output files.

The SDS controller treats a server reset flag as a request
to stop the active session. Physical reset is a separate board action.

### Show the frame index with each detection

After the server closes a recording or replay, run this from the application
directory with the Detections file you want to inspect:

```sh
python3 scripts/index_sds_detections.py .cache/sds/Detections.1.p.sds
```

The script matches that file to `Metrics.1.p.sds` by timeslot and writes
`DetectionsIndexed.1.p.sds`. Refresh the Arm SDS view, then open the new
file under **DetectionsIndexed**. Every face from the same frame gets the same
`frame` value. Use `Detections.1.sds` for the original live recording.

## Verification

On 24 November 2026, the E8 enumerated as `SDSIO-Client` and completed the
VS Code reference playback with SDSIO-Server 3.1.5. Input, Panel, Detections,
and Metrics each contained 50 blocks at timeslots 0 through 9800 ms in 200 ms
steps. Metrics reported one face per frame. The panel passed SDS Check, and
the first frame showed pixelation, a yellow box, and the confidence label.

On 26 November 2026, VS Code **Record → Stop** captured 27 live camera frames
under label `2`. Input, Panel, Detections, and Metrics contained the same
strictly increasing timeslots from 0 through 7278 ms. The detection block
counts matched Metrics on every frame. The server closed all four streams
after Stop. Disconnect recovery and replay of this live capture remain to be
verified.

Host checks use the firmware's SDSIO protocol code with a simulated USB byte
stream. The optional stock-server check runs the unmodified Arm 3.1.0 server
manager and feeds all 50 frames through that protocol. The host harness
substitutes deterministic detector and renderer outputs.

```sh
mkdir -p .cache/tests
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  -Itests/sds_host -Isrc/face -Isrc/sds tests/sds_host/protocol.c \
  -o .cache/tests/sds-protocol
.cache/tests/sds-protocol

# Set SDS_UTILS to the ARM/SDS/3.1.0 utilities folder. Use a Python
# environment with the dependencies listed in its requirements.txt.
python tests/sds_host/check_stock_server.py "$SDS_UTILS/sdsio-server.py" \
  .cache/tests/sds-protocol .cache/sds/Input.reference.0.sds
python "$SDS_UTILS/sds-check.py" -i .cache/sds/Input.reference.0.sds
```

Hardware acceptance requires live Record and Stop, four aligned streams, and
all 50 reference replay timeslots with one face per frame. Inspect rendered
pixelation, boxes, and labels, and confirm advancing capture, inference,
output, release, and successful U85 completion counts. Exercise Stop during
transfer and inference, malformed playback, server restart, and native USB
unplug/replug. Follow the [hardware deployment checks](hardware.md) and
record the SDS image and model hashes with the results. Measure processing FPS
and latency on the SDS image.

See [Arm SDS](https://marketplace.visualstudio.com/items?itemName=Arm.cmsis-sds)
and the [SDSIO reference](https://arm-software.github.io/SDS-Framework/main/sdsio.html).
