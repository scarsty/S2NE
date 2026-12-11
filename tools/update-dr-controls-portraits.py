"""Apply first-battle player control and exact-name NE portrait overrides."""
import hashlib
import json
import shutil
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def number(data, offset, size=4):
    return int.from_bytes(data[offset:offset + size], 'little')


def roster(root, stages):
    palette = (root / 'SUPERSP.PAL').read_bytes()
    binary = (root / 'SUPERSP.BIN').read_bytes()
    table = number(palette, 848) - 11
    names = {}
    entries = []
    for stage in range(1, stages + 1):
        header = table + 2 + (stage - 1) * 30
        units = table + number(binary, header) + number(binary, header + 26)
        for index in range(binary[header + 8]):
            offset = units + index * 101
            ident = number(binary, offset, 2)
            name = binary[offset + 2:offset + 15].split(b'\0')[0].decode('cp950')
            if 0 < ident < 200:
                names.setdefault(name, set()).add(ident)
            entries.append((stage, ident, name, offset))
    return binary, names, entries


def main():
    dr = ROOT / 'dr'
    binary, dr_names, entries = roster(dr, 103)
    _, ne_names, _ = roster(ROOT, 139)
    kinds = (ROOT / 'KINDSP.BIN').read_bytes()
    for index in range(number(kinds, 22, 2)):
        offset = number(kinds, 18) + index * 37
        name = kinds[offset:offset + 13].split(b'\0')[0].decode('cp950')
        if name in dr_names and name not in ne_names and kinds[offset + 13]:
            ne_names.setdefault(name, set()).add(kinds[offset + 13])
    backup = ROOT / 'S2NE' / 'out' / 'dr-controls-portraits-backup'
    updated = bytearray(binary)
    controls = []
    for stage, ident, name, offset in entries:
        if stage == 1 and ident in (6, 17, 18):
            if binary[offset + 49] not in (4, 7):
                raise RuntimeError('Unexpected first-stage control behavior')
            # Behavior 7 keeps scripted arrival timing but uses player control.
            updated[offset + 49] = 7
            controls.append({'id': ident, 'name': name})
    if len(controls) != 3:
        raise RuntimeError('First-stage role set is incomplete')
    copies = []
    for name in sorted(dr_names.keys() & ne_names.keys()):
        if len(ne_names[name]) != 1:
            continue
        source = next(iter(ne_names[name]))
        for target in sorted(dr_names[name]):
            add_portraits(copies, dr, name, source, target)
    backup.mkdir(exist_ok=True)
    if not (backup / 'SUPERSP.BIN').exists():
        shutil.copy2(dr / 'SUPERSP.BIN', backup / 'SUPERSP.BIN')
    for _, _, _, _, destination in copies:
        if destination.exists():
            folder = backup / 'portraits'
            folder.mkdir(exist_ok=True)
            if not (folder / destination.name).exists():
                shutil.copy2(destination, folder / destination.name)
    (dr / 'SUPERSP.BIN').write_bytes(updated)
    report = {'controls': controls, 'portraits': []}
    previous_report = backup / 'report.json'
    copied_files = {item[4].name for item in copies}
    if previous_report.exists():
        for item in json.loads(previous_report.read_text(encoding='utf-8'))['portraits']:
            if item['file'] not in copied_files:
                report['portraits'].append(item)
    for name, source, target, origin, destination in copies:
        shutil.copy2(origin, destination)
        digest = hashlib.sha256(origin.read_bytes()).hexdigest()
        if hashlib.sha256(destination.read_bytes()).hexdigest() != digest:
            raise RuntimeError('Portrait copy verification failed')
        report['portraits'].append({'name': name, 'ne_id': source, 'dr_id': target,
                                   'file': destination.name, 'sha256': digest})
    manifest = ROOT / 'S2NE' / 'out' / 'dr-before-ne-class-trial' / 'report.json'
    if not (backup / 'class-report.json').exists():
        shutil.copy2(manifest, backup / 'class-report.json')
    data = json.loads(manifest.read_text(encoding='utf-8'))
    data['sha256']['SUPERSP.BIN'] = hashlib.sha256(updated).hexdigest()
    manifest.write_text(json.dumps(data, indent=2), encoding='utf-8')
    (backup / 'report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps(report, ensure_ascii=True, indent=2))


def add_portraits(copies, dr, name, source, target):
    for small in (0, 1):
        filename = f'{(source - 1) * 2 + small}.png'
        origin = ROOT / 'texture' / 'portraits' / filename
        if small and not origin.exists():
            continue
        if not origin.is_file():
            raise RuntimeError(f'Missing NE portrait: {origin}')
        destination = dr / 'texture' / 'portraits' / f'{(target - 1) * 2 + small}.png'
        refinement = ROOT / 'S2NE' / 'out' / 'art-refinement' / 'deployment.json'
        if refinement.exists() and target not in (14, 20):
            protected = json.loads(refinement.read_text(encoding='utf-8'))
            if any(ROOT / item['destination'] == destination for item in protected):
                print(f'Keeping reviewed DR identity redraw: {destination.name}')
                continue
        copies.append((name, source, target, origin, destination))


if __name__ == '__main__':
    main()
