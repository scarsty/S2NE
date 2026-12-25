"""Build and preview S1 battle replacements and selected refinements of the original artwork."""
import argparse
from functools import cache
from itertools import groupby
import csv
import html
import importlib
import io
import json
from pathlib import Path
import re
import struct

sprites = importlib.import_module('reuse-s1-battle-sprites')
images = importlib.import_module('export-resource-images')
pack = sprites.pack
BATTLE_TO_S1 = (1, 3, 0, 2)
DIRECTIONS = ('左下', '右下', '右上', '左上')
RED = (57, 58, 59, 60, 61, 62)
TEAL = tuple(range(178, 186))
EARTH = tuple(range(206, 214))
ROBE = (106, 107, 108, 143, 58, 59)
GUARD_ARMOR = tuple(range(46, 57))

# Palette ramps from the shared battle palette; do not remap outlines, skin, shadow or cycle slots.
COLORS = {
    44: ('青绿幼龙', TEAL, (199, 200, 201, 202, 203, 204, 205, 206)),
    46: ('赤红火龙', TEAL, (73, 57, 58, 59, 60, 61, 62, 63)),
    47: ('暗红巨火龙', TEAL, (139, 140, 141, 142, 57, 58, 59, 60)),
    48: ('淡蓝冰龙', EARTH, (246, 247, 248, 249, 250, 251, 252, 253)),
    49: ('深蓝巨冰龙', EARTH, (165, 164, 160, 163, 161, 170, 162, 172)),
    62: ('赤褐沙盗装', tuple(range(106, 112)), (138, 139, 140, 142, 144, 146)),
    64: ('赭红毒蝎', tuple(range(45, 53)), (128, 129, 130, 131, 132, 133, 134, 135)),
    65: ('岩土褐', tuple(range(243, 254)), tuple(range(126, 137))),
    66: ('紫灰蜘蛛', tuple(range(243, 252)), (156, 155, 154, 153, 160, 163, 161, 170, 172)),
    70: ('花岗岩灰', tuple(range(243, 254)), (234, 234, 235, 236, 237, 238, 239, 240, 241, 242, 242)),
    77: ('炭灰黑龙', TEAL, (234, 235, 236, 237, 238, 239, 240, 241)),
    83: ('铜鳞巴蛇', tuple(range(195, 200)), (109, 111, 113, 115, 117)),
    84: ('靛蓝相柳', tuple(range(210, 221)), (165, 166, 167, 168, 169, 170, 171, 172, 173, 174, 175)),
    85: ('紫鳞九头龙', TEAL, (156, 155, 154, 153, 35, 160, 163, 172)),
    89: ('金棕法袍', ROBE, (109, 110, 111, 112, 114, 116)),
    90: ('青绿法袍', ROBE, (195, 196, 197, 198, 199, 201)),
    91: ('青蓝法袍', ROBE, (178, 179, 180, 181, 183, 185)),
    92: ('橙红法袍', ROBE, (73, 74, 75, 76, 69, 71)),
    93: ('土褐法袍', ROBE, (106, 107, 108, 129, 130, 131)),
    96: ('苔绿巨龟', tuple(range(243, 250)), (205, 206, 207, 208, 209, 210, 211)),
    97: ('低饱和蓝灰服饰', RED, (246, 247, 248, 249, 250, 251)),
}
ENEMY_GUARD = ('深灰帝国军甲', GUARD_ARMOR, tuple(range(234, 245)))


ORIGINAL_ART = {
    53: (53, '狼族士兵：褐色皮具与暖色护甲', ((range(105, 116), (50, 33, 20)),)),
    54: (54, '狼战士：金褐护甲', ((range(194, 203), (55, 44, 18)),)),
    55: (55, '狼嚎战士：青铜绿护甲', ((range(64, 73), (17, 50, 39)),)),
    136: (61, '黏怪：黄绿暗部与亮绿胶质', ((range(83, 95), (21, 58, 17)),)),
    137: (62, '沙盗骑兵：绿色衣甲与沙褐皮具', ((range(83, 88), (22, 46, 22)),
                                             (range(105, 116), (55, 37, 17)))),
    155: (80, '大风：朱红羽翼', ((range(210, 219), (62, 21, 14)),)),
    158: (83, '巴蛇：橙褐头部和苔绿蛇身', ((range(116, 120), (60, 31, 11)),
                                             (range(89, 95), (30, 51, 17)))),
    160: (85, '九头龙：翠绿鳞片与青色高光', ((range(83, 95), (19, 51, 22)),
                                             (range(64, 69), (35, 59, 52)))),
}


