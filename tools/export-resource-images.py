"""Export original graphics as numbered PNG groups with kys-cpp index.txt anchors."""
import argparse
import hashlib
import json
from pathlib import Path
import struct
import zlib


def number(data, offset, size=2):
    if offset < 0 or offset + size > len(data):
        raise ValueError(f"Truncated number at {offset}")
    return int.from_bytes(data[offset:offset + size], "little")


def native_prg(root, palette):
    data = (root / "SUPERSP.PRG").read_bytes()
    if data[:8] != b"S2NEPK03":
        return data
    magic, version, kind, pal_size, domains, mappings, extents, payload = struct.unpack_from("<8sIIIIIIQ", data)
    if version != 3 or kind != 2 or domains != 2 or data[40:40 + pal_size] != palette:
        raise ValueError("Invalid merged PRG header/palette")
    domain, count, first, size, checksum = struct.unpack_from("<IIQQQ", data, 40 + pal_size)
    table = 40 + pal_size + 64 + mappings * 32
    base = table + extents * 32
    if domain != 0 or base + payload != len(data) or size > 1024 ** 3:
        raise ValueError("Invalid merged PRG extent header")
    output = bytearray()
    for i in range(first, first + count):
        start, length, offset, _ = struct.unpack_from("<QQQQ", data, table + i * 32)
        if start != len(output) or offset + length > payload:
            raise ValueError("Invalid merged PRG extent")
        output.extend(data[base + offset:base + offset + length])
    if len(output) != size or output[8:16] != b"SuperSp_":
        raise ValueError("Invalid restored PRG")
    return bytes(output)


