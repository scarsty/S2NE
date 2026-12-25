"""Build a resource-format fixture, not a runnable S1 campaign.

The S1 export supplies PRG groups 1–8 (group 8 has no backdrops) and DAT6.
NE supplies the PAL directory layout and primary DAT19 for the menu palette.
Other DAT IDs are empty index slots; there is no NE gameplay fallback.
"""
import argparse
import hashlib
import importlib
import json
import struct
from itertools import groupby
from pathlib import Path

from pack_resources import BIASES, MAGIC, fnv

HEADER = struct.Struct("<8sIIIIIIQ")
RECORD = struct.Struct("<IIQQQ")
EXTENT = struct.Struct("<QQQQ")
PAIR = struct.Struct("<II")
PRG_TABLE = 1320
NATIVE_HEADER = 28
MAX_IMAGE = 1024 ** 3


def pal_tables(pal):
    if len(pal) < 1392:
        raise ValueError("Truncated NE PAL")
    tables = []
    position = 808
    for encoded, bias in zip(struct.unpack_from("<5I", pal, 768), BIASES, strict=True):
        count = encoded - bias
        if count < 0 or position + count * PAIR.size > len(pal):
            raise ValueError("Invalid NE PAL table extent")
        tables.append((position, bias, count))
        position += count * PAIR.size
    if tables[3] != (PRG_TABLE, 10, 9) or tables[2][2] < 19 or tables[4][2] < 6:
        raise ValueError("Unsupported NE PAL directory layout")
    return tables


def pal_spans(pal, table):
    position, bias, count = table
    spans = []
    for i in range(count):
        offset, size = PAIR.unpack_from(pal, position + i * PAIR.size)
        if min(offset, size) < bias + i:
            raise ValueError("Invalid PAL resource span")
        spans.append((offset - bias - i, size - bias - i))
    return spans


def index_spans(pal, kind, sizes):
    tables = pal_tables(pal)
    if kind == 1:
        spans = [pal_spans(pal, tables[group]) for group in (2, 4)]
    else:
        primary = pal_spans(pal, tables[3])
        tail = primary[-1][0]
        spans = [primary, [*primary[:-1], (tail, sizes[1] - tail)]]
    for entries, size in zip(spans, sizes, strict=True):
        if any(offset > size or length < 0 or length > size - offset for offset, length in entries):
            raise ValueError("PAL resource span exceeds its domain")
        if max(offset + length for offset, length in entries) != size:
            raise ValueError("Unindexed resource domain tail")
    return spans


def exact_read(stream, size):
    data = stream.read(size)
    if len(data) != size:
        raise ValueError("Truncated bundle")
    return data


