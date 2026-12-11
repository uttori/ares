# Desktop video recording

In a recorder-enabled desktop build, select **Load → Record Next Game**, then open a game with an emulated video source. The recorder reports if there is no attached screen or emulated frame clock. The status bar shows when recording is armed and when it starts. Assign **Record Video** under **Settings → Hotkeys**. Press the assigned key to finish and save, or choose **Tools → Stop Recording**. The same key arms capture when no game is loaded and starts a new take during play. From the command line, use `ares --record-next-game path/to/game.z64`.

Choose the format under **Settings → Recording**. **FFV1** saves lossless RGB video and stereo 16-bit PCM in MKV. **MP4** saves H.264 video and stereo AAC on macOS, Windows and Linux. **Auto** prefers FFV1 when available. Add `--record-format ffv1` or `--record-format mp4` to override the format for one launch.

Movies are saved beside screenshots. Window scaling, shaders, volume and mute affect playback only. A pre-armed recording retains audio generated before its first picture. Starting during play waits for the next complete emulated boundary. Pauses add no media time and fast-forward uses the same emulated timeline. Loading a state, resetting, rewinding, unloading the game, quitting, or changing the mixer rate finalizes the recording.

Screen-based capture uses the primary screen's rendered viewport and records its intended display aspect. The shared scheduler supplies emulated time for each completed picture. Super Famicom and the cores with dedicated video clocks retain their specific capture timing. Detaching the primary screen finishes the take. Encoding can slow emulation if the writer falls behind.

Game Boy and Game Boy Color record the 160×144 rendered viewport, including its color mode and optional interframe blending. Timing follows the PPU's executed dots, including LCD-off intervals. On stop, the recorder trims trailing audio to the last complete picture.

Atari 2600 records the rendered viewport with the core's regional display aspect. Completed pictures follow the cartridge's accepted VSYNC edges, including frames with shortened scanlines. A scheduler yield during missing sync leaves the current picture interval open. The recorder duplicates the TIA's mono mix to both channels and finishes audio at the last completed picture. Long gaps can use a temporary PCM file so memory stays bounded. Matroska stores timestamps at millisecond resolution. [Atari Stella Programmer’s Guide](https://www.atarihq.com/danb/files/stella.pdf)

WonderSwan and WonderSwan Color record the rendered viewport, including any visible LCD icons. In **Automatic** orientation, a game's orientation change rotates the pixels in the next completed picture. Each change between landscape and portrait starts a numbered part and splits the audio at the same emulated frame boundary. [WonderSwan LCD icon control](https://ws.nesdev.org/wiki/Display/IO_Ports)

Nintendo 64 cartridge games record the software or Vulkan scanout. A cold-boot take uses a black lead-in for audio before the first VI scanout. Capture keeps the programmed field timing, including changes to line length or the number of lines. The software renderer displays different framebuffer resolutions inside its regional canvas. A Vulkan viewport size change starts a numbered part at the field boundary, with audio cut at the matching sample position. While the VI is disabled during a take, the last displayed image stays on screen and the audio continues.

Super Famicom records native NTSC or PAL fields. A 256-dot field stays 256 pixels wide. Hires and mixed fields preserve all 512 dots. The game selects 224 or 239 active lines. Interlace produces one full-height picture per field using the preceding field's opposite rows. On entering interlace the first field supplies both sets of rows.

Each geometry change starts a numbered file in the same directory. If mixer samples arrive after a cut, the writer can hold one picture until the audio catches up. On stop, it supplies silence for any remaining samples up to the committed picture boundary. Join the parts in numerical order after scaling them to a common size. The status bar reports the last part saved. Stopping before any picture creates no movie. An interrupted or failed write can leave an `.mkv.partial` file or a `.mp4.partial` directory with the unfinished movie inside.

## MP4 settings

Edit MP4 preferences under **Settings → Recording**. ares saves them in `Recording/MP4` in its settings file and keeps them when you select FFV1. Every part of a take uses the settings selected when the take begins. Changes during recording apply to the next take.

