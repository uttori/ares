"""Generate an Atari 2600 cartridge or verify its variable-cadence FFV1 take."""

import argparse
import json
from pathlib import Path
import struct
import subprocess


COLOR_CLOCKS_PER_LINE = 228
SHORT_LINES = 32
# After WSYNC, the three-cycle STA reaches RSYNC at color clock 9. RSYNC leaves a three-clock tail.
RSYNC_LINE_CLOCKS = 12
WIDTH = 180
GAP_LINES = 26_000  # More than one second of emulated NTSC or PAL time.


def frame_lines(pal):
    # The last interval outlasts the receiver's 675-line scheduler fallback.
    return (312, 350, 280, 700) if pal else (262, 310, 246, 700)


def cartridge(path, pal, gap=False):
    """Alternate light and dark pictures and gate TIA audio on the same sync edges."""
    code = bytearray.fromhex("78 d8 a2 ff 9a")  # SEI; CLD; LDX #$FF; TXS

    def store(register, value):
        code.extend((0xA9, value, 0x85, register))

    def wait_lines(lines):
        # One WSYNC per iteration. The loop and chunk transitions fit in horizontal blank.
        while lines:
            chunk = min(lines, 255)
            code.extend((0xA2, chunk, 0x85, 0x02, 0xCA, 0xD0, 0xFB))
            lines -= chunk

    def field(lines, shorten=False):
        wait_lines(lines - 3 - (2 * SHORT_LINES if shorten else 0))
        if shorten:
            # Each iteration waits through a regular line and then shortens the next line.
            code.extend((0xA2, SHORT_LINES, 0x85, 0x02, 0x85, 0x03, 0xCA, 0xD0, 0xF9))
        store(0x00, 2)  # VSYNC high for three full lines.
        wait_lines(3)
        store(0x00, 0)  # The falling edge presents the completed picture.

    store(0x01, 0)  # VBLANK
    store(0x09, 0)  # COLUBK
    store(0x15, 4)  # AUDC0, pure tone
    store(0x17, 15)  # AUDF0
    store(0x19, 0)  # AUDV0
    store(0x1A, 0)  # AUDV1
    lines = frame_lines(pal)
    if gap:
        # Hold VBLANK and a tone well beyond the receiver's missing-sync yields.
        # The first accepted picture must still contain all of this startup audio.
        store(0x01, 2)
        store(0x19, 15)
        field(GAP_LINES)
        store(0x01, 0)
    else:
        field(lines[0])  # Prime the receiver with a dark boot picture.

    loop = 0xF000 + len(code)
    for index, length in enumerate(lines):
        bright = index % 2 == 0
        store(0x09, 0x0E if bright else 0)
        store(0x19, 15 if bright else 0)
        if gap and index == 2:
            # This time the recorder already has a picture but receives no new VSYNC.
            store(0x01, 2)
            field(GAP_LINES)
            store(0x01, 0)
            continue
        field(length, shorten=index == len(lines) - 1)
    code.extend(struct.pack("<BH", 0x4C, loop))  # JMP loop

    rom = bytearray(4096)
    rom[:len(code)] = code
    struct.pack_into("<HH", rom, 0xFFC, 0xF000, 0xF000)
    path.write_bytes(rom)


def run(*args):
    return subprocess.check_output(args)


