"""Rebuild S1 runtime resources cleanly from the 12/13 refined-eight baseline + V2 recruitable mapping.

Design principles:
- Preserve all original 1..172 class slots (male trees, NPCs, refined original-art monsters) without overwriting male classes into female ones.
- Append 24 dedicated slots (173..196, total 196 <= 255) for female lines (Judy, Xueer, Wushuang/Lianqiaoyi, Hankaidi),
  Daiweila's hawk line, and Kanpeite's human-like Berserker line.
- All 196 visual slots use the unified 3/4-group layout:
    group 0 = standing idle (1 frame per facing)
    group 1 = walking
    group 2 = physical attack
    group 3 = spell/special (when present)
"""
import argparse
import csv
import importlib
import io
import json
import shutil
import struct
from pathlib import Path

sprites = importlib.import_module("reuse-s1-battle-sprites")
vplan = importlib.import_module("stage-s1-visual-plan")
pack = sprites.pack

BATTLE_TO_S1 = (1, 3, 0, 2)
KIND_SIZE = 37

# All 8 refined original-art slots preserved intact from s1-visual-refined-eight (53/54/55 wolves + 136/137/155/158/160 monsters).
PRESERVED_ORIGINAL_ART_SLOTS = {53, 54, 55, 136, 137, 155, 158, 160}

# Minimal visual fixes on existing 1..172 slots:
# - Ensure male Monk slots 18 (player male tree) and 93 (enemy) use DR #19 male Monk instead of CSV's DR #46 Nun.
# - Protagonist exclusive slot 63 (Mengqi) uses NE #81 Swordsman original palette.
VISUAL_OVERRIDES = {
    18: ("DR", 19, True),
    93: ("DR", 19, True),
    63: ("NE", 81, False),
}

# 24 dedicated new slots appended after 172 (total 196 <= 255).
# (new_slot, base_s1_slot, big5_name, donor_edition, donor_id, has_cast_group)
NEW_SLOTS = [
    # 茱笛：女版弓箭线 (173..177)
    (173, 8,  "獵人",     "DR", 38, False),
    (174, 9,  "弓箭手",   "DR", 39, False),
    (175, 10, "神箭手",   "DR", 40, False),
    (176, 11, "弩手",     "DR", 41, False),
    (177, 12, "連弩手",   "DR", 42, False),
    # 雪儿：女版神官线 (178..182)
    (178, 18, "修女",     "DR", 46, True),
    (179, 19, "聖徒",     "DR", 47, True),
    (180, 20, "女祭司",   "DR", 48, True),
    (181, 21, "女主教",   "DR", 49, True),
    (182, 22, "女神官",   "DR", 50, True),
    # 无双 / 莲乔伊：女版魔法线 + 魔剑支 (183..189)
    (183, 25, "魔女",     "DR", 56, True),
    (184, 26, "魔術師",   "DR", 57, True),
    (185, 28, "法師",     "DR", 58, True),
    (186, 29, "大法師",   "DR", 59, True),
    (187, 29, "魔法導師", "DR", 60, True),
    (188, 30, "魔導士",   "DR", 61, True),
    (189, 31, "魔劍使",   "DR", 62, True),
    # 韩凯蒂：女版飞马线 (190..191)
    (190, 35, "飛馬騎士", "DR", 66, False),
    (191, 36, "聖龍騎士", "DR", 67, False),
    # 戴薇拉：鹰族线 (192..194)
    (192, 51, "鷹戰士",   "DR", 84, False),
    (193, 52, "飛鷹戰士", "DR", 85, True),
    (194, 52, "遨翔者",   "DR", 86, False),
    # 坎培特：狂战线（走像人的路线，不覆盖原 53..55 狼人线）(195..196)
    (195, 54, "狂戰士",   "NE", 10, False),
    (196, 55, "嗜血戰士", "NE", 22, False),
]

# Name updates only on Mengqi's protagonist-exclusive slots 63..69 (existing 1..62 untouched!).
NAME_OVERRIDES = {
    63: "劍手",
    65: "劍客",
    66: "魔法劍士",
    67: "靈劍使",
    68: "霸皇劍士",
    69: "劍宗",
}

