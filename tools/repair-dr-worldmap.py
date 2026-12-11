"""Install original DR world graphics and normalized towns without regenerating the campaign."""
import argparse
import hashlib
import json
import struct
from pathlib import Path

from importlib.util import module_from_spec, spec_from_file_location


def load(name, filename):
    spec = spec_from_file_location(name, Path(__file__).with_name(filename))
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def spans(data, domain):
    palette_size, mappings = struct.unpack_from('<II', data, 16)[0], struct.unpack_from('<I', data, 24)[0]
    table = 40 + palette_size + 64
    return [(offset, size) for i in range(mappings)
            for d, _, offset, size, _ in [struct.unpack_from('<IIQQQ', data, table + i * 32)] if d == domain]


def repair(root, source, check):
    cv = load('world_converter', 'convert-dr-content.py')
    images = load('world_images', 'export-resource-images.py')
    packer = load('world_packer', 'pack_resources.py')
    dr = root / 'dr'
    towns, world, markers, png = cv.world_resources(source, cv.number((root / 'ITEMSP.BIN').read_bytes(), 0, 2), images)
    names = ('SUPERSP.BIN', 'SUPERSP.PAL', 'SUPERSP.DAT', 'SUPERSP.PRG')
    old = {name: (dr / name).read_bytes() for name in names}
    baseline = root / 'S2NE' / 'out' / 'dr-worldmap-backup' / 'SUPERSP.DAT'
    baseline_dat = baseline.read_bytes() if baseline.exists() else old['SUPERSP.DAT']
    baseline_image = cv.unpack_primary(baseline_dat)
    a, n = spans(baseline_dat, 0)[6]
    ne_dat = (root / 'SUPERSP.DAT').read_bytes()
    ne_image = cv.unpack_primary(ne_dat)
    p, z = spans(ne_dat, 0)[10]
    overlay_palette = bytes(value >> 2 for value in ne_image[p:p + z][-768:])
    markers = cv.merge_world_markers(baseline_image[a:a + n], markers,
                                    (source / 'SUPER2.PAL').read_bytes(), overlay_palette, images)
    pal, binary = bytearray(old['SUPERSP.PAL']), bytearray(old['SUPERSP.BIN'])
    at, length = cv.number(pal, 872) - 14, cv.number(pal, 876) - 14
    if binary[at:at + length] != towns:
        cv.put(pal, 872, len(binary) + 14)
        cv.put(pal, 876, len(towns) + 14)
        binary.extend(towns)
    directory = 808
    directories = []
    for group, bias in enumerate((56, 11, 8, 10, 20)):
        count = cv.number(pal, 768 + group * 4, 2) - bias
        if group in (2, 4):
            directories.append((directory, bias, count))
        directory += count * 8
    domains = []
    for domain, (directory, bias, count) in enumerate(directories):
        image = cv.unpack_primary(old['SUPERSP.DAT'], domain)
        entries = spans(old['SUPERSP.DAT'], domain)
        output = bytearray(image[:28])
        new_spans = []
        for index, (offset, size) in enumerate(entries):
            content = {7: markers, 11: world}.get(index + 1, image[offset:offset + size])
            new_spans.append((len(output), len(content)))
            output.extend(content)
        if len(new_spans) != count:
            raise ValueError('DAT directory count mismatch')
        cv.put(output, 0, len(output) - 28)
        for index, (offset, size) in enumerate(new_spans):
            cv.put(pal, directory + index * 8, offset + bias + index)
            cv.put(pal, directory + index * 8 + 4, size + bias + index)
        domains.append((output, new_spans))
    prg = [(cv.unpack_primary(old['SUPERSP.PRG'], domain), spans(old['SUPERSP.PRG'], domain)) for domain in range(2)]
    outputs = {'SUPERSP.BIN': bytes(binary), 'SUPERSP.PAL': bytes(pal),
               'SUPERSP.DAT': cv.bundle(pal, *domains[0], packer.fnv, kind=1, secondary=domains[1]),
               'SUPERSP.PRG': cv.bundle(pal, *prg[0], packer.fnv, secondary=prg[1]),
               'texture/worldmap/11.png': png}
    changed = [name for name, content in outputs.items() if not (dr / name).exists() or (dr / name).read_bytes() != content]
    if check and changed:
        raise ValueError('DR world resources are stale: ' + ', '.join(changed))
    for domain in range(2):
        before, after = cv.unpack_primary(old['SUPERSP.DAT'], domain), cv.unpack_primary(outputs['SUPERSP.DAT'], domain)
        for index, ((a, n), (b, m)) in enumerate(zip(spans(old['SUPERSP.DAT'], domain), spans(outputs['SUPERSP.DAT'], domain))):
            if index + 1 not in (7, 11) and before[a:a + n] != after[b:b + m]:
                raise ValueError('Unrelated DAT entry changed')
        if cv.unpack_primary(outputs['SUPERSP.PRG'], domain) != prg[domain][0]:
            raise ValueError('PRG payload changed')
    if changed:
        backup = root / 'S2NE' / 'out' / 'dr-worldmap-backup'
        backup.mkdir(parents=True, exist_ok=True)
        for name in changed:
            path = dr / name
            saved = backup / name
            if path.exists() and not saved.exists():
                saved.parent.mkdir(parents=True, exist_ok=True)
                saved.write_bytes(path.read_bytes())
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(outputs[name])
        (backup / 'report.json').write_text(json.dumps({
            'towns': cv.number(towns, 0, 2), 'size': [1000, 709],
            'sha256': {name: hashlib.sha256(content).hexdigest() for name, content in outputs.items()}
        }, indent=2) + '\n', encoding='utf-8')
    print(f'PASS DR worldmap: {cv.number(towns, 0, 2)} towns, both DAT domains, original markers, unrelated payloads preserved; changed={len(changed)}')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument('--source', type=Path, default=Path(r'D:\project\S2DR-workspace'))
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    repair(args.root, args.source, args.check)