class BundleIndex:
    """Validate S2NEPK03 metadata; read only requested bytes from the NE source."""

    def __init__(self, stream, pal, kind):
        magic, version, actual_kind, pal_size, domains, count, extent_count, payload = HEADER.unpack(
            exact_read(stream, HEADER.size))
        if (magic, version, actual_kind, pal_size, domains) != (MAGIC, 3, kind, len(pal), 2):
            raise ValueError("Invalid S2NEPK03 header")
        if exact_read(stream, pal_size) != pal:
            raise ValueError("Bundle PAL differs from external PAL")
        tables = pal_tables(pal)
        expected_count = tables[2][2] + tables[4][2] if kind == 1 else 18
        if count != expected_count or not 0 < extent_count <= 2 * (count * 2 + 1):
            raise ValueError("Invalid bundle mapping/extent count")
        self.base = HEADER.size + pal_size + (domains + count + extent_count) * RECORD.size
        descriptors = [RECORD.unpack(exact_read(stream, RECORD.size)) for _ in range(domains)]
        self.sizes = [descriptor[3] for descriptor in descriptors]
        spans = index_spans(pal, kind, self.sizes)
        self.mappings = []
        for domain, entries in enumerate(spans):
            records = []
            for ident, (offset, size) in enumerate(entries, 1):
                *mapping, checksum = RECORD.unpack(exact_read(stream, RECORD.size))
                if mapping != [domain, ident, offset, size]:
                    raise ValueError("Bundle mapping differs from domain/PAL index")
                records.append((offset, size, checksum))
            self.mappings.append(records)
        self.extents = []
        self.checksums = []
        first = 0
        coverage = []
        for domain, (actual, blocks, start, size, checksum) in enumerate(descriptors):
            if actual != domain or start != first or not 0 < blocks <= extent_count - first or not NATIVE_HEADER <= size <= MAX_IMAGE:
                raise ValueError("Invalid bundle domain descriptor")
            first += blocks
            entries = []
            end = 0
            for _ in range(blocks):
                logical, length, physical, block_hash = EXTENT.unpack(exact_read(stream, EXTENT.size))
                if logical != end or not 0 < length <= size - end or physical + length > payload:
                    raise ValueError("Invalid bundle domain extent")
                end += length
                coverage.append((physical, physical + length))
                entries.append((logical, length, physical, block_hash))
            if end != size:
                raise ValueError("Incomplete bundle domain extent coverage")
            self.extents.append(entries)
            self.checksums.append(checksum)
        end = 0
        for start, stop in sorted(coverage):
            if start > end:
                raise ValueError("Unindexed bundle payload gap")
            end = max(end, stop)
        if first != extent_count or end != payload or stream.seek(0, 2) != self.base + payload:
            raise ValueError("Invalid bundle payload length or coverage")
        self.stream = stream

    def entry(self, domain, ident):
        if domain not in (0, 1) or not 1 <= ident <= len(self.mappings[domain]):
            raise ValueError("Invalid bundle entry domain or ID")
        offset, length, checksum = self.mappings[domain][ident - 1]
        content = bytearray()
        for logical, size, physical, _ in self.extents[domain]:
            start, stop = max(offset, logical), min(offset + length, logical + size)
            if start < stop:
                self.stream.seek(self.base + physical + start - logical)
                content.extend(exact_read(self.stream, stop - start))
        if fnv(content) != checksum:
            raise ValueError("Bundle entry checksum mismatch")
        return bytes(content)

    def image(self, domain):
        image = bytearray()
        for _, length, physical, checksum in self.extents[domain]:
            self.stream.seek(self.base + physical)
            block = exact_read(self.stream, length)
            if fnv(block) != checksum:
                raise ValueError("Bundle extent checksum mismatch")
            image.extend(block)
        native_header(image)
        if fnv(image) != self.checksums[domain]:
            raise ValueError("Bundle domain image checksum mismatch")
        data = memoryview(image)
        for offset, length, checksum in self.mappings[domain]:
            if fnv(data[offset:offset + length]) != checksum:
                raise ValueError("Bundle mapping checksum mismatch")
        return image


def native_header(image):
    if (len(image) < NATIVE_HEADER or image[8:16] != b"SuperSp_"
            or struct.unpack_from("<I", image)[0] != len(image) - NATIVE_HEADER):
        raise ValueError("Invalid native resource header")


def read_export(export):
    pal = (export / "map-resources.pal").read_bytes()
    prg = (export / "map-resources.prg").read_bytes()
    movement = (export / "s1-movement-table.bin").read_bytes()
    if len(pal) != PRG_TABLE + 8 * PAIR.size or any(value > 63 for value in pal[:768]):
        raise ValueError("Expected an S1 map export PAL with an eight-group directory")
    native_header(prg)
    groups = []
    end = NATIVE_HEADER
    for offset, size in pal_spans(pal, (PRG_TABLE, 10, 8)):
        if offset != end or size < 2 or size > len(prg) - offset:
            raise ValueError("Invalid S1 PRG export group extent")
        end += size
        groups.append(prg[offset:end])
    if end != len(prg) or groups[7] != b"\0\0":
        raise ValueError("Expected a complete S1 PRG export with no backdrops")
    if len(movement) < 6 or struct.unpack_from("<3H", movement) != (36, 23, 13):
        raise ValueError("Invalid S1 DAT6 terrain dimensions")
    rows, remainder = divmod(len(movement) - 6 - 36 * 11, 36 * 3)
    if rows != 109 or remainder:
        raise ValueError("Invalid S1 DAT6 class rows or terrain names")
    return pal[:768], groups, movement


