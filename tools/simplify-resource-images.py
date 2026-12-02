"""Convert an audited image export to PNG/TXT textures without index sidecars."""
import argparse
import importlib.util
import json
from pathlib import Path
import struct
import zlib

spec = importlib.util.spec_from_file_location('images', Path(__file__).with_name('export-resource-images.py'))
images = importlib.util.module_from_spec(spec)
spec.loader.exec_module(images)


def read_png(path):
    data = path.read_bytes()
    width, height = struct.unpack_from('>II', data, 16)
    pos, compressed = 8, bytearray()
    while pos < len(data):
        length = struct.unpack_from('>I', data, pos)[0]
        kind, payload = data[pos + 4:pos + 8], data[pos + 8:pos + 8 + length]
        if struct.unpack_from('>I', data, pos + 8 + length)[0] != zlib.crc32(kind + payload):
            raise ValueError(f'Invalid PNG CRC: {path}')
        if kind == b'IDAT':
            compressed.extend(payload)
        pos += length + 12
    rows = zlib.decompress(compressed)
    stride = width * 4 + 1
    if len(rows) != stride * height or any(rows[y * stride] for y in range(height)):
        raise ValueError(f'Unsupported PNG rows: {path}')
    return width, height, bytearray(b''.join(rows[y * stride + 1:(y + 1) * stride] for y in range(height)))