def refined_palette(source, target, ramps):
    mapping = bytearray(pack.palette_remap(source, target))
    colors = list(struct.iter_unpack('3B', target))
    candidates = (1, 2, *range(32, 256))
    for indices, tone in ramps:
        for index in indices:
            original = source[index * 3:index * 3 + 3]
            light = max(original) / max(tone)
            rgb = tuple(round(old * 0.55 + value * light * 0.45) for old, value in zip(original, tone))
            mapping[index] = min(candidates, key=lambda i: sum((a - b) ** 2 for a, b in zip(rgb, colors[i])))
    return bytes(mapping)


def refine_original_slot(slot, base, base_frames, source_palette, palette, similar):
    _, _, ramps = ORIGINAL_ART[slot]
    size, start, _, _, motion = base
    remap = refined_palette(source_palette, palette, ramps)
    codec = importlib.import_module('export-s1-content')
    frames = []
    for frame, shift in base_frames[start:start + size]:
        if shift:
            raise ValueError(f'Unexpected displacement in original S1 slot {slot}')
        _, _, pixels = images.decode(frame, source_palette, unit=True, return_indices=True)
        tile = pack.enhance_map_tile(frame[:4] + pixels, remap, similar)
        encoded = bytearray(tile[:4])
        for color, run in groupby(tile[4:]):
            length = sum(1 for _ in run)
            while length:
                chunk = min(127, length)
                encoded.extend((chunk, color))
                length -= chunk
        codec.validate_battle_frame(encoded, f'S1 refined slot {slot}')
        frames.append((bytes(encoded), shift))
    return frames, motion


def sequences(row):
    return row[4].rstrip(b'\0').split(b'\0')


def sequence(actions, group, direction):
    pos = group * 4 + direction
    return actions[pos] if pos < len(actions) else b''


