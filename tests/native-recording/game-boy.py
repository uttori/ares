"""Generate a Game Boy A/V sync cartridge or verify a recording of it."""

import argparse
from itertools import groupby
import json
from pathlib import Path
import struct
import subprocess


FRAME_SECONDS = 456 * 154 / 4_194_304
TONE_FRAMES = 360
LATE_TONE_FRAMES = 90
TONE_HZ = 512
WIDTH, HEIGHT = 160, 144


def cartridge(path, cgb_speed, late_cue=False):
    """Toggle a uniform background and stereo tone on the same VBlanks."""
    rom = bytearray(32_768)
    rom[0x100:0x104] = bytes.fromhex("00 c3 50 01")  # NOP; JP $0150
    boot = Path(__file__).resolve().parents[2] / "mia/Firmware/Game Boy/boot.dmg-1.rom"
    rom[0x104:0x134] = boot.read_bytes()[0xA8:0xD8]  # Header bytes checked by the built-in boot ROM.
    rom[0x134:0x13F] = b"AVSYNC TEST"
    if cgb_speed:
        rom[0x143] = 0xC0  # Require native CGB mode before using its palette and speed registers.
    rom[0x14D] = (-sum(rom[0x134:0x14D]) - 25) & 255

    code = bytearray()

    def store(register, value):
        code.extend((0x3E, value, 0xE0, register))

    def fill_vram(address, count, value):
        # LD HL,address; LD BC,count. Reload A each iteration because the loop uses it to check BC.
        code.extend(struct.pack("<BHBH", 0x21, address, 0x01, count))
        code.extend((0x3E, value, 0x22, 0x0B, 0x78, 0xB1, 0x20, 0xF8))

    def background(dark):
        if not cgb_speed:
            store(0x47, 0xFF if dark else 0)
            return
        color = 0x7FFF
        if dark:
            color = 0x4000 if cgb_speed == "double" else 0x0010
        store(0x68, 0x80)  # Palette zero, color zero, with byte auto-increment.
        store(0x69, color & 255)
        store(0x69, color >> 8)

    def require_speed(expected):
        # A wrong KEY1 speed bit or a still-armed switch traps before the next visual marker.
        code.extend((0xF0, 0x4D, 0xE6, 0x81, 0xFE, expected, 0x28, 0x02, 0x18, 0xFE))

    # Set up a predictable blank tile and leave LCD off long enough to span frame boundaries.
    code.extend(bytes.fromhex("f3 31 fe ff"))  # DI; LD SP,$FFFE
    store(0x40, 0)
    if cgb_speed:
        store(0x4F, 1)
        fill_vram(0x9800, 0x400, 0)  # Select bank zero and palette zero for every tile.
        store(0x4F, 0)
        fill_vram(0x8FF0, 16, 0)
    fill_vram(0x9800, 0x400, 0xFF)
    code.extend(bytes.fromhex("01 00 20 0b 78 b1 20 fb"))  # Another $2000 * 28 dots with LCD off.
    store(0x26, 0)
    store(0x26, 0x80)
    store(0x24, 0x77)
    store(0x25, 0)
    background(False)
    store(0x40, 0x91)
    calls = []

    def wait_frames(count):
        code.extend((0x06, count, 0xCD, 0, 0, 0x05, 0x20, 0xFA))  # LD B,n; CALL VBlank; DEC B; JR NZ
        calls.append(len(code) - 5)

    wait_frames(30)
    if cgb_speed:
        require_speed(0)
        if cgb_speed == "double":
            code.extend(bytes.fromhex("af ea ff ff"))  # Clear IE before STOP.
            store(0x00, 0x30)
            store(0x4D, 1)
            code.extend(bytes.fromhex("10 00"))  # STOP switches CPU speed during this VBlank.
            require_speed(0x80)
    background(True)
    store(0x16, 0x80)
    store(0x17, 0xF0)
    store(0x18, 0)
    store(0x19, 0x87)  # Trigger at period setting $700 for a 512 Hz square wave.
    store(0x25, 0x22)  # Route square 2 to both channels.
    wait_frames(TONE_FRAMES // 2)
    wait_frames(TONE_FRAMES // 2)
    if cgb_speed:
        require_speed(0x80 if cgb_speed == "double" else 0)
    store(0x25, 0)
    background(False)
    if late_cue:
        # The wait routine uses an eight-bit counter. Repeat it to put a
        # second synchronized tone and color change near the ten-minute mark.
        for _ in range(140):
            wait_frames(250)
        background(True)
        store(0x25, 0x22)
        wait_frames(LATE_TONE_FRAMES)
        store(0x25, 0)
        background(False)
    code.extend(bytes.fromhex("18 fe"))

    vblank = 0x150 + len(code)
    for index in calls:
        struct.pack_into("<H", code, index, vblank)
    # Leave an existing VBlank first, so every call waits for a new VBlank.
    code.extend(bytes.fromhex("f0 44 fe 90 30 fa f0 44 fe 90 38 fa c9"))
    rom[0x150:0x150 + len(code)] = code
    path.write_bytes(rom)


def run(*args):
    return subprocess.check_output(args)


def verify(movie, cold_boot, cgb_speed):
    """Check FFV1 cadence, audio length and the offset of two known A/V transitions."""
    probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", movie))
    video, audio = probe["streams"]
    assert (video["codec_name"], video["width"], video["height"], video["sample_aspect_ratio"]) == ("ffv1", WIDTH, HEIGHT, "1:1")
    assert (audio["codec_name"], audio["channels"]) == ("pcm_s16le", 2)
    rate = int(audio["sample_rate"])
    pts = [float(packet["pts_time"]) for packet in probe["packets"] if packet["stream_index"] == video["index"]]
    assert pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:])), "non-monotonic video timeline"
    if cold_boot:
        deltas = [b - a for a, b in zip(pts, pts[1:])]
        assert any(abs(delta - FRAME_SECONDS) > .002 for delta in deltas), "LCD restart did not produce a variable interval"

    pixels = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:v", "-fps_mode", "passthrough", "-pix_fmt", "rgb24", "-f", "rawvideo", "-")
    stride = WIDTH * HEIGHT * 3
    assert len(pixels) == len(pts) * stride
    runs = []
    for color, frames in groupby(range(len(pts)), key=lambda frame: pixels[frame * stride:frame * stride + 3]):
        group = list(frames)
        runs.append((color, group[0], len(group)))
    # The diagnostic tone spans exactly 360 uniform dark pictures between light pictures.
    matches = [(i, start) for i, (_, start, count) in enumerate(runs) if count == TONE_FRAMES]
    assert len(matches) == 1, f"expected one {TONE_FRAMES}-frame tone picture run: {runs[-8:]}"
    group, start = matches[0]
    stop = start + TONE_FRAMES
    assert 0 < group < len(runs) - 1 and runs[group - 1][0] == runs[group + 1][0]
    assert sum(runs[group][0]) < sum(runs[group - 1][0]), "expected a dark marker on a light background"
    assert pixels[start * stride:(start + 1) * stride] == runs[group][0] * (WIDTH * HEIGHT)
    if cgb_speed:
        marker = runs[group][0]
        channel = 2 if cgb_speed == "double" else 0
        assert marker[channel] > max(marker[:channel] + marker[channel + 1:]), f"wrong CGB speed marker: {marker.hex()}"
    # Include the frames leading into the CGB speed switch as well as the tone interval.
    cadence_start = start - 16 if cgb_speed else start
    assert cadence_start >= 0
    worst = max(abs(pts[index] - pts[cadence_start] - (index - cadence_start) * FRAME_SECONDS)
                for index in range(cadence_start, len(pts)))
    assert worst < .0011, f"video cadence error {worst * 1000:.3f} ms"

    pcm = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:a", "-f", "s16le", "-")
    # Limit detection to the cartridge's quiet lead-in and lead-out, excluding boot sounds.
    begin = round((pts[start] - .1) * rate)
    end = round((pts[stop] + .1) * rate)
    # Muting the Game Boy channels can leave a DC offset, so measure excursions from the quiet level.
    quiet_left, quiet_right = struct.unpack_from("<hh", pcm, begin * 4)
    loud = [index for index, (left, right) in enumerate(struct.iter_unpack("<hh", pcm[begin * 4:end * 4]), begin)
            if min(abs(left - quiet_left), abs(right - quiet_right)) >= 1024]
    assert loud, "expected the square-wave tone on both channels"
    start_error = loud[0] / rate - pts[start]
    stop_error = (loud[-1] + 1) / rate - pts[stop]
    assert abs(start_error) < FRAME_SECONDS and abs(stop_error) < FRAME_SECONDS, (start_error, stop_error)
    # Estimate pitch from rising edges well inside the tone to catch any change in the APU rate.
    pitch_start = round((pts[start] + 1) * rate)
    window = pcm[pitch_start * 4:(pitch_start + rate) * 4]
    signal = [left >= quiet_left + 1024 for left, _ in struct.iter_unpack("<hh", window)]
    edges = [index for index in range(1, len(signal)) if signal[index] and not signal[index - 1]]
    assert len(edges) > 1, "expected a repeating tone"
    pitch = (len(edges) - 1) * rate / (edges[-1] - edges[0])
    assert abs(pitch - TONE_HZ) < 1, f"expected {TONE_HZ} Hz, got {pitch:.3f} Hz"
    # The file quantizes video timestamps to milliseconds. Use the actual PPU period for the last frame.
    endpoint = len(pcm) / (4 * rate) - (pts[-1] + FRAME_SECONDS)
    assert abs(endpoint) < .0011, f"audio endpoint differs by {endpoint * 1000:.3f} ms"
    print(f"{len(pts)} frames, {len(pcm) // 4} stereo samples at {rate} Hz, "
          f"cadence error {worst * 1000:.3f} ms, tone offsets {start_error * 1000:+.3f}/{stop_error * 1000:+.3f} ms, "
          f"tone {pitch:.3f} Hz, endpoint {endpoint * 1000:+.3f} ms")


