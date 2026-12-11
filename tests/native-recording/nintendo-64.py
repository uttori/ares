"""Build an N64 scanout diagnostic or verify its lossless recordings."""

import argparse
import json
from pathlib import Path
import re
import struct
import subprocess


MODE_FIELDS = 180
SWITCH_FIELDS = (MODE_FIELDS - 1, 2 * MODE_FIELDS - 1)
CUE_FIELDS = (30, *SWITCH_FIELDS, SWITCH_FIELDS[-1] + 270)


def cartridge(path, bootstrap, pal):
    """Run original MIPS code from Libdragon's open-source ELF loader."""
    boot = bytearray(int(x, 16) for x in re.findall(r"0x([0-9a-fA-F]{2})\b", bootstrap.read_text()))
    assert boot[:4] == bytes.fromhex("80371240"), "Expected Libdragon tools/ipl3.h"
    boot[32:52] = b"VI Capture Test     "
    boot[62] = ord("P" if pal else "E")
    boot.extend(bytes(-len(boot) % 256))

    code = []

    def immediate(op, target, source, value):
        code.append(op << 26 | source << 21 | target << 16 | (value & 0xFFFF))

    def load(register, value):
        immediate(15, register, 0, value >> 16)  # LUI
        immediate(13, register, register, value)  # ORI

    def store(register, offset, value):
        load(8, value)
        immediate(43, 8, register, offset)  # SW

    def branch(op, rs, rt, index):
        immediate(op, rt, rs, index - len(code) - 1)
        code.append(0)  # Delay slot.

    def fill(address, size, value):
        load(9, 0xA0000000 | address)
        load(10, 0xA0000000 | (address + size))
        load(8, value)
        loop = len(code)
        immediate(43, 8, 9, 0)
        immediate(9, 9, 9, 4)
        branch(5, 9, 10, loop)  # BNE

    vi, ai = 16, 17
    load(vi, 0xA4400000)
    load(ai, 0xA4500000)
    store(vi, 0, 0)
    low_red, high_green, low_blue = 0x20000, 0x100000, 0x70000
    fill(low_red, 320 * 240 * 4, 0xDC1008FF)
    fill(high_green, 640 * 480 * 4, 0x08D020FF)
    fill(low_blue, 320 * 240 * 4, 0x1008E0FF)

    # Each short DMA pulse has an identifying stereo channel and sign.
    pulse_size = 3072
    cues = (0x3000, 0x4000, 0x5000)
    for address, samples in zip(cues, (0x38000000, 0x00003800, 0xC8000000)):
        fill(address, pulse_size, samples)
    store(ai, 16, 1033 if pal else 1013)
    store(ai, 20, 15)
    store(ai, 8, 1)

    def pulse(address):
        store(ai, 0, address)
        store(ai, 4, pulse_size)

    nominal_line = 3178 if pal else 3094
    vertical_start = 44 if pal else 34
    horizontal_start = 128 if pal else 108

    def mode(address, wide, longer_lines=False):
        line = nominal_line + 600 * longer_lines
        # Change both the source framebuffer and actual timing. Serration also
        # changes the height of the Vulkan scanout while the software canvas stays fixed.
        store(vi, 20, 0x03E52239)
        store(vi, 24, (624 if pal else 524) + (not wide))
        store(vi, 28, line - 1)
        store(vi, 32, line << 16 | line)
        store(vi, 36, horizontal_start << 16 | (horizontal_start + 640))
        store(vi, 40, vertical_start << 16 | (vertical_start + 480))
        store(vi, 48, 1024 if wide else 512)
        store(vi, 52, 2048 if wide else 1024)
        store(vi, 8, 640 if wide else 320)
        store(vi, 4, address)
        store(vi, 0, 0x303 | (0x40 if wide else 0))

    def wait_fields(count):
        # Poll the line before VSTART and mask off the interlaced field parity.
        # Mode and AI writes then reach their devices before the next scanout.
        load(11, vertical_start - 2)
        load(12, count)
        start = len(code)
        for op in (4, 5):  # First leave the line, then wait for it.
            poll = len(code)
            immediate(35, 13, vi, 16)  # LW
            immediate(12, 13, 13, 0x3FE)  # ANDI
            branch(op, 13, 11, poll)
        immediate(9, 12, 12, -1)
        branch(5, 12, 0, start)

    mode(low_red, wide=False)
    wait_fields(31)
    pulse(cues[0])
    wait_fields(MODE_FIELDS - 31)
    mode(high_green, wide=True, longer_lines=True)
    pulse(cues[1])
    wait_fields(MODE_FIELDS)
    mode(low_blue, wide=False)
    pulse(cues[2])
    wait_fields(270)
    pulse(cues[0])
    branch(4, 0, 0, len(code))

    # Only a single executable PT_LOAD is needed. IPL3 copies it into low RDRAM.
    entry = 0x80000400
    data = struct.pack(f">{len(code)}I", *code)
    elf = struct.pack(">16sHH5I6H", b"\x7fELF\x01\x02\x01", 2, 8, 1, entry,
                      52, 0, 0x20000000, 52, 32, 1, 0, 0, 0)
    segment = struct.pack(">8I", 1, 256, entry, entry, len(data), len(data), 5, 8)
    boot.extend((elf + segment).ljust(256, b"\0") + data)
    path.write_bytes(boot.ljust(1024 * 1024, b"\0"))