def verify(movie, pal):
    """Check each VSYNC interval and the audio gates against the cartridge schedule."""
    clock = 3_546_894 if pal else 3_579_575
    height = 243 if pal else 228
    sar = "76:45" if pal else "8:5"
    probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", movie))
    video, audio = probe["streams"]
    assert (video["codec_name"], video["width"], video["height"], video["sample_aspect_ratio"]) == ("ffv1", WIDTH, height, sar)
    assert (audio["codec_name"], audio["channels"]) == ("pcm_s16le", 2)
    rate = int(audio["sample_rate"])

    pictures = [packet for packet in probe["packets"] if packet["stream_index"] == video["index"]]
    pts = [float(packet["pts_time"]) for packet in pictures]
    durations = [float(packet["duration_time"]) for packet in pictures]
    lines = frame_lines(pal)
    assert len(pts) >= 1 + len(lines) * 2, "record at least two complete cadence cycles"
    assert pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:])), "non-monotonic frame timestamps"
    # Anchor to the first loop picture because the CPU boot starts partway into the first line.
    expected_pts = pts[1]
    worst_pts = 0
    worst_duration = 0
    for index in range(1, len(pts)):
        phase = (index - 1) % len(lines)
        clocks = lines[phase] * COLOR_CLOCKS_PER_LINE
        if phase == len(lines) - 1:
            clocks -= SHORT_LINES * (COLOR_CLOCKS_PER_LINE - RSYNC_LINE_CLOCKS)
        duration = clocks / clock
        worst_pts = max(worst_pts, abs(pts[index] - expected_pts))
        worst_duration = max(worst_duration, abs(durations[index] - duration))
        expected_pts += duration
    # Matroska timestamps and durations are quantized to milliseconds.
    assert worst_pts < .0011 and worst_duration < .0011, (worst_pts, worst_duration)

    rgb = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:v", "-enc_time_base", "1:1000", "-fps_mode", "passthrough",
              "-pix_fmt", "rgb24", "-f", "rawvideo", "-")
    stride = WIDTH * height * 3
    assert len(rgb) == len(pts) * stride
    pixel = (100 * WIDTH + WIDTH // 2) * 3
    for index in range(len(pts)):
        value = rgb[index * stride + pixel]
        assert (value > 100) == bool(index % 2), f"wrong picture at frame {index}"

    pcm = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:a", "-f", "s16le", "-")
    gates = []
    for index, (left, right) in enumerate(struct.iter_unpack("<hh", pcm)):
        assert left == right, "TIA mono should be duplicated to both channels"
        if left < 2048:
            continue
        # Coalesce high samples within one tone burst across the low half of the square wave.
        if not gates or index - gates[-1][1] > rate // 200:
            gates.append([index, index])
        gates[-1][1] = index
    assert len(gates) == len(pts) // 2, (len(gates), len(pts))
    worst_sync = 0
    expected_end = pts[-1] + durations[-1]
    for (first, last), index in zip(gates, range(1, len(pts), 2)):
        end = pts[index + 1] if index + 1 < len(pts) else expected_end
        worst_sync = max(worst_sync, abs(first / rate - pts[index]), abs((last + 1) / rate - end))
    endpoint = len(pcm) / (4 * rate) - expected_end
    assert worst_sync < .003, f"tone edge offset {worst_sync * 1000:.3f} ms"
    assert abs(endpoint) < .0015, f"audio endpoint offset {endpoint * 1000:+.3f} ms"
    print(f"{len(pts)} frames, {len(pcm) // 4} stereo samples at {rate} Hz, "
          f"PTS error {worst_pts * 1000:.3f} ms, duration error {worst_duration * 1000:.3f} ms, "
          f"tone edge offset {worst_sync * 1000:.3f} ms, endpoint {endpoint * 1000:+.3f} ms")


def verify_gap(movie, pal):
    """Check startup and mid-take blanking without a gap in their sustained audio."""
    probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", movie))
    video, audio = probe["streams"]
    rate = int(audio["sample_rate"])
    pictures = sorted((packet for packet in probe["packets"] if packet["stream_index"] == video["index"]),
                      key=lambda packet: packet["pts"])
    pts = [float(packet["pts_time"]) for packet in pictures]
    assert pts[0] == 0 and len(pts) >= 4
    clock = 3_546_894 if pal else 3_579_575
    duration = GAP_LINES * COLOR_CLOCKS_PER_LINE / clock
    assert abs(pts[1] - duration) < .002
    luma = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:v", "-vf", "format=gray,crop=1:1:90:100",
               "-enc_time_base", "1:1000", "-fps_mode", "passthrough", "-f", "rawvideo", "-")
    assert len(luma) == len(pts) and luma[0] < 16 and luma[1] > 100 and luma[3] < 16
    # A reordered MP4 packet can carry a decode-order duration. Use the
    # scheduled final field and compare it to the presented PCM or AAC instead.
    phase = (len(pts) - 2) % 4
    lengths = frame_lines(pal)
    final_lines = GAP_LINES if phase == 2 else lengths[phase]
    final_clocks = final_lines * COLOR_CLOCKS_PER_LINE
    if phase == 3:
        final_clocks -= SHORT_LINES * (COLOR_CLOCKS_PER_LINE - RSYNC_LINE_CLOCKS)
    end = pts[-1] + final_clocks / clock
    gap_end = pts[4] if len(pts) > 4 else end
    assert abs(gap_end - pts[3] - duration) < .002
    decode = ["ffmpeg", "-v", "error", "-i", movie, "-map", "0:a"]
    if audio["codec_name"] == "aac":
        assert abs(float(video["duration"]) - end) < .002
        decode += ["-t", audio["duration"]]
    pcm = run(*decode, "-f", "s16le", "-")
    assert abs(len(pcm) / (4 * rate) - end) < .002
    for start, stop in ((0, pts[1]), (pts[3], gap_end)):
        window = rate // 100
        # A missing or zero-filled block is visible in a window wider than the TIA tone period.
        for index in range(round(start * rate) + 2 * window, round(stop * rate) - 2 * window, window):
            block = pcm[index * 4:(index + window) * 4]
            assert max(min(left, right) for left, right in struct.iter_unpack("<hh", block)) > 2048, index
    print(f"{len(pts)} pictures, startup {pts[1]:.6f} s, mid-take gap {gap_end - pts[3]:.6f} s, "
          f"{len(pcm) // 4} stereo samples at {rate} Hz")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--rom", type=Path)
    mode.add_argument("--movie", type=Path)
    parser.add_argument("--pal", action="store_true")
    parser.add_argument("--gap", action="store_true", help="use the long missing-sync and startup-audio fixture")
    args = parser.parse_args()
    if args.rom:
        cartridge(args.rom, args.pal, args.gap)
    elif args.gap:
        verify_gap(args.movie, args.pal)
    else:
        verify(args.movie, args.pal)
