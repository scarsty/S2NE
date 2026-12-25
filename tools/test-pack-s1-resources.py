import hashlib
import importlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import tempfile
import unittest


spec = importlib.util.spec_from_file_location("pack_s1_resources", Path(__file__).with_name("pack-s1-resources.py"))
pack = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pack)


class SpriteReuseTests(unittest.TestCase):
    def test_missing_donor_direction_keeps_the_whole_s1_action(self):
        reuse = importlib.import_module('reuse-s1-battle-sprites')
        s1 = (2, 0, 4, 7, b'\x01\0' * 4 + b'\x02\0' * 4)
        donor = (1, 0, 0, 0, b'\x01\0' * 7)
        original_frames = [(b'old idle', 2), (b'old walk', 255)]
        donor_frames = [(b'new idle', 0)]
        (count, a, b, motion), frames, fallback = reuse.combine(s1, donor, original_frames, donor_frames)
        self.assertEqual((count, a, b), (2, 4, 7))
        self.assertEqual(motion.rstrip(b'\0').split(b'\0'), [b'\x01'] * 4 + [b'\x02'] * 4)
        self.assertEqual(frames, [donor_frames[0], original_frames[1]])
        self.assertEqual(fallback, [1])

    def test_missing_donor_idle_leaves_appearance_untouched(self):
        reuse = importlib.import_module('reuse-s1-battle-sprites')
        s1 = (1, 0, 0, 0, b'\x01\0' * 4)
        donor = (1, 0, 0, 0, b'\x01\0' * 3)
        self.assertIsNone(reuse.combine(s1, donor, [(b'old', 0)], [(b'new', 0)]))


def native(entries):
    payload = b"".join(entries)
    return struct.pack("<I4x8s12x", len(payload), b"SuperSp_") + payload


def spans(entries):
    offset = 28
    for entry in entries:
        yield offset, len(entry)
        offset += len(entry)


def pal_entries(pal, start, bias, entries):
    for i, (offset, length) in enumerate(spans(entries)):
        struct.pack_into("<II", pal, start + i * 8, offset + bias + i, length + bias + i)


def archived_dat(pal, entries):
    # Independently write installed-style metadata, with each selected entry
    # split across extents so harvesting the menu entry must assemble it.
    packed = bytearray()
    descriptors, records, extents = [], [], []
    for domain, assets in enumerate(entries):
        image = native(assets)
        descriptors.append(struct.pack("<IIQQQ", domain, 2, len(extents), len(image), pack.fnv(image)))
        for i, ((offset, length), entry) in enumerate(zip(spans(assets), assets, strict=True), 1):
            records.append(struct.pack("<IIQQQ", domain, i, offset, length, pack.fnv(entry)))
        split = 35 if domain == 0 else 31
        for start, stop in ((0, split), (split, len(image))):
            extents.append(struct.pack("<QQQQ", start, stop - start, len(packed), pack.fnv(image[start:stop])))
            packed.extend(image[start:stop])
    header = struct.pack("<8sIIIIIIQ", b"S2NEPK03", 3, 1, len(pal), 2, len(records), len(extents), len(packed))
    return b"".join([header, pal, *descriptors, *records, *extents, packed])