# Promotion branches for Mengqi's exclusive line (63..69) and the 24 new slots (173..196).
# All original 1..62 male/common promotion trees stay completely untouched!
PROMOTION_OVERRIDES = {
    # 孟祈主角剑宗线 (NE 81->82/83->84/85->86)
    63:  (66, 65),
    65:  (67, 68),
    66:  (67, 68),
    67:  (69,),
    68:  (69,),
    69:  (63,),
    # 茱笛女弓箭线
    173: (174,),
    174: (175,),
    175: (176,),
    176: (177,),
    177: (173,),
    # 雪儿女神官线
    178: (179,),
    179: (180, 23),
    180: (181,),
    181: (182,),
    182: (178,),
    # 无双/莲乔伊女魔法线
    183: (184,),
    184: (185, 188),
    185: (186,),
    186: (187,),
    187: (183,),
    188: (189,),
    189: (183,),
    # 韩凯蒂女飞马线
    190: (191,),
    191: (190,),
    # 戴薇拉鹰族线
    192: (193,),
    193: (194,),
    194: (192,),
    # 坎培特狂战线
    195: (196,),
    196: (195,),
}

# Per-role class remapping in stage-*.json unit records (role_id, old_class) -> new_class.
ROLE_CLASS_REMAP = {
    # 杨铁/克来恩/史莱德/欧兹: S1 #1士兵 -> slot 2 戰士 (DR#1，保持走男树)
    (2, 1): 2,
    (4, 1): 2,
    (5, 1): 2,
    (6, 1): 2,
    # 雪儿: 全部映射到女版神官线 178..182
    (7, 18): 178,
    (7, 19): 179,
    (7, 20): 180,
    (7, 21): 181,
    (7, 22): 182,
    # 茱笛: 全部映射到女版弓箭线 173..177
    (8, 8):  173,
    (8, 9):  174,
    (8, 10): 175,
    (8, 11): 176,
    (8, 12): 177,
    # 无双 (role 9) & 莲乔伊 (role 13): 全部映射到女版魔法线 183..189
    (9, 25):  183, (9, 26):  184, (9, 27):  185, (9, 28):  185, (9, 29):  186, (9, 30):  188, (9, 31):  189,
    (13, 25): 183, (13, 26): 184, (13, 27): 185, (13, 28): 185, (13, 29): 186, (13, 30): 188, (13, 31): 189,
    # 戴薇拉: 映射到独立鹰族线 192..194
    (14, 50): 192,
    (14, 51): 192,
    (14, 52): 193,
    # 坎培特: 映射到独立狂战线 195..196
    (15, 54): 195,
    (15, 55): 196,
    # 韩凯蒂: 映射到独立女版飞马线 190..191
    (18, 35): 190,
    (18, 36): 191,
}


# Exact NE skill training masks (byte +35 = magic/divine/dark/summon, byte +36 = martial/sword)
# aligned strictly to ne/KINDSP.BIN bit definitions so S1 classes learn real NE sword, magic, divine & martial skills.
NE_SKILL_OVERRIDES = {
    # 剑士线 (NE 剑法: 0x02 初阶剑法, 0x06 双剑法)
    3: (0x00, 0x02), 4: (0x00, 0x02), 5: (0x00, 0x06), 6: (0x00, 0x06), 7: (0x00, 0x06),
    # 格斗线 (NE 内劲/武术: 0x01)
    39: (0x00, 0x01), 40: (0x00, 0x03), 41: (0x00, 0x01), 42: (0x00, 0x01), 43: (0x00, 0x01),
    # 男神官线 (NE 神术: bit0/5/6)
    18: (0x01, 0x00), 19: (0x41, 0x00), 20: (0x41, 0x00), 21: (0x61, 0x00), 22: (0x61, 0x00),
    23: (0x0A, 0x00), 24: (0xCE, 0x00),
    # 男/通用魔法线 (NE 魔法: bit1/2/3/4/5/7)
    25: (0x04, 0x00), 26: (0x14, 0x00), 27: (0x04, 0x00), 28: (0x2C, 0x00), 29: (0xAE, 0x00),
    30: (0x0C, 0x00), 31: (0x08, 0x02),
    # 黑骑士/龙
    37: (0x02, 0x00), 38: (0x02, 0x00),
    45: (0x0D, 0x00), 46: (0x0D, 0x00), 47: (0x0D, 0x00), 48: (0x0D, 0x00), 49: (0x0D, 0x00),
    # 茱笛女弓箭线 (终阶连弩手含 NE#60 0x01)
    177: (0x01, 0x00),
    # 雪儿女神官线 (NE 修女/圣徒/祈导师/圣女/女神官含召唤)
    178: (0x01, 0x00), 179: (0x41, 0x00), 180: (0x61, 0x00), 181: (0x61, 0x00), 182: (0xE9, 0x00),
    # 无双/莲乔伊女魔法线 (NE 魔女/魔术师/法师/大法师/魔法导师 + 魔剑支)
    183: (0x06, 0x00), 184: (0x14, 0x00), 185: (0x2C, 0x00), 186: (0xAE, 0x00), 187: (0xBF, 0x00),
    188: (0x0C, 0x00), 189: (0x08, 0x02),
}


