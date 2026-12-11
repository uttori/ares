"""Generate a WonderSwan rotation cartridge or check its FFV1 recording parts."""

import argparse
import json
from pathlib import Path
import struct
import subprocess


LCD_WIDTH, LCD_HEIGHT = 224, 144
FRAME_SECONDS = 159 * 256 / 3_072_000
PORTRAIT_FRAMES = 120
MARKERS = ((2, 3), (20, 5), (6, 12))


def cartridge(path, color):
    """Rotate an asymmetric tile pattern twice and pan a continuous tone at each turn."""
    code = bytearray.fromhex("fa fc 31 c0 8e d8 8e c0 8e d0 bc 00 1f")  # Set DS, ES and SS to IRAM.

    def out(port, value):
        code.extend((0xB0, value, 0xE6, port))  # MOV AL,value; OUT port,AL

    def fill_words(address, count, value):
        code.extend(struct.pack("<BHBHBH", 0xBF, address, 0xB9, count, 0xB8, value))
        code.extend(b"\xf3\xab")  # REP STOSW

    def word(address, value):
        code.extend(struct.pack("<BBHH", 0xC7, 0x06, address, value))

    out(0x00, 0)  # Hide the tilemap during setup.
    out(0x15, 4)  # Horizontal orientation.
    out(0x16, 158)
    out(0x07, 1)  # Screen 1 map at $0800.
    out(0x10, 0)
    out(0x11, 0)
    if color:
        out(0x60, 0x80)  # Native color, two bitplanes per tile row.
        for index, value in enumerate((0xFFF, 0xF00, 0x0F0, 0x00F)):
            word(0xFE00 + index * 2, value)
    else:
        out(0x1C, 0xF0)
        out(0x1D, 0xA5)
        out(0x20, 0x10)
        out(0x21, 0x32)

    fill_words(0x0800, 1024, 0)
    for index, value in enumerate((0, 0x00FF, 0xFF00, 0xFFFF)):
        fill_words(0x2000 + index * 16, 8, value)
    for tile, (x, y) in enumerate(MARKERS, 1):
        word(0x0800 + (y * 32 + x) * 2, tile)
    out(0x14, 1)
    out(0x00, 1)

    out(0x90, 0)
    fill_words(0x3000, 4, 0xFFFF)
    fill_words(0x3008, 4, 0)
    out(0x8F, 0xC0)  # Sound wave table at $3000.
    out(0x80, 0x40)
    out(0x81, 0x07)  # Channel 1 pitch $740 produces a 500 Hz square wave.
    out(0x91, 0x08)  # Enable the headphone stereo output.
    out(0x88, 0xF0)
    out(0x90, 1)

    calls = []

    def wait_frames(count):
        code.extend(struct.pack("<BH", 0xB9, count))
        calls.append(len(code) + 1)
        code.extend(bytes.fromhex("e8 00 00 e2 fb"))  # CALL wait_frame; LOOP to the CALL.

    wait_frames(PORTRAIT_FRAMES)
    out(0x15, 2)  # The LCD icon register selects vertical orientation in Automatic mode.
    out(0x88, 0x0F)
    wait_frames(PORTRAIT_FRAMES)
    out(0x15, 4)
    out(0x88, 0xF0)
    code.extend(bytes.fromhex("eb fe"))

    for offset in calls:
        struct.pack_into("<h", code, offset, len(code) - offset - 2)
    # Leave line zero before waiting for the next one, so each call counts a whole frame.
    code.extend(bytes.fromhex("e4 02 84 c0 74 fa e4 02 84 c0 75 fa c3"))

    rom = bytearray(128 * 1024)
    rom[-65536:-65536 + len(code)] = code
    rom[-16:-11] = bytes.fromhex("ea 00 00 00 f0")  # JMP FAR F000:0000 from the cartridge footer.
    rom[-9] = color
    rom[-4] = 4  # Horizontal boot orientation and 16-bit ROM bus.
    struct.pack_into("<H", rom, len(rom) - 2, sum(rom) & 0xFFFF)
    path.write_bytes(rom)


def run(*args):
    return subprocess.check_output(args)


def read_part(path, width, height):
    probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", path))
    video, audio = probe["streams"]
    assert (video["codec_name"], video["width"], video["height"], video["sample_aspect_ratio"]) == ("ffv1", width, height, "1:1")
    assert (audio["codec_name"], audio["channels"], int(audio["sample_rate"])) == ("pcm_s16le", 2, 48_000)
    packets = [packet for packet in probe["packets"] if packet["stream_index"] == video["index"]]
    pts = [float(packet["pts_time"]) for packet in packets]
    assert pts[0] == 0 and all(a < b for a, b in zip(pts, pts[1:]))
    rgb = run("ffmpeg", "-v", "error", "-noautorotate", "-i", path, "-map", "0:v", "-enc_time_base", "1:1000",
              "-fps_mode", "passthrough", "-pix_fmt", "rgb24", "-f", "rawvideo", "-")
    stride = width * height * 3
    assert len(rgb) == len(pts) * stride
    end = pts[-1] + float(packets[-1]["duration_time"])
    return pts, rgb, end