def unpack_fixture(test, root, name, kind, expected):
    """Independently verify the on-disk layout against the known source assets."""
    data = (root / name).read_bytes()
    pal = (root / "SUPERSP.PAL").read_bytes()
    total_records = sum(map(len, expected))
    magic, version, actual_kind, pal_size, domains, count, extents, payload = struct.unpack_from("<8sIIIIIIQ", data)
    test.assertEqual((magic, version, actual_kind, pal_size, domains, count),
                     (b"S2NEPK03", 3, kind, len(pal), 2, total_records))
    test.assertEqual(data[40:40 + pal_size], pal)
    desc = 40 + pal_size
    mapping = desc + 64
    extent = mapping + total_records * 32
    base = extent + extents * 32
    test.assertEqual(len(data) - base, payload)
    for domain, entries in enumerate(expected):
        directory, bias = ((992, 8), (1392, 20))[domain] if kind == 1 else (1320, 10)
        ident, blocks, first, size, checksum = struct.unpack_from("<IIQQQ", data, desc + domain * 32)
        test.assertEqual(ident, domain)
        native_image = bytearray()
        for i in range(first, first + blocks):
            offset, length, physical, block_hash = struct.unpack_from("<QQQQ", data, extent + i * 32)
            test.assertEqual(offset, len(native_image))
            block = data[base + physical:base + physical + length]
            test.assertEqual(pack.fnv(block), block_hash)
            native_image.extend(block)
        test.assertEqual((len(native_image), pack.fnv(native_image)), (size, checksum))
        test.assertEqual(native_image, native(entries))
        for i, ((offset, length), entry) in enumerate(zip(spans(entries), entries, strict=True), 1):
            record = struct.unpack_from("<IIQQQ", data, mapping)
            test.assertEqual(record, (domain, i, offset, length, pack.fnv(entry)))
            encoded_offset, encoded_size = struct.unpack_from("<II", pal, directory + (i - 1) * 8)
            test.assertEqual(encoded_offset - bias - i + 1, offset)
            if kind == 2 and domain == 1 and i == 9:
                test.assertEqual(size - offset, length)
            else:
                test.assertEqual(encoded_size - bias - i + 1, length)
            mapping += 32
    return pal