def run(*args):
    return subprocess.check_output(args)


def check(movie, vulkan, pal):
    """Recover the fixture's field schedule, decoded colors, and stereo cue times."""
    width, height = 640, 576 if pal else 480
    clock, line, lines = (49_656_530, 3178, 313) if pal else (48_681_818, 3094, 263)
    rate = 48_000
    parts = [movie]
    while (part := movie.with_stem(f"{movie.stem}-{len(parts) + 1}")).exists():
        parts.append(part)
    assert len(parts) == (3 if vulkan else 1), parts

    boundaries = [0]
    pcm = bytearray()
    counts, sample_counts = [], []
    max_pts_error = max_duration_error = max_audio_pts_error = 0
    startup_samples = 0

    def field_interval(field):
        # V_SYNC alternates the interlaced field length by one line. The
        # fixture writes H_SYNC on the preceding line, after it was timed.
        if SWITCH_FIELDS[0] <= field < SWITCH_FIELDS[1]:
            return (lines - (field - SWITCH_FIELDS[0]) % 2) * (line + 600)
        return lines * line

    for part in parts:
        first = len(boundaries) - 1
        origin = boundaries[-1]
        probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", part))
        video, audio = probe["streams"]
        part_height = height
        sar = "6:5" if pal else "1:1"
        if vulkan and first != SWITCH_FIELDS[0]:
            part_height //= 2
            sar = "3:5" if pal else "1:2"
        assert (video["codec_name"], video["width"], video["height"], video["sample_aspect_ratio"]) == (
            "ffv1", width, part_height, sar), video
        assert (audio["codec_name"], audio["channels"], int(audio["sample_rate"])) == ("pcm_s16le", 2, rate)
        assert video["time_base"] == audio["time_base"] == "1/1000"

        pictures = [p for p in probe["packets"] if p["stream_index"] == video["index"]]
        # The two center rows cover both field parities in a woven software picture.
        rgb = run("ffmpeg", "-v", "error", "-i", part, "-map", "0:v", "-vf",
                  f"crop=1:2:{width // 2}:{part_height // 2}", "-enc_time_base", "1:1000",
                  "-fps_mode", "passthrough", "-pix_fmt", "rgb24", "-f", "rawvideo", "-")
        assert len(rgb) == 6 * len(pictures)
        samples = 0
        for packet in probe["packets"]:
            if packet["stream_index"] != audio["index"]:
                continue
            max_audio_pts_error = max(max_audio_pts_error, abs(packet["pts"] - samples * 1000 / rate))
            samples += int(packet["size"]) // 4

        startup_ms = 0
        if first == 0 and rgb[:6] == bytes(6):
            # A cold-boot take can include a black picture before the first
            # scanout. PCM resolves that boundary more precisely than MKV PTS.
            lead = pictures.pop(0)
            rgb = rgb[6:]
            active_ticks = sum(field_interval(field) for field in range(len(pictures)))
            startup_samples = samples - round(active_ticks * rate / clock)
            startup_ms = startup_samples * 1000 / rate
            assert startup_samples > 0 and lead["pts"] == 0
            assert abs(pictures[0]["pts"] - startup_ms) < .53
            assert abs(lead["duration"] - startup_ms) < 1.03

        counts.append(len(pictures))
        if vulkan and first < SWITCH_FIELDS[1]:
            next_boundary = next(i for i in SWITCH_FIELDS if i > first)
            assert first + len(pictures) == next_boundary, counts
        colors = tuple(bytes.fromhex(color) for color in ("dc1008", "08d020", "1008e0"))
        for local, packet in enumerate(pictures):
            field = first + local
            phase = sum(field >= boundary for boundary in SWITCH_FIELDS)
            rows = rgb[6 * local:6 * local + 3], rgb[6 * local + 3:6 * local + 6]
            assert colors[phase] in rows, (field, rows)
            interval = field_interval(field)
            expected_pts = (boundaries[-1] - origin) * 1000 / clock + startup_ms
            boundaries.append(boundaries[-1] + interval)
            max_pts_error = max(max_pts_error, abs(packet["pts"] - expected_pts))
            max_duration_error = max(max_duration_error, abs(packet["duration"] - interval * 1000 / clock))

        decoded = run("ffmpeg", "-v", "error", "-i", part, "-map", "0:a", "-f", "s16le", "-")
        assert len(decoded) == samples * 4
        sample_counts.append(samples)
        pcm.extend(decoded)
        # Compare the joined sample position at every cut and at the final picture.
        assert abs(len(pcm) // 4 - startup_samples - round(boundaries[-1] * rate / clock)) <= 2, sample_counts

    assert len(boundaries) > CUE_FIELDS[-1] + 2, "record until after the final left-channel pulse"
    # Measuring the lead from rounded PCM can add up to one sample of error.
    pts_tolerance = 0.501 + (1000 / rate if startup_samples else 0)
    assert max_pts_error <= pts_tolerance, max_pts_error
    assert max_duration_error <= 1.001, max_duration_error
    assert max_audio_pts_error <= 0.501, max_audio_pts_error

    pulses, previous = [], (0, 0)
    for sample, stereo in enumerate(struct.iter_unpack("<hh", pcm)):
        cue = tuple(int(value > 8000) - int(value < -8000) for value in stereo)
        if any(cue) and not any(previous):
            pulses.append((sample, cue))
        previous = cue
    assert tuple(cue for _, cue in pulses) == ((1, 0), (0, 1), (-1, 0), (1, 0)), pulses
    cue_offsets = [((sample - startup_samples) / rate - boundaries[field] / clock) * 1000
                   for (sample, _), field in zip(pulses, CUE_FIELDS)]
    assert max(map(abs, cue_offsets)) < 1.0, cue_offsets
    print(f"{'Vulkan' if vulkan else 'Software'} {counts} fields, PCM samples {sample_counts}, "
          f"startup {startup_samples * 1000 / rate:.3f} ms, "
          f"max video PTS / duration error {max_pts_error:.3f} / {max_duration_error:.3f} ms, "
          f"max audio PTS error {max_audio_pts_error:.3f} ms, "
          f"audio cue offsets {[round(value, 3) for value in cue_offsets]} ms")
    return pcm


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--rom", type=Path)
    parser.add_argument("--ipl3", type=Path)
    parser.add_argument("--pal", action="store_true")
    parser.add_argument("--software", type=Path, help="First MKV from software scanout")
    parser.add_argument("--vulkan", type=Path, help="First MKV from Vulkan scanout with Weave Deinterlacing")
    args = parser.parse_args()
    if args.rom:
        if not args.ipl3:
            parser.error("--rom requires --ipl3")
        cartridge(args.rom, args.ipl3, args.pal)
    elif not (args.software or args.vulkan):
        parser.error("provide --rom, --software or --vulkan")
    software = check(args.software, vulkan=False, pal=args.pal) if args.software else None
    vulkan = check(args.vulkan, vulkan=True, pal=args.pal) if args.vulkan else None
    if software is not None and vulkan is not None:
        assert software == vulkan, "joined PCM differs between renderers"
        print("Joined PCM matches the software reference byte-for-byte")