def encode_big5_name(text: str, width: int = 12) -> bytes:
    raw = text.encode("big5")
    if len(raw) > width:
        raise ValueError(f"Big5 name too long ({len(raw)} > {width}): {text}")
    return raw.ljust(width, b"\0")


def build_three_group_motion_from_donor(donor_motion_bytes: bytes, has_cast: bool) -> bytes:
    """Map NE/DR donor sequences into S1-facing 3/4-group layout: 0=idle, 1=walk, 2=attack, [3=cast]."""
    donor = donor_motion_bytes.rstrip(b"\0").split(b"\0")

    def seq(group: int, direction: int) -> bytes:
        idx = group * 4 + direction
        return donor[idx] if idx < len(donor) else b""

    groups = 4 if has_cast else 3
    result = [b""] * (groups * 4)
    for battle_dir, s1_dir in enumerate(BATTLE_TO_S1):
        walk = seq(1, battle_dir) or seq(0, battle_dir)
        idle = seq(0, battle_dir) or (walk[:1] if walk else b"")
        atk = seq(2, battle_dir) or walk
        result[0 * 4 + s1_dir] = idle
        result[1 * 4 + s1_dir] = walk
        result[2 * 4 + s1_dir] = atk
        if has_cast:
            cast = seq(3, battle_dir) or atk
            result[3 * 4 + s1_dir] = cast
    motion = b"\0".join(result) + b"\0"
    if len(motion) > 200:
        raise ValueError(f"Motion sequence too long: {len(motion)}")
    return motion.ljust(200, b"\0")


