"""Convert locally owned S1 media to the installation layout; never modify the DOS source."""

import argparse
import importlib
import json
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path


sys.path.insert(0, str(Path(__file__).resolve().parent))
s1 = importlib.import_module("export-s1-content")


def variable(value):
    if not 0 <= value < 1 << 28:
        raise ValueError("MIDI value out of range")
    result = bytearray([value & 127])
    value >>= 7
    while value:
        result.insert(0, (value & 127) | 128)
        value >>= 7
    return result


def midi_from_xmi(data):
    def chunks(start, end):
        while start + 8 <= end:
            kind, size = struct.unpack_from(">4sI", data, start)
            body = start + 8
            stop = body + size
            if stop > end:
                raise ValueError("Invalid XMIDI chunk extent")
            if kind in (b"FORM", b"CAT "):
                if size < 4:
                    raise ValueError("Truncated XMIDI container")
                yield from chunks(body + 4, stop)
            elif kind == b"EVNT":
                yield data[body:stop]
            start = stop + (size & 1)
        if start < end:
            raise ValueError("Truncated XMIDI chunk header")

    if data[:4] != b"FORM" or data[8:12] != b"XDIR":
        raise ValueError("Expected FORM/XDIR XMIDI")
    tracks = list(chunks(0, len(data)))
    if len(tracks) != 1:
        raise ValueError("Expected one XMIDI event track")
    reader = s1.Reader(tracks[0], "XMIDI events")

    def read_variable():
        value = 0
        for _ in range(4):
            byte, = reader.read("B")
            value = (value << 7) | (byte & 127)
            if byte < 128:
                return value
        raise ValueError("Invalid XMIDI variable length")

    events = []
    tick = 0
    while reader.pos < len(reader.data):
        status, = reader.read("B")
        while status < 128:
            tick += status
            status, = reader.read("B")
        kind = status & 0xf0
        prefix = bytes([status])
        if status in (0xff, 0xf0, 0xf7):
            if status == 0xff:
                prefix += reader.take(1)
            payload = reader.take(read_variable())
            if prefix == b"\xff\x2f":
                if payload:
                    raise ValueError("Invalid XMIDI end event")
                break
            if prefix != b"\xff\x51":
                events.append((tick, prefix + variable(len(payload)) + payload))
        elif 0x80 <= kind <= 0xe0:
            payload = reader.take(1 if kind in (0xc0, 0xd0) else 2)
            if any(byte >= 128 for byte in payload):
                raise ValueError("Invalid XMIDI channel event")
            events.append((tick, prefix + payload))
            if kind == 0x90:
                events.append((tick + read_variable(), bytes([0x80 | (status & 15), payload[0], 0])))
        else:
            raise ValueError("Unsupported XMIDI event")
    else:
        raise ValueError("Missing XMIDI end event")

    track = bytearray(b"\x00\xff\x51\x03\x07\xa1\x20")
    previous = 0
    for time, event in sorted(events, key=lambda event: event[0]):
        track.extend(variable(time - previous) + event)
        previous = time
    track.extend(variable(max(tick - previous, 0)) + b"\xff\x2f\x00")
    return b"MThd" + struct.pack(">IHHH", 6, 0, 1, 60) + b"MTrk" + struct.pack(">I", len(track)) + track