def native_motion(original, donor, *, ranged):
    result = [b''] * 12
    substitutions = set()
    for direction, s1_direction in enumerate(BATTLE_TO_S1):
        for group, source_group, proposed in ((0, 0, 0), (1, 0, 1), (2, 1, 2)):
            index = group * 4 + s1_direction
            source = sequence(original, source_group, s1_direction)
            if not source and group != 1:
                continue
            chosen = sequence(donor, proposed, direction)
            if not chosen:
                chosen = sequence(donor, 2, direction)
                substitutions.add(group)
            if not chosen:
                raise ValueError(f'Missing native donor attack for facing {direction}')
            if group == 2 and ranged:
                substitutions.add(group)
            if not source:
                source = next(x for x in original[group * 4:group * 4 + 4] if x)
            # Select/repeat existing frames without changing the duration of an existing S1 sequence.
            count = len(source)
            result[index] = bytes(chosen[i * (len(chosen) - 1) // max(1, count - 1)] for i in range(count))
    motion = b'\0'.join(result) + b'\0'
    if len(motion) > 200 or len(result) > 30:
        raise ValueError('Action sequences exceed S1 animation limits')
    return motion.ljust(200, b'\0'), sorted(substitutions)


def recolor(frame, lookup):
    output = bytearray(frame)
    pos = 4
    while pos < len(output):
        op = output[pos]
        pos += 1
        count = op & 127 if op & 128 else int(op != 0)
        output[pos:pos + count] = output[pos:pos + count].translate(lookup)
        pos += count
    return bytes(output)


def variant(slot, ident):
    spec = ENEMY_GUARD if slot == 76 else COLORS.get(ident)
    if spec is None:
        return '原配色', bytes(range(256))
    label, source, target = spec
    if len(source) != len(target) or min(*source, *target) < 34:
        raise ValueError(f'Invalid color ramp for {slot}')
    return label, bytes(dict(zip(source, target, strict=True)).get(i, i) for i in range(256))


def write_preview(directory, filename, pairs, palette):
    decoded = [(*images.decode(frame, palette, unit=True), struct.unpack('b', bytes([shift]))[0])
               for frame, shift in pairs]
    left = min(-(w // 2) + dx for w, h, rgba, dx in decoded)
    right = max(-(w // 2) + dx + w for w, h, rgba, dx in decoded)
    height = max(h for w, h, rgba, dx in decoded)
    width = right - left
    labels = ('S1 原形象', '实际替换版')
    result = []
    for i, (w, h, rgba, dx) in enumerate(decoded):
        pixels = bytearray(width * height * 4)
        for y in range(h):
            start = ((height - h + y) * width - w // 2 + dx - left) * 4
            pixels[start:start + w * 4] = rgba[y * w * 4:(y + 1) * w * 4]
        suffix = f'{filename}-{i}.png'
        (directory / suffix).write_bytes(images.png(width, height, pixels))
        result.append(f'<img src="comparison/{suffix}" width="{width}" height="{height}" loading="lazy" alt="{labels[i]}">')
    return ''.join(result)


def preview_report(plan, directory, rows, original, original_frames, result, output_frames, palette, refined):
    source = plan.read_text(encoding='utf-8')
    names = {}
    for row in rows:
        ident = row['s1_class_id']
        if ident not in names or (names[ident][0] == '闲置' and row['scope'] != '闲置'):
            names[ident] = (row['scope'], int(row['s1_slot']))
    anchor = '<h1>S1 战场形象全量替换方案</h1>'
    header = '''<style>.pair{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:4px;align-items:end;text-align:center}.pair img{display:block;margin:auto;max-width:100%;height:auto;image-rendering:pixelated;background:#ebeff3}.faces{display:grid;gap:.5rem}.faces summary{cursor:pointer}.faces .pair{margin:.25rem 0}.key{display:flex;justify-content:space-around;font-size:.8em}</style>
<h1>S1 战场形象全量对照</h1><p>普通行直接显示右下朝向；可展开同一槽的其余三个方向。每对左为 S1 实际原帧，右为打包后的实际替换帧；两端使用同尺寸画布、同脚底锚点、不镜像。职业总表取一个代表槽，下方逐槽表保留所有阵营变体。</p>
<p><strong>只用已有动作，不补画。</strong> 主角沿用白志超剑系；作家改蓝灰衣色，不重画成便装。九头龙仍是单首龙底稿，冰龙仍是地龙底稿，其他形体近似以右图为准，不再承诺重绘。两域共 172 个槽，换色和动画处理以<a href="battle-sprite-report.json">实际构建报告</a>为准。特殊组若借用同一人物的普通动作，在报告中按槽标记。</p>'''
    if refined:
        header = header.replace('九头龙仍是单首龙底稿，冰龙仍是地龙底稿，其他形体近似以右图为准，不再承诺重绘。',
                                '八个指定关卡槽改用边缘精修及调色后的 S1 原始帧，包含原版多首九头龙。冰龙仍是地龙底稿。')
    if source.count(anchor) != 1:
        raise ValueError('Unexpected comparison template')
    source = source.replace(anchor, header)
    source = re.sub(r'<p><strong>状态：方案，未替换安装资源。</strong>.*?</p>', '', source, count=1)
    source = re.sub(r'<h2>执行和验收</h2><ol>.*?</ol>', '', source, count=1, flags=re.S)
    source = source.replace('优先保留同一人物的身形与发型，通过服装、护具和武器区分各阶，不逐阶强制换色。',
                            '作家和侠客共用劍手底稿，以衣色区分，其余各阶保留供体已有服装与动作。')
    source = source.replace('<th>处理级别</th><th>供体附加组</th><th>视觉与验收要求</th>', '<th>原版 / 替换版</th><th>实际处理</th>')
    source = source.replace('<th>S1 原组</th>', '<th>S1 原组</th><th>原版 / 替换版</th>')
    source = source.replace('s1-visual-slots.csv', html.escape(plan.with_name('s1-visual-slots.csv').resolve().as_uri()))
    source = re.sub('href="(../../../class-catalog/[^\"]+)"',
                    lambda m: 'href="' + html.escape((plan.parent / m[1]).resolve().as_uri()) + '"', source)
    assets = directory / 'comparison'
    assets.mkdir()
    for row in rows:
        slot = int(row['s1_slot'])
        ident = int(row['s1_class_id'])
        before, after = original[slot - 1], result[slot - 1]
        previews = {}
        for facing in (1, 0, 2, 3):
            direction = BATTLE_TO_S1[facing]
            pairs = [(frames[entry[1] + sequences(entry)[direction][0] - 1])
                     for entry, frames in ((before, original_frames), (after, output_frames))]
            previews[facing] = f'<div class="pair" role="group" aria-label="{DIRECTIONS[facing]}">{write_preview(assets, f"{slot}-{facing}", pairs, palette)}</div>'
        content = '<div class="faces"><div class="key"><span>S1 原形象</span><span>替换版</span></div>' + previews[1]
        content += '<details><summary>右下 · 展开其它三向</summary>' + ''.join(
            f'<small>{DIRECTIONS[d]}</small>{previews[d]}' for d in (0, 2, 3)) + '</details></div>'
        pattern = fr'(<tr><td>{slot}</td><td>.*?</td><td><a href="#class-{ident}">.*?</a></td><td>.*?</td><td>.*?</td>)</tr>'
        source, count = re.subn(pattern, lambda m: f'{m[1]}<td>{content}</td></tr>', source, count=1)
        if count != 1:
            raise ValueError(f'Missing HTML slot {slot}')
        if refined and slot in ORIGINAL_ART:
            pattern = fr'(<tr><td>{slot}</td><td>.*?</td><td><a href="#class-{ident}">.*?</a></td>)<td>.*?</td>'
            source = re.sub(pattern, r'\1<td>S1 原帧精修</td>', source, count=1)
        if names[row['s1_class_id']][1] == slot:
            pattern = fr'(<tr id="class-{ident}"><td>.*?</td><td>.*?</td>).*?</tr>'
            label = variant(slot, ident)[0]
            if refined and slot in ORIGINAL_ART:
                pattern = fr'(<tr id="class-{ident}"><td>.*?</td>)<td>.*?</td>.*?</tr>'
                source = re.sub(pattern, lambda m: f'{m[1]}<td>S1 原帧精修</td><td>{content}</td><td>{ORIGINAL_ART[slot][1]}</td></tr>', source, count=1)
                continue
            if row['requires_redraw'] == '1' and ident != 97:
                label += '；沿用近似轮廓，不补画'
            source, count = re.subn(pattern, lambda m: f'{m[1]}<td>{content}</td><td>{label}</td></tr>', source, count=1)
            if count != 1:
                raise ValueError(f'Missing HTML class {ident}')
    (directory / 'index.html').write_text(source, encoding='utf-8')


def stage(args):
    with args.plan.with_name('s1-visual-slots.csv').open(encoding='utf-8-sig', newline='') as stream:
        rows = list(csv.DictReader(stream))
    palette, groups = sprites.read_prg(args.s1, rest=True)
    if groups[0][:2] != groups[1][:2]:
        raise ValueError('S1 battle banks differ between domains')
    base, base_frames = sprites.read_sprites(*groups[0][:2])
    if ([int(row['s1_slot']) for row in rows] != list(range(1, len(base) + 1)) or len(base) != 172 or
            {int(row['s1_class_id']) for row in rows} != set(range(1, 110))):
        raise ValueError('Expected all 172 slots and all 109 S1 classes')
    donors = {}
    for edition, path in (('NE', args.ne), ('DR', args.dr)):
        pal, bank = sprites.read_prg(path)
        if palette[:768] != pal[:768] or bank[0] != bank[1]:
            raise ValueError(f'{edition} base battle palettes or domains disagree')
        donors[edition] = (*sprites.read_sprites(*bank[0]), sprites.kind_names(path))

    @cache
    def borrow(edition, donor_id, lookup):
        donor_rows, frames, _ = donors[edition]
        count, start, _, _, motion = donor_rows[donor_id - 1]
        ready = [(recolor(frame, lookup), shift) for frame, shift in frames[start:start + count]]
        if lookup != bytes(range(256)) and ready == frames[start:start + count]:
            raise ValueError(f'{edition} #{donor_id}: configured ramp does not affect any pixels')
        return ready, motion

    result, frames, report = [], [], []
    base_offsets = {}
    if args.refine_original:
        source_palette, original_groups, _ = pack.read_export(args.refine_original)
        source_rows, source_frames = sprites.read_sprites(*original_groups[:2])
        similar = pack.map_color_similarity(palette[:768])
    for row, original in zip(rows, base, strict=True):
        slot, ident, donor_id = (int(row[k]) for k in ('s1_slot', 's1_class_id', 'donor_id'))
        if args.refine_original and slot in ORIGINAL_ART:
            expected_class, label, _ = ORIGINAL_ART[slot]
            source_row = source_rows[slot - 1]
            if ident != expected_class or row['scope'] != '关卡' or source_row[2:] != original[2:]:
                raise ValueError(f'S1 original slot {slot} does not match the expected class or motions')
            refined, motion = refine_original_slot(slot, source_row, source_frames, source_palette, palette[:768], similar)
            result.append((len(refined), len(frames), original[2], original[3], motion))
            frames.extend(refined)
            report.append({'slot': slot, 'class': ident, 'donor': 'S1 原帧精修', 'color': label,
                           'shape_approximation': False, 'groups_using_native_basic_attack': []})
            continue
        edition = row['donor_edition']
        if donor_id > {'NE': 136, 'DR': 162}[edition] or donors[edition][2][donor_id] != row['donor_name']:
            raise ValueError(f'Invalid donor for slot {slot}')
        label, lookup = variant(slot, ident)
        donor_frames, motion = borrow(edition, donor_id, lookup)
        key = edition, donor_id, lookup
        if key not in base_offsets:
            base_offsets[key] = len(frames)
            frames.extend(donor_frames)
        source = sequences(original)
        donor_motion = motion.rstrip(b'\0').split(b'\0')
        motion, substitutions = native_motion(source, donor_motion, ranged=ident in {8, 9, 10, 11, 12, 68})
        result.append((len(donor_frames), base_offsets[key], original[2], original[3], motion))
        report.append({'slot': slot, 'class': ident, 'donor': f'{edition} {donor_id}', 'color': label,
                       'shape_approximation': row['requires_redraw'] == '1' and ident != 97,
                       'groups_using_native_basic_attack': substitutions})

    rebuilt = sprites.write_sprites(result, frames)
    if sprites.read_sprites(*rebuilt) != (result, frames):
        raise ValueError('Rebuilt battle banks failed round-trip validation')
    pal = bytearray(palette)
    table = pack.pal_tables(palette)[3]
    contents = [[*rebuilt, *domain[2:]] for domain in groups]
    native = [pack.native_image(pal if i == 0 else None, table, data) for i, data in enumerate(contents)]
    prg = pack.encode_bundle(pal, 2, native)
    index = pack.BundleIndex(io.BytesIO(prg), pal, 2)
    if [[index.entry(domain, j) for j in range(1, 10)] for domain in range(2)] != contents:
        raise ValueError('PRG domains failed round-trip validation')
    dat = (args.s1 / 'SUPERSP.DAT').read_bytes()
    start = pack.HEADER.size
    new_dat = dat[:start] + pal + dat[start + len(pal):]
    if pack.BundleIndex(io.BytesIO(dat), palette, 1).mappings != pack.BundleIndex(io.BytesIO(new_dat), pal, 1).mappings:
        raise ValueError('PRG changed DAT resource directories')
    args.output.mkdir(parents=True, exist_ok=False)
    for name, data in zip(sprites.FILES, (pal, prg, new_dat), strict=True):
        (args.output / name).write_bytes(data)
    preview_report(args.plan, args.output, rows, base, base_frames, result, frames, palette, args.refine_original)
    (args.output / 'battle-sprite-report.json').write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print(f'{len(result)} slots, {sum(r["color"] != "原配色" for r in report)} recolored, '
          f'{sum(bool(r["groups_using_native_basic_attack"]) for r in report)} native attack substitutions')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('s1', 'ne', 'dr', 'plan', 'output'):
        parser.add_argument('--' + name, required=True, type=Path)
    parser.add_argument('--refine-original', type=Path, metavar='S1_EXPORT',
                        help='Restore and refine the original four-facing art for eight campaign slots')
    stage(parser.parse_args())


if __name__ == '__main__':
    main()
