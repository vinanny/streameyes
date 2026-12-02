# StreamEye

A local H.264 bitstream analyzer with a browser UI. It parses Annex-B elementary streams and MP4 H.264 tracks, indexes frames and syntax elements, renders decoded / predicted / unfiltered / residual pictures, and overlays macro-block partitions and motion vectors — all on your own machine, with no npm, frontend framework, or CMake.

## Features

- **Open a bitstream** — accepts `.264` / `.h264` (Annex-B) and `.mp4` with an H.264 (`avc1` / `avc3`) video track; audio tracks are ignored.
- **Stream summary** — profile/level, chroma format, resolution, frame rate, duration, total frame count, I/P/B counts, average frame size, min/max QP.
- **Frame navigation** — per-frame bar chart colored by I/P/B, hover metadata (index, type, bytes, file offset, POC, QP), stream vs display order, type filters, jump-to-index / jump-to-offset.
- **Per-frame details** — frame type and IDR flag, byte size, original file offset, POC, frame QP, slice count.
- **Macro-block view** — click a block to inspect its slice, partition size, prediction mode (intra / inter / skipped), intra prediction mode, reference index and motion vector, transform size.
- **Four reconstructed pictures** — decoded, predicted, unfiltered (pre-deblock), and residual; each can be viewed as YUV, luma Y only, or chroma U / V only.
- **Syntax tree & hex view** — NAL tree expanding SPS, PPS, slice header fields with offsets and byte counts; hex view of the current frame / NAL at its original file offset.
- **Save results** — save summary / frame info as text, or save the current picture as raw I420 YUV.

## Architecture

```
Browser (public/: index.html, app.js, styles.css)
        │  HTTP (127.0.0.1:8766)
        ▼
  server.ps1  (HttpListener; serves static files, uploads the stream,
               forwards to the analyzer, reads raw bytes by offset)
        │  subprocess
        ├── streameye.exe   hand-written C++17 parser
        │     ├── index         stream / frame / syntax JSON
        │     ├── macroblocks   block-level JSON (delegates to mbexport)
        │     └── picture       raw I420 plane bytes (delegates to mbexport)
        │
        └── mbexport.exe     trimmed FFmpeg 9.1 build: H.264 decoder,
                             H.264 parser, H.264/MOV demuxers, file protocol
```

- `streameye.exe` parses the container, NAL units, SPS/PPS, slice headers, frame grouping and POC itself; it does not call FFmpeg for indexing or syntax.
- `mbexport.exe` is a small C tool linked against a static FFmpeg subset. It decodes one frame, records macro-block data and the four pictures during reconstruction, and outputs JSON or raw I420.

## Project Structure

```
streameyes/
├── public/            # Plain HTML / CSS / JS frontend (no framework)
│   ├── index.html
│   ├── app.js
│   └── styles.css
├── src/               # Hand-written C++17 analyzer (streameye.exe)
│   ├── main.cpp       # CLI entry: index / macroblocks / picture
│   ├── annexb.*       # Annex-B NAL splitting, emulation-prevention removal
│   ├── mp4.*          # MP4 avc1/avc3 track, avcC, sample parsing
│   ├── sps.* pps.*    # SPS / PPS parsing
│   ├── slice.*        # Slice header, frame grouping, POC
│   ├── syntax.*       # Syntax element tree
│   ├── mb.*           # Hand-written CAVLC block layer (kept, not used by UI)
│   ├── bit_reader.h
│   ├── cavlc_tab.inc
│   ├── json_out.h
│   └── poc.*
├── tools/
│   └── mbexport.c     # FFmpeg-backed macro-block / picture export tool
├── docs/              # Design notes, feature list, implementation plan (Chinese)
├── build.ps1          # Compile streameye.exe with g++ or cl
├── build-mb.ps1       # Configure/build FFmpeg subset and compile mbexport.exe
└── server.ps1         # Local HTTP server (127.0.0.1:8766)
```

## Prerequisites

- Windows
- A C++17 compiler on `PATH`: MSYS2 UCRT64 `g++` or MSVC `cl` (used by `build.ps1`)
- For `mbexport.exe`: MSYS2 with UCRT64 `gcc`/`bash`, and the FFmpeg 9.1 source tree at the sibling path referenced in `build-mb.ps1` (`..\ffmpeg-9.1\ffmpeg-9.1`)

## Build

### 1. Analyzer (`streameye.exe`)

```powershell
.\build.ps1
```

The script picks up `g++` if available, otherwise falls back to `cl`, compiles all `src/*.cpp` to `streameye.exe`.

### 2. Macro-block / picture exporter (`mbexport.exe`)

```powershell
.\build-mb.ps1
```

This configures a minimal static FFmpeg build (H.264 decoder/parser, H.264 and MOV demuxers, file protocol), builds it, and links `tools/mbexport.c` against the resulting static libraries.

## Run

Start the local server:

```powershell
.\server.ps1
```

Then open <http://127.0.0.1:8766> in your browser and choose a `.264` / `.h264` / `.mp4` file.

## Command Line

`streameye.exe` can also be called directly:

```text
streameye.exe index <file> [start length]
streameye.exe macroblocks <file> <frame> [start length]
streameye.exe picture <file> <frame> <decoded|predicted|unfiltered|residual> [start length]
```

- Success writes JSON (or raw I420 for `picture`) to stdout; failure writes one Chinese message to stderr and exits non-zero.
- `[start length]` is an optional byte range into the original file.

## HTTP API

| Method | Path | Purpose |
| --- | --- | --- |
| POST | `/api/open` | Upload / open a bitstream for analysis. |
| GET | `/api/index?from=&count=` | Stream summary and per-frame index JSON. |
| GET | `/api/frame?index=&view=&from=&count=` | Block-level JSON without `view`; raw I420 plane bytes with `view=decoded\|predicted\|unfiltered\|residual` (headers `X-Width`, `X-Height`, `X-Full-Range`). |
| GET | `/api/bytes?offset=&length=` | Raw original-file bytes at a file offset (hex view). |

## Tech Stack

- **Analyzer:** C++17, hand-written parser (no FFmpeg dependency for indexing/syntax)
- **Exporter:** C11 + trimmed static FFmpeg 9.1 (libavcodec / libavformat / libavutil)
- **Frontend:** vanilla HTML / CSS / JavaScript, Canvas + `ImageData`
- **Server:** PowerShell `HttpListener`, bound to `127.0.0.1:8766`

## Scope and Limitations

- Only **8-bit 4:2:0 progressive** H.264; interlaced/field coding, frame crops (FMO), SP slices, other bit depths and chroma formats report a short message and are not decoded.
- CABAC frames: block-level partition and vector information is not parsed yet; the four reconstructed pictures are still produced.
- No FLV input, and no codecs other than H.264.
- Segment-only MP4 (`moof` without a complete sample table) and MP4 files without an H.264 track are reported as unsupported.
- UI text is currently in Chinese.

## License

MIT