def cel_png(frame, palette, label, *, transparent=False):
    s1.validate_battle_frame(frame, label)
    reader = s1.Reader(frame, label)
    width, height = (value + 1 for value in reader.read("HH"))
    pixels = bytearray()
    rgb = tuple(bytes(color * 255 // 63 for color in palette[i:i + 3]) for i in range(0, 768, 3))
    while reader.pos < len(frame):
        code, = reader.read("B")
        if code == 0:
            indexes = b"\0"
        elif code < 128:
            indexes = reader.take(1) * code
        else:
            indexes = reader.take(code & 127)
        if transparent:
            for index in indexes:
                pixels.extend(rgb[index] + (b"\0" if not index and code < 128 else b"\xff"))
        else:
            pixels.extend(indexes)

    return png(width, height, pixels, b"" if transparent else b"".join(rgb))


def png(width, height, pixels, palette):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    stride = width if palette else width * 4
    rows = b"".join(b"\0" + pixels[i:i + stride] for i in range(0, len(pixels), stride))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 3 if palette else 6, 0, 0, 0))
            + (chunk(b"PLTE", palette) if palette else b"")
            + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def cast_png(frame, label):
    if (len(frame) < 897 or struct.unpack_from("<4B4H", frame) != (10, 5, 1, 8, 0, 0, 319, 479)
            or frame[65] != 1 or struct.unpack_from("<H", frame, 66)[0] != 320 or frame[-769] != 12):
        raise ValueError(f"Invalid S1 cast illustration {label}")
    # The DOS loader includes the palette marker in its RLE read. Card 5 consumes it as the final run's color.
    reader = s1.Reader(frame[128:-768], label)
    pixels = bytearray()
    for _ in range(480):
        end = len(pixels) + 320
        while len(pixels) < end:
            code, = reader.read("B")
            if code < 192:
                pixels.append(code)
            elif not (code & 63) or len(pixels) + (code & 63) > end:
                raise ValueError(f"Invalid S1 cast scan line {label}")
            else:
                pixels.extend(reader.take(1) * (code & 63))
    if reader.pos < len(reader.data) and reader.take(1) != b"\x0c":
        raise ValueError(f"Invalid S1 cast palette marker {label}")
    reader.done()
    return png(320, 480, pixels, frame[-768:])