def audio_samples(path):
    return run("ffmpeg", "-v", "error", "-i", path, "-map", "0:a", "-f", "s16le", "-")


def active_picture(frame, width, first_row, rows, columns):
    # The simulated icon strip is outside the game's LCD image in either orientation.
    return b"".join(frame[y * width * 3:(y * width + columns) * 3] for y in range(first_row, first_row + rows))


def verify(movie, color, reference):
    """Check raw pixel orientation, per-part timing and the stereo transition at each cut."""
    width, height = (237, 144) if color else (224, 157)
    paths = [movie, movie.with_name(movie.stem + "-2.mkv"), movie.with_name(movie.stem + "-3.mkv")]
    assert all(path.is_file() for path in paths), "record until the screen returns to landscape"
    assert not movie.with_name(movie.stem + "-4.mkv").exists(), "unexpected extra recording part"

    before, landscape, end1 = read_part(paths[0], width, height)
    during, portrait, end2 = read_part(paths[1], height, width)
    after, returned, end3 = read_part(paths[2], width, height)
    assert len(before) >= PORTRAIT_FRAMES and len(during) == PORTRAIT_FRAMES and len(after) >= 2

    stride = width * height * 3
    original = active_picture(landscape[-stride:], width, 0, LCD_HEIGHT, LCD_WIDTH)
    # Verify the picture itself contains the three markers, independently of the rotation comparison.
    def pixel(x, y):
        offset = (y * LCD_WIDTH + x) * 3
        return original[offset:offset + 3]

    marks = [pixel(x * 8 + 4, y * 8 + 4) for x, y in MARKERS]
    assert len({pixel(4, 4), *marks}) == 4, "expected three distinct markers and a background"
    if color:
        assert all(mark[channel] > max(mark[:channel] + mark[channel + 1:]) for channel, mark in enumerate(marks))
    else:
        assert sum(marks[0]) < sum(marks[2]) < sum(marks[1]) < sum(pixel(4, 4))

    # A left rotation maps (x,y) to (y,width-1-x). Excluding icons leaves 224 portrait rows.
    expected_portrait = b"".join(pixel(x, y) for x in reversed(range(LCD_WIDTH)) for y in range(LCD_HEIGHT))
    for index in range(len(during)):
        frame = portrait[index * stride:(index + 1) * stride]
        assert active_picture(frame, height, width - LCD_WIDTH, LCD_WIDTH, LCD_HEIGHT) == expected_portrait, index
    for index in range(len(after)):
        frame = returned[index * stride:(index + 1) * stride]
        assert active_picture(frame, width, 0, LCD_HEIGHT, LCD_WIDTH) == original, index

    cadence = max(abs(value - index * FRAME_SECONDS) for pts in (during, after) for index, value in enumerate(pts))
    assert cadence < .00051, f"frame cadence error {cadence * 1000:.3f} ms"
    chunks = [audio_samples(path) for path in paths]
    pcm = b"".join(chunks)
    samples = [len(chunk) // 4 for chunk in chunks]
    assert samples[1] == round(PORTRAIT_FRAMES * FRAME_SECONDS * 48_000), samples
    if reference:
        assert pcm == audio_samples(reference), "PCM differs from the unsplit take"
    endpoints = [count / 48_000 - end for count, end in zip(samples, (end1, end2, end3))]
    assert max(map(abs, endpoints)) < .0015, endpoints

    offsets = []
    for cut, channel in ((samples[0], 1), (sum(samples[:2]), 0)):
        begin, end = cut - 240, cut + 240
        pairs = struct.iter_unpack("<hh", pcm[begin * 4:end * 4])
        first = next((index for index, pair in enumerate(pairs, begin) if abs(pair[channel]) >= 1024), None)
        assert first is not None, "expected the tone to move to the other stereo channel"
        offsets.append((first - cut) / 48_000)
    assert max(map(abs, offsets)) < .0025, offsets
    print(f"{len(before)}/{len(during)}/{len(after)} frames, PCM samples {samples}, "
          f"cadence {cadence * 1000:.3f} ms, pan offsets {[round(x * 1000, 3) for x in offsets]} ms, "
          f"endpoint offsets {[round(x * 1000, 3) for x in endpoints]} ms")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--rom", type=Path)
    mode.add_argument("--movie", type=Path)
    parser.add_argument("--color", action="store_true")
    parser.add_argument("--reference", type=Path, help="unsplit take of the same run with Horizontal forced")
    args = parser.parse_args()
    if args.rom:
        cartridge(args.rom, args.color)
    else:
        verify(args.movie, args.color, args.reference)