| Setting | Choices |
| --- | --- |
| Video bitrate | Auto or a target of 250–100,000 kb/s |
| Audio bitrate | Auto or a target of 64, 96, 128, 160, 192, 256 or 320 kb/s on macOS and Linux. Windows supports Auto, 96, 128, 160 or 192 kb/s. |
| Audio sample rate | Auto, 44,100 Hz or 48,000 Hz. Auto uses 44,100 Hz with a 44,100 Hz mixer and 48,000 Hz otherwise. |
| H.264 profile | Auto, Baseline, Main or High. The encoder selects the H.264 level. |
| Keyframe interval | Auto or a maximum interval of 1–600 frames |
| Frame reordering | Auto, Off or On on macOS and Linux. Baseline and Windows allow Auto or Off. Windows uses Off for Auto. |
| Fast start | Auto, Off or On on macOS and Linux. On puts the movie index before the media for progressive playback. Windows allows Auto or Off. Auto uses Off on all three platforms. |

On macOS, AVFoundation chooses the speed and the bitrate defaults. The recorder uses **Off** for automatic frame reordering because enabling it can shorten the final picture in a variable-cadence take. [Apple video compression properties](https://developer.apple.com/documentation/avfoundation/avvideocompressionpropertieskey)

On Windows, **Advanced** exposes Media Foundation's constant quality (1–100) and encoding effort (0–100). Set either video bitrate or constant quality to **Auto** when using the other. With both set to **Auto**, the writer requests 4,000 kb/s. The default AAC bitrate is 96 kb/s. Windows MP4 may end with up to one AAC packet of padding (about 21 ms at 48 kHz or 23 ms at 44.1 kHz). Very short parts can have a longer silent tail because the encoder needs a minimum amount of audio to produce packets. [Microsoft H.264 encoder](https://learn.microsoft.com/en-us/windows/win32/medfound/h-264-video-encoder) · [Microsoft AAC encoder](https://learn.microsoft.com/en-us/windows/win32/medfound/aac-encoder)

On Linux, **Advanced** exposes libx264's constant quality (CRF 1–51) and speed presets `ultrafast`, `superfast`, `veryfast`, `faster`, `fast`, `medium`, `slow`, `slower`, `veryslow` and `placebo`. Set video bitrate to **Auto** to use an explicit CRF, or set CRF to **Auto** to use a bitrate target. With both set to **Auto**, libx264 uses CRF 23. Auto selects the `veryfast` preset, a 128 kb/s AAC target and frame reordering for profiles that support it. [FFmpeg libx264 options](https://ffmpeg.org/ffmpeg-codecs.html#libx264_002c-libx264rgb)

Bitrate settings request an average. The encoder can produce a higher or lower rate depending on the content. For example, Apple's H.264 encoder averaged 622 kb/s on the 30-second motion fixture with a 500 kb/s target. [MP4 settings verification](IMPLEMENTATION-PLAN.md#mp4-settings-verification)

The MP4 writers duplicate rows or columns on an odd-sized axis and adjust the sample aspect ratio to preserve the entire picture and its display proportions. Windows uses limited-range BT.601 for SD playback. The macOS and Linux writers use limited-range BT.709.

## Build

Enable `-DARES_ENABLE_FFV1=ON` and select the cores you want to record with `ARES_CORES`. CMake uses pkg-config to find FFmpeg 6 or later with the FFV1 encoder, Matroska muxer and file protocol. The default build has no FFmpeg dependency.

On macOS, enable `-DARES_ENABLE_MP4=ON` to link the system encoders. Use `-DARES_ENABLE_FFV1=OFF` for an MP4-only build.

On Windows, configure the desktop target with `-DARES_ENABLE_MP4=ON -DARES_ENABLE_FFV1=OFF` to record using system Media Foundation without FFmpeg. If the system H.264 or AAC encoder is unavailable, ares reports the missing media capability before capture. Windows N requires the Media Feature Pack. [Microsoft Media Feature Pack](https://support.microsoft.com/en-us/windows/experience/platform-variants/media-feature-pack-for-windows-n)

On Linux, enable `-DARES_ENABLE_MP4=ON` with a distribution build of FFmpeg 6 or later. CMake uses pkg-config to find `libavcodec`, `libavformat`, `libavutil`, `libswscale`, and `libswresample`. The linked libraries must include libx264, the AAC encoder, the MP4 muxer, and file output. An explicit MP4 request reports missing capabilities before a take starts. A build of FFmpeg with FFV1 and Matroska can still record MKV. [FFmpeg muxers](https://ffmpeg.org/ffmpeg-formats.html#mov_002c-mp4_002c-ismv)

For a self-contained macOS app, build shared FFmpeg libraries with relocatable install names. The local build uses the [FFmpeg 8.0.1 source release](https://ffmpeg.org/releases/ffmpeg-8.0.1.tar.xz). Run the following from the FFmpeg source directory with `prefix` set to an absolute installation directory.

```sh
./configure --prefix="$prefix" --disable-all --disable-autodetect --disable-network \
  --disable-programs --disable-doc --enable-avcodec --enable-avformat \
  --enable-encoder=ffv1 --enable-muxer=matroska --enable-protocol=file \
  --enable-shared --disable-static --install-name-dir=@rpath
make -j && make install
```

Set the FFmpeg build's deployment target to match the app. From the ares checkout, configure and build with the same options used for your desktop build.

```sh
PKG_CONFIG_PATH="$prefix/lib/pkgconfig" cmake -S . -B build -DARES_ENABLE_FFV1=ON
cmake --build build --target desktop-ui
```

The macOS target embeds the three FFmpeg dylibs and their LGPL notice in the app. Other platforms use the FFmpeg libraries available to their runtime loader.

## Verify an MP4 take

Use the same diagnostic cartridge, region, renderer and number of fields for both formats. Pass the first part of each take to the checker. It compares presentation timestamps, display aspect ratio, geometry and the audio endpoint. The N64 fixture also supports a comparison of the four stereo pulses with `--cues`.

```sh
python3 tests/native-recording/mp4.py "path/to/take.mp4" "path/to/reference.mkv"
```

Add `--audio-rate 44100`, `--profile High`, `--reordering on`, `--keyframes 15` or `--fast-start` to check the corresponding custom options.
For the Windows writer, add `--media-foundation --reordering off` to check its implicit SD color and AAC padding.

For a stand-alone ten-minute A/V check, generate the late-cue Game Boy cartridge. Record from cold boot for at least ten minutes, then pass the MP4 to the checker. It measures the stereo tone against the video marker near each end of the take.

```sh
python3 tests/native-recording/game-boy.py --rom AVSync-Long.gb --late-cue
ares --record-next-game --record-format mp4 AVSync-Long.gb
python3 tests/native-recording/game-boy.py --movie "path/to/take.mp4" --late-cue
```

For a Media Foundation take, add `--media-foundation` to the last command to allow one AAC packet of end padding. The frame cadence and audio cue tolerances stay the same.

## Verify an Atari 2600 recording

Generate either diagnostic cartridge, arm a cold-boot recording, and let it run for several seconds. Keep the `(PAL)` suffix in the PAL cartridge filename for region selection. The checker compares every recorded interval with the cartridge's scanline schedule and checks the audio edges against its alternating light and dark pictures.

```sh
python3 tests/native-recording/atari-2600.py --rom "Variable Sync.a26"
python3 tests/native-recording/atari-2600.py --rom "Variable Sync (PAL).a26" --pal
python3 tests/native-recording/atari-2600.py --movie "path/to/ntsc.mkv"
python3 tests/native-recording/atari-2600.py --movie "path/to/pal.mkv" --pal
```

Add `--gap` to generation and verification for a cartridge with long blank intervals at startup and during the take. With this fixture the checker accepts the matching FFV1 or macOS MP4. Stop after the second long interval completes.

## Verify the shared scheduler clock

Generate the NTSC Famicom fixture, arm a cold-boot take with a 48 kHz mixer, and record at least 64 frames. The fixture enables rendering, blanks twelve frames, and resumes rendering while an APU pulse continues. The checker compares timestamps against the NTSC PPU clock, including the odd-frame dot skip, and checks the last picture and audio endpoints. Use either FFV1 or macOS MP4.

```sh
python3 tests/native-recording/famicom.py --rom CaptureClock.nes
ares --record-next-game --record-format ffv1 --system Famicom CaptureClock.nes
python3 tests/native-recording/famicom.py --movie "path/to/CaptureClock.mkv"
```

## Verify a Game Boy recording

Generate the diagnostic cartridge with `python3 tests/native-recording/game-boy.py --rom AVSync.gb`. Disable interframe blending, arm a cold-boot recording, and play until the screen turns dark and then returns to light. Stop after a few more frames. Python 3, FFmpeg and ffprobe verify the variable boot cadence, the two audio and picture transitions, and the endpoint.

```sh
python3 tests/native-recording/game-boy.py --movie "path/to/AVSync.mkv" --cold-boot
```

For native Game Boy Color, generate and record one cartridge per CPU speed. Both start in native color mode. The double-speed cartridge switches during VBlank and checks the CPU speed register at the start and end of the tone. The normal-speed marker is red and the double-speed marker is blue. [CGB speed register](https://github.com/gbdev/pandocs/blob/master/src/CGB_Registers.md#ff4d--key1spd-cgb-mode-only-prepare-speed-switch)

```sh
python3 tests/native-recording/game-boy.py --rom AVSync-normal.gbc --cgb-speed normal
python3 tests/native-recording/game-boy.py --rom AVSync-double.gbc --cgb-speed double
python3 tests/native-recording/game-boy.py --movie "path/to/normal.mkv" --cold-boot --cgb-speed normal
python3 tests/native-recording/game-boy.py --movie "path/to/double.mkv" --cold-boot --cgb-speed double
```

## Verify a WonderSwan rotation

Generate a diagnostic cartridge and arm a cold-boot recording with **Automatic** orientation, headphones enabled, interframe blending disabled, and a 48 kHz mixer. Let the cartridge turn from landscape to portrait and back, then stop after a few more frames. Pass the first MKV to the checker. It opens all three parts, checks the decoded rotation and frame timestamps, and measures the tone's change of stereo channel at each cut.

```sh
python3 tests/native-recording/wonderswan.py --rom Rotate.ws
python3 tests/native-recording/wonderswan.py --movie "path/to/Rotate.mkv"
python3 tests/native-recording/wonderswan.py --rom Rotate.wsc --color
python3 tests/native-recording/wonderswan.py --movie "path/to/color/Rotate.mkv" --color
```

For a sample-by-sample continuity check, record the same number of frames from cold boot again with **Horizontal** forced in the system's orientation menu. Pass the resulting single MKV with `--reference`.

## Verify a Nintendo 64 scanout change

Use Python 3, FFmpeg and ffprobe. Save Libdragon's open-source `tools/ipl3.h` locally and pass it to the diagnostic generator. The cartridge changes the framebuffer from 320×240 progressive to 640×480 interlaced and back. It changes the VI line length and plays distinct stereo pulses at the transitions. [Libdragon bootstrap source](https://github.com/DragonMinded/libdragon/blob/trunk/tools/ipl3.h)

```sh
python3 tests/native-recording/nintendo-64.py --ipl3 /path/to/ipl3.h --rom VI-Scanout.z64
```

Arm capture, load the cartridge with a 48 kHz mixer and stop after the late left-channel pulse, about 12 seconds after the first NTSC picture or 14 seconds for PAL. For Vulkan, use SD quality with **Weave Deinterlacing** enabled to exercise an actual output-size change. Use `--pal` when generating and verifying a PAL cartridge. Pass the first MKV from either renderer. To compare the joined PCM byte for byte, stop both takes on the same VI boundary and pass both files.

```sh
python3 tests/native-recording/nintendo-64.py \
  --software "path/to/software/VI-Scanout.mkv" \
  --vulkan "path/to/vulkan/VI-Scanout.mkv"
```

## Verify a Super Famicom cold boot

With Python 3, FFmpeg and ffprobe available, create the diagnostic cartridge by running `python3 tests/native-recording/check.py Boot.sfc`. Arm the recorder, load the cartridge, let it run for at least six frames with a 48 kHz mixer, and stop with the hotkey. Check the resulting movie from the ares source directory.

```sh
python3 tests/native-recording/check.py Boot.sfc --movie "path/to/Boot.mkv"
```

The checker verifies the red power-on picture, each subsequent RGB frame, field timestamps and the duration of the stereo PCM track. Use `--pal` in both commands for a PAL cartridge.

Add `--modes` to generation and verification for a cartridge that changes geometry. Record at least eight fields and pass the first MKV. The checker reads the numbered files in sequence and checks individual high-resolution dots, a mid-field mode change, overscan and interlaced row replacement.

If you have the headless reference frontend, add `--headless /path/to/ares-headless` to either verification command for a sample-by-sample audio comparison against a fresh boot. For this comparison, pass `--accurate` if pixel accuracy was enabled during capture.