def native_image(pal, table, entries):
    position, bias, count = table
    if len(entries) != count:
        raise ValueError("Wrong resource count for PAL table")
    image = bytearray(NATIVE_HEADER)
    image[8:16] = b"SuperSp_"
    for i, data in enumerate(entries):
        if pal is not None:
            PAIR.pack_into(pal, position + i * PAIR.size, len(image) + bias + i, len(data) + bias + i)
        image.extend(data)
    struct.pack_into("<I", image, 0, len(image) - NATIVE_HEADER)
    return image


def encode_bundle(pal, kind, images):
    sizes = list(map(len, images))
    spans = index_spans(pal, kind, sizes)
    descriptors, mappings, extents, payload = (bytearray() for _ in range(4))
    for domain, (image, entries) in enumerate(zip(images, spans, strict=True)):
        checksum = fnv(image)
        descriptors.extend(RECORD.pack(domain, 1, domain, len(image), checksum))
        extents.extend(EXTENT.pack(0, len(image), len(payload), checksum))
        payload.extend(image)
        data = memoryview(image)
        for ident, (offset, size) in enumerate(entries, 1):
            mappings.extend(RECORD.pack(domain, ident, offset, size, fnv(data[offset:offset + size])))
    header = HEADER.pack(MAGIC, 3, kind, len(pal), 2, len(mappings) // RECORD.size, 2, len(payload))
    return b"".join((header, pal, descriptors, mappings, extents, payload))


def first_battle_media(export, palette):
    source = export / "first-battle"
    index = json.loads((source / "index.json").read_text(encoding="utf-8"))

    def asset(name):
        data = (source / name).read_bytes()
        if hashlib.sha256(data).hexdigest() != index["assets"][name]:
            raise ValueError(f"First-battle media checksum mismatch: {name}")
        return data

    return portrait_and_music(index, palette, asset)


def portrait_and_music(index, palette, asset):
    ids = set(index["source_portrait_ids"])
    if not ids or min(ids) < 1 or max(ids) > 199 or len(palette) != 768:
        raise ValueError("Invalid first-battle portrait index or palette")
    frames = []
    for ident in range(1, max(ids) + 1):
        for variant in (1, 4):
            if ident in ids:
                frames.append(b"\0" + asset(f"portraits/{ident}-{variant}.bin"))
            else:
                frames.append(b"\0" * 6)
    archive = bytearray(struct.pack("<H", len(frames)))
    offset = 2 + len(frames) * PAIR.size
    for frame in frames:
        archive.extend(PAIR.pack(offset, len(frame)))
        offset += len(frame)
    archive.extend(b"".join(frames))
    return {"portraits.bin": archive, "portraits.pal": palette,
            **{f"music/{ident}.xmi": asset(f"music/{ident}.xmi") for ident in index["source_music_ids"]}}


def palette_remap(source, target, *, object_shadows=False):
    if len(source) != 768 or len(target) != 768 or max(source + target) > 63:
        raise ValueError("Expected two VGA palettes")
    # NE animates 3–31 globally; these are not ordinary color destinations.
    candidates = (1, 2, *range(34, 256)) if object_shadows else (1, 2, *range(32, 256))
    source_rgb = list(struct.iter_unpack("3B", source))
    target_rgb = list(struct.iter_unpack("3B", target))
    mapping = bytearray(256)
    for index, rgb in enumerate(source_rgb[1:], 1):
        if object_shadows and index in (32, 33):
            mapping[index] = index
        else:
            mapping[index] = min(candidates, key=lambda color: sum((a - b) ** 2 for a, b in zip(rgb, target_rgb[color])))
    return bytes(mapping)


def double_tile(data, remap):
    width, height = (value + 1 for value in struct.unpack_from("<HH", data))
    if len(data) != 4 + width * height or max(width, height) > 4096:
        raise ValueError("Invalid S1 raw map tile")
    pixels = data[4:].translate(remap)
    output = bytearray(struct.pack("<HH", width * 2 - 1, height * 2 - 1))
    for y in range(height):
        source = pixels[y * width:(y + 1) * width]
        row = bytearray(width * 2)
        row[::2] = row[1::2] = source
        output.extend(row * 2)
    return bytes(output)


def enhance_map_tile(data, remap, similar, *, object_shadows=False):
    output = bytearray(double_tile(data, remap))
    width, height = (value + 1 for value in struct.unpack_from("<HH", data))
    pixels = data[4:].translate(remap)
    protected = (0, 32, 33) if object_shadows else (0,)
    stride = width * 2
    for y in range(1, height - 1):
        for x in range(1, width - 1):
            p = y * width + x
            center = pixels[p]
            if center in protected:
                continue
            north, west, east, south = (pixels[p - width], pixels[p - 1], pixels[p + 1], pixels[p + width])
            if (north == south or (north not in protected and south not in protected and similar[north][south])
                    or west == east or (west not in protected and east not in protected and similar[west][east])):
                continue
            q = 4 + y * 2 * stride + x * 2
            # Scale2x-style corners; keep the original tile footprint and shadow mask.
            for vertical, horizontal, offset in ((north, west, 0), (north, east, 1),
                                                 (south, west, stride), (south, east, stride + 1)):
                if vertical not in protected and horizontal not in protected and similar[vertical][horizontal]:
                    output[q + offset] = horizontal
    return bytes(output)


def map_color_similarity(palette):
    colors = list(struct.iter_unpack("3B", palette))
    # Allow small shade differences on the 6-bit VGA palette without blending distinct colors.
    return tuple(bytes(i == j or sum((a - b) ** 2 for a, b in zip(left, right)) <= 9
                       for j, right in enumerate(colors)) for i, left in enumerate(colors))


def double_battle_frames(data, remap, s1):
    return scale_battle_frames(data, remap, s1, 2, 1)


def scale_battle_frames(data, remap, s1, numerator, denominator):
    if not 1 <= denominator <= numerator:
        raise ValueError("Invalid S1 battle frame scale")
    reader = s1.Reader(data, "S1 battle frame directory")
    count, = reader.read("H")
    spans = [reader.read("IHB") for _ in range(count)]
    output = bytearray(data[:reader.pos])
    for index, (offset, size, displacement) in enumerate(spans):
        if displacement or offset != reader.pos:
            raise ValueError("Invalid S1 battle frame extent or displacement")
        frame = s1.Reader(reader.take(size), "S1 battle frame")
        s1.validate_battle_frame(frame.data, frame.label)
        width, height = (value + 1 for value in frame.read("HH"))
        w, h = (value * numerator // denominator for value in (width, height))
        if max(w, h) > 512:
            raise ValueError("S1 battle frame would exceed runtime dimensions")
        pixels = bytearray()
        while frame.pos < size:
            command, = frame.read("B")
            if command & 128:
                pixels.extend(frame.take(command & 127))
            elif command:
                pixels.extend(frame.take(1) * command)
            else:
                pixels.append(0)
        if (numerator, denominator) == (2, 1):
            tile = double_tile(frame.data[:4] + pixels, remap)
        else:
            pixels = pixels.translate(remap)
            columns = [x * denominator // numerator for x in range(w)]
            rows = [bytes(pixels[y * width + x] for x in columns) for y in range(height)]
            tile = struct.pack("<HH", w - 1, h - 1) + b"".join(rows[y * denominator // numerator] for y in range(h))
        encoded = bytearray(tile[:4])
        for color, run in groupby(tile[4:]):
            length = sum(1 for _ in run)
            while length:
                chunk = min(127, length)
                encoded.extend((chunk, color))
                length -= chunk
        if len(encoded) > 0xffff:
            raise ValueError("Scaled S1 battle frame exceeds the PRG entry size limit")
        struct.pack_into("<IHB", output, 2 + 7 * index, len(output), len(encoded), displacement)
        output.extend(encoded)
    reader.done()
    return bytes(output)


def runtime_graphics(groups, source_palette, target_palette):
    s1 = importlib.import_module("export-s1-content")
    ordinary = palette_remap(source_palette, target_palette)
    shadows = palette_remap(source_palette, target_palette, object_shadows=True)
    tiles = [list(s1.table(group, "II", "S1 raw tiles")) for group in groups[2:5]]
    similar = map_color_similarity(target_palette)
    scaled = [[enhance_map_tile(tile, ordinary, similar) for tile in tiles[0]]]
    scaled.extend([enhance_map_tile(tile, shadows, similar, object_shadows=True) for tile in layer]
                  for layer in tiles[1:])
    maps = []
    for data in s1.table(groups[5], "II", "S1 maps"):
        width, height, count, tile_width, tile_height, elevation_step, scenery, special = struct.unpack_from("<8H", data)
        if (tile_width, tile_height, elevation_step) != (32, 16, 8) or count != width * height * 2:
            raise ValueError("Unexpected S1 map geometry")
        reader = s1.Reader(data, "S1 map record")
        output = bytearray(reader.take(28 + count * 5))
        struct.pack_into("<3H", output, 6, tile_width * 2, tile_height * 2, elevation_step * 2)
        for _ in range(scenery):
            x, y, w, h, tile = reader.read("4hH")
            output.extend(struct.pack("<4hH", x, y, w * 2, h * 2, tile))
        output.extend(reader.take(special * 6))
        for original, layer in zip(tiles, scaled, strict=True):
            used, = reader.read("H")
            mapping = reader.take(len(layer) * 2)
            slots = sorted((slot, index) for index, (slot,) in enumerate(struct.iter_unpack("<H", mapping)) if slot)
            if [slot for slot, _ in slots] != list(range(1, used + 1)):
                raise ValueError("Invalid S1 map tile slots")
            output.extend(struct.pack("<H", used) + mapping)
            old_offset = new_offset = 0
            for _, index in slots:
                offset, length = reader.read("II")
                if offset != old_offset or length != len(original[index]):
                    raise ValueError("Invalid S1 source map tile extent")
                size = len(layer[index])
                output.extend(struct.pack("<II", new_offset, size))
                old_offset += length
                new_offset += size
        reader.done()
        maps.append(bytes(output))
    return [groups[0], double_battle_frames(groups[1], ordinary, s1),
            *(s1.ne_table(layer) for layer in scaled), s1.ne_table(maps), *groups[6:]]


def build(export, ne, output, *, shared_interface=False, first_battle=False, appearance_movement=None,
          appearance_index=None, empty_help=False, runtime_visuals=False):
    if output.exists():
        raise FileExistsError(f"Fixture directory already exists: {output}")
    if any(output.resolve().is_relative_to(source.resolve()) for source in (export, ne)):
        raise ValueError("Fixture output must be outside the read-only input directories")
    source_pal = (ne / "SUPERSP.PAL").read_bytes()
    tables = pal_tables(source_pal)
    s1_palette, groups, movement = read_export(export)
    if appearance_index is not None:
        original_count, = struct.unpack_from("<H", groups[0])
        count, = struct.unpack_from("<H", appearance_index)
        if count < original_count or len(appearance_index) != 2 + count * 208 or appearance_movement is None:
            raise ValueError("Invalid replacement S1 appearance index")
        groups[0] = appearance_index
    if appearance_movement is not None:
        expected_length = len(movement)
        if appearance_index is not None:
            expected_length = 6 + count * 108 + 396
        if len(appearance_movement) != expected_length or appearance_movement[:6] != movement[:6] or appearance_movement[-396:] != movement[-396:]:
            raise ValueError("Invalid appearance-ordered S1 movement table")
        movement = appearance_movement
    movement_origin = "S1 movement (appearance order)" if appearance_movement is not None else "S1 movement (source class order)"
    with (ne / "SUPERSP.DAT").open("rb") as stream:
        provider = BundleIndex(stream, source_pal, 1)
        title = provider.entry(0, 19)
        interface = {domain: {ident: provider.entry(domain, ident) for ident in ids}
                     for domain, ids in enumerate(((5, 7, 12, 20), (5, 7, 12)))} if shared_interface else {}
        if any(not entry for entries in interface.values() for entry in entries.values()):
            raise ValueError("Missing NE shared battle or setup interface entry")
    if len(title) < 897 or title[0] != 10 or title[-769] != 12:
        raise ValueError("Invalid NE DAT19 title PCX palette")

    pal = bytearray(source_pal)
    if runtime_visuals:
        groups = runtime_graphics(groups, s1_palette, source_pal[:768])
    else:
        pal[:768] = s1_palette
    # S2NE takes the secondary group-nine size from EOF, not the PAL size.
    prg = (native_image(pal, tables[3], [*groups, groups[6]]),
           native_image(None, tables[3], [*groups, groups[5]]))
    dat = []
    for domain, table in enumerate((tables[2], tables[4])):
        entries = [b""] * table[2]
        for ident, entry in interface.get(domain, {}).items():
            entries[ident - 1] = entry
        entries[5] = movement
        if empty_help:
            entries[2] = b"\0\0"
            interface.setdefault(domain, {})[3] = entries[2]
        if domain == 0:
            entries[18] = title
        dat.append(native_image(pal, table, entries))
    bundles = [("SUPERSP.DAT", 1, dat), ("SUPERSP.PRG", 2, prg)]
    packed = [encode_bundle(pal, kind, images) for _, kind, images in bundles]
    report = {
        "runtime_ready": False,
        "purpose": "S1 resource-format fixture; not a campaign or gameplay asset pack",
        "palette": "NE palette with remapped S1 graphics" if runtime_visuals else "S1 MAP.PAL index 0; per-map palette switching not supplied",
        "prg": {"groups_1_to_6": "S1 converted graphics and maps", "group_7": "raw S1 attributes",
                "pixel_scale": 2 if runtime_visuals else 1,
                "group_8": "empty (no backdrops)", "group_9": {"primary": "attributes", "secondary": "maps"}},
        "dat": {"primary": {6: movement_origin, 19: "NE menu title/palette",
                            **{i: "empty diagnostic shop help" if i == 3 else "NE shared interface" for i in interface.get(0, {})}},
                "secondary": {6: movement_origin,
                              **{i: "empty diagnostic shop help" if i == 3 else "NE shared interface" for i in interface.get(1, {})}},
                "missing": {"primary": [i for i in range(1, tables[2][2] + 1) if i not in (6, 19) and i not in interface.get(0, {})],
                            "secondary": [i for i in range(1, tables[4][2] + 1) if i != 6 and i not in interface.get(1, {})]},
                "missing_policy": "zero-byte indexed slots; do not load as assets"},
    }
    output.mkdir()
    (output / "SUPERSP.PAL").write_bytes(pal)
    for (name, kind, images), data in zip(bundles, packed, strict=True):
        path = output / name
        path.write_bytes(data)
        with path.open("rb") as stream:
            index = BundleIndex(stream, (output / "SUPERSP.PAL").read_bytes(), kind)
            for domain, image in enumerate(images):
                if index.image(domain) != image:
                    raise ValueError(f"{name}: domain {domain} round-trip mismatch")
    if first_battle:
        for name, asset in first_battle_media(export, s1_palette).items():
            path = output / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(asset)
        report["first_battle_media"] = "S1 portraits (dialogue frame 1, status frame 4) and XMIDI"
    (output / "resource-fixture.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("export", type=Path, help="read-only S1 export directory")
    parser.add_argument("ne", type=Path, help="read-only installed NE resource directory")
    parser.add_argument("output", type=Path, help="new fixture directory; must not exist")
    parser.add_argument("--shared-interface", action="store_true", help="include the NE setup and battle UI; still a fixture")
    parser.add_argument("--first-battle", action="store_true", help="include validated S1 portraits and XMIDI")
    args = parser.parse_args()
    try:
        build(args.export, args.ne, args.output, shared_interface=args.shared_interface, first_battle=args.first_battle)
    except (OSError, ValueError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")
    print(f"Verified S1 PRG/DAT resource fixture in {args.output} (not gameplay-ready)")


if __name__ == "__main__":
    main()