def decode(data, palette, raw=False, zero_transparent=True, typed=False, unit=False,
           return_indices=False, raw_zero_transparent=True):
    header = 1 if typed else 0
    if typed:
        image_type = number(data, 0, 1)
        if image_type > 1:
            raise ValueError("Invalid typed sprite")
        raw = image_type == 1
    width, height = number(data, header) + 1, number(data, header + 2) + 1
    if width > 8192 or height > 8192:
        raise ValueError(f"Invalid image dimensions {width}x{height}")
    rgba = bytearray()
    indices = bytearray()
    pos = header + 4
    colors = [bytes(min(255, palette[i * 3 + k] * 255 // 63) for k in range(3)) for i in range(256)]
    while pos < len(data) if unit else len(rgba) < width * height * 4:
        if raw:
            op, count = 0x81, 1
        else:
            op = number(data, pos, 1)
            pos += 1
            count = (op & 127) if op else 1
        if (not count and not (unit and op == 128)) or len(rgba) // 4 + count > width * height:
            raise ValueError("Invalid sprite run")
        if not unit and not raw and count > width - (len(rgba) // 4 % width):
            raise ValueError("Sprite run crosses row boundary")
        repeated = 0
        if op and not op & 128:
            repeated = number(data, pos, 1)
            pos += 1
        for _ in range(count):
            ink = repeated
            if op & 128:
                ink = number(data, pos, 1)
                pos += 1
            indices.append(ink)
            transparent = ink == 0 and ((raw and raw_zero_transparent) or unit
                                        or (not raw and not op & 128 and zero_transparent))
            rgba.extend(bytes(4) if transparent else colors[ink] + b"\xff")
    if len(rgba) != width * height * 4:
        raise ValueError("Truncated decoded sprite")
    return width, height, bytes(indices if return_indices else rgba)


def spell_frames(entry):
    header = struct.unpack_from('<8H', entry)
    count, x, y, width, height, blends, order, delay = header
    order = order if order < 32768 else order - 65536
    directory = 16 + blends * 2 + max(0, order)
    data = directory + count * 8
    if not count or data > len(entry):
        raise ValueError('Invalid SPELLSP directory')
    frames = []
    previous = 0
    for i in range(count):
        offset = number(entry, directory + i * 8, 4)
        length = number(entry, directory + i * 8 + 4, 4)
        if offset != previous or data + offset + length > len(entry):
            raise ValueError('Invalid SPELLSP frame extent')
        frame = entry[data + offset:data + offset + length]
        if (number(frame, 0) + 1, number(frame, 2) + 1) != (width, height):
            raise ValueError('SPELLSP frame dimensions disagree with header')
        frames.append(frame)
        previous = offset + length
    if data + previous != len(entry):
        raise ValueError('Unexpected SPELLSP trailing data')
    if order > 0:
        sequence = list(entry[16 + blends * 2:directory])
        if any(i < 1 or i > count for i in sequence):
            raise ValueError('Invalid SPELLSP playback order')
        sequence = [i - 1 for i in sequence]
    else:
        sequence = list(range(count)) * (1 - order)
    metadata = dict(header=list(header), anchor=[-1 if x == 65535 else x or width // 2,
                                                -1 if y == 65535 else y or height],
                    delay_ms=delay * 10, order_signed=order, playback=sequence,
                    blend_indices=list(entry[16:16 + blends]),
                    blend_percentages=list(entry[16 + blends:16 + blends * 2]))
    return frames, metadata


def png(width, height, rgba):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    rows = b"".join(b"\0" + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))


def export_dr_portraits(root, ne_root, output):
    palette = (ne_root / "SUPERSP.PAL").read_bytes()
    source_palette = (root / "SUPER2.PAL").read_bytes()
    cel = (root / "SUPER2.CEL").read_bytes()
    base = number(source_palette, 774 + 3 * 8, 4) - 59
    count = number(cel, base)
    if not count or count % 2:
        raise ValueError("Invalid DR portrait pair count")
    output.mkdir(parents=True, exist_ok=True)
    for index in range(0, count, 2):
        offset, length = struct.unpack_from("<II", cel, base + 2 + index * 8)
        if offset < 2 + count * 8 or base + offset + length > len(cel):
            raise ValueError("Invalid DR portrait extent")
        width, height, rgba = decode(cel[base + offset:base + offset + length], palette, typed=True)
        (output / f"{index}.png").write_bytes(png(width, height, rgba))
    (output / "manifest.json").write_text(json.dumps({"count": count // 2,
        "palette": "NE", "small_size": [92, 111], "filter": "linear"}), encoding="utf-8")
    print(f"Exported {count // 2} DR large portrait PNGs using NE palette")


def native_dat_entry(root, palette, ident):
    data = (root / "cd" / "windows-disc1" / "SUPERSP" / "SUPERSP.DAT").read_bytes()
    table = 808
    for group, bias in enumerate((56, 11, 8, 10, 20)):
        count = number(palette, 768 + group * 4, 4) - bias
        if group == 2:
            if ident < 1 or ident > count:
                raise ValueError(f"Invalid opening DAT entry {ident}")
            offset = number(palette, table + (ident - 1) * 8, 4) - bias - (ident - 1)
            length = number(palette, table + (ident - 1) * 8 + 4, 4) - bias - (ident - 1)
            if offset + length > len(data):
                raise ValueError("Truncated opening DAT entry")
            return data[offset:offset + length]
        table += count * 8
    raise ValueError("Missing opening DAT group")


def decode_pcx(entry, global_palette, use_embedded_palette):
    if len(entry) < 897 or entry[0] != 10 or entry[2] != 1 or entry[3] != 8:
        raise ValueError("Unsupported opening PCX")
    width, height = number(entry, 8, 2) + 1, number(entry, 10, 2) + 1
    stride = number(entry, 66, 2)
    palette_offset = len(entry) - 768
    if entry[palette_offset - 1] != 12:
        raise ValueError("Opening PCX palette marker missing")
    palette = entry[palette_offset:] if use_embedded_palette else global_palette
    output = bytearray(width * height * 4)
    position, cursor = 0, 128
    while position < stride * height:
        value = entry[cursor]
        cursor += 1
        count = value & 63 if value & 192 == 192 else 1
        if value & 192 == 192:
            value = entry[cursor]
            cursor += 1
        for _ in range(count):
            x, y = position % stride, position // stride
            position += 1
            if x >= width or value == 0:
                continue
            destination = (y * width + x) * 4
            for channel in range(3):
                output[destination + channel] = palette[value * 3 + channel] if use_embedded_palette else min(255, palette[value * 3 + channel] * 255 // 63)
            output[destination + 3] = 255
    return width, height, bytes(output)


def export(root, output, portraits_only=False):
    if output.exists():
        raise ValueError("Output must not exist; refusing to overwrite an earlier export")
    palette = (root / "SUPERSP.PAL").read_bytes()
    cel = (root / "SUPERSP.CEL").read_bytes()
    prg = native_prg(root, palette)
    output.mkdir(parents=True)
    manifest = {"format": "kys-cpp numbered PNG + index.txt", "sources": {}, "images": []}
    for name in ("SUPERSP.PAL", "SUPERSP.CEL", "SUPERSP.PRG"):
        manifest["sources"][name] = hashlib.sha256((root / name).read_bytes()).hexdigest()

    title = output / "opening"
    title.mkdir(parents=True, exist_ok=True)
    for resource in (19, 20):
        entry = native_dat_entry(root, palette, resource)
        width, height, rgba = decode_pcx(entry, palette, resource == 19)
        (title / f"{resource}.png").write_bytes(png(width, height, rgba))
    for group, resources in {
        "interbattle": (12, 13, 14, 15, 17),
        "worldmap": (11,),
        "ending": tuple(range(26, 41)),
    }.items():
        directory = output / group
        directory.mkdir(parents=True, exist_ok=True)
        for resource in resources:
            entry = native_dat_entry(root, palette, resource)
            width, height, rgba = decode_pcx(entry, palette, True)
            (directory / f"{resource}.png").write_bytes(png(width, height, rgba))

    def write(group, ident, data, offset, raw=False, anchor=False, opaque=False, typed=False,
              unit=False, raw_zero_transparent=True, indexed=False):
        width, height, rgba = decode(data, palette, raw, not opaque, typed, anchor or unit,
                                     raw_zero_transparent=raw_zero_transparent)
        directory = output / group
        directory.mkdir(parents=True, exist_ok=True)
        (directory / f"{ident}.png").write_bytes(png(width, height, rgba))
        if indexed:
            (directory / f"{ident}.indices").write_bytes(
                decode(data, palette, raw, not opaque, typed, anchor or unit, True,
                       raw_zero_transparent)[2])
        dx, dy = (width // 2, height) if anchor else (0, 0)
        with (directory / "index.txt").open("a", encoding="utf-8", newline="\n") as stream:
            stream.write(f"{ident}: {dx}, {dy}\n")
        manifest["images"].append(dict(group=group, id=ident, offset=offset, length=len(data),
                                       width=width, height=height, dx=dx, dy=dy,
                                       rgba_sha256=hashlib.sha256(rgba).hexdigest()))

    base = number(palette, 824, 4) - 58
    for i in range(number(cel, base)):
        offset, length = struct.unpack_from("<II", cel, base + 2 + i * 8)
        if base + offset + length > len(cel):
            raise ValueError("Truncated portrait entry")
        write("portraits", i, cel[base + offset:base + offset + length], base + offset, typed=True)
    if portraits_only:
        (output / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
        print(f"Exported {len(manifest['images'])} portrait PNGs to {output}")
        return
    base = number(palette, 816, 4) - 57
    for i in range(number(cel, base)):
        offset, length = struct.unpack_from("<II", cel, base + 2 + i * 8)
        if base + offset + length > len(cel):
            raise ValueError("Truncated CEL entry")
        entry = cel[base + offset:base + offset + length]
        write("cel-transparent", i + 142, entry, base + offset)
        write("cel-opaque", i + 142, entry, base + offset, opaque=True)
    for group, name in ((3, "ground"), (4, "objects"), (5, "scenery")):
        base = number(palette, 1320 + (group - 1) * 8, 4) - 9 - group
        for i in range(number(prg, base)):
            offset, length = struct.unpack_from("<II", prg, base + 2 + i * 8)
            if base + offset + length > len(prg):
                raise ValueError("Truncated PRG entry")
            write(name, i + 1, prg[base + offset:base + offset + length], base + offset, raw=True)
    base = number(palette, 1376, 4) - 17
    for i in range(number(prg, base)):
        offset, length = struct.unpack_from('<II', prg, base + 2 + i * 8)
        if base + offset + length > len(prg):
            raise ValueError('Truncated battlefield backdrop')
        entry = prg[base + offset:base + offset + length]
        write('battle-backdrops/opaque', i + 1, entry, base + offset, typed=True,
              opaque=True, raw_zero_transparent=False, indexed=True)
        write('battle-backdrops/transparent', i + 1, entry, base + offset, typed=True,
              indexed=True)
    base = number(palette, 808, 4) - 56
    for i in range(number(cel, base)):
        offset, length = struct.unpack_from('<II', cel, base + 2 + i * 8)
        if base + offset + length > len(cel):
            raise ValueError('Truncated SPELLSP entry')
        frames, metadata = spell_frames(cel[base + offset:base + offset + length])
        metadata['visual'] = i
        metadata['source_offset'] = base + offset
        metadata['source_length'] = length
        for j, frame in enumerate(frames):
            frame_offset = base + offset + 16 + metadata['header'][5] * 2 + max(0, metadata['order_signed']) + len(frames) * 8
            frame_offset += sum(len(previous) for previous in frames[:j])
            write(f'spells/{i:03}', j, frame, frame_offset, unit=True, indexed=True)
        (output / 'spells' / f'{i:03}' / 'animation.json').write_text(
            json.dumps(metadata, indent=2), encoding='utf-8')
    binary = (root / 'SUPERSP.BIN').read_bytes()
    manifest['sources']['SUPERSP.BIN'] = hashlib.sha256(binary).hexdigest()
    dispatch = number(palette, 920, 4) - 20
    count = number(binary, dispatch)
    mappings = [dict(skill=i + 1, visual=number(binary, dispatch + 2 + i, 1),
                     dispatch=number(binary, dispatch + 2 + count + i, 1),
                     tint_color=number(binary, dispatch + 2 + count * 2 + i, 1),
                     tint_amount=number(binary, dispatch + 2 + count * 3 + i, 1))
                for i in range(count)]
    (output / 'spells' / 'skills.json').write_text(json.dumps(mappings, indent=2), encoding='utf-8')
    base = number(palette, 1328, 4) - 11
    for i in range(number(prg, base)):
        offset = number(prg, base + 2 + i * 7, 4)
        length = number(prg, base + 6 + i * 7)
        if base + offset + length > len(prg):
            raise ValueError("Truncated unit frame")
        write("unit-frames", i, prg[base + offset:base + offset + length], base + offset, anchor=True)
    index = number(palette, 1320, 4) - 10
    appearances = []
    count = number(prg, index)
    for i in range(count):
        metadata = index + 2 + i * 8
        start = number(prg, metadata + 2)
        block = prg[index + 2 + count * 8 + i * 200:index + 2 + count * 8 + (i + 1) * 200]
        sequences = []
        for sequence in block.split(b"\0")[:30]:
            sequences.append([start + frame - 1 for frame in sequence])
        for sequence_id, sequence in enumerate(sequences):
            if not sequence:
                continue
            directory = output / 'unit-animations' / f'{i + 1:03}' / f'action-{sequence_id // 4:02}' / f'direction-{sequence_id % 4}'
            directory.mkdir(parents=True)
            anchors = []
            for j, frame in enumerate(sequence):
                source = output / 'unit-frames' / f'{frame}.png'
                (directory / f'{j}.png').write_bytes(source.read_bytes())
                off = number(prg, base + 2 + frame * 7, 4)
                w, h = number(prg, base + off) + 1, number(prg, base + off + 2) + 1
                anchors.append(f'{j}: {w // 2}, {h}\n')
            (directory / 'index.txt').write_text(''.join(anchors), encoding='utf-8')
            (directory / 'animation.json').write_text(json.dumps(dict(
                appearance=i + 1, action=sequence_id // 4, direction=sequence_id % 4,
                global_frames=sequence, anchors='index.txt'), indent=2), encoding='utf-8')
        appearances.append(dict(appearance=i + 1, first=start, metadata_hex=prg[metadata:metadata + 8].hex(),
                                sequences=sequences, sequence_block_hex=block.hex()))
    (output / "appearances.json").write_text(json.dumps(appearances, indent=2), encoding="utf-8")
    (output / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2), encoding="utf-8")
    print(f"Exported {len(manifest['images'])} PNGs to {output}")


def s1_class_appearances(source, audit):
    classes = json.loads(source.read_text(encoding='utf-8-sig'))
    table = json.loads(audit.read_text(encoding='utf-8-sig'))['tables']
    preferred = {}
    for roster in table['stage_rosters'].values():
        for unit in roster:
            key = (unit['bank'] != 'PMAN', unit['class'])
            ident = unit['source_class']
            if ident not in preferred or key < preferred[ident]:
                preferred[ident] = key
    return {row['source_id']: preferred.get(row['source_id'], (False, row['ne_appearance_candidates'][
        'EMAN' if 44 <= row['source_id'] <= 96 else 'PMAN']))[1] for row in classes}


def export_class_standing(root, output, appearances=None):
    palette = (root / 'SUPERSP.PAL').read_bytes()
    prg = native_prg(root, palette)
    index = number(palette, 1320, 4) - 10
    frames = number(palette, 1328, 4) - 11
    count = number(prg, index)
    if appearances is None:
        if not count or count != number((root / 'KINDSP.BIN').read_bytes(), 4):
            raise ValueError('Appearance count does not match class table')
        appearances = {ident: ident for ident in range(1, count + 1)}
    if not appearances or any(not 1 <= slot <= count for slot in appearances.values()):
        raise ValueError('Invalid class appearance mapping')
    sprites = {}
    for ident, slot in appearances.items():
        i = slot - 1
        start = number(prg, index + 2 + i * 8 + 2)
        sequence = index + 2 + count * 8 + i * 200
        # Action 0, direction 1: first southeast-facing standing frame.
        end = min(sequence + 200, len(prg))
        facing = prg.index(0, sequence, end) + 1
        if facing >= end or not prg[facing]:
            raise ValueError(f'Missing southeast standing frame for class {i + 1}')
        frame = start + prg[facing] - 1
        if frame >= number(prg, frames):
            raise ValueError(f'Invalid frame index for class {i + 1}')
        entry = frames + 2 + frame * 7
        offset = frames + number(prg, entry, 4)
        length = number(prg, entry + 4)
        if offset + length > len(prg):
            raise ValueError(f'Truncated frame for class {i + 1}')
        sprites[ident] = png(*decode(prg[offset:offset + length], palette, unit=True))
    output.mkdir(parents=True, exist_ok=False)
    for ident, image in sprites.items():
        (output / f'{ident}.png').write_bytes(image)
    print(f'Exported {len(sprites)} class standing sprites to {output}')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("output", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--portraits-only", action="store_true")
    mode.add_argument("--class-standing-only", action="store_true")
    mode.add_argument("--s1-class-standing", nargs=2, type=Path, metavar=("SOURCE_CLASSES", "CAMPAIGN_AUDIT"))
    args = parser.parse_args()
    if args.s1_class_standing:
        export_class_standing(args.root.resolve(), args.output.resolve(), s1_class_appearances(*args.s1_class_standing))
    elif args.class_standing_only:
        export_class_standing(args.root.resolve(), args.output.resolve())
    else:
        export(args.root.resolve(), args.output.resolve(), args.portraits_only)


if __name__ == "__main__":
    main()
