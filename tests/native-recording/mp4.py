"""Compare an MP4 take with a matching FFV1 diagnostic take."""

import argparse
from fractions import Fraction
import json
from pathlib import Path
import struct
import subprocess


def run(*args):
    return subprocess.check_output(args)


def parts(first):
    yield first
    for index in range(2, 10000):
        part = first.with_stem(f"{first.stem}-{index}")
        if not part.exists():
            return
        yield part


def inspect(path):
    probe = json.loads(run("ffprobe", "-v", "error", "-show_streams", "-show_packets", "-of", "json", path))
    tracks = {s["codec_type"]: s for s in probe["streams"]}
    packets = {kind: [p for p in probe["packets"] if p["stream_index"] == s["index"]]
               for kind, s in tracks.items()}
    return tracks, packets


def audio_bytes(path, duration=None):
    args = []
    if duration is not None:
        # Use the edit-list timeline. Negative AAC packet timestamps are priming,
        # and decoder output after the track's endpoint is padding.
        args = ["-af", f"aresample=async=1:first_pts=0,atrim=end={duration:.9f}"]
    return run("ffmpeg", "-v", "error", "-i", path, "-map", "0:a", *args, "-f", "s16le", "-")


def cues(audio, rate):
    found = []
    for index, stereo in enumerate(struct.iter_unpack("<hh", audio)):
        if found and index / rate - found[-1][0] < 0.1:
            continue
        sign = tuple(int(value > 8000) - int(value < -8000) for value in stereo)
        if any(sign):
            found.append((index / rate, sign))
    return found


def av_check(args):
    mp4, ffv1 = list(parts(args.movie)), list(parts(args.reference))
    assert len(mp4) == len(ffv1), (mp4, ffv1)
    pts_error = endpoint_error = 0.0
    encoded_audio, reference_audio = bytearray(), bytearray()
    for movie, reference in zip(mp4, ffv1):
        tracks, packets = inspect(movie)
        expected, expected_packets = inspect(reference)
        video, audio = tracks["video"], tracks["audio"]
        source = expected["video"]
        assert video["codec_name"] == "h264" and audio["codec_name"] == "aac"
        assert audio["channels"] == 2 and int(audio["sample_rate"]) == args.audio_rate
        if args.media_foundation:
            # The Windows software encoder can omit the SD color description.
            assert video.get("color_range", "tv") == "tv"
            assert video.get("color_space", "smpte170m") in ("smpte170m", "bt470bg")
        else:
            assert video["color_range"] == "tv" and video["color_space"] == "bt709"
        if args.profile:
            assert args.profile in video["profile"], video["profile"]
        if args.reordering:
            assert bool(video["has_b_frames"]) == (args.reordering == "on")
        width, height = source["width"], source["height"]
        assert (video["width"], video["height"]) == (width * (1 + width % 2), height * (1 + height % 2))
        sar = lambda stream: Fraction(stream["sample_aspect_ratio"].replace(":", "/"))
        assert sar(video) * Fraction(video["width"], video["height"]) == sar(source) * Fraction(width, height)

        for track in packets.values():
            assert all(a["dts"] < b["dts"] for a, b in zip(track, track[1:])), "non-monotonic DTS"
        display = sorted(packets["video"], key=lambda p: p["pts"])
        timestamps = [float(p["pts_time"]) for p in display]
        target = [float(p["pts_time"]) for p in expected_packets["video"]]
        assert len(display) == len(target) and all(a < b for a, b in zip(timestamps, timestamps[1:]))
        pts_error = max(pts_error, max(abs(a - b) for a, b in zip(timestamps, target)))
        if args.keyframes:
            keys = [i for i, p in enumerate(display) if "K" in p["flags"]]
            assert keys[0] == 0 and all(b - a <= args.keyframes for a, b in zip(keys, keys[1:] + [len(display)]))
        if args.fast_start:
            with movie.open("rb") as file:
                while True:
                    size, name = struct.unpack(">I4s", file.read(8))
                    if name == b"moov":
                        break
                    assert size >= 8 and name != b"mdat", (movie, name)
                    file.seek(size - 8, 1)

        pcm = audio_bytes(reference)
        audio_duration = len(pcm) / (4 * int(expected["audio"]["sample_rate"]))
        endpoint = float(audio["duration"])
        delta = endpoint - audio_duration
        endpoint_error = max(endpoint_error, abs(delta))
        if args.media_foundation:
            # Allow the final partial packet, or the three-packet minimum on very short parts.
            block = 1024 / int(audio["sample_rate"])
            assert audio_duration - 0.0015 <= endpoint <= max(audio_duration + block, 3 * block) + 0.0015, (movie, delta)
            assert packets["audio"], f"{movie} has an empty AAC track"
        if args.cues:
            reference_audio.extend(pcm)
            encoded_audio.extend(audio_bytes(movie, endpoint))
        print(f"{movie.name}: {len(display)} H.264 pictures, {video['width']}×{video['height']}, "
              f"AAC {audio['sample_rate']} Hz, {endpoint:.6f} s")

    # FFV1 timestamps are quantized to 1 ms. Short clips can differ at the EOF cut
    # by a sub-ms rounding interval in the MP4 edit list.
    assert pts_error <= 0.0015, pts_error
    if not args.media_foundation:
        assert endpoint_error <= 0.0015, endpoint_error
    print(f"Max video PTS deviation {pts_error * 1000:.3f} ms. Max audio endpoint deviation {endpoint_error * 1000:.3f} ms.")
    if args.cues:
        source, recorded = cues(reference_audio, 48_000), cues(encoded_audio, args.audio_rate)
        assert len(source) == len(recorded) == 4, (source, recorded)
        assert [sign for _, sign in source] == [sign for _, sign in recorded]
        errors = [abs(a[0] - b[0]) for a, b in zip(source, recorded)]
        assert max(errors) < 0.003, (source, recorded)
        print(f"Max AAC cue deviation {max(errors) * 1000:.3f} ms after codec priming.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("movie", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--audio-rate", type=int, default=48000)
    parser.add_argument("--profile")
    parser.add_argument("--reordering", choices=("on", "off"))
    parser.add_argument("--keyframes", type=int)
    parser.add_argument("--fast-start", action="store_true")
    parser.add_argument("--media-foundation", action="store_true", help="Allow Windows AAC end padding and implicit SD color")
    parser.add_argument("--cues", action="store_true", help="Check the N64 diagnostic's four stereo pulses")
    av_check(parser.parse_args())