def verify_long_mp4(movie, media_foundation=False):
    """Check the first and last A/V cues after AAC priming and require ten minutes of capture."""
    probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", movie))
    video, audio = probe["streams"]
    assert (video["codec_name"], video["width"], video["height"]) == ("h264", WIDTH, HEIGHT)
    assert (audio["codec_name"], audio["channels"]) == ("aac", 2)
    rate = int(audio["sample_rate"])
    end = float(audio["duration"])
    assert end >= 600, f"record at least 600 seconds, got {end:.3f} seconds"
    video_packets = [p for p in probe["packets"] if p["stream_index"] == video["index"]]
    assert all(a["dts"] < b["dts"] for a, b in zip(video_packets, video_packets[1:]))
    audio_packets = [p for p in probe["packets"] if p["stream_index"] == audio["index"]]
    assert all(a["pts"] + a["duration"] == b["pts"] for a, b in zip(audio_packets, audio_packets[1:]))
    pts = sorted(float(p["pts_time"]) for p in video_packets)
    assert pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:]))

    # Decode one center pixel per picture to locate cuts without buffering the full ten-minute video.
    pixels = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:v",
                 "-vf", "format=gray,crop=1:1:80:72", "-enc_time_base", "1:1000",
                 "-fps_mode", "passthrough", "-f", "rawvideo", "-")
    assert len(pixels) == len(pts)
    marks = []
    for dark, group in groupby(range(len(pts)), key=lambda frame: pixels[frame] < 128):
        frames = list(group)
        if dark and len(frames) in {TONE_FRAMES, LATE_TONE_FRAMES}:
            marks.append((frames[0], frames[-1] + 1))
    assert [last - first for first, last in marks] == [TONE_FRAMES, LATE_TONE_FRAMES], marks
    assert marks[1][0] - marks[0][1] == 35000, marks
    worst = max(abs((value - pts[marks[0][0]]) - (index - marks[0][0]) * FRAME_SECONDS)
                for index, value in enumerate(pts) if index >= marks[0][0])
    assert worst <= .001, worst

    pcm = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:a",
              "-af", f"aresample=async=1:first_pts=0,atrim=end={end:.9f}", "-f", "s16le", "-")
    offsets = []
    for first, last in marks:
        start = round((pts[first] - .05) * rate)
        stop = round((pts[last] + .05) * rate)
        quiet_left, quiet_right = struct.unpack_from("<hh", pcm, start * 4)
        loud = [index for index, (left, right) in enumerate(struct.iter_unpack("<hh", pcm[start * 4:stop * 4]), start)
                if min(abs(left - quiet_left), abs(right - quiet_right)) >= 1024]
        assert loud
        offsets.append((loud[0] / rate - pts[first], (loud[-1] + 1) / rate - pts[last]))
    assert max(abs(error) for pair in offsets for error in pair) < FRAME_SECONDS, offsets
    drift = max(abs(a - b) for a, b in zip(*offsets))
    assert drift < FRAME_SECONDS, drift
    endpoint = len(pcm) / (4 * rate) - (pts[-1] + FRAME_SECONDS)
    if media_foundation:
        # The Windows sink presents the last whole AAC-LC packet, including any end padding.
        assert -.001 <= endpoint <= 1024 / rate + 1 / rate, endpoint
    else:
        assert abs(endpoint) < .001, endpoint
    print(f"{len(pts)} pictures, {end:.6f} s of AAC, cadence error {worst * 1000:.3f} ms, "
          f"cue offsets {[[round(e * 1000, 3) for e in pair] for pair in offsets]} ms, "
          f"drift {drift * 1000:.3f} ms, endpoint {endpoint * 1000:+.3f} ms")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--rom", type=Path)
    mode.add_argument("--movie", type=Path)
    parser.add_argument("--cold-boot", action="store_true")
    parser.add_argument("--cgb-speed", choices=("normal", "double"), help="use the native Game Boy Color diagnostic")
    parser.add_argument("--late-cue", action="store_true", help="generate the long fixture or verify its MP4 take")
    parser.add_argument("--media-foundation", action="store_true", help="allow Windows AAC end padding in the long MP4 check")
    args = parser.parse_args()
    if args.media_foundation and not (args.movie and args.late_cue):
        parser.error("--media-foundation requires --movie and --late-cue")
    if args.rom:
        cartridge(args.rom, args.cgb_speed, args.late_cue)
    elif args.late_cue:
        verify_long_mp4(args.movie, args.media_foundation)
    else:
        verify(args.movie, args.cold_boot, args.cgb_speed)
