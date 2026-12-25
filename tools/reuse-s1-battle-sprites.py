"""Stage native NE/DR battle sprites on an existing full S1 installation."""
import argparse
from collections import defaultdict
import hashlib
import importlib
import io
import json
from pathlib import Path
import struct

pack = importlib.import_module('pack-s1-resources')
FRAME = struct.Struct('<IHB')
APPEARANCE = struct.Struct('<4H')
FILES = ('SUPERSP.PAL', 'SUPERSP.PRG', 'SUPERSP.DAT')
# DR's public class, not the later same-name personal class.
PUBLIC_DR = {2: 1, 28: 58}
# The NE sword and witch branches are different character types.
DR_ONLY = {3, 24}


def read_json(path):
    return json.loads(path.read_text(encoding='utf-8-sig'))


def kind_names(root):
    data = (root / 'KINDSP.BIN').read_bytes()
    count, = struct.unpack_from('<H', data, 4)
    start, = struct.unpack_from('<I', data, 18)
    if not count or start + 37 * count > len(data):
        raise ValueError(f'Invalid KIND table: {root}')
    return {i + 1: data[pos:pos + 14].split(b'\0', 1)[0].decode('cp950').strip()
            for i, pos in enumerate(range(start, start + 37 * count, 37))}


def by_name(records):
    result = defaultdict(list)
    for ident, name in records.items():
        if name:
            result[name].append(ident)
    return result


def read_sprites(index, images):
    count, = struct.unpack_from('<H', index)
    image_count, = struct.unpack_from('<H', images)
    if len(index) != 2 + 208 * count or len(images) < 2 + FRAME.size * image_count:
        raise ValueError('Invalid sprite group extent')
    frames, sprites = [], []
    for offset, size, shift in FRAME.iter_unpack(images[2:2 + FRAME.size * image_count]):
        if offset < 2 + FRAME.size * image_count or size < 4 or offset + size > len(images):
            raise ValueError('Invalid sprite bitmap extent')
        frames.append((images[offset:offset + size], shift))
    for i in range(count):
        size, start, a, b = APPEARANCE.unpack_from(index, 2 + i * 8)
        row = 2 + 8 * count + 200 * i
        motion = index[row:row + 200]
        if start + size > image_count or (size and max(motion) > size) or (not size and any(motion)):
            raise ValueError(f'Invalid frame references in appearance {i + 1}')
        sprites.append((size, start, a, b, motion))
    return sprites, frames