def simplify(root, source, output):
    if output.exists():
        raise ValueError('Output must not exist')
    manifest = json.loads((source / 'manifest.json').read_text(encoding='utf-8'))
    import hashlib
    for name, digest in manifest['sources'].items():
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != digest:
            raise ValueError(f'Source hash mismatch: {name}')
    palette = (root / 'SUPERSP.PAL').read_bytes()
    prg = images.native_prg(root, palette)
    colors = [bytes(min(255, palette[i * 3 + k] * 255 // 63) for k in range(3)) for i in range(256)]
    output.mkdir(parents=True)

    def save(group, name, w, h, rgba):
        directory = output / group
        directory.mkdir(parents=True, exist_ok=True)
        (directory / f'{name}.png').write_bytes(images.png(w, h, rgba))

    for group in ('portraits', 'cel-transparent', 'ground', 'objects', 'scenery', 'battle-backdrops/transparent'):
        destination = 'ui' if group == 'cel-transparent' else group.replace('/transparent', '')
        directory = output / destination
        directory.mkdir(parents=True, exist_ok=True)
        (directory / 'index.txt').write_bytes((source / group / 'index.txt').read_bytes())
        cycles = []
        for item in manifest['images']:
            if item['group'] != group:
                continue
            ident = item['id']
            path = source / group / f'{ident}.png'
            w, h, rgba = read_png(path)
            if group == 'cel-transparent' and 493 <= ident <= 794:
                entry = images.decode(
                    (source / group / f'{ident}.indices').read_bytes(),
                    palette,
                    return_indices=True)[2] if (source / group / f'{ident}.indices').exists() else None
                if entry is None:
                    source_item = next(item for item in manifest['images'] if item['group'] == group and item['id'] == ident)
                    raw_entry = (root / 'SUPERSP.CEL').read_bytes()[source_item['offset']:source_item['offset'] + source_item['length']]
                    entry = images.decode(raw_entry, palette, return_indices=True)[2]
                active = []
                for start, count, period in ((3, 8, 170), (11, 8, 100), (19, 13, 100)):
                    positions = [p for p, ink in enumerate(entry) if start <= ink < start + count and rgba[p * 4 + 3]]
                    if positions:
                        active.append((start, count, period, positions))
                if active:
                    times = sorted({time for _, _, period, _ in active for time in range(0, 1700, period)})
                    delays = []
                    for frame, time in enumerate(times):
                        layer = bytearray(rgba)
                        for start, count, period, positions in active:
                            phase = (time // period) % count
                            for p in positions:
                                ink = start + (entry[p] - start - phase) % count
                                layer[p * 4:p * 4 + 4] = colors[ink] + b'\xff'
                        save(destination, f'{ident}_{frame}', w, h, layer)
                        next_time = times[(frame + 1) % len(times)] + (1700 if frame + 1 == len(times) else 0)
                        delays.append(next_time - time)
                    (directory / f'{ident}.png').unlink()
                    cycles.append(f'{ident}: ' + ', '.join(map(str, delays)) + '\n')
                    continue
            if group in ('ground', 'objects', 'scenery'):
                sidecar = path.with_suffix('.indices')
                if sidecar.exists():
                    indices = sidecar.read_bytes()
                else:
                    entry = prg[item['offset']:item['offset'] + item['length']]
                    indices = images.decode(entry, palette, raw=True, return_indices=True)[2]
                active = []
                for start, count, period in ((3, 8, 170), (11, 8, 100), (19, 13, 100)):
                    positions = [p for p, ink in enumerate(indices) if start <= ink < start + count and rgba[p * 4 + 3]]
                    if not positions:
                        continue
                    active.append((start, count, period, positions))
                if active:
                    frame_count = max(count for _, count, _, _ in active)
                    delays = []
                    for frame in range(frame_count):
                        layer = bytearray(rgba)
                        for start, count, period, positions in active:
                            phase = frame
                            for p in positions:
                                ink = start + (indices[p] - start - phase) % count
                                layer[p * 4:p * 4 + 4] = colors[ink] + b'\xff'
                        save(destination, f'{ident}_{frame}', w, h, layer)
                        delays.append(100)
                    cycles.append(f'{ident}: ' + ', '.join(map(str, delays)) + '\n')
                    continue
            save(destination, ident, w, h, rgba)
        if cycles or destination == 'battle-backdrops':
            (directory / 'frames.txt').write_text(''.join(cycles), encoding='utf-8')
    appearances = json.loads((source / 'appearances.json').read_text())
    for appearance in appearances:
        group = f"units/{appearance['appearance']}"
        rows, anchors, next_frame = [], [], 0
        for sequence_id, sequence in enumerate(appearance['sequences']):
            rows.append(f'{sequence_id // 4}, {sequence_id % 4}: {next_frame}, {len(sequence)}\n')
            for frame in sequence:
                w, h, rgba = read_png(source / 'unit-frames' / f'{frame}.png')
                save(group, next_frame, w, h, rgba)
                anchors.append(f'{next_frame}: {w // 2}, {h}\n')
                next_frame += 1
        directory = output / group
        directory.mkdir(parents=True, exist_ok=True)
        (directory / 'frames.txt').write_text(''.join(rows), encoding='utf-8')
        (directory / 'index.txt').write_text(''.join(anchors), encoding='utf-8')
    for directory in sorted((source / 'spells').iterdir()):
        if not directory.is_dir():
            continue
        meta = json.loads((directory / 'animation.json').read_text())
        blends = dict(zip(meta['blend_indices'], meta['blend_percentages']))
        group = f'spells/{int(directory.name)}'
        for frame, original in enumerate(meta['playback']):
            w, h, rgba = read_png(directory / f'{original}.png')
            indices = (directory / f'{original}.indices').read_bytes()
            for p, ink in enumerate(indices):
                if ink and ink in blends:
                    rgba[p * 4 + 3] = max(0, min(100, blends[ink])) * 255 // 100
            save(group, frame, w, h, rgba)
        (output / group / 'frames.txt').write_text(
            f"count: {len(meta['playback'])}\ndelay_ms: {meta['delay_ms']}\nanchor: {meta['anchor'][0]}, {meta['anchor'][1]}\n", encoding='utf-8')
    mappings = json.loads((source / 'spells' / 'skills.json').read_text())
    (output / 'spells' / 'skills.txt').write_text(''.join(
        f"{m['skill']}: {m['visual']}, {m['dispatch']}, {m['tint_color']}, {m['tint_amount']}\n" for m in mappings), encoding='utf-8')
    (output / 'palette.txt').write_text(''.join(f'{i}: {c[0]}, {c[1]}, {c[2]}\n' for i, c in enumerate(colors)), encoding='utf-8')
    print(f'Exported {len(list(output.rglob("*.png")))} PNGs; no indices or JSON sidecars')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('root', type=Path)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    simplify(args.root, args.source, args.output)
