"""Add S1 promotion data without replacing installed battle art or stage files."""
import argparse
import importlib
import json
from pathlib import Path
import struct

pack = importlib.import_module('pack-s1-resources')
tables = importlib.import_module('build-s1-first-battle-tables')


def load(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def replace_pal(bundle, old, new):
    start = pack.HEADER.size
    if bundle[start:start + len(old)] != old:
        raise ValueError('Archive does not contain the matching old palette')
    return bundle[:start] + new + bundle[start + len(old):]


def resources(root, catalogue, owners, *, movement=None, kinds=None):
    old = (root / 'SUPERSP.PAL').read_bytes()
    pal = bytearray(old)
    if kinds is None:
        kinds = (root / 'KINDSP.BIN').read_bytes()
    count, = struct.unpack_from('<H', kinds, 4)
    binary = tables.install_growth((root / 'SUPERSP.BIN').read_bytes(), pal, catalogue, owners, count)
    files = {'SUPERSP.BIN': binary, 'KINDSP.BIN': kinds}
    if movement is None:
        files['SUPERSP.DAT'] = replace_pal((root / 'SUPERSP.DAT').read_bytes(), old, pal)
    else:
        with (root / 'SUPERSP.DAT').open('rb') as stream:
            dat = pack.BundleIndex(stream, old, 1)
            images = []
            for domain, table in enumerate(pack.pal_tables(old)[i] for i in (2, 4)):
                entries = [dat.entry(domain, i) for i in range(1, len(dat.mappings[domain]) + 1)]
                if len(entries[5]) != len(movement):
                    raise ValueError('S1 movement extent does not match the class count')
                entries[5] = movement
                images.append(pack.native_image(pal, table, entries))
        files['SUPERSP.DAT'] = pack.encode_bundle(pal, 1, images)
    files['SUPERSP.PRG'] = replace_pal((root / 'SUPERSP.PRG').read_bytes(), old, pal)
    files['SUPERSP.PAL'] = pal
    return files


def stage_returns(root, catalogue, chains, roster, output):
    _, original = tables.promotion_slots(catalogue, chains, roster, return_to_base=False)
    _, updated = tables.promotion_slots(catalogue, chains, roster)
    kinds = bytearray((root / 'KINDSP.BIN').read_bytes())
    start, count = struct.unpack_from('<IH', kinds)
    records, class_count = struct.unpack_from('<IH', kinds, 18)
    if start != 34 or records != start + count * 8 or records + count * tables.KIND_SIZE > len(kinds) or count != class_count:
        raise ValueError('Unexpected installed S1 class table layout')
    if max((*updated, *(target for targets in updated.values() for target in targets))) > count:
        raise ValueError('Installed S1 class table lacks promotion slots')
    for slot in range(1, count + 1):
        pos = start + (slot - 1) * 8
        old = bytes(original.get(slot, ())).ljust(8, b'\0')
        new = bytes(updated.get(slot, ())).ljust(8, b'\0')
        if kinds[pos:pos + 8] not in (old, new):
            raise ValueError(f'Installed S1 promotion branch does not match at slot {slot}')
        kinds[pos:pos + 8] = new
    output.mkdir(parents=True, exist_ok=False)
    (output / 'KINDSP.BIN').write_bytes(kinds)
    print(f'Staged {len(updated) - len(original)} terminal-to-base branches')


def stage(root, source, audit, output, return_only=False):
    audit = load(audit)['tables']
    catalogue = {row['source_id']: row for row in load(source / 'source-classes.json')}
    chains = load(source / 'source-class-chains.json')['promotions']
    roster = {int(slot): ident for slot, ident in audit['appearance_to_source_class'].items()}
    if return_only or 'promotion_targets' in audit:
        return stage_returns(root, catalogue, chains, roster, output)
    owners, branches = tables.promotion_slots(catalogue, chains, roster)
    current = (root / 'KINDSP.BIN').read_bytes()
    if tables.digest(current) != audit['output_sha256']['KINDSP.BIN']:
        raise ValueError('Installed KINDSP must match the input campaign audit')
    count, = struct.unpack_from('<H', current, 4)
    classes = {ident: bytes(row['source_record']) for ident, row in catalogue.items()}
    actions, _ = tables.campaign_action_rows(load(source / 'source-actions.json'), set(owners.values()))
    width = len(audit['matchup']['source_categories'])
    kinds = tables.kind_table(classes, owners, actions, bytes(width ** 2), width,
                             appearance_count=count, campaign=True, promotions=branches)
    movement = tables.terrain_table((source / 's1-movement-table.bin').read_bytes(),
                                    load(source / 'source-terrain.json'), owners, appearance_count=count)
    files = resources(root, catalogue, owners, movement=movement, kinds=kinds)
    output.mkdir(parents=True, exist_ok=False)
    for name, data in files.items():
        (output / name).write_bytes(data)
    print(f'Staged {len(branches)} appearance branches and {len(owners) - len(roster)} new class slots')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('root', 'source', 'audit', 'output'):
        parser.add_argument(name, type=Path)
    parser.add_argument('--return-only', action='store_true', help='Only update an installed promotion-ready KINDSP.BIN')
    stage(**vars(parser.parse_args()))