def fli_to_flc(data):
    reader = s1.Reader(data, "S1 FLI")
    size, kind, count, width, height, depth, flags, ticks = reader.read("I7H")
    if (size, kind, width, height, depth) != (len(data), 0xaf11, 320, 200, 8) or not count or not 1 <= ticks <= 70:
        raise ValueError("Invalid S1 FLI header")
    reader.pos = 128
    frames = []
    for _ in range(count + 1):
        frame_size, frame_kind, chunks = reader.read("IHH")
        if frame_kind != 0xf1fa or frame_size < 16:
            raise ValueError("Invalid S1 FLI frame")
        reader.take(8)
        frame = s1.Reader(reader.take(frame_size - 16), "S1 FLI frame")
        parts = []
        for _ in range(chunks):
            length, chunk = frame.read("IH")
            remaining = len(frame.data) - frame.pos
            if chunk == 16 and length == width * height + 4:
                length += 2
            if length < 6 or chunk not in (11, 12, 15, 16):
                raise ValueError("Unsupported S1 FLI chunk")
            payload_size = length - 6
            if chunk == 15 and len(parts) == chunks - 1 and payload_size == remaining + 1:
                # Some DOS BRUN chunks include a phantom byte in the declared length.
                payload_size -= 1
            payload = frame.take(payload_size)
            if len(payload) & 1:
                payload += b"\0"
            parts.append(struct.pack("<IH", len(payload) + 6, chunk) + payload)
        frame.done()
        payload = b"".join(parts)
        frames.append(struct.pack("<IHH8x", len(payload) + 16, frame_kind, chunks) + payload)
    reader.done()
    header = bytearray(128)
    struct.pack_into("<I6HI", header, 0, 128 + sum(map(len, frames)), 0xaf12, count, width, height, depth, flags, (ticks * 1000 + 35) // 70)
    struct.pack_into("<HH", header, 38, 5, 6)
    struct.pack_into("<II", header, 80, 128, 128 + len(frames[0]))
    return header + b"".join(frames)


def export(source, output, ffmpeg):
    if output.resolve().is_relative_to(source.resolve()) or not (output / "content.json").is_file():
        raise ValueError("Media destination must be an existing S1 installation outside the DOS source")
    manifest = json.loads((output / "content.json").read_text(encoding="utf-8"))
    if not isinstance(manifest, dict) or manifest.get("name") != "S1":
        raise ValueError("Media destination is not an S1 installation")
    palettes = (source / "MAP.PAL").read_bytes()
    if len(palettes) != 3 * 768 or max(palettes) > 63:
        raise ValueError("Invalid S1 VGA palettes")
    output = output.resolve()
    with tempfile.TemporaryDirectory(prefix=".s1-media-", dir=output) as directory:
        staging = Path(directory)

        def write(name, data):
            path = staging / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)

        def write_art(name, data, width, height, *, portrait=False):
            target = output / name
            if target.is_file():
                with target.open("rb") as current:
                    header = current.read(24)
                if header[:16] == b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR" and struct.unpack(">II", header[16:]) == (width, height):
                    return
            path = staging / name
            path.parent.mkdir(parents=True, exist_ok=True)
            filters = f"scale={width}:{height}:flags=neighbor,setsar=1"
            if portrait:
                filters = (f"format=rgba,scale={width}:{height}:flags=neighbor:force_original_aspect_ratio=decrease,"
                           f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:color=black@0,setsar=1")
            subprocess.run([ffmpeg, "-nostdin", "-v", "error", "-f", "image2pipe", "-c:v", "png", "-i", "pipe:0",
                            "-vf", filters, "-frames:v", "1", "-threads", "1", "-update", "1", str(path)],
                           input=data, check=True)

        portraits = list(s1.table((source / "HEAD.CEL").read_bytes(), "IH", "HEAD.CEL"))
        titles = list(s1.table((source / "MAIN.CEL").read_bytes(), "IH", "MAIN.CEL"))
        stills = list(s1.table((source / "STORY.CEL").read_bytes(), "IH", "STORY.CEL"))
        tracks = list(s1.table((source / "MIDI.BIN").read_bytes(), "II", "MIDI.BIN"))
        if (len(portraits), len(titles), len(stills), len(tracks)) != (408, 7, 10, 24):
            raise ValueError("Unexpected S1 media counts")
        for index in range(102):
            name = f"texture/portraits/{2 * index}.png"
            write_art(name, cel_png(portraits[index * 4], palettes[:768], name, transparent=True), 106, 124, portrait=True)
        write_art("texture/opening/19.png", cel_png(titles[0], palettes[768:1536], "MAIN.CEL title"), 640, 480)
        for index, frame in enumerate(stills, 26):
            name = f"texture/ending/{index}.png"
            write_art(name, cel_png(frame, palettes[:768], name), 640, 480)
        for index, frame in enumerate(s1.dat_entries(source, range(12, 22)), 1):
            name = f"texture/ending/cast-{index}.png"
            write_art(name, cast_png(frame, name), 640, 1152)
        write("texture/ending/story.bin", (source / "STORY.BIN").read_bytes())
        names = ("cutscene/movie-1.flc", "cutscene/movie-2.flc", "ending/movie-1.flc")
        for name, data in zip(names, s1.dat_entries(source, range(23, 26)), strict=True):
            write(f"texture/{name}", fli_to_flc(data))
        for index, data in enumerate(tracks, 1):
            write(f"music/{index}.mid", midi_from_xmi(data))
        (staging / "MP3").mkdir()
        for track in range(2, 25):
            name = f"Track{track:02}"
            subprocess.run([ffmpeg, "-nostdin", "-v", "error", "-i", str(source / "CD" / (name + ".ogg")),
                            "-map_metadata", "-1", "-vn", "-ar", "44100", "-ac", "2", "-c:a", "libmp3lame", "-b:a", "320k",
                            "-metadata", f"title={name}", "-metadata", f"track={track}",
                            str(staging / "MP3" / f"SUPERSP_A{track:02}.mp3")], check=True)
        for path in sorted(staging.rglob("*")):
            if path.is_file():
                target = output / path.relative_to(staging)
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(path, target)
        for index, data in enumerate(tracks, 1):
            legacy = output / "music" / f"{index}.xmi"
            if legacy.is_file() and legacy.read_bytes() == data:
                legacy.unlink()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--ffmpeg", default="ffmpeg")
    args = parser.parse_args()
    try:
        export(args.source, args.output, args.ffmpeg)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")


if __name__ == "__main__":
    main()
