# Zaima

Zaima is an open-source, cross-platform, all-in-one media conversion and
compression tool. It is designed around one small, portable engine that every
platform UI shares, so the same behaviour ships on desktop, Android and Apple
platforms.

Zaima is licensed under the [GNU General Public License v3.0](LICENSE).

## What it does

- **Images** — decode, resize and re-encode through libvips (JPEG, PNG, WebP,
  AVIF, TIFF, BMP and more).
- **Video** — transcode, resize, remux (stream copy) and extract audio with
  FFmpeg's `libav*` libraries, with optional GPU hardware encoding and a
  CPU-only Eco mode.
- **Audio** — encode to AAC, MP3, Opus, Vorbis, FLAC or WAV with resampling and
  channel downmixing.
- **HandBrake-style compression presets** — `archive`, `balanced` and `tiny`
  tune rate factor, encoder speed, audio bitrate and resolution caps.
- **Target file size** — cap the output size (for example `25MB`); Zaima derives
  the video bitrate from the duration, audio budget and container overhead.
- **Audio + cover to video** — turn an audio track and a still cover image into
  an MP4/WebM/MKV video, with the cover scaled and the audio stream copied or
  re-encoded.
- **MP4 fast start** — `.mp4` / `.m4v` outputs move the `moov` atom to the front
  so playback can start before the whole file is downloaded.

## Architecture

```
zaima/
├── core/                 libzaima — pure C++20, no UI dependencies
│   ├── include/zaima/    zaima.h — stable C11 ABI (the only public surface)
│   └── src/              image (libvips), media (FFmpeg), jobs, system caps
├── cli/                  zaima-cli — reference command-line front end
├── ui/
│   ├── desktop/          Qt 6 Widgets desktop front end (C ABI only)
│   ├── android/          Kotlin/JNI front end (planned)
│   └── apple/            Swift/ObjC front end (planned)
└── tests/                CTest suite with no external test framework
```

The public header is plain C11 and includes only `<stdbool.h>` and `<stdint.h>`.
libvips and FFmpeg headers never leak outside `core/src/`, and the shared
library exports only the `zaima_*` C ABI symbols.

## Requirements

- CMake 3.20 or newer
- A C++20 compiler (GCC 11+, Clang 14+, Apple Clang 14+, MSVC 19.30+)
- Ninja (recommended) or another CMake generator
- libvips development files (`vips-dev`, `libvips-dev`)
- FFmpeg development files: `libavformat`, `libavcodec`, `libavutil`,
  `libswscale`, `libswresample`
- Qt 6 Widgets development files (optional, for `zaima-desktop`)

On Debian/Ubuntu:

```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  libvips-dev libavformat-dev libavcodec-dev libavutil-dev \
  libswscale-dev libswresample-dev qt6-base-dev libxcb-cursor0
```

On macOS (Homebrew):

```bash
brew install cmake ninja pkg-config vips ffmpeg qt
```

On Windows, use vcpkg or MSYS2 for libvips and FFmpeg, then configure with the
matching CMake toolchain.

## Build

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

Useful options:

| Option | Default | Meaning |
| --- | --- | --- |
| `ZAIMA_BUILD_SHARED` | `OFF` | Build `libzaima` as a shared library |
| `ZAIMA_BUILD_CLI` | `ON` | Build the `zaima-cli` executable |
| `ZAIMA_BUILD_DESKTOP` | `OFF` | Build the Qt 6 `zaima-desktop` GUI |
| `ZAIMA_BUILD_TESTS` | `ON` | Build and register the CTest suite |

For the desktop GUI:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DZAIMA_BUILD_DESKTOP=ON
cmake --build build
./build/ui/desktop/zaima-desktop
```

The GUI links `zaima_core` through the public C ABI and has no access to
libvips, FFmpeg or core internals. It requires `Qt6 COMPONENTS Widgets`.

For a shared build:

```bash
cmake -S . -B build-shared -G Ninja -DZAIMA_BUILD_SHARED=ON
cmake --build build-shared
```

## Desktop GUI

`zaima-desktop` is a batch-oriented Qt 6 Widgets front end:

- Header badge with OS, architecture, logical cores, Eco threads and the
  detected GPU backend from `zaima_get_system_caps`.
- Drag and drop, `Add Files...`, `Remove` and `Clear` for the batch queue.
- Per-row status (`Pending`, `Running`, `Done`, `Cancelled`, `Error`) plus
  output size and percentage saved.
- Task mode (`Auto`, image, video, audio, audio + cover), output format,
  output folder, overwrite policy and cover image picker.
- Compression presets, manual quality, target size, resize and stream copy.
- Acceleration policy (auto, CPU only, GPU only) and Eco CPU mode.
- Jobs run sequentially on a background `QThread`; progress callbacks are
  marshalled to the UI with queued signals and Cancel calls
  `zaima_job_cancel` immediately.

Headless startup check:

```bash
QT_QPA_PLATFORM=offscreen ./build/ui/desktop/zaima-desktop --smoke-test
```

## Tests

```bash
cd build
ctest --output-on-failure
```

The suite covers the C ABI, job option copying, cancellation, image, video and
audio pipelines, compression presets, target-size output, audio-to-video, the
CLI's `--version` / `--info` output, the desktop worker queue and a headless
desktop startup smoke test.

## CLI usage

```bash
# Host capabilities
zaima-cli --info
zaima-cli --version

# Image conversion
zaima-cli -i photo.png -o photo.webp -q 85

# Video transcode with a HandBrake-style preset
zaima-cli -i input.mkv -o output.mp4 --preset balanced

# Compress to fit a 25 MB target
zaima-cli -i input.mov -o output.mp4 --target-size 25MB --preset balanced

# Stream copy (remux) without re-encoding
zaima-cli -i input.mkv -o output.mp4 --copy

# GPU encoding when available, CPU-only otherwise
zaima-cli -i input.mp4 -o output.mp4 --preset archive
zaima-cli -i input.mp4 -o output.mp4 --cpu-only --eco

# Extract audio
zaima-cli -i video.mp4 -o audio.mp3 --task audio

# Audio plus a cover image to a video
zaima-cli -i track.flac -o track.mp4 --cover artwork.jpg --task audio2video
```

Compression presets:

| Preset | Rate factor | Audio | Resolution |
| --- | --- | --- | --- |
| `archive` | ~19 | AAC stereo 160 kbps | Source |
| `balanced` | ~22 | AAC stereo 128 kbps | Source |
| `tiny` | ~27 | AAC stereo 96 kbps | Capped to 720p |

`--target-size` accepts raw bytes or `K`/`KB`, `M`/`MB`, `G`/`GB` suffixes. It
cannot be combined with `--copy`, and impossible targets (below 4 KB) are
rejected with `ZAIMA_ERR_INVALID_ARG`.

Run `zaima-cli --help` for the complete option list.

## Status

The C++20 core, C ABI, image engine, video/audio engine, compression presets,
target-size control, audio-to-video pipeline, CLI and Qt 6 desktop GUI are
implemented and tested. Android (Kotlin/JNI) and Apple (Swift) front ends are
the next milestones.