def promote_s1_motion_to_three_groups(s1_motion_bytes: bytes) -> bytes:
    """Shift a native S1 2/3-group motion (0=walk, 1=attack, [2=cast]) up by 1 group, adding group 0=idle (first frame of walk)."""
    orig = s1_motion_bytes.rstrip(b"\0").split(b"\0")
    orig_groups = max(2, (len(orig) + 3) // 4)
    result = [b""] * ((orig_groups + 1) * 4)
    for s1_dir in range(4):
        walk = orig[s1_dir] if s1_dir < len(orig) else b""
        result[s1_dir] = walk[:1] if walk else b""
    for g in range(orig_groups):
        for s1_dir in range(4):
            src = g * 4 + s1_dir
            if src < len(orig):
                result[(g + 1) * 4 + s1_dir] = orig[src]
    motion = b"\0".join(result) + b"\0"
    if len(motion) > 200:
        raise ValueError(f"Shifted S1 motion too long: {len(motion)}")
    return motion.ljust(200, b"\0")


def rebuild_kindsp(baseline_bytes: bytes, plan_csv: Path, ne_dir: Path, dr_dir: Path) -> bytes:
    old_count = struct.unpack_from("<H", baseline_bytes, 4)[0]
    if old_count != 172:
        raise ValueError(f"Expected 172 baseline classes, got {old_count}")
    branches_at = struct.unpack_from("<I", baseline_bytes, 0)[0]
    records_at = struct.unpack_from("<I", baseline_bytes, 18)[0]
    matchup_at = struct.unpack_from("<I", baseline_bytes, 24)[0]
    matchup_w = struct.unpack_from("<H", baseline_bytes, 28)[0]
    actions_at = struct.unpack_from("<I", baseline_bytes, 30)[0]

    # Load NE & DR KINDSP tables to import NE ability names, skill category names, and per-class skill masks.
    ne_kind = (ne_dir / "KINDSP.BIN").read_bytes()
    dr_kind = (dr_dir / "KINDSP.BIN").read_bytes()
    ne_ab_at, ne_ab_cnt = struct.unpack_from("<IH", ne_kind, 6)
    ne_cat_at, ne_cat_cnt = struct.unpack_from("<IH", ne_kind, 12)
    ne_rec_at = struct.unpack_from("<I", ne_kind, 18)[0]
    dr_rec_at = struct.unpack_from("<I", dr_kind, 18)[0]
    ability_names = ne_kind[ne_ab_at:ne_cat_at]
    category_names = ne_kind[ne_cat_at:ne_rec_at]

    def donor_rec(edition: str, donor_id: int) -> bytes:
        src = ne_kind if edition == "NE" else dr_kind
        base = ne_rec_at if edition == "NE" else dr_rec_at
        return src[base + (donor_id - 1) * KIND_SIZE:base + donor_id * KIND_SIZE]

    def apply_ne_skill_fields(rec: bytearray, slot: int, edition: str, donor_id: int) -> None:
        d = donor_rec(edition, donor_id)
        rec[19] = d[19]          # innate class ability (連擊/閃躲/祝福/學者/劍宗特技等)
        rec[22:26] = d[22:26]    # innate/starter spell flags
        if d[34]:
            rec[34] = d[34]      # class tier
        if slot in NE_SKILL_OVERRIDES:
            rec[35], rec[36] = NE_SKILL_OVERRIDES[slot]
        elif edition == "NE":
            rec[35], rec[36] = d[35], d[36]
        else:
            rec[35], rec[36] = 0, 0

    with plan_csv.open(encoding="utf-8-sig", newline="") as f:
        plan_rows = list(csv.DictReader(f))

    old_branches = [bytearray(baseline_bytes[branches_at + i * 8:branches_at + (i + 1) * 8]) for i in range(old_count)]
    old_records = [bytearray(baseline_bytes[records_at + i * KIND_SIZE:records_at + (i + 1) * KIND_SIZE]) for i in range(old_count)]
    matchup = baseline_bytes[matchup_at:matchup_at + matchup_w * matchup_w]
    old_ranges = [struct.unpack_from("<HH", baseline_bytes, actions_at + i * 4) for i in range(old_count)]
    action_payload = baseline_bytes[actions_at + old_count * 4:]

    new_count = old_count + len(NEW_SLOTS)
    branches = list(old_branches)
    records = list(old_records)
    ranges = list(old_ranges)

    # Apply NE skill/ability fields to all 1..172 slots according to their DR/NE donor.
    for plan_row in plan_rows:
        slot = int(plan_row["s1_slot"])
        if slot in VISUAL_OVERRIDES:
            ed, did, _ = VISUAL_OVERRIDES[slot]
        else:
            ed, did = plan_row["donor_edition"], int(plan_row["donor_id"])
        apply_ne_skill_fields(records[slot - 1], slot, ed, did)

    for new_slot, base_slot, name, ed, did, _ in NEW_SLOTS:
        assert new_slot == len(records) + 1
        branches.append(bytearray(8))
        rec = bytearray(old_records[base_slot - 1])
        rec[:12] = encode_big5_name(name, 12)
        apply_ne_skill_fields(rec, new_slot, ed, did)
        records.append(rec)
        ranges.append(old_ranges[base_slot - 1])

    for slot, name in NAME_OVERRIDES.items():
        records[slot - 1][:12] = encode_big5_name(name, 12)

    for slot, targets in PROMOTION_OVERRIDES.items():
        if not all(1 <= t <= new_count and t <= 255 for t in targets):
            raise ValueError(f"Invalid promotion targets for slot {slot}: {targets}")
        br = bytearray(8)
        br[:len(targets)] = bytes(targets)
        branches[slot - 1] = br

    header = bytearray(baseline_bytes[:34])
    new_branches_bytes = b"".join(branches)
    new_ab_at = 34 + len(new_branches_bytes)
    new_cat_at = new_ab_at + len(ability_names)
    new_records_at = new_cat_at + len(category_names)
    new_records_bytes = b"".join(records)
    new_matchup_at = new_records_at + len(new_records_bytes)
    new_actions_at = new_matchup_at + len(matchup)

    struct.pack_into("<IH", header, 0, 34, new_count)
    struct.pack_into("<IH", header, 6, new_ab_at, ne_ab_cnt)
    struct.pack_into("<IH", header, 12, new_cat_at, ne_cat_cnt)
    struct.pack_into("<IH", header, 18, new_records_at, new_count)
    struct.pack_into("<IH", header, 24, new_matchup_at, matchup_w)
    struct.pack_into("<I", header, 30, new_actions_at)

    directory = b"".join(struct.pack("<HH", first, length) for first, length in ranges)
    return b"".join([header, new_branches_bytes, ability_names, category_names, new_records_bytes, matchup, directory, action_payload])


def rebuild_growth(bin_bytes: bytes, pal: bytearray) -> bytes:
    g_off_enc, g_len_enc = struct.unpack_from("<II", pal, 904)
    g_off = g_off_enc - 18
    g_len = g_len_enc - 18
    old_count = struct.unpack_from("<H", bin_bytes, g_off)[0]
    if old_count != 172:
        raise ValueError(f"Expected 172 growth entries, got {old_count}")
    f_start = g_off + 2
    f_size = old_count * 108
    b_start = f_start + f_size
    b_size = old_count * 50
    if 2 + f_size + b_size != g_len:
        raise ValueError("Unexpected growth table length")

    formulas = bytearray(bin_bytes[f_start:f_start + f_size])
    baselines = bytearray(bin_bytes[b_start:b_start + b_size])
    for _, base_slot, _, _, _, _ in NEW_SLOTS:
        formulas.extend(bin_bytes[f_start + (base_slot - 1) * 108:f_start + base_slot * 108])
        baselines.extend(bin_bytes[b_start + (base_slot - 1) * 50:b_start + base_slot * 50])

    # S1 originally has no ST stat (stat index 2 is 0); grant NE-compatible ST baseline & growth for all 196 classes.
    new_count = old_count + len(NEW_SLOTS)
    st_formula = struct.pack("<6h", 0, 1, 36, 9, 0, 0)  # +4 ST per level
    for i in range(new_count):
        f_off = i * 108 + 2 * 12
        b_off = i * 50 + 2 * 2
        if struct.unpack_from("<h", baselines, b_off)[0] == 0:
            struct.pack_into("<h", baselines, b_off, 40)
            formulas[f_off:f_off + 12] = st_formula

    growth = struct.pack("<H", new_count) + bytes(formulas) + bytes(baselines)
    new_bin = bin_bytes[:g_off] + growth
    struct.pack_into("<II", pal, 904, g_off + 18, len(growth) + 18)
    return new_bin


def rebuild_dat_with_extended_dat6(baseline_dat: bytes, baseline_pal: bytes, pal: bytearray) -> bytes:
    idx = pack.BundleIndex(io.BytesIO(baseline_dat), baseline_pal, 1)
    tables_base = pack.pal_tables(baseline_pal)
    d0_count = tables_base[2][2]
    d1_count = tables_base[4][2]
    d0 = [idx.entry(0, i) for i in range(1, d0_count + 1)]
    d1 = [idx.entry(1, i) for i in range(1, d1_count + 1)]

    dat6 = d0[5]
    stride, ground_cnt, obj_cnt = struct.unpack_from("<3H", dat6, 0)
    row_size = stride * 3
    names_len = stride * 11
    old_count = (len(dat6) - 6 - names_len) // row_size
    if old_count != 172 or 6 + old_count * row_size + names_len != len(dat6):
        raise ValueError(f"Unexpected DAT6 layout: len={len(dat6)}, old_count={old_count}")

    rows = [dat6[6 + i * row_size:6 + (i + 1) * row_size] for i in range(old_count)]
    names = dat6[6 + old_count * row_size:]
    for _, base_slot, _, _, _, _ in NEW_SLOTS:
        rows.append(rows[base_slot - 1])
    new_dat6 = dat6[:6] + b"".join(rows) + names
    d0[5] = new_dat6
    if len(d1) >= 6:
        d1[5] = new_dat6

    tables = pack.pal_tables(pal)
    native0 = pack.native_image(pal, tables[2], d0)
    native1 = pack.native_image(pal, tables[4], d1)
    return pack.encode_bundle(pal, 1, [native0, native1])


def rebuild_prg(refined_dir: Path, plan_csv: Path, ne_dir: Path, dr_dir: Path, pal: bytearray) -> bytes:
    _, ref_groups = sprites.read_prg(refined_dir, rest=True)
    ref_rows, ref_frames = sprites.read_sprites(*ref_groups[0][:2])
    if len(ref_rows) != 172:
        raise ValueError(f"Expected 172 refined-eight slots, got {len(ref_rows)}")

    with plan_csv.open(encoding="utf-8-sig", newline="") as f:
        plan_rows = list(csv.DictReader(f))
    if len(plan_rows) != 172:
        raise ValueError(f"Expected 172 plan CSV rows, got {len(plan_rows)}")

    donors = {}
    for ed, path in (("NE", ne_dir), ("DR", dr_dir)):
        _, bank = sprites.read_prg(path)
        donors[ed] = sprites.read_sprites(*bank[0])

    new_frames = []
    donor_cache = {}

    def borrow_donor(edition: str, donor_id: int, lookup: bytes, has_cast: bool):
        key = (edition, donor_id, lookup)
        d_rows, d_frames = donors[edition]
        d_count, d_start, _, _, d_motion = d_rows[donor_id - 1]
        if key not in donor_cache:
            donor_cache[key] = (len(new_frames), d_count)
            if lookup == bytes(range(256)):
                new_frames.extend(d_frames[d_start:d_start + d_count])
            else:
                new_frames.extend((vplan.recolor(fr, lookup), sh) for fr, sh in d_frames[d_start:d_start + d_count])
        start_idx, frame_count = donor_cache[key]
        motion = build_three_group_motion_from_donor(d_motion, has_cast)
        return frame_count, start_idx, motion

    new_rows = []
    identity = bytes(range(256))
    for plan_row, ref_row in zip(plan_rows, ref_rows, strict=True):
        slot = int(plan_row["s1_slot"])
        s1_class_id = int(plan_row["s1_class_id"])
        has_cast = "2" in plan_row["s1_original_groups"]

        if slot in VISUAL_OVERRIDES:
            edition, donor_id, ov_cast = VISUAL_OVERRIDES[slot]
            fc, st, motion = borrow_donor(edition, donor_id, identity, ov_cast)
            new_rows.append((fc, st, ref_row[2], ref_row[3], motion))
        elif slot in PRESERVED_ORIGINAL_ART_SLOTS:
            fc, old_st, w2, w3, old_motion = ref_row
            st = len(new_frames)
            new_frames.extend(ref_frames[old_st:old_st + fc])
            motion = promote_s1_motion_to_three_groups(old_motion)
            new_rows.append((fc, st, w2, w3, motion))
        else:
            edition = plan_row["donor_edition"]
            donor_id = int(plan_row["donor_id"])
            _, lookup = vplan.variant(slot, s1_class_id)
            fc, st, motion = borrow_donor(edition, donor_id, lookup, has_cast)
            new_rows.append((fc, st, ref_row[2], ref_row[3], motion))

    for new_slot, base_slot, _, edition, donor_id, has_cast in NEW_SLOTS:
        assert new_slot == len(new_rows) + 1
        orig = ref_rows[base_slot - 1]
        fc, st, motion = borrow_donor(edition, donor_id, identity, has_cast)
        new_rows.append((fc, st, orig[2], orig[3], motion))

    rebuilt_banks = sprites.write_sprites(new_rows, new_frames)
    table = pack.pal_tables(pal)[3]
    contents = [[*rebuilt_banks, *domain[2:]] for domain in ref_groups]
    native = [pack.native_image(pal if i == 0 else None, table, data) for i, data in enumerate(contents)]
    return pack.encode_bundle(pal, 2, native), len(new_frames)


def rebuild_stages(baseline_stage_dir: Path, out_stage_dir: Path, kindsp_bytes: bytes) -> tuple[int, int]:
    out_stage_dir.mkdir(parents=True, exist_ok=True)
    rec_at = struct.unpack_from("<I", kindsp_bytes, 18)[0]
    kind_cnt = struct.unpack_from("<H", kindsp_bytes, 4)[0]

    def class_training_mask(cid: int) -> int:
        if 1 <= cid <= kind_cnt:
            off = rec_at + (cid - 1) * KIND_SIZE
            return kindsp_bytes[off + 35] | (kindsp_bytes[off + 36] << 8)
        return 0

    changed_units = 0
    skilled_units = 0
    for src in sorted(baseline_stage_dir.glob("stage-*.json")):
        data = json.loads(src.read_text(encoding="utf-8"))
        for unit in data.get("units", []):
            rec = unit["record"]
            role_id = rec[0] | (rec[1] << 8)
            cls_id = rec[16] | (rec[17] << 8)
            new_cls = ROLE_CLASS_REMAP.get((role_id, cls_id))
            if new_cls is not None:
                rec[16] = new_cls & 0xFF
                rec[17] = (new_cls >> 8) & 0xFF
                cls_id = new_cls
                changed_units += 1
            # Grant innate bit-0 starter NE skill (thr=0) and NE-compatible initial ST for playable roles (1..20).
            if 1 <= role_id <= 20:
                cur_st = rec[31] | (rec[32] << 8)
                if cur_st == 0:
                    lv = rec[18] | (rec[19] << 8)
                    init_st = max(40, min(200, 30 + lv * 5))
                    rec[31] = init_st & 0xFF
                    rec[32] = (init_st >> 8) & 0xFF
                mask = class_training_mask(cls_id)
                granted = False
                for g in range(11):
                    if mask & (1 << g):
                        off = 79 + g * 2
                        cur = rec[off] | (rec[off + 1] << 8)
                        nxt = cur | 1
                        if nxt != cur:
                            rec[off] = nxt & 0xFF
                            rec[off + 1] = (nxt >> 8) & 0xFF
                            granted = True
                if granted:
                    skilled_units += 1
        (out_stage_dir / src.name).write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return changed_units, skilled_units


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--refined", type=Path, required=True)
    parser.add_argument("--plan-csv", type=Path, required=True)
    parser.add_argument("--ne", type=Path, required=True)
    parser.add_argument("--dr", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    out = args.output
    if out.exists():
        shutil.rmtree(out)
    out.mkdir(parents=True)

    for name in ("ITEMSP.BIN", "ITEMHLSP.BIN", "SUPERSP.CEL", "SUPERSP.CFG", "portraits.bin", "portraits.pal", "content.json"):
        shutil.copyfile(args.baseline / name, out / name)
    if (args.baseline / "music").is_dir():
        shutil.copytree(args.baseline / "music", out / "music")

    kindsp = rebuild_kindsp((args.baseline / "KINDSP.BIN").read_bytes(), args.plan_csv, args.ne, args.dr)
    (out / "KINDSP.BIN").write_bytes(kindsp)

    baseline_pal = (args.baseline / "SUPERSP.PAL").read_bytes()
    pal = bytearray(baseline_pal)

    new_bin = rebuild_growth((args.baseline / "SUPERSP.BIN").read_bytes(), pal)
    (out / "SUPERSP.BIN").write_bytes(new_bin)

    new_dat = rebuild_dat_with_extended_dat6((args.baseline / "SUPERSP.DAT").read_bytes(), baseline_pal, pal)
    new_prg, frame_count = rebuild_prg(args.refined, args.plan_csv, args.ne, args.dr, pal)

    hdr_end = pack.HEADER.size
    new_dat = new_dat[:hdr_end] + bytes(pal) + new_dat[hdr_end + len(pal):]

    (out / "SUPERSP.PAL").write_bytes(pal)
    (out / "SUPERSP.DAT").write_bytes(new_dat)
    (out / "SUPERSP.PRG").write_bytes(new_prg)

    changed, skilled = rebuild_stages(args.baseline / "stage", out / "stage", kindsp)

    total = 172 + len(NEW_SLOTS)
    print(f"Rebuilt S1 V2 (strictly separated male/female, 3-group idle/walk/attack) in {out}:")
    print(f"  KINDSP.BIN : {len(kindsp):,} bytes ({total} classes)")
    print(f"  SUPERSP.BIN: {len(new_bin):,} bytes ({total} growth entries)")
    print(f"  SUPERSP.DAT: {len(new_dat):,} bytes ({total} DAT6 terrain rows)")
    print(f"  SUPERSP.PRG: {len(new_prg):,} bytes ({total} visual slots, {frame_count} deduped frames)")
    print(f"  Stages     : 52 stages, {changed} class remaps, {skilled} units granted innate starter NE skills")


if __name__ == "__main__":
    main()
