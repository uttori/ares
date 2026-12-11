#!/usr/bin/env python3
"""Build a mapper-0 Famicom fixture for the shared scheduler's capture clock."""

import argparse
from fractions import Fraction
from itertools import groupby
import json
from pathlib import Path
import struct
import subprocess


def cartridge(destination):
    # Wait for PPU warm-up, then keep the pulse channel active while the picture blanks and returns.
    program = bytearray.fromhex("""
        78 d8 a2 ff 9a a9 00 8d 00 20 8d 01 20 8d 10 40
        a9 40 8d 17 40 a9 01 8d 15 40 a9 3f 8d 00 40
        a9 f0 8d 02 40 a9 08 8d 03 40
    """)
    wait_calls = []

    def wait_frames(count):
        program.extend((0xA2, count))
        wait_calls.append(len(program))
        program.extend((0x20, 0, 0, 0xCA, 0xD0, 0xFA))

    def background(color, mask):
        # Reset the PPU address after updating the backdrop so the visible area uses palette entry zero.
        program.extend(bytes.fromhex("ad 02 20 a9 3f 8d 06 20 a9 00 8d 06 20 a9"))
        program.extend((color,))
        program.extend(bytes.fromhex("8d 07 20 a9 00 8d 06 20 8d 06 20 8d 05 20 8d 05 20 a9"))
        program.extend((mask, 0x8D, 0x01, 0x20))

    wait_frames(4)
    background(0x30, 0x08)
    wait_frames(24)
    background(0x0F, 0)
    wait_frames(12)
    background(0x30, 0x08)
    idle = 0x8000 + len(program)
    program.extend((0x4C, idle & 0xFF, idle >> 8))

    wait = 0x8000 + len(program)
    program.extend(bytes.fromhex("2c 02 20 10 fb 60"))
    for call in wait_calls:
        program[call + 1:call + 3] = wait.to_bytes(2, "little")

    prg = bytearray([0xEA]) * 0x8000
    prg[:len(program)] = program
    prg[-6:] = (0x8000).to_bytes(2, "little") * 3
    destination.write_bytes(b"NES\x1a\x02" + bytes(11) + prg)


def run(*command):
    return subprocess.check_output(command)


def verify(movie):
    streams = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-of", "json", movie))["streams"]
    video, audio = streams
    ffv1 = video["codec_name"] == "ffv1"
    width = 283 if ffv1 else 566
    assert (video["codec_name"], video["width"], video["height"]) == ("ffv1" if ffv1 else "h264", width, 242)
    assert video["sample_aspect_ratio"] == ("8:7" if ffv1 else "4:7")
    assert (audio["codec_name"], audio["channels"], audio["sample_rate"]) == ("pcm_s16le" if ffv1 else "aac", 2, "48000")

    packets = json.loads(run("ffprobe", "-v", "error", "-select_streams", "v", "-show_packets",
                             "-show_entries", "packet=pts,duration", "-of", "json", movie))["packets"]
    packets.sort(key=lambda packet: packet["pts"])
    time_base = Fraction(video["time_base"])
    pts = [int(packet["pts"]) * time_base for packet in packets]
    assert len(pts) >= 64 and pts[0] == 0
    assert all(left < right for left, right in zip(pts, pts[1:])), pts

    # The NTSC PPU skips one dot on odd prerender lines only while rendering.
    # Mask writes affect that boundary before the corresponding viewport changes.
    clock = Fraction(4, 21_477_273)
    boundaries = [Fraction(0)]
    for frame in range(len(pts)):
        odd_skip = frame % 2 == 1 and (3 <= frame < 30 or frame >= 43)
        boundaries.append(boundaries[-1] + (341 * 262 - odd_skip) * clock)
    error = max(abs(observed - expected) for observed, expected in zip(pts, boundaries))
    assert error <= time_base / 2 + Fraction(1, 1 << 24), float(error)

    pixels = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:v", "-vf",
                 f"format=gray,crop=1:1:{width // 2}:80", "-fps_mode", "passthrough", "-f", "rawvideo", "-")
    assert len(pixels) == len(pts)
    levels = (int(level >= 10) + int(level >= 100) for level in pixels)
    groups = [len(list(group)) for _, group in groupby(levels)]
    assert groups == [4, 27, 12, len(pts) - 43], groups

    if ffv1:
        video_end = pts[-1] + int(packets[-1]["duration"]) * time_base
        assert abs(video_end - boundaries[-1]) < 2 * time_base
        pcm = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:a", "-f", "s16le", "-")
        audio_end = Fraction(len(pcm) // 4, 48000)
    else:
        video_end = int(video["duration_ts"]) * time_base
        audio_end = int(audio["duration_ts"]) * Fraction(audio["time_base"])
        assert abs(video_end - boundaries[-1]) <= Fraction(1, 48000)
        pcm = run("ffmpeg", "-v", "error", "-i", movie, "-map", "0:a", "-t", str(float(audio_end)), "-f", "s16le", "-")
    assert abs(audio_end - boundaries[-1]) <= Fraction(2, 48000)

    # Each blank frame must retain the audible APU pulse and both stereo channels.
    for frame in range(31, 43):
        start = round(boundaries[frame] * 48000) * 4
        end = round(boundaries[frame + 1] * 48000) * 4
        loudest = max(min(abs(left), abs(right)) for left, right in struct.iter_unpack("<hh", pcm[start:end]))
        assert loudest > 512, (frame, loudest)
    print(f"{len(pts)} frames, PTS error {float(error) * 1000:.6f} ms, "
          f"video endpoint error {float(video_end - boundaries[-1]) * 1000:+.6f} ms, "
          f"audio endpoint error {float(audio_end - boundaries[-1]) * 1000:+.6f} ms")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--rom", type=Path)
    mode.add_argument("--movie", type=Path)
    args = parser.parse_args()
    if args.rom:
        cartridge(args.rom)
    else:
        verify(args.movie)