class PackS1ResourcesTest(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory(dir=Path.cwd())
        self.addCleanup(work.cleanup)
        root = Path(work.name)
        self.ne, self.export, self.output = (root / name for name in ("ne", "export", "output"))
        self.ne.mkdir()
        self.export.mkdir()
        self.groups = [bytes([i]) * (i + 2) for i in range(1, 8)] + [b"\0\0"]
        self.movement = struct.pack("<3H", 36, 23, 13) + b"M" * (109 * 108 + 36 * 11)
        self.title = b"\x0a" + bytes(128) + b"\x0c" + bytes(768)
        self.export_pal = bytearray(1384)
        self.export_pal[:768] = bytes([13]) * 768
        pal_entries(self.export_pal, 1320, 10, self.groups)
        (self.export / "map-resources.pal").write_bytes(self.export_pal)
        (self.export / "map-resources.prg").write_bytes(native(self.groups))
        (self.export / "s1-movement-table.bin").write_bytes(self.movement)
        self.ne_pal = bytearray(2488)
        struct.pack_into("<5I", self.ne_pal, 768, 61, 29, 49, 19, 61)
        template = [b"NE primary"] * 41, [b"NE secondary"] * 41
        template[0][18] = self.title
        # DAT19 begins at byte 28 and crosses the extent boundary.
        template[0][:18] = [b""] * 18
        for start, bias, entries in zip((992, 1392), (8, 20), template, strict=True):
            pal_entries(self.ne_pal, start, bias, entries)
        self.dat_path = self.ne / "SUPERSP.DAT"
        self.source_dat = archived_dat(self.ne_pal, template)
        self.dat_path.write_bytes(self.source_dat)
        (self.ne / "SUPERSP.PAL").write_bytes(self.ne_pal)

    def test_fixture_preserves_s1_groups_and_ne_ui_only_in_both_domain_indexes(self):
        pack.build(self.export, self.ne, self.output)
        prg = [self.groups + [self.groups[6]], self.groups + [self.groups[5]]]
        # Distinct lengths exercise the EOF override for secondary group 9.
        pal = unpack_fixture(self, self.output, "SUPERSP.PRG", 2, prg)
        self.assertEqual(struct.unpack_from("<II", pal, 1384),
                         (28 + sum(map(len, self.groups)) + 18, len(self.groups[6]) + 18))
        dat = [b""] * 41, [b""] * 41
        dat[0][5] = dat[1][5] = self.movement
        dat[0][18] = self.title
        unpack_fixture(self, self.output, "SUPERSP.DAT", 1, dat)
        self.assertEqual(pal[:768], self.export_pal[:768])
        self.assertEqual(pal[768:992], self.ne_pal[768:992])
        report = json.loads((self.output / "resource-fixture.json").read_text(encoding="utf-8"))
        self.assertFalse(report["runtime_ready"])
        self.assertIn(5, report["dat"]["missing"]["primary"])
        self.assertIn(19, report["dat"]["missing"]["secondary"])
        self.assertEqual(self.dat_path.read_bytes(), self.source_dat)
        with self.assertRaises(FileExistsError):
            pack.build(self.export, self.ne, self.ne)
        with self.assertRaisesRegex(ValueError, "outside the read-only input directories"):
            pack.build(self.export, self.ne, self.ne / "new")
        self.assertFalse((self.ne / "new").exists())

    def test_enlarging_battle_frames_keeps_transparency_and_palette_indexes(self):
        s1 = importlib.import_module("export-s1-content")
        frame = struct.pack("<HH", 3, 3) + bytes((4, 0, 4, 5, 4, 6, 4, 7))
        source = struct.pack("<HIHB", 1, 9, len(frame), 0) + frame
        result = pack.scale_battle_frames(source, bytes(range(256)), s1, 5, 4)
        offset, length, shift = struct.unpack_from("<IHB", result, 2)
        scaled = result[offset:offset + length]
        s1.validate_battle_frame(scaled, "enlarged fixture")
        self.assertEqual(shift, 0)
        self.assertEqual(scaled[:4], struct.pack("<HH", 4, 4))
        self.assertEqual(scaled[4:], bytes((10, 0, 5, 5, 5, 6, 5, 7)))

    def test_runtime_graphics_scales_sprites_with_the_map_without_changing_grid_coordinates(self):
        s1 = importlib.import_module("export-s1-content")
        source = bytearray(768)
        target = bytearray(768)
        source[15:18] = target[3:6] = target[9:12] = target[96:99] = bytes((63, 30, 1))
        tile = struct.pack("<HH", 3, 0) + bytes((0, 5, 32, 33))
        frame = struct.pack("<HH", 3, 0) + bytes((0, 1, 5, 0x82, 5, 0))
        wide = struct.pack("<HH", 63, 0) + bytes((64, 5))
        frames = struct.pack("<HIHBIHB", 2, 16, len(frame), 0, 16 + len(frame), len(wide), 0) + frame + wide
        cell = struct.pack("<BHH", 3, 1, 1)
        scenery = struct.pack("<4hH", 4, 6, 4, 1, 1)
        special = b"abcdef"
        lookup = struct.pack("<HHII", 1, 1, 0, len(tile))
        record = struct.pack("<8H12x", 1, 1, 2, 32, 16, 8, 1, 1) + cell * 2 + scenery + special + lookup * 3
        tiles = s1.ne_table([tile])
        groups = [b"actions", frames, tiles, tiles, tiles, s1.ne_table([record]), b"attributes", b"backdrop"]
        converted = pack.runtime_graphics(groups, bytes(source), bytes(target))
        self.assertEqual(converted[0], groups[0])
        self.assertEqual(struct.unpack_from("<H", converted[1]), (2,))
        battle_pixels = []
        for index in range(2):
            offset, length, displacement = struct.unpack_from("<IHB", converted[1], 2 + index * 7)
            frame = converted[1][offset:offset + length]
            self.assertEqual(displacement, 0)
            s1.validate_battle_frame(frame, "test output")
            pixels = bytearray()
            cursor = 4
            while cursor < len(frame):
                code = frame[cursor]
                cursor += 1
                if code & 128:
                    count = code & 127
                    pixels.extend(frame[cursor:cursor + count])
                    cursor += count
                elif code:
                    pixels.extend(bytes((frame[cursor],)) * code)
                    cursor += 1
                else:
                    pixels.append(0)
            battle_pixels.append((struct.unpack_from("<HH", frame), bytes(pixels)))
        self.assertEqual(battle_pixels, [((7, 1), bytes((0, 0, 1, 1, 1, 1, 0, 0)) * 2), ((127, 1), b"\1" * 256)])
        ground, = s1.table(converted[2], "II", "ground")
        obj, = s1.table(converted[3], "II", "object")
        self.assertEqual(ground, struct.pack("<HH", 7, 1) + bytes((0, 0, 1, 1, 2, 2, 2, 2)) * 2)
        self.assertEqual(obj[4:], bytes((0, 0, 1, 1, 32, 32, 33, 33)) * 2)
        mapped, = s1.table(converted[5], "II", "map")
        self.assertEqual(mapped[28:38], cell * 2)
        self.assertEqual(struct.unpack_from("<4hH", mapped, 38), (4, 6, 8, 2, 1))
        self.assertEqual(mapped[48:], special + struct.pack("<HHII", 1, 1, 0, len(ground)) * 3)

    def test_map_enlargement_smooths_interior_corners_without_touching_masks_or_tile_borders(self):
        palette = bytes(channel for color in range(256) for channel in (color // 4, color % 4 * 20, 0))
        source = struct.pack("<HH", 4, 3) + bytes((
            0, 44, 40, 32, 33,
            40, 80, 80, 44, 32,
            40, 80, 80, 33, 33,
            0, 120, 120, 0, 32,
        ))
        remap = bytes(range(256))
        nearest = pack.double_tile(source, remap)[4:]
        enhanced = pack.enhance_map_tile(source, remap, pack.map_color_similarity(palette), object_shadows=True)[4:]
        self.assertEqual(enhanced[22:24], bytes((40, 80)))
        self.assertEqual(enhanced[26:28], bytes((44, 44)))
        for i, value in enumerate(nearest):
            y, x = divmod(i, 10)
            if x < 2 or x >= 8 or y < 2 or y >= 6 or value in (0, 32, 33):
                self.assertEqual(enhanced[i], value)
            else:
                self.assertNotIn(enhanced[i], (0, 32, 33))

    def test_diagnostic_help_uses_empty_header_without_importing_ne_shop_data(self):
        pack.build(self.export, self.ne, self.output, empty_help=True)
        pal = (self.output / "SUPERSP.PAL").read_bytes()
        with (self.output / "SUPERSP.DAT").open("rb") as stream:
            index = pack.BundleIndex(stream, pal, 1)
            for domain in (0, 1):
                self.assertEqual(index.entry(domain, 3), b"\0\0")
                self.assertEqual(index.entry(domain, 5), b"")

    def test_first_battle_media_keeps_sparse_portrait_ids_and_checks_source_hashes(self):
        source = self.export / "first-battle"
        inputs = {"portraits/3-1.bin": b"dialogue", "portraits/3-4.bin": b"status", "music/1.xmi": b"score"}
        for name, data in inputs.items():
            path = source / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        (source / "index.json").write_text(json.dumps({"source_portrait_ids": [3], "source_music_ids": [1],
            "assets": {name: hashlib.sha256(data).hexdigest() for name, data in inputs.items()}}), encoding="utf-8")
        result = pack.first_battle_media(self.export, bytes(768))
        archive = result["portraits.bin"]
        self.assertEqual(struct.unpack_from("<H", archive)[0], 6)
        for slot, data in ((4, b"\0dialogue"), (5, b"\0status")):
            offset, size = struct.unpack_from("<2I", archive, 2 + slot * 8)
            self.assertEqual(archive[offset:offset + size], data)
        self.assertEqual(result["music/1.xmi"], b"score")
        (source / "music/1.xmi").write_bytes(b"other score")
        with self.assertRaisesRegex(ValueError, "checksum mismatch"):
            pack.first_battle_media(self.export, bytes(768))

    def test_rejects_mismatched_secondary_mapping_even_with_valid_primary_title(self):
        data = bytearray(self.source_dat)
        offset = 40 + len(self.ne_pal) + 64 + 41 * 32
        struct.pack_into("<I", data, offset, 0)
        self.dat_path.write_bytes(data)
        with self.assertRaisesRegex(ValueError, "domain/PAL index"):
            pack.build(self.export, self.ne, self.output)
        self.assertFalse(self.output.exists())

    def test_rejects_bad_selected_entry_checksum_and_export_span(self):
        data = bytearray(self.source_dat)
        offset = 40 + len(self.ne_pal) + 64 + 18 * 32 + 24
        data[offset] ^= 1
        index = pack.BundleIndex(io.BytesIO(data), self.ne_pal, 1)
        with self.assertRaisesRegex(ValueError, "entry checksum"):
            index.entry(0, 19)
        struct.pack_into("<I", self.export_pal, 1320, 37)
        (self.export / "map-resources.pal").write_bytes(self.export_pal)
        with self.assertRaisesRegex(ValueError, "export group extent"):
            pack.build(self.export, self.ne, self.output)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
