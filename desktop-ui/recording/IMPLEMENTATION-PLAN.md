# Multisystem desktop video recording

Develop on `feature/multisystem-video-recorder`, based on the working [SNES recorder at `1d731a62b`](https://github.com/uttori/ares/commit/1d731a62b554c5ead9cb1d4d0116a9b501218a79). Use that commit as the regression reference. Keep implementation commits on the new branch.

The desktop recorder will offer two outputs for systems that produce video. **FFV1 in Matroska** preserves RGB pixels and stereo 16-bit PCM. **MP4 with H.264 and AAC** produces a movie suitable for sharing. Both consume the same emulated timeline and pre-volume audio mix. SNES supplies its native picture to both. Other systems supply the rendered viewport, including core palette, deinterlacing, overlays and rotation, before window scaling and GPU shaders.

## Implementation checklist

### 1. Establish the working reference

- [x] Create the development branch from the standalone recorder commit.
- [x] Capture the diagnostic cartridge from cold boot on the baseline. Cover NTSC and PAL, accurate and performance PPUs, and geometry changes. Record the build settings, ROM hashes, decoded RGB hashes, PCM sample counts and field timestamps in the audit log. Reuse the [existing procedure](README.md) and [checker](../../tests/native-recording/check.py).
- [x] Repeat those checks after extracting the SNES source. Require matching decoded pixels and PCM, the same first field, and timing within the existing checker's tolerance. Compare decoded media so container metadata can vary between takes.

### 2. Separate the capture source from the file writer

- [x] Move BGR555 brightness expansion, low/hires dot selection, field weaving, pixel aspect and regional cadence out of the [FFV1 writer](movie-ffv1.cpp) into the [SNES capture adapter](snes-video.cpp). Retain both PPUs' [pre-swap field observer](../../ares/sfc/ppu/native-video.hpp).
- [x] Give the FFV1 writer a [completed RGB picture](video-frame.hpp) with byte pitch, active dimensions, pixel aspect, presentation time and duration in integer ticks with an explicit time base. Keep fractional timing across frames and file parts.
- [x] Use the same frame input for MP4 and select exactly one video source per take. Supply stereo audio in blocks with a starting sample index and mixer rate.
- [x] Record the timed 160×144 Game Boy viewport with pre-volume audio. Verify cold boot, mid-game start, LCD restarts, reset and state load using [the Game Boy diagnostic](../../tests/native-recording/game-boy.py). Exercise the Game Boy Color frontend in DMG mode.
- [x] Build with only `ARES_CORES=gb` and `ARES_ENABLE_FFV1=ON` and record a Game Boy MKV.
- [x] Verify native Game Boy Color recording at normal and double CPU speed. Verify the speed switch during an active take, the frame cadence across the switch, and the pitch, sync and endpoint of recorded audio. [Native CGB results](#native-game-boy-color-verification)
- [x] Record Atari 2600 FFV1 at accepted VSYNC edges. Verify NTSC and PAL variable frame durations, RSYNC-shortened lines, intervals that cross the missing-sync fallback, and audio sync. Confirm the regional pixel aspect and exercise mid-game start, reset, and state load. [Atari 2600 results](#atari-2600-verification)
- [x] Record WonderSwan and WonderSwan Color FFV1 with game-controlled orientation. Check decoded portrait pixels, return to landscape, and audio timing and sample continuity across both cuts in performance and pixel-accurate modes. [WonderSwan results](#wonderswan-verification)
- [x] Record Nintendo 64 cartridge FFV1 from software and Vulkan scanout. Verify NTSC and PAL variable VI timing, progressive and interlaced framebuffer changes, Vulkan viewport splits, and audio sync and continuity. [Nintendo 64 results](#nintendo-64-verification)
- [x] Capture the primary screen at the [rendered viewport handoff](../../ares/ares/node/video/screen.cpp) before desktop presentation. Use the delivered dimensions and row pitch, retain the applied rotation and carry the intended display aspect. Check source selection at load and detach. Report when a core exposes no screen or capture clock. [Capture source results](#shared-capture-source-verification)
- [x] Stamp committed pictures before the screen buffer swap. Carry elapsed emulated time across [shared scheduler](../../ares/ares/scheduler/scheduler.cpp) rebases and retain the dedicated clocks in other cores. Verify variable cadence, blank intervals and the last picture's duration. [Capture source results](#shared-capture-source-verification)
- [x] Give a worker ownership of the encoder and files. Bound pending audio and wait for the writer to consume each picture before lending another buffer. Drain on stop and propagate writer failures to the frontend. Exercise stop with a screen callback outstanding, unload, and a write failure during capture. [Capture source results](#shared-capture-source-verification)

### 3. Preserve recording controls and boundaries

- [x] Keep **Record Next Game**, **Record Video**, the assigned hotkey, `--record-next-game`, and the screenshot-directory destination. Use one format choice for armed and mid-game takes, with a `--record-format ffv1|mp4` override. **Auto** uses FFV1 when both formats are built and MP4 in an MP4-only build. An explicit unavailable format fails before a take starts.
- [x] Arm before power-on and retain audio preceding the first picture. Start mid-game takes at the next complete boundary. Keep memory bounded when video is late and verify sample continuity during startup and a long blank interval. [Recording boundary results](#recording-boundary-verification)
- [x] Keep pause out of media time and fast-forward on the emulated clock. Disable speculative run-ahead during a take. Finalize on reset, state load, rewind, unload, quit or a negotiated mixer-rate change. Verify the menu and hotkey paths, and restore run-ahead on stop or error. [Recording boundary results](#recording-boundary-verification)
- [x] Retain numbered sibling files on geometry changes. Split at a common media boundary and keep sample counts continuous across parts. Reserve names exclusively and publish only after finalization succeeds. Verify stop before the first picture, occupied paths, and failed final writes. [Recording boundary results](#recording-boundary-verification)

#### MP4 settings

- [x] Add **Settings → Recording** with the format selector and macOS **MP4 encoding** controls. Put video and audio bitrate in the main panel and additional controls under **Advanced**. Label units, default to **Auto**, and store preferences under `Recording/MP4` through the [BML settings bindings](../settings/settings.cpp).
- [x] Implement the macOS H.264/AAC writer independently of FFmpeg and test the combined, MP4-only and FFV1-only builds. Check variable PTS, DTS ordering, AAC rate conversion and priming, BT.709 range and matrix metadata, display aspect and part boundaries. [macOS MP4 results](#macos-mp4-verification)
- [x] Verify that macOS MP4 preferences persist across restart, that all parts use the choices made at the start of the take, and that an unsupported profile and reordering combination is rejected.
- [x] Build Linux MP4 with distribution FFmpeg and verify the combined and MP4-only desktop builds. Check runtime capability detection with minimal FFmpeg, Linux bitrate and constant-quality controls, preference persistence, and settings snapshots across parts. [Linux MP4 results](#linux-mp4-verification)
- [x] Build Windows H.264/AAC MP4 with Media Foundation and FFV1 disabled. Verify that Auto records MP4, the desktop imports no FFmpeg libraries, and the encoder accepts the Windows bitrate, profile, keyframe, quality, effort and AAC controls. [Windows MP4 results](#windows-mp4-verification)
- [x] Build Windows with both writers and minimal FFmpeg. Verify Auto selects FFV1, an explicit MP4 request still works through Media Foundation, and concurrent FFV1 takes preserve occupied paths. [Windows MP4 results](#windows-mp4-verification)
- [x] Verify Windows MP4 preference persistence, the take-wide snapshot through WonderSwan rotation, and early rejection of unsupported settings. [Windows MP4 results](#windows-mp4-verification)
- [x] Inventory the writable recording options for each selected H.264 encoder, AAC encoder and MP4 writer. Expose supported choices and ranges, including backend-specific controls. Document the available settings per backend in the [recorder guide](README.md#mp4-settings).

| Group | Controls to expose when the active writer supports them |
| --- | --- |
| H.264 video | Target bitrate (kb/s) or backend-specific quality, speed preset or effort where supported, profile, maximum keyframe interval (frames), and B-frame reordering where supported. Each encoder selects the H.264 level. |
| AAC audio | Target bitrate (kb/s) and output sample rate (Hz). Offer rates and bitrates accepted for stereo by the selected encoder. |
| MP4 container | Fast start for progressive playback, where the writer can place the movie index ahead of media data during finalization. |

- [x] Validate combinations against the active writer, including profile restrictions and bitrate versus quality mode. Recheck saved overrides when opening the writer. If a saved choice is unavailable on this machine, name it and offer **Auto** or a supported replacement. Snapshot the choices when a take starts and reuse them for every part. Edits apply to the next take. [MP4 settings results](#mp4-settings-verification)
- [x] On each platform, record with defaults and with custom values. Restart ares to check persistence, switch formats and back, and change a preference during a segmented take. Inspect output profile, keyframe spacing, AAC rate and index placement where applicable. For a target bitrate, verify encoder configuration and measure a representative clip over time. Log the encoder, requested values, observed results and an unsupported-choice case. [MP4 settings results](#mp4-settings-verification)

### 4. Implement and package both formats

| Output | Implementation | Acceptance check |
| --- | --- | --- |
| FFV1 + PCM, all desktop platforms | Reuse the optional FFmpeg Matroska writer and the existing `ARES_ENABLE_FFV1` switch. Compile the native SNES adapter when `sfc` is selected. | A build containing only a non-SNES core records an MKV. The existing minimal FFmpeg build still produces a native SNES take. |
| H.264 + AAC MP4, macOS | Use AVFoundation's asset writer with timestamped video and audio inputs. Link the system frameworks. [Apple writer documentation](https://developer.apple.com/documentation/avfoundation/avassetwriter) | A build without FFmpeg records an MP4 that plays and seeks in QuickTime Player. |
| H.264 + AAC MP4, Windows | Use the Media Foundation Sink Writer and system encoders. Load Media Foundation on demand and probe for H.264 and AAC before capture. [Sink Writer](https://learn.microsoft.com/en-us/windows/win32/medfound/using-the-sink-writer) · [Media Feature Pack](https://support.microsoft.com/en-us/windows/experience/platform-variants/media-feature-pack-for-windows-n) | An MP4-only build on Windows 11 recorded decodable H.264/AAC through the desktop. Windows N still needs a runtime check. [Windows MP4 results](#windows-mp4-verification) |
| H.264 + AAC MP4, Linux | Use the distribution's FFmpeg libraries with libx264, AAC, the MP4 muxer and file output. Check those capabilities before a take. [FFmpeg encoders](https://ffmpeg.org/ffmpeg-codecs.html) | Combined and MP4-only desktop captures passed. A minimal FFmpeg build recorded MKV and reported MP4 unavailable. [Linux MP4 results](#linux-mp4-verification) |

- [ ] Build each writer independently of the SNES core. Make native MP4 available independently of FFmpeg on macOS and Windows. Exercise FFV1-only, MP4-only, both-format and recording-disabled configurations where applicable. Keep test tools such as `ffprobe` separate from runtime dependencies.
- [ ] For MP4, convert RGB to an encoder-supported pixel format and set matching color range and matrix metadata. Handle odd active dimensions such as SNES's 239 lines without cropping gameplay. Preserve display aspect. Negotiate an AAC-supported rate, resample when necessary, and account for priming, padding and encoder drain at stop and at part boundaries.
- [x] Document the format selector, macOS build flags and options, native SNES versus rendered-viewport behavior, and file naming. [Recorder guide](README.md)

### 5. Verify the release candidate

- [x] Compare macOS MP4 with FFV1 using the Game Boy, Atari 2600 NTSC, WonderSwan Color rotation, Super Famicom mode-change, and Nintendo 64 NTSC software and Vulkan diagnostics.
- [x] Check macOS MP4 A/V drift over ten minutes and seek in the recording with the native AVFoundation decoder. [macOS MP4 results](#macos-mp4-verification)
- [x] Compare Linux MP4 with FFV1 using the Game Boy, Atari 2600 NTSC, WonderSwan Color rotation and Super Famicom mode-change diagnostics. Exercise play and seek in a Linux player.
- [x] Check Linux A/V drift over ten minutes using early and late tones paired with Game Boy video markers. Exercise AAC conversion from a 48 kHz mixer to 44.1 kHz.
- [x] Compare Windows Media Foundation MP4 with FFV1 for Game Boy, Atari 2600 NTSC, WonderSwan Color rotation and Super Famicom mode changes. Decode the Game Boy cues at both AAC rates and the Atari cues at 44.1 kHz. [Windows MP4 results](#windows-mp4-verification)
- [x] Check Windows A/V drift over ten minutes in the Media Foundation-only MP4 build with AAC conversion from a 48 kHz mixer to 44.1 kHz. [Windows MP4 results](#windows-mp4-verification)
- [x] Check Windows Media Player Legacy playback and forward and backward seeks, and verify both tracks decode after seeking with Media Foundation. [Windows MP4 results](#windows-mp4-verification)
- [x] Run the FFmpeg-free MP4-only build as a native Windows ARM64 process. Recheck default and custom captures, variable frame timing, ten-minute A/V drift, and playback and seeking through Windows Media Player Legacy's control. [Native ARM64 results](#native-windows-arm64-mp4-verification)
- [x] Exercise both formats on Game Boy (fixed viewport), Atari 2600 (variable frame length), WonderSwan (rotation), and N64 (renderer-dependent scanout). Use the existing SNES mode-switch cartridge to check mixed hires, interlace, overscan and segmentation. Record core, renderer, region and build revision for each run. [Cross-format results](#cross-format-release-verification)
- [ ] Enumerate the desktop systems in the tested build. For each working video source, record a boot-to-stop smoke result for both formats. Record any unavailable fixture, untested renderer or core without video explicitly. Saturn's [empty run loop](../../ares/saturn/system/system.cpp) is one known case.
- [ ] Probe stream codecs, dimensions, aspect, sample rate, frame timestamps and durations. Compare FFV1 against reference RGB and PCM. For lossy MP4 use visible frame markers and audible impulses to check order, color, clipping and sync after accounting for AAC delay. Verify monotonic presentation timestamps in display order and monotonic decode timestamps in packet order so B-frame reordering is covered. Require no cumulative A/V drift beyond one source-frame interval in a ten-minute take. Check the first and last parts as well as a geometry-change boundary.
- [ ] Check seek and playback in QuickTime Player, Windows Media Player and a Linux player on their respective hosts. Exercise a slow writer or full output volume. Record capture throughput, peak queue size, playback results and remaining limitations.

## Audit log

Append a dated row when a checklist item is verified or a design decision changes. Include the revision, platform/core, command or fixture, result and any remaining gap. Mark an implementation item complete only after its acceptance check has evidence.

| Date | Revision or scope | Evidence and outcome |
| --- | --- | --- |
| 2026-11-18 | Branch setup | Created `feature/multisystem-video-recorder` at `1d731a62b`. The SNES reference was at `1d731a62b` and `ares-integration` at `90004e89b`. |
| 2026-11-18 | Baseline source review | Inspected the [build gate](../CMakeLists.txt), [session](../program/recording.cpp), [screen](../../ares/ares/node/video/screen.cpp), [mixer](../program/platform.cpp) and [writer](movie.cpp). Confirmed the SNES-only source and timing assumptions, threaded presentation, shared pre-volume audio tap, and geometry-based file splitting. |
| 2026-11-18 | Scope and verification | Selected FFV1/MKV and H.264/AAC MP4 for desktop recording. Native MP4 writers are planned for macOS and Windows, with FFmpeg on Linux. This entry records planning and source inspection. Baseline captures, new recorder builds and platform playback checks are pending. |
| 2026-11-18 | MP4 preferences planned | Confirmed BML persistence and documented adjustable encoder properties. Added the Recording settings panel, per-backend option inventory and output checks to the checklist. Installed-encoder capabilities still need verification on each platform. [AVFoundation compression properties](https://developer.apple.com/documentation/avfoundation/avvideocompressionpropertieskey) · [Media Foundation H.264](https://learn.microsoft.com/en-us/windows/win32/medfound/h-264-video-encoder) · [Media Foundation AAC](https://learn.microsoft.com/en-us/windows/win32/medfound/aac-encoder) · [FFmpeg codec options](https://ffmpeg.org/ffmpeg-codecs.html) |
| 2026-11-20 | SNES reference and RGB extraction | Built macOS arm64 desktop with `ARES_CORES=sfc`, `ARES_ENABLE_FFV1=ON` and the minimal FFmpeg 8.0.1 libraries. Used the desktop capture harness with deterministic entropy, a 48 kHz mixer and the Record Video hotkey. All six runs from the reference code at `40b9dbf7c` passed the native checker. All six rebuilt runs matched decoded RGB and PCM SHA-256 hashes, PCM lengths, stream metadata and packet timing for every part. |
| 2026-11-20 | FFV1 writer input | Compiled the writer on its own and passed a synthetic BGRX test at one millisecond per tick. Checked padded rows, variable presentation times, a split on pixel aspect alone, PCM continuity across the split and rejection of a changed time base. Core-independent screen capture and MP4 remain open. |
| 2026-11-20 | Game Boy FFV1 | Built macOS arm64 with `ARES_CORES=sfc;gb` and `ARES_ENABLE_FFV1=ON`. Recorded 160×144 FFV1 with stereo PCM at 48 kHz through the desktop recorder. The PPU clock traveled with the completed viewport, and the selected screen rendered synchronously for the take. Reset and a valid state load both finalized playable MKVs. Repeated all six SNES captures with identical RGB, PCM, and packet timing. [Game Boy verification instructions](README.md#verify-a-game-boy-recording) |
| 2026-11-20 | Game Boy-only desktop build | Built macOS arm64 with `ARES_CORES=gb` and minimal FFmpeg 8.0.1. The cold-boot results matched the combined build. A 337-frame take stopped on a 31 ms LCD restart frame. Its last frame started at 5.639 s and the decoded audio ended 0.250 ms before the video's packet endpoint. Native CGB mode and the remaining cores are open. |
| 2026-11-20 | Native Game Boy Color at `98c11a8d2` | Rebuilt the macOS arm64 Game Boy-only desktop with FFV1 enabled. Recorded two 900-frame cold-boot takes at 48 kHz. The double-speed fixture switched during VBlank in the active take. Both fixtures checked the requested speed in KEY1 at the tone boundaries and emitted distinct CGB palette markers. The checker rejected both recordings when given the other speed. The expanded checker also passed the three existing Game Boy and DMG-mode recordings. [Verification commands](README.md#verify-a-game-boy-recording) |
| 2026-11-20 | Atari 2600 FFV1 | Built macOS arm64 with `ARES_CORES=sfc;gb;a26` and `ARES_ENABLE_FFV1=ON`. Recorded NTSC and PAL at 48 kHz using the desktop hotkey harness. Each 3,001-return test yielded 2,401 accepted pictures. The checker rejected an NTSC timing expectation that omitted RSYNC, with 114.728 ms cumulative PTS error over the short fixture. Mid-game start, reset, and valid state restoration produced readable MKVs. All six SNES captures matched the reference, and Game Boy plus both native CGB speed tests passed. SECAM remains open. [Verification commands](README.md#verify-an-atari-2600-recording) |
| 2026-11-20 | WonderSwan FFV1 rotation | Built macOS arm64 with `ARES_CORES=sfc;gb;a26;ws` and `ARES_ENABLE_FFV1=ON`. Captured 720 frames at 48 kHz per take using the desktop hotkey harness. The cartridges wrote the LCD icon register to turn left and return to landscape. Both models passed with either pixel-accuracy setting, and every joined PCM track matched its fixed-landscape reference byte-for-byte. An initial SNES regression attempt hit a screen-worker crash in the PAL performance case. A fresh run passed all six checks against the baseline. Atari NTSC and PAL, Game Boy, and both native CGB speed checks also passed on the rebuilt binary. [Verification commands](README.md#verify-a-wonderswan-rotation) |
| 2026-11-20 | Nintendo 64 FFV1 after `e0027ed2f` | Built macOS arm64 with `ARES_CORES=sfc;gb;a26;ws;n64`, `ARES_ENABLE_FFV1=ON`, FFmpeg 8.0.1 and MoltenVK. Captured 660 committed fields at 48 kHz per renderer and region. The cartridge programmed 320×240 progressive, 640×480 interlaced, and then 320×240 progressive with a longer VI line period in the middle. The software renderer kept a fixed canvas. Vulkan SD with Weave Deinterlacing produced three parts. Decoded PCM matched across renderers in both regions. The first software attempt exposed an existing null hidden-RDRAM access with Vulkan disabled. The fallback now guards those accesses and uses the allocated canvas pitch. All six SNES captures matched the baseline. Game Boy, both native CGB speed checks, Atari 2600 NTSC and PAL, and a rotation check on each WonderSwan model passed. [Verification commands](README.md#verify-a-nintendo-64-scanout-change) |
| 2026-11-20 | Native macOS MP4 after `1f9400046` | Built arm64 desktop with `ARES_ENABLE_MP4=ON` in both the combined build and a Game Boy-only build. The MP4-only executable links Apple frameworks and has no FFmpeg library load commands. It produced a 900-picture H.264/AAC Game Boy take with the default preferences. The N64 NTSC software and Vulkan takes passed with High profile, a 2,400 kb/s target, a 15-frame maximum key interval, frame reordering, 128 kb/s AAC targeting 44.1 kHz, and Fast Start. The native AVFoundation decoder opened and sought the MP4s. All six FFV1 SNES reference runs matched decoded RGB, PCM and packet timing on retry after a Cocoa harness crash. [MP4 verification commands](README.md#verify-an-mp4-take) |
| 2026-11-20 | Linux MP4 after `efebff314` | Built Debian 13 arm64 with FFmpeg 7.1.5 and GTK3. The combined build recorded both formats and preferred FFV1 in Auto. A Game Boy-only MP4 build recorded MP4 in Auto and rejected an explicit FFV1 request. A separate probe linked against minimal FFmpeg 8.0.1, recorded FFV1 with PCM and rejected MP4 before opening a file. Verified four desktop fixtures in both formats and played a Game Boy MP4 starting from a seek in ffplay under Xvfb. The ten-minute Game Boy fixture passed. All six macOS SNES FFV1 captures matched the baseline after rebuilding. [Linux MP4 results](#linux-mp4-verification) |
| 2026-11-20 | Windows MP4 after `ee0634fd9` | Cross-built the x64 ares desktop with MinGW-w64 and ran it on Windows 11 Pro ARM64, build 22631, using Windows x64 emulation. Set `ARES_ENABLE_MP4=ON` and `ARES_ENABLE_FFV1=OFF`. The PE import table contained SDL and Windows system libraries. The desktop recorder ran the Game Boy, variable-timing Atari 2600, rotating WonderSwan Color and Super Famicom mode-change fixtures under a frame-step harness. Maximum MP4 presentation timestamp difference from FFV1 was 0.514 ms. The decoded Game Boy and Atari cues stayed within 1.1 ms of their picture markers. [Windows MP4 results](#windows-mp4-verification) |
| 2026-11-20 | Long macOS MP4 at `cc62c9af2` | The Game Boy-only arm64 build used the native encoder with FFV1 disabled. The late-cue fixture recorded 602.764875 s with 0.598 ms maximum A/V drift at 44.1 kHz. The native AVFoundation decoder sought and decoded a picture. [macOS MP4 results](#macos-mp4-verification) |
| 2026-11-20 | Windows native playback at `cc62c9af2` | Windows Media Player Legacy played the Game Boy MP4 and resumed after forward and backward seeks. The Media Foundation Source Reader decoded both the picture and audio at each position. [Windows MP4 results](#windows-mp4-verification) |
| 2026-11-20 | Combined Windows build at `032e8f896` | Built the Game Boy desktop with both formats and minimal FFmpeg 8.0.1. The Windows CRT rejected the exclusive `fopen` mode used for FFV1. With Win32 `CreateFileW` and `CREATE_NEW`, Auto recorded FFV1, explicit MP4 recorded through Media Foundation, and two concurrent writers preserved occupied output and partial paths. [Windows MP4 results](#windows-mp4-verification) |
| 2026-11-20 | Long Windows MP4 at `cc62c9af2` | The FFmpeg-free Media Foundation build captured 602.767 s of 44.1 kHz AAC with 0.603 ms maximum A/V drift. The Windows player and native decoder both sought to the late cue at 599 s. [Windows MP4 results](#windows-mp4-verification) |
| 2026-11-20 | Native Windows ARM64 MP4 at `4a8cc67b4` | Built the desktop with Media Foundation enabled and FFV1 disabled. Verified native execution on Windows 11 Pro ARM64 and no FFmpeg imports. Five short takes matched the FFV1 presentation timestamps within 0.514 ms, and Game Boy and Atari 2600 cues stayed within 1.1 ms of their picture markers. The 36,000-picture Game Boy take had 0.603 ms of A/V drift. Windows Media Player Legacy resumed after seeks to 599 s and back to 2 s, and the native decoder returned both tracks. Standalone player rendering remains open at the first-run setup screen. [Native ARM64 results](#native-windows-arm64-mp4-verification) |
| 2026-11-28 | Cross-format release verification at `17039d04f` | Re-ran 17 checks against the saved desktop captures. Both formats passed for Game Boy, NTSC Atari 2600, WonderSwan Color, NTSC Nintendo 64 software and Vulkan, and NTSC Super Famicom mode changes. The six macOS MP4 comparisons stayed within 0.500 ms of the FFV1 picture timestamps and 0.012 ms of the FFV1 audio endpoints. Both Nintendo 64 MP4s kept the four decoded cue positions within 0.014 ms of FFV1. Also rechecked native CGB FFV1 at both CPU speeds and PAL Nintendo 64 FFV1. [Cross-format results](#cross-format-release-verification) |
| 2026-11-28 | Shared capture sources after `6177a0d42` | Built the macOS arm64 desktop with all 19 default cores, FFV1 and MP4. Fresh Famicom and Master System takes passed in both formats. Famicom MP4 timestamps matched the PPU clock within 56 ns across the odd-frame dot skip and forced blanking, and both audio endpoints were within 0.008 ms. Verified stop during a repaint, screen detach on unload, reset, state restore, missing source, missing clock and a failed file reservation followed by a successful take. Fresh FFV1 regression takes passed on Game Boy, Atari 2600, WonderSwan, Super Famicom and Nintendo 64 software and Vulkan. [Capture source results](#shared-capture-source-verification) |
| 2026-11-28 | Recording boundaries after `88f43e104` | Built macOS arm64 with FFV1 and MP4. Atari 2600 retained 164,527 stereo samples through 1.656 s gaps at startup and during capture in both formats. The Famicom pause and fast-forward take matched the uninterrupted take's picture timestamps and PCM. Menu, hotkey, reset, state load, rewind, unload, quit and negotiated mixer-rate changes finalized the expected takes. Verified numbered-file collisions, late PCM across a split, and a failed Matroska final write with no final publication. [Recording boundary results](#recording-boundary-verification) |
| 2026-11-28 | MP4 settings at `69293ed1a` | Exercised Apple AVFoundation on macOS arm64, libx264 and AAC on Debian 13 arm64, and Media Foundation on Windows 11 ARM64. All three desktop builds preserved take settings through WonderSwan Color rotation and picked up edits after restart. Combined desktop builds passed the MP4 → FFV1 → MP4 round trip, using x64 emulation for the Windows combined build. Ran 28 rejection cases and measured encoded bitrate with the same 30-second motion fixture on all three platforms. [MP4 settings results](#mp4-settings-verification) |

### SNES reference captures

Each row covers both PPUs. Video timestamps are the first five packet PTS values in milliseconds from the first part. The modes recording has one picture in its first part. RGB hashes cover all decoded frames in the first part. The full local reports are `build/multisystem-recording-validation/{baseline,extracted}/evidence.json`. Both have SHA-256 `5408f9a64f0a5f9bdf7c6fa66b8632eeccdcedb14d1ef21eed4827ed8261f4da`.

| Fixture | ROM SHA-256 | First part RGB SHA-256 | Fields / parts | Stereo samples | Initial video PTS (ms) |
| --- | --- | --- | --- | --- | --- |
| NTSC | `234ccde4d3beb82eb79b649e86bb467d408941df0c8ad185654e0a698cb826d7` | `733e83557ecc4f10703e3ab6296f40045558e706d860530ed0367f42d80732bc` | 24 / 1 | 19,105 | 0, 15, 32, 49, 65 |
| PAL | `ab769ac73420bfb268df9c29a047c9df5ab1073942e99b365d55919fd0ce59d8` | `733e83557ecc4f10703e3ab6296f40045558e706d860530ed0367f42d80732bc` | 24 / 1 | 22,818 | 0, 15, 35, 55, 75 |
| NTSC mode changes | `909fbe6ba7c5bccd9095cd8923903c5b3185a2b0b7f98ed985097e306f50d94d` | `8afdacbcb8672aab5fb23ac2685d14663561e58fd6020c78decd043c1f6128ab` | 8 / 4 | 6,326 | 0 |

### Game Boy verification

The diagnostic `AVSync.gb` has SHA-256 `5220db48463c4a9feb9394726070fc978d667ceef0b37aafdaa45b9ac260c7ba`. Its dark interval lasts 360 frames. The checker compares the steady video cadence against 70,224 dots at 4,194,304 Hz and measures the audio transitions against the matching picture timestamps. Cold-boot Game Boy packet intervals include 29 ms and 31 ms across LCD transitions. The mid-game start omits one incomplete picture. Positive offsets mean the audio follows the picture.

| Capture | Frames | Stereo samples | Maximum cadence error (ms) | Tone on / off offsets (ms) | Audio endpoint offset (ms) |
| --- | --- | --- | --- | --- | --- |
| Game Boy cold boot | 900 | 724,602 | 0.777 | +1.333 / −0.292 | +0.132 |
| Game Boy mid-game start | 899 | 723,213 | 0.738 | +0.813 / +0.188 | +0.195 |
| Game Boy Color cold boot in DMG mode | 900 | 724,658 | 0.979 | +0.563 / −0.063 | +0.299 |

### Native Game Boy Color verification

Both recordings finished as a single 160×144 FFV1 MKV with 900 frames and 724,356 stereo PCM samples at 48 kHz. The cadence check spans 16 frames before the tone through the end of the take, including the switch from normal to double speed. The desktop harness confirmed native CGB mode and CPU clocks of 4,194,304 Hz and 8,388,608 Hz respectively. In both runs, the PPU remained at 4,194,304 Hz and the APU at 2,097,152 Hz. The expected tone is 512 Hz. Positive offsets mean audio follows video. The local captures and clock logs are under `build/game-boy-recording-validation/cgb-clock-proof/`.

| CPU mode during tone | Maximum cadence error (ms) | Tone on / off offsets (ms) | Recorded tone (Hz) | Audio endpoint offset (ms) |
| --- | --- | --- | --- | --- |
| Normal speed, red marker | 0.589 | +1.042 / +0.417 | 512.003 | +0.007 |
| Double speed, blue marker | 0.589 | +1.042 / +0.396 | 511.992 | +0.007 |

| Fixture | ROM SHA-256 |
| --- | --- |
| `AVSync-normal.gbc` | `98de60b8f2aebf09a8594a3ff18467241b9c403c51f65a56cf4843727091f8e9` |
| `AVSync-double.gbc` | `31224a4359c953b7377e9384d3ddbc8ff83b1d6dae93f2a2d0fa4f8457712d37` |

### Atari 2600 verification

The diagnostic alternates the background color and gates a TIA tone at the same frame boundaries. It cycles through four VSYNC intervals, including a 700-line picture with 32 RSYNC-shortened lines and one scheduler fallback return. Both recordings contain exactly 2,401 FFV1 pictures and 1,200 corresponding tone bursts. The mono TIA samples matched in both decoded PCM channels. The measured errors include Matroska's millisecond timestamp and duration quantization. Positive endpoint offsets mean audio ends after video. Local takes are under `build/atari-recording-validation/sustained/`. [Diagnostic](../../tests/native-recording/atari-2600.py)

| Region | Frame lines | Viewport / pixel aspect | 48 kHz stereo samples | Max PTS error (ms) | Max duration error (ms) | Max tone edge offset (ms) | Audio endpoint offset (ms) |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| NTSC | 262, 310, 246, 700 | 180×228 / 8:5 | 2,729,821 | 0.803 | 0.688 | 1.083 | −0.729 |
| PAL | 312, 350, 280, 700 | 180×243 / 76:45 | 2,984,690 | 0.562 | 0.499 | 1.063 | +0.042 |

| Fixture | ROM SHA-256 |
| --- | --- |
| `Variable Sync.a26` | `80d32df84432867a64cb27e17b90e9361beb6cc129f219c45303be9fa268e00d` |
| `Variable Sync (PAL).a26` | `d2d3aab162596b148036d85be8dfd28f79a019f0935a6ef9a7b28d9913e70434` |

### WonderSwan verification

Both models produced three square-pixel FFV1 parts. The checker compared every portrait and returning landscape frame against an asymmetric tile pattern in the decoded LCD area. Each take contained 457,920 stereo samples. Joining the three PCM tracks in order gave the same samples as the single-part run with **Horizontal** forced. Each geometry change coincided with a stereo tone changing channels. The table gives the measured delay of the new channel from the cut. Results match between performance and pixel-accurate mode for each model. Local takes are under `build/wonderswan-recording-validation/{rotation,rotation-accurate}/`. [Diagnostic](../../tests/native-recording/wonderswan.py)

| Model | Landscape → portrait viewport | Frames by part | PCM samples by part | Max PTS error (ms) | Tone delay at each cut (ms) | Max video/audio endpoint error (ms) |
| --- | --- | --- | --- | ---: | ---: | ---: |
| WonderSwan | 224×157 → 157×224 | 366 / 120 / 234 | 232,776 / 76,320 / 148,824 | 0.500 | 0.604 | 0.500 |
| WonderSwan Color | 237×144 → 144×237 | 368 / 120 / 232 | 234,048 / 76,320 / 147,552 | 0.500 | 0.104 | 0.000 |

| Fixture | ROM SHA-256 |
| --- | --- |
| `Rotate.ws` | `33590156a7224e3b8a3c186c397506e51f918426a0c48768c0830958933854ad` |
| `Rotate.wsc` | `8c98977397be189bf1a82d04374cee9a245f95e8fa2318bdb1661a59c6d6db7e` |

### Nintendo 64 verification

Each take includes 660 fields and four stereo DMA cues. The checker measured every decoded picture's timestamp and duration against the cartridge's programmed VI clock, including the alternating interlaced field lengths. It checked the RGB marker on every picture, the PCM timestamp for each packet, and the sample position at every part boundary. The Vulkan logs confirmed paraLLEl-RDP scanout. The largest cue offset from the matching emulated field boundary was 0.044 ms. Final PCM endpoints were within one sample of the VI timeline in both regions. [Diagnostic and checker](../../tests/native-recording/nintendo-64.py)

| Region and scanout | Viewport by part | Fields by part | Stereo samples by part | Max PTS error (ms) | Max packet duration error (ms) | Max absolute cue offset (ms) |
| --- | --- | --- | --- | ---: | ---: | ---: |
| NTSC software | 640×480 | 660 | 557,213 | 0.500 | 0.715 | 0.026 |
| NTSC Vulkan | 640×240 / 640×480 / 640×240 | 179 / 180 / 301 | 143,616 / 172,097 / 241,500 | 0.500 | 0.957 | 0.026 |
| PAL software | 640×576 | 660 | 666,958 | 0.499 | 0.262 | 0.044 |
| PAL Vulkan | 640×288 / 640×576 / 640×288 | 179 / 180 / 301 | 172,114 / 205,423 / 289,421 | 0.500 | 0.814 | 0.044 |

In a separate NTSC run, software scanout used the canvas allocated for Vulkan HD. The harness disabled the VI for about 1.5 s after the last active field, then reset the console. The finalized MKV contained 840 pictures. The extra pictures held the last visible color, the initial PCM matched the ordinary software take byte for byte, and the audio ended within one sample of the last VI interval. Restoring an unsynchronized state in a Vulkan take finalized a readable 15-field MKV with PCM.

Local evidence is under `build/n64-recording-validation/{ntsc-both,pal-verified,inactive-reset,restore-final}/`. Verification covers the Nintendo 64 cartridge frontend on macOS arm64.

| Fixture | SHA-256 |
| --- | --- |
| Libdragon `tools/ipl3.h` | `b404b0a7707c159c8beb945e02ca71b3106b5c3ef9f54f92a06e5fdc70a74cae` |
| NTSC `VI-Scanout.z64` | `48e346c128284bba78d408c344184e82e636605f6fac44a9cd9b5798bcce37b0` |
| PAL `VI-Scanout.z64` | `2e43e0c0b334c08e7ed92781d7d276d563e4027e1cd957d1d4987b7f5745936b` |

### macOS MP4 verification

The checker compares MP4 packet timing and geometry with the matching FFV1 take. AAC endpoints are measured on the presentation timeline after the edit list accounts for encoder priming. The N64 fixture's four audio pulses also test the alignment of decoded samples after this trim. [Cross-format checker](../../tests/native-recording/mp4.py)

| Capture | Pictures by part | AAC rate | Max PTS difference (ms) | Max audio endpoint difference (ms) | Max decoded cue difference (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| Game Boy, MP4-only defaults | 900 | 48,000 Hz | 0.499 | 0.000 | |
| NTSC Atari 2600 | 241 | 48,000 Hz | 0.497 | 0.000 | |
| WonderSwan Color, automatic rotation | 368 / 120 / 232 | 48,000 Hz | 0.500 | 0.000 | |
| NTSC Super Famicom mode changes | 1 / 2 / 3 / 2 | 44,100 Hz | 0.361 | 0.012 | |
| NTSC N64 software | 660 | 44,100 Hz | 0.500 | 0.010 | 0.014 |
| NTSC N64 Vulkan | 179 / 180 / 301 | 44,100 Hz | 0.500 | 0.005 | 0.014 |

Apple's offline AVAssetWriter mode stalled during the synthetic two-track test. The recorder sets the live-input policy and pumps both tracks from bounded queues. Fast Start places `moov` ahead of `mdat`. Releasing the writer after it drains removes Apple's temporary file before publication. The system encoder rounded fractional clean-aperture offsets in the odd-height probe. The writer now duplicates an odd-sized axis and adjusts the sample aspect ratio to preserve the full viewport and display proportions.

The SNES fixture's four parts kept Main profile, 44.1 kHz AAC, reordering disabled and Fast Start while the Recording panel changed the saved profile to Baseline and the rate to 48 kHz. The take after restart used those new values. The CLI format override preserved the saved format. Baseline with reordering enabled was rejected before a file was opened. Opening Settings for the first time with a game loaded initially crashed in the Cocoa input menu. Input target population now waits for the settings controls to be attached.

The 2,400 kb/s video and 128 kb/s audio targets produced mean rates of 27.1 kb/s and 4.1 kb/s on the N64 software diagnostic. Its solid colors and short pulses compress far below the targets. This run verifies configuration, frame timing and audio sync. A sustained high-motion bitrate test remains open.

The macOS MP4-only build captured 36,000 pictures and 602.764875 s of 44.1 kHz AAC from a 48 kHz mixer in 146.2 wall-clock seconds. The two picture marker intervals stayed within 0.001 ms of the expected cumulative Game Boy cadence. Audio offsets at the start and end of the early tone were +1.048 ms and +0.045 ms. At the late tone they were +0.449 ms and +0.069 ms. Maximum A/V drift was 0.598 ms, and the audio endpoint was within one AAC sample of the last picture's end. AVFoundation decoded a 160×144 picture after seeking to about 362 s. Local evidence is under `build/mp4-validation/macos-drift/`. QuickTime Player verification remains open.

### Linux MP4 verification

The Linux desktop hotkey harness used a 48 kHz mixer. The checker compared FFV1 and MP4 presentation timestamps, display aspect, codec and color metadata, decode order, and audio endpoints. [Cross-format checker](../../tests/native-recording/mp4.py)

| Capture | Pictures by part | AAC rate | Max PTS difference (ms) | Max audio endpoint difference (ms) |
| --- | --- | ---: | ---: | ---: |
| Game Boy | 900 | 48,000 Hz | 0.499 | 0.000 |
| NTSC Atari 2600 | 241 | 48,000 Hz | 0.497 | 0.000 |
| WonderSwan Color rotation | 368 / 120 / 232 | 48,000 Hz | 0.500 | 0.000 |
| NTSC Super Famicom mode changes | 1 / 2 / 3 / 2 | 44,100 Hz | 0.361 | 0.021 |

The SNES parts retained Main profile, CRF 17, the `fast` preset, 44.1 kHz AAC and Fast Start after the Recording panel changed the saved settings. The next process loaded Baseline, CRF 24, `ultrafast` and 48 kHz AAC. Setting both video bitrate and CRF caused a startup error before any partial file was reserved.

A 30-second synthetic motion probe measured average video rates of 506.8 kb/s and 1,998.2 kb/s for 500 and 2,000 kb/s targets. Its stereo tone averaged 128.1 kb/s for a 128 kb/s AAC target. Local logs and captures are under `build/linux-mp4-validation/`.

The ten-minute Game Boy take contained 36,000 pictures and 602.764875 s of contiguous 44.1 kHz AAC. Video cadence stayed within 0.001 ms of the expected handheld clock after the first cue. The early tone began 1.048 ms after its video marker and ended 0.045 ms after its end marker. The late tone offsets were 0.449 and 0.069 ms. The largest change in alignment was 0.598 ms, and the final audio endpoint was within one AAC sample of the last picture's end. The desktop harness finished in 193.1 wall-clock seconds under Xvfb. The late-cue ROM SHA-256 is `1afb9d79fa2ae11c5df018c62325f9fa06dc8b661694dee161de755842bb7d4e`. [Long-capture verification commands](README.md#verify-an-mp4-take)

### MP4 settings verification

The desktop harness used the production **Settings → Recording** callbacks, `--record-next-game` and the **Record Video** hotkey. The Game Boy default take used a 48 kHz mixer. The 720-picture WonderSwan Color fixture rotated landscape → portrait → landscape to open three parts while preferences changed. Packet inspection checked the H.264 profile and maximum keyframe interval in display order, B-frame reordering, stereo AAC sample rate and whether the top-level `moov` atom preceded `mdat`. Host FFmpeg decoded the default and custom desktop files. [Available settings](README.md#mp4-settings)

On macOS arm64 and Debian 13 arm64, the three WonderSwan parts kept Main, a four-picture maximum keyframe interval, 44.1 kHz AAC at a 128 kb/s target, frame reordering Off and Fast Start On. The panel saved Baseline, seven pictures, 48 kHz AAC at a 160 kb/s target and Fast Start Off. It also saved 900 kb/s on macOS and CRF 24 with `ultrafast` on Linux. The next launch used the saved FFV1 format. Switching to MP4 during that take left its output in MKV. Another launch used the saved Baseline MP4 settings. The explicit MP4 override on the default take kept the saved format at Auto. The libx264 log confirmed CRF 17 for each rotating part and CRF 24 after restart.

The macOS and Linux desktop rejected video targets of 249 and 100,001 kb/s, a 601-picture keyframe interval, 44,101 Hz AAC, Extended profile, Baseline with reordering On and an invalid Fast Start choice. Linux also rejected a simultaneous bitrate target and CRF, an unknown preset and CRF 52. The errors named the choice or conflict and offered a supported replacement. None reserved a partial file.

The Windows 11 ARM64 MP4-only desktop had no FFmpeg imports and selected MP4 in Auto. All three WonderSwan parts kept Main, a four-picture maximum keyframe interval, 44.1 kHz AAC at 128 kb/s, quality 78 and effort 15. The next process used the panel's saved Baseline, seven pictures, 48 kHz AAC at 160 kb/s, quality 31 and effort 90. Both sets kept frame reordering off and the index after the media. The desktop rejected Fast Start On, reordering On, 320 kb/s AAC, a simultaneous bitrate target and quality, quality or effort 101, and the five shared out-of-range or unknown numeric and profile choices before reserving a partial file.

The Windows x64 combined build ran under emulation on the ARM64 guest with minimal FFmpeg for FFV1. A panel edit during a Main/44.1 kHz Game Boy MP4 take saved FFV1 and the revised MP4 options. After restart the FFV1 take finished as MKV even when the panel switched back to MP4. A third process recorded Constrained Baseline MP4 with 48 kHz AAC and the revised settings.

The 900-picture motion probe used 320×180 video at a constant 30 fps. The two target runs used High profile, a 24-picture maximum keyframe interval, 44.1 kHz stereo AAC targeting 128 kb/s, and frame reordering Off. Fast Start was enabled where available. Measured rates use encoded track bytes divided by track duration.

| Encoder | Video Auto (kb/s) | Video at 500 target (kb/s) | Video at 2,000 target (kb/s) | AAC at 128 target (kb/s) |
| --- | ---: | ---: | ---: | ---: |
| Apple AVFoundation | 621 | 622 | 2,003 | 108 |
| FFmpeg libx264 and native AAC | 3,992 | 547 | 2,141 | 128 |
| Windows Media Foundation | 4,024 | 540 | 2,018 | 128 |

AVFoundation set `AVVideoAverageBitRateKey` and Media Foundation set `MF_MT_AVG_BITRATE` in bits per second. libx264 reported `rc=abr` with the requested values. All six target runs stayed within the requested maximum keyframe interval. Linux CRF 17 and 30 measured 7,378 and 1,991 kb/s on the same motion. All ten listed libx264 presets encoded. Windows quality 25 and 85 measured 2,588 and 11,103 kb/s, and effort 0 and 100 both encoded. The Windows motion probe verified native ARM64 with `IsWow64Process2`.

Apple and Linux accepted all seven listed AAC bitrates at both sample rates. Media Foundation accepted all four Windows choices at both sample rates. Each encoder emitted the requested Baseline, Main and High profiles. Apple and Linux emitted B-frames on the constant-cadence probe with reordering On and placed the index after the media with Fast Start Off. The automatic levels across these motion probes ranged from 1.3 to 2.1.

Local settings, test logs, desktop captures and Windows motion-probe track tables are under `build/mp4-settings-validation/`. See the [recording boundary results](#recording-boundary-verification) for the macOS variable-cadence caveat with explicit B-frame reordering.

### Windows MP4 verification

The desktop harness armed the real recorder from the command line and stopped it through the **Record Video** hotkey. The 48 kHz mixer fed both the default 48 kHz and custom 44.1 kHz AAC takes. The host checker compared packet timestamps, geometry, display aspect, profile, keyframes and decoder output with the existing FFV1 reference captures. Host FFmpeg was used for inspection only. [Windows verification command](README.md#verify-an-mp4-take)

| Capture | H.264 pictures by part | AAC rate | Max PTS difference (ms) | Max AAC tail (ms) | Max decoded A/V cue offset (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| Game Boy, Auto and defaults | 900 | 48,000 Hz | 0.514 | 8.125 | 1.062 |
| Game Boy, custom | 900 | 44,100 Hz | 0.514 | 20.315 | 1.056 |
| NTSC Atari 2600, custom | 241 | 44,100 Hz | 0.501 | 9.940 | 0.592 |
| WonderSwan Color, automatic rotation | 368 / 120 / 232 | 44,100 Hz | 0.513 | 14.231 | |
| NTSC Super Famicom, accurate PPU and mode changes | 1 / 2 / 3 / 2 | 44,100 Hz | 0.362 | 54.410 | |

The custom takes used Main profile, a 15-frame keyframe interval, quality 78, effort 15 and a 128 kb/s AAC target. The Windows writer keeps B-frame reordering off. Enabling it in an alternating 17/25 ms timestamp probe shifted the first displayed picture by 17 ms. Fast Start produced incorrect media offsets with both Windows file stream wrappers, so the writer keeps the index after the media. The software encoder omitted the color description in the tested SD files. The writer supplies limited-range BT.601 pixels for SD decoder defaults.

All three WonderSwan parts retained Main profile and 44.1 kHz audio after the Recording panel changed the saved profile to Baseline, AAC rate to 48 kHz, quality to 31 and effort to 90. The next process loaded those settings and recorded Constrained Baseline with 48 kHz audio. The CLI MP4 override preserved the saved Auto format. The stock app rejected an explicit FFV1 request. The Windows prefs rejected Fast Start On, frame reordering On, 320 kb/s AAC and a simultaneous bitrate target and quality value before reserving output.

A 480-picture motion probe used alternating 17 ms and 25 ms intervals. The 500 and 2,000 kb/s video targets measured 533.2 and 2,038.1 kb/s. Quality 25 and 85 measured 981.2 and 3,575.9 kb/s with the same source and profile. Both effort endpoints, 0 and 100, encoded with a 24-picture keyframe interval. The 160 kb/s AAC target measured 160.3 kb/s in all six runs.

The Sink Writer leaves the final partially used AAC packet in the presentation. A 17 ms synthetic part needed silence beyond two AAC blocks before the codec produced audio. Its video remained 17 ms and the encoded audio ended at 63.979 ms with 48 kHz AAC or 69.660 ms with 44.1 kHz AAC. The AAC encoder attenuated the initial transient in those one-picture probes. These silent tails need trimming when joining short parts. [MPEG-4 file sink](https://learn.microsoft.com/en-us/windows/win32/medfound/mpeg-4-file-sink)

The Super Famicom fixture initially exposed a test harness crash when kiosk mode skipped the debugger window that the harness hides. The windowed run with the two Super Famicom databases captured all four parts through the existing native field callback. Each part contained AAC, including the one-picture part. The 239-line interlaced interval encoded at 512×478 with the reference display aspect.

Windows Media Player Legacy 12.0.22621.2506 played the Game Boy take from the start, then resumed after seeks to 8 s and back to 2 s. The offscreen player control did not expose the rendered picture. The native Media Foundation Source Reader decoded 160×144 NV12 and PCM at both positions and returned the expected dark and light picture markers. [Windows Media Player seek API](https://learn.microsoft.com/en-us/previous-versions/windows/desktop/wmp/controls-currentposition) · [Media Foundation Source Reader seek API](https://learn.microsoft.com/en-us/windows/win32/api/mfreadwrite/nf-mfreadwrite-imfsourcereader-setcurrentposition)

The Game Boy-only Windows build enabled both recorder formats and loaded the FFV1, Matroska and file components of FFmpeg 8.0.1. Auto yielded 180 FFV1 pictures with stereo PCM. Explicit MP4 in the same executable yielded 180 H.264 pictures with 48 kHz AAC even though its FFmpeg build had no MP4 muxer or AAC encoder. Presentation timestamps matched within 0.512 ms, and the MP4 audio endpoint differed by 3.417 ms. Both takes finished through the Record Video hotkey, and the saved format remained Auto. A separate concurrent FFV1 probe preserved an existing final file and an existing partial file and published two distinct numbered movies. [CreateFileW](https://learn.microsoft.com/en-us/windows/win32/api/fileapi/nf-fileapi-createfilew)

The MP4-only Windows build captured 36,000 pictures and 602.766893 s of contiguous 44.1 kHz AAC from a 48 kHz mixer. After the first marker, cumulative picture timing stayed within 0.009 ms of the Game Boy clock. The early tone began 1.056 ms after its picture marker and ended 0.053 ms after the end marker. The late offsets were 0.452 ms and 0.084 ms. Maximum drift between the cue offsets was 0.603 ms. Decoded AAC ended 1.935 ms after the final picture boundary. Capture took 1,643.2 wall-clock seconds under Windows x64 emulation. At 599 s, Windows Media Player Legacy resumed, and the native Media Foundation decoder returned the dark picture and PCM. Both checks also sought back to 2 s.

The rebuilt macOS combined app matched the six SNES FFV1 references for decoded RGB and PCM, stream metadata and packet timing. The updated MP4 checker also passed the four existing Linux fixtures. Local Windows x64 build imports, logs and captures are under `build/windows-mp4-validation/`.

### Native Windows ARM64 MP4 verification

The Release desktop at `4a8cc67b4` used LLVM-MinGW UCRT `20261117`, Clang 23.1.6 and SDL 3.2.10. The build used `ARES_CORES=gb;sfc;a26;ws`, `ARES_ENABLE_MP4=ON` and `ARES_ENABLE_FFV1=OFF`. The desktop and harness both have the ARM64 PE machine type (`0xAA64`) and have no FFmpeg imports. In a Windows 11 Pro ARM64 VM (build 22631) on Apple silicon, `IsWow64Process2` reported process machine `0x0000` and native machine `0xAA64` for every capture. The stock desktop rejected `--record-format ffv1` as unavailable. [IsWow64Process2](https://learn.microsoft.com/en-us/windows/win32/api/wow64apiset/nf-wow64apiset-iswow64process2)

All five short takes repeated the frame counts, AAC rates, maximum PTS differences and AAC tails in the [Windows MP4 table](#windows-mp4-verification). The custom Game Boy take used Main profile, 15-picture keyframe spacing, and 44.1 kHz AAC with a 128 kb/s target. The two Game Boy takes stayed within 1.062 ms of their picture cues. The 120 Atari 2600 tone gates stayed within 0.592 ms of their picture cues through the variable cadence. WonderSwan Color encoded landscape, portrait and landscape as three parts, and the accurate Super Famicom PPU encoded four parts with the expected geometry and display aspect. Both segmented captures contained AAC in every part. The one-picture Super Famicom part retained the expected AAC padding.

The late-cue Game Boy take captured 36,000 pictures and 602.766893 s of contiguous 44.1 kHz AAC from the 48 kHz mixer. Cadence stayed within 0.009 ms of the Game Boy clock after the first cue. The early tone offsets were 1.056 ms at onset and 0.053 ms at release. The late offsets were 0.452 ms and 0.084 ms. Maximum drift between cues was 0.603 ms, and the AAC track ended 1.935 ms after the final picture boundary. The harness finalized the take in 249.0 wall-clock seconds via the **Record Video** hotkey. [Late-cue verification command](README.md#verify-an-mp4-take)

Windows Media Player Legacy 12.0.22621.2506 advanced from the beginning and resumed after forward and backward seeks on both the short and long Game Boy takes. On the short take it advanced from 8 s to 8.514 s and from 2 s to 2.536 s. On the long take it advanced from 599 s to 599.519 s and from 2 s to 2.551 s. The ARM64 Media Foundation Source Reader returned 160×144 NV12 pictures and PCM at all four positions, with the expected dark forward-seek and light backward-seek cues. The playback probe used the offscreen player control. The standalone player required first-run privacy and application choices, so visible playback remains open. Physical Windows hardware and Windows N also remain open.

The build and runtime manifest are under `build/windows-arm64-mp4/`. The imports, capture reports, movies and seek logs are under `build/windows-arm64-validation/`. The long movie SHA-256 is `25817ccabfc92f03e5d99c01b81c446263ed28c4c54371c09d49fe71b11de9a0`.

### Cross-format release verification

The release check re-ran the branch's diagnostic scripts at `17039d04f` against the saved November 20 captures. The revision columns identify source checkpoints for those builds. The MP4 comparison checks all numbered parts for dimensions, display aspect, frame count, presentation and decode order, and AAC endpoints. The FFV1 diagnostics also verify the fixture-specific picture and audio behavior. [Verification commands](README.md#verify-an-mp4-take)

| Core and region | Renderer or fixture | FFV1 source checkpoint | MP4 source checkpoint | Pictures by part | Maximum MP4 PTS difference |
| --- | --- | --- | --- | --- | ---: | ---: |
| Game Boy, DMG | Native 160×144 viewport, `AVSync.gb` | Debian arm64 `ee0634fd9` | macOS arm64 `efebff314` and Debian arm64 `ee0634fd9` | 900 | 0.499 ms |
| Atari 2600, NTSC | TIA variable scanlines, `Variable Sync.a26` | macOS arm64 `1f9400046` | macOS arm64 `efebff314` | 241 | 0.497 ms |
| WonderSwan Color | Pixel-accurate LCD, automatic rotation, `Rotate.wsc` | macOS arm64 `1f9400046` | macOS arm64 `efebff314` | 368 / 120 / 232 | 0.500 ms |
| Nintendo 64, NTSC | Software VI, `VI-Scanout.z64` | macOS arm64 `1f9400046` | macOS arm64 `efebff314` | 660 | 0.500 ms |
| Nintendo 64, NTSC | Vulkan SD with weave deinterlacing, `VI-Scanout.z64` | macOS arm64 `1f9400046` | macOS arm64 `efebff314` | 179 / 180 / 301 | 0.500 ms |
| Super Famicom, NTSC | Performance PPU, `modes.sfc` | macOS arm64 `efebff314` | macOS arm64 `efebff314` | 1 / 2 / 3 / 2 | 0.361 ms |
| Super Famicom, NTSC | Accurate PPU, `modes.sfc` | macOS arm64 `032e8f896` | Windows ARM64 `4a8cc67b4` | 1 / 2 / 3 / 2 | 0.362 ms |

The Game Boy cold-boot FFV1 tone edges were within 1.333 ms of their picture markers. Each native CGB FFV1 take held the same 160×144 viewport for 900 pictures, and the tone stayed within 0.01 Hz of 512 Hz at both CPU speeds. The Atari FFV1 checker confirmed the variable scanline schedule and a maximum 0.958 ms tone-edge offset. WonderSwan joined FFV1 PCM matched the fixed-landscape take sample for sample. The Nintendo 64 software and Vulkan FFV1 recordings had byte-identical joined PCM in both NTSC and PAL. Both NTSC MP4 takes kept the four decoded cues within 0.014 ms of their FFV1 positions.

Both Super Famicom FFV1 mode checks verified mixed hires dots, interlaced row replacement through the final overscan line, and 6,326 joined stereo samples. The corresponding MP4s had all four expected geometries, including 512×478 for the overscan and interlaced part. The macOS AAC endpoint stayed within 0.012 ms of FFV1. The Windows one-picture part retained the previously measured 54.410 ms AAC tail. [Windows ARM64 results](#native-windows-arm64-mp4-verification)

This verification reused existing captures. PAL Nintendo 64 and native CGB were rechecked in FFV1. The broader desktop core inventory and player checks remain separate checklist items.

### Shared capture source verification

Sixteen rendered viewport call sites now supply a shared scheduler timestamp. It follows the clock of the active emulated thread and retains fractional ticks across scheduler exits. The desktop subscribes to the primary screen and consumes the completed viewport synchronously. A separate writer thread owns encoding and publication for the full take. Each picture has to finish passing through the writer before the next callback can supply one, and pending mixer audio stays bounded. The dedicated Super Famicom, Game Boy, Atari 2600, WonderSwan and Nintendo 64 timing paths remain in use.

The NTSC Famicom fixture at 48 kHz produced 72 pictures and 57,505 stereo samples in each format. The blanked interval occupied twelve pictures and retained the audible pulse. FFV1 stored 283×242 with an 8:7 sample aspect ratio. MP4 stored 566×242 with a 4:7 sample aspect ratio. The MP4 picture and audio endpoints were within 0.008 ms of the expected boundary. Matroska rounded picture timestamps to milliseconds and reported the final packet's end 1.028 ms early. Decoded FFV1 audio ended 0.007 ms early. The NTSC Master System fixture also produced 72 pictures in each format, with a 0.499 ms maximum timestamp difference and identical audio endpoints. [Famicom verification command](README.md#verify-the-shared-scheduler-clock)

The desktop recorder finalized a four-picture take with an untimed repaint still in progress. Reset, restore and unload each finalized a 24-picture take. Adding and removing a secondary screen kept the primary source active. The failed output reservation reported the error from the triggering frame, published no file for that take, and allowed an immediate restart. The missing-screen and missing-clock cases also produced no movie. Nintendo 64 software and Vulkan each recorded 639 fields and their joined FFV1 PCM matched byte-for-byte.

Local build and probe evidence is under `build/capture-sources-validation/`. The all-core boot-to-stop inventory and cross-platform runtime checks for the new capture sources remain release verification work.

### Recording boundary verification

The macOS arm64 build used `ARES_CORES=sfc;gb;a26;ws;n64;fc` with both writers. The NTSC Atari 2600 fixture held VBLANK and a tone while withholding VSYNC for 26,000 scanlines, first before the initial picture and then mid-take. Both formats preserved all seven pictures and 164,527 stereo samples at 48 kHz, with an audible tone throughout both 1.656 s intervals. The producer batches at most 1,024 stereo frames. The writer holds up to 8,192 pending frames in memory and uses a temporary file for older PCM. The Nintendo 64 cold-boot take included a 184.521 ms black lead-in, and software and Vulkan recorded byte-identical joined PCM. [Atari fixture and verification](README.md#verify-an-atari-2600-recording)

The 48-picture Famicom take with a 250 ms pause and fast-forward matched the uninterrupted take's timestamps and all 38,337 stereo samples. Starting from the menu partway through the Atari 2600 startup gap skipped that incomplete interval and began at PTS zero on the next complete picture. The Record Video and Load State hotkeys, rewind, reset, unload, quit, and a dummy SDL mixer change from 48 to 44.1 kHz each closed a 24-picture take. Run-ahead was disabled during capture and restored on stop or a failed file reservation.

The split probe delivered one sample late and verified 960 and 1,920 samples in the two parts in both formats. The joined FFV1 PCM matched the input byte for byte. Stopping on the deferred split yielded 960 samples per part, with silence for samples the mixer had yet to deliver. The Super Famicom mode fixture retained its four parts and trimmed one trailing sample to the last completed field. The WonderSwan Color rotation retained three parts. The occupied-output test preserved a file, a dangling symlink and a partial, then used suffix 4. A publication collision retained a decodable partial for both formats. A file-size limit triggered a Matroska finalization error and left only its partial. Stopping before a picture created no movie.

With B-frame reordering enabled, AVAssetWriter reported a video endpoint of 1.709 s when the take ended on a long Atari blank picture at 3.349 s. Automatic reordering now uses Off on macOS, and the final picture and AAC track both reach the intended boundary. Explicit On remains available and can shorten the last picture of a variable-cadence take.

Local evidence is under `build/recording-boundaries-validation/`. The Windows ARM64 writer compiled in a syntax check. Runtime checks for these changes on Windows and Linux remain part of the release build matrix.