def combine(original, donor, original_frames, donor_frames):
    size, start, a, b, motion = original
    donor_size, donor_start, _, _, donor_motion = donor
    old, new = (stream.rstrip(b'\0').split(b'\0') for stream in (motion, donor_motion))
    if not donor_size or len(new) < 4 or not all(new[:4]):
        return None
    frames = list(donor_frames[donor_start:donor_start + donor_size])
    fallback, actions, remap = [], [], {}
    for action in range(0, min(len(old), 30), 4):
        present = old[action:action + 4]
        borrowed = new[action:action + 4]
        use_donor = all(not sequence or (i < len(borrowed) and borrowed[i])
                        for i, sequence in enumerate(present))
        if not use_donor:
            fallback.append(action // 4)
        for i, sequence in enumerate(present):
            if sequence and use_donor:
                actions.append(borrowed[i])
                continue
            for local in sequence:
                if local not in remap:
                    frames.append(original_frames[start + local - 1])
                    remap[local] = len(frames)
            if len(frames) > 255:
                return None
            actions.append(bytes(remap[local] for local in sequence))
    stream = b'\0'.join(actions) + b'\0'
    if len(stream) > 200:
        return None
    return (len(frames), a, b, stream.ljust(200, b'\0')), frames, fallback


def write_sprites(sprites, frames):
    index = struct.pack('<H', len(sprites)) + b''.join(APPEARANCE.pack(*row[:4]) for row in sprites)
    index += b''.join(row[4] for row in sprites)
    header, data = bytearray(struct.pack('<H', len(frames))), bytearray()
    base = 2 + FRAME.size * len(frames)
    for frame, shift in frames:
        header.extend(FRAME.pack(base + len(data), len(frame), shift))
        data.extend(frame)
    return index, bytes(header + data)


def read_prg(root, *, rest=False):
    pal = (root / FILES[0]).read_bytes()
    with (root / FILES[1]).open('rb') as stream:
        index = pack.BundleIndex(stream, pal, 2)
        return pal, [[index.entry(domain, i) for i in range(1, 10 if rest else 3)] for domain in range(2)]


def sha(data):
    return hashlib.sha256(data).hexdigest()


def stage(args):
    audit = read_json(args.audit)['tables']
    slots = {int(slot): ident for slot, ident in audit['appearance_to_source_class'].items()}
    classes = {r['source_id']: r['name'] for r in read_json(args.s1_classes)}
    ne, dr = kind_names(args.ne), kind_names(args.dr)
    dr_source = {r['source_id']: r['name'] for r in read_json(args.dr_classes)['records']}
    if any(dr.get(ident) != name for ident, name in dr_source.items()):
        raise ValueError('DR original classes do not match the installed DR IDs')
    names = {'NE': by_name(ne), 'DR': by_name(dr_source)}
    matches = {ident: {edition: lookup.get(name, []) for edition, lookup in names.items()}
               for ident, name in classes.items()}
    pal, original = read_prg(args.s1, rest=True)
    variants = defaultdict(set)
    for roster in audit['stage_rosters'].values():
        for unit in roster:
            variants[unit['class']].add(unit['bank'])
    if any(not variants[slot] for slot in slots):
        raise ValueError('Campaign audit has an appearance with no bank')
    donors = {}
    for edition, path in (('NE', args.ne), ('DR', args.dr)):
        source_pal, groups = read_prg(path)
        if source_pal[:768] != pal[:768]:
            raise ValueError(f'{edition} battle palette differs from S1')
        if groups[0] != groups[1]:
            raise ValueError(f'{edition} sprite bank differs between resource domains')
        donors[edition] = read_sprites(*groups[0])
    if original[0][:2] != original[1][:2]:
        raise ValueError('S1 sprite bank differs between resource domains')
    expected = audit['output_sha256']
    if (sha(original[0][0]) != expected['prg-group-1.bin'] or
            sha((args.s1 / 'KINDSP.BIN').read_bytes()) != expected['KINDSP.BIN']):
        raise ValueError('S1 base installation does not match the campaign audit; use the pre-overlay resources')
    sprites, frames = read_sprites(*original[0][:2])
    result, output_frames = list(sprites), list(frames)
    borrowed, retained = {}, {}
    used_donors = defaultdict(set)
    for slot in sorted(slots, key=lambda slot: ('PMAN' not in variants[slot], slot)):
        ident = slots[slot]
        choices = matches[ident]
        if not any(choices.values()):
            continue
        if ident == 109:
            retained[slot] = 'Two different original DR kings share the name'
            continue
        for edition in ('DR', 'NE'):
            if edition == 'NE' and ident in DR_ONLY:
                continue
            options = choices[edition]
            if edition == 'DR' and ident in PUBLIC_DR:
                options = [PUBLIC_DR[ident]] if PUBLIC_DR[ident] in options else []
            if len(options) != 1 or (edition, options[0]) in used_donors[ident]:
                continue
            donor_id = options[0]
            donor_sprites, donor_frames = donors[edition]
            if donor_id > len(donor_sprites):
                raise ValueError(f'{edition} #{donor_id} does not have a native appearance')
            animation = combine(sprites[slot - 1], donor_sprites[donor_id - 1], frames, donor_frames)
            if animation is None:
                continue
            (count, a, b, motion), replacement, fallback = animation
            result[slot - 1] = (count, len(output_frames), a, b, motion)
            output_frames.extend(replacement)
            used_donors[ident].add((edition, donor_id))
            borrowed[slot] = {'s1_class': ident, 'name': classes[ident], 'bank': sorted(variants[slot]),
                              'edition': edition, 'donor': donor_id, 's1_actions': fallback}
            break
        else:
            retained[slot] = 'No distinct, unambiguous compatible donor for this appearance'
    if not borrowed:
        raise ValueError('No battle sprites were matched')

    groups = write_sprites(result, output_frames)
    if read_sprites(*groups) != (result, output_frames):
        raise ValueError('Round-trip sprite validation failed')
    new_pal = bytearray(pal)
    table = pack.pal_tables(pal)[3]
    images = [pack.native_image(new_pal if domain == 0 else None, table, [*groups, *entries[2:]])
              for domain, entries in enumerate(original)]
    prg = pack.encode_bundle(new_pal, 2, images)
    dat = (args.s1 / FILES[2]).read_bytes()
    with (args.s1 / FILES[2]).open('rb') as stream:
        dat_sizes = pack.BundleIndex(stream, pal, 1).sizes
    if pack.index_spans(pal, 1, dat_sizes) != pack.index_spans(new_pal, 1, dat_sizes):
        raise ValueError('PRG change altered DAT resource directories')
    # DAT has the shared PAL inline; its directory, checksums and payload do not change.
    dat = dat[:pack.HEADER.size] + new_pal + dat[pack.HEADER.size + len(pal):]

    report = {'all': counts(matches, classes), 'campaign': counts(matches, set(slots.values())),
              'campaign_appearance_count': len(slots),
              'borrowed_class_count': len({entry['s1_class'] for entry in borrowed.values()}),
              'borrowed': borrowed, 'retained': retained,
              'matches': {ident: {'name': classes[ident], **choices} for ident, choices in matches.items()
                          if any(choices.values())},
              'sha256': {name: sha(data) for name, data in zip(FILES, (new_pal, prg, dat), strict=True)}}
    args.output.mkdir(parents=True, exist_ok=False)
    for name, data in zip(FILES, (new_pal, prg, dat), strict=True):
        (args.output / name).write_bytes(data)
    (args.output / 'battle-sprite-report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n',
                                                         encoding='utf-8')
    print(json.dumps({**report['all'], 'campaign': report['campaign'], 'borrowed_slots': len(borrowed),
                      'borrowed_classes': report['borrowed_class_count']}, ensure_ascii=False))


def restore(s1, original, audit, output, *, enlarge=False):
    pal, installed = read_prg(s1, rest=True)
    source_pal, source = read_prg(original)
    expected = read_json(audit)['tables']['output_sha256']['prg-group-1.bin']
    if (source_pal[:768] != pal[:768] or source[0] != source[1] or
            sha(source[0][0]) != expected or any(g[0][:2] != source[0][0][:2] for g in installed)):
        raise ValueError('Original S1 battle bank does not match the installed campaign')
    read_sprites(*source[0])
    battle = source[0]
    if enlarge:
        codec = importlib.import_module('export-s1-content')
        battle = [battle[0], pack.scale_battle_frames(battle[1], bytes(range(256)), codec, 5, 4)]
        read_sprites(*battle)
    groups = [battle + entries[2:] for entries in installed]
    new_pal = bytearray(pal)
    table = pack.pal_tables(pal)[3]
    images = [pack.native_image(new_pal if domain == 0 else None, table, entries)
              for domain, entries in enumerate(groups)]
    prg = pack.encode_bundle(new_pal, 2, images)
    dat = (s1 / FILES[2]).read_bytes()
    dat_index = pack.BundleIndex(io.BytesIO(dat), pal, 1)
    start = pack.HEADER.size
    restored_dat = dat[:start] + new_pal + dat[start + len(pal):]
    if pack.BundleIndex(io.BytesIO(restored_dat), new_pal, 1).mappings != dat_index.mappings:
        raise ValueError('PRG change altered DAT resource directories')
    index = pack.BundleIndex(io.BytesIO(prg), new_pal, 2)
    if [[index.entry(domain, i) for i in range(1, 10)] for domain in range(2)] != groups:
        raise ValueError('Restored PRG groups failed round-trip validation')
    output.mkdir(parents=True, exist_ok=False)
    for name, data in zip(FILES, (new_pal, prg, restored_dat), strict=True):
        (output / name).write_bytes(data)


def counts(matches, ids):
    pairs = [(bool(matches[i]['NE']), bool(matches[i]['DR'])) for i in ids]
    return {'classes': len(pairs), 'ne': sum(n for n, _ in pairs), 'dr': sum(d for _, d in pairs),
            'both': sum(n and d for n, d in pairs), 'union': sum(n or d for n, d in pairs)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('s1', 'audit', 'output'):
        parser.add_argument('--' + key, type=Path, required=True)
    for key in ('ne', 'dr', 's1-classes', 'dr-classes'):
        parser.add_argument('--' + key, type=Path)
    parser.add_argument('--restore-from', type=Path, help='Full S1 campaign build with original battle sprites')
    parser.add_argument('--enlarge', action='store_true', help='Increase original S1 battle frames by 25%%')
    args = parser.parse_args()
    if args.enlarge and not args.restore_from:
        parser.error('--enlarge requires --restore-from')
    if args.restore_from:
        restore(args.s1, args.restore_from, args.audit, args.output, enlarge=args.enlarge)
    else:
        if any(getattr(args, name) is None for name in ('ne', 'dr', 's1_classes', 'dr_classes')):
            parser.error('sprite reuse requires --ne, --dr, --s1-classes and --dr-classes')
        stage(args)


if __name__ == '__main__':
    main()
