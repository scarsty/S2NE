r"""Assemble a local S1 diagnostic fixture or three-battle preview, not a distributable campaign."""

import argparse
import hashlib
import importlib
import json
import shutil
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
tables = importlib.import_module("build-s1-first-battle-tables")
compiler = importlib.import_module("compile-s1-stages")
pack = importlib.import_module("pack-s1-resources")
progression = importlib.import_module("stage-s1-promotions")


def stage_record(source, index, audit):
    units = []
    for unit, original, slot in zip(source["units"], index["roster"], audit["roster"], strict=True):
        role = unit["source_id"]
        if role != original["role"] or role != slot["source_role"]:
            raise ValueError("First-battle roster order differs between source and audit")
        behavior = unit["source_behavior"]
        behavior_map = {0: 0, 2: 2, 3: 3, 4: 1}
        if source["id"] == 48:
            behavior_map.update({1: 1, 6: 1})
        if behavior not in behavior_map:
            raise ValueError(f"Unsupported S1 behavior {behavior} in stage {source['id']}")
        units.append({"class": slot["class"], "role": role, "allegiance": 0, "roles": [-1, -1, -1],
                      "behavior": behavior_map[behavior], "pose": unit["source_facing"],
                      "action_points": original["movement"], "kill_xp": original["source_kill_xp"],
                      "stats": {"st": 0}, "learned": [0] * 11})
    header = source["source_header"]
    return compiler.compile_stage(source, {
        "items": {str(item): item for item in index["source_item_ids"]},
        "header": {"map": header["map"], "music": header["music"], "next_stage": header["next_stage"],
                   "alternate_stage": header["side_stage"], "mode": 3 if source["id"] == 48 else 0,
                   "flags": [0] * 3, "reserved": [0] * 8},
        "units": units, "events": {},
    })


def write_json(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")


def build(export, ne, source_root, output, *, local_preview=False, full_campaign=False):
    if any(output.is_relative_to(p) for p in (export.parent, ne, source_root)):
        raise ValueError("Output must be outside the source trees")
    if output.name.lower() == "s1" and not (local_preview or full_campaign):
        raise ValueError("Use --local-preview or --full-campaign to build an S1 installation")
    if full_campaign:
        build_campaign(export, ne, source_root, output)
        return
    kinds_and_items, audit = tables.build(export, source_root, stage_three=local_preview)
    source = compiler.read_json(export / tables.STAGE)
    index = compiler.read_json(export / "first-battle" / "index.json")
    stage = stage_record(source, index, audit)
    host_files = ("SUPERSP.BIN", "SUPERSP.CEL", "SUPERSP.CFG")
    for name in host_files:
        if not (ne / name).is_file():
            raise FileNotFoundError(ne / name)
    pack.build(export, ne, output, shared_interface=True, first_battle=True,
               appearance_movement=kinds_and_items.pop("s1-movement-table.bin"), empty_help=True, runtime_visuals=local_preview)
    for name, data in kinds_and_items.items():
        (output / name).write_bytes(data)
    for name in host_files:
        shutil.copyfile(ne / name, output / name)
    (output / "ITEMHLSP.BIN").write_bytes(b"\0\0")
    (output / "stage").mkdir()
    write_json(output / "stage" / "stage-1.json", stage)
    manifest = {"name": "S1", "entry_stage": 1, "available_stages": [1]}
    if local_preview:
        classes = compiler.read_json(export / "source-classes.json")
        supported = audit["appearance_to_source_class"]
        media_index = {key: set(index[key]) for key in ("source_portrait_ids", "source_music_ids")}
        for chapter in (2, 3, 48):
            chapter_source = compiler.read_json(export / "source-stages" / f"stage-{chapter}.json")
            rows = []
            bank = "PMAN"
            for unit in chapter_source["units"]:
                if unit["source_behavior"] in (2, 3):
                    bank = "EMAN"
                kind = classes[unit["source_class"] - 1]
                role, appearance = unit["source_id"], kind["ne_appearance_candidates"][bank]
                portrait = role or kind["source_record"][0x0A]
                if portrait:
                    media_index["source_portrait_ids"].add(portrait)
                spells = [36] if chapter == 3 and role == 7 else []
                if supported.get(appearance) != unit["source_class"] or (chapter != 48 and unit["source_initial_spells"] != spells):
                    raise ValueError(f"Unsupported stage {chapter} dependency for role {role}")
                raw = bytes(unit["source_record"])
                rows.append({"role": role, "movement": kind["source_movement"], "source_kill_xp": struct.unpack_from("<h", raw, 0x3F)[0],
                             "source_role": role, "class": appearance})
            chapter_items = set(index["source_item_ids"]) | tables.STAGE_THREE_ITEMS.keys() | tables.INTERLUDE_ITEMS.keys()
            chapter_index = index | {"roster": rows, "source_item_ids": sorted(chapter_items)}
            write_json(output / "stage" / f"stage-{chapter}.json", stage_record(chapter_source, chapter_index, {"roster": rows}))
            media_index["source_music_ids"].add(chapter_source["source_header"]["music"])
            for event in chapter_source["events"]:
                for line in event["lines"]:
                    if line["speaker"] > 0:
                        media_index["source_portrait_ids"].add(line["speaker"])
                    media_index["source_music_ids"].update(line[key] for key in ("music_before", "music_after") if line[key])
        media_index = {key: sorted(ids) for key, ids in media_index.items()}
        source = tables.s1.first_battle_assets(source_root, media_index)
        for name, data in pack.portrait_and_music(media_index, (output / "portraits.pal").read_bytes(), source.__getitem__).items():
            (output / name).write_bytes(data)
        (output / "resource-fixture.json").unlink()
        manifest.update(available_stages=[1, 2, 3, 48], fresh_stages=[2, 3, 48], preview_last_stage=48,
                        scope="local three-battle preview and story interlude; spells not adapted")
    else:
        write_json(output / "fixture-audit.json", {"verified_tables": audit, "runtime_ready": False,
                   "ne_host_files_sha256": {name: hashlib.sha256((output / name).read_bytes()).hexdigest() for name in host_files},
                   "notes": ["NE host tables are used for diagnostics only", "Spells explicitly disabled", "Only stage 1 registered"]})
    write_json(output / "content.json", manifest)


def build_campaign(export, ne, source_root, output):
    mapping_path = source_root / "s1-recruitable-character-mapping.json"
    if not mapping_path.is_file():
        mapping_path = Path(__file__).resolve().parent.parent / "analysis" / "content-imports" / "s1" / "import" / "s1-recruitable-character-mapping.json"
    character_mapping = None
    if mapping_path.is_file():
        mapping_data = compiler.read_json(mapping_path)
        runtime_mapping = mapping_data.get("runtime_mapping", {})
        runtime = runtime_mapping.get("legacy_to_runtime", {})
        character_mapping = {
            str(row["id"]): row | {
                "runtime_class_by_legacy": runtime,
                "runtime_class_by_bank": runtime_mapping.get(row.get("bank"), {}),
                "visual_class_by_bank": runtime_mapping.get("visual_class_by_bank", {}),
                "visual_class_by_role": runtime_mapping.get("visual_class_by_role", {}),
            }
            for row in mapping_data["characters"]
        }
    resources, audit = tables.build(export, source_root, full_campaign=True,
                                    character_mapping=character_mapping)
    shop = (source_root / "SHOP.BIN").read_bytes()
    treasures = compiler.treasure_tables(shop, audit["items"])
    stages, limitations = compiler.compile_campaign(
        export, audit["stage_rosters"], audit["items"], treasures, character_mapping)
    audit["source_sha256"]["SHOP.BIN"] = hashlib.sha256(shop).hexdigest()
    audit["stage_treasures"] = treasures
    pack.build(export, ne, output, shared_interface=True, empty_help=True, runtime_visuals=True,
               appearance_movement=resources.pop("s1-movement-table.bin"),
               appearance_index=resources.pop("prg-group-1.bin"))
    for name, data in resources.items():
        (output / name).write_bytes(data)
    for name in ("SUPERSP.BIN", "SUPERSP.CEL", "SUPERSP.CFG"):
        shutil.copyfile(ne / name, output / name)
    catalogue = {row["source_id"]: row for row in compiler.read_json(export / "source-classes.json")}
    for name, data in progression.resources(output, catalogue, audit["class_slot_owners"]).items():
        (output / name).write_bytes(data)
    media_index = {key: audit[key] for key in ("source_portrait_ids", "source_music_ids")}
    media = tables.s1.first_battle_assets(source_root, media_index)
    palette = (source_root / "MAP.PAL").read_bytes()[:768]
    for name, data in pack.portrait_and_music(media_index, palette, media.__getitem__).items():
        path = output / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
    (output / "stage").mkdir()
    for ident, stage in stages.items():
        write_json(output / "stage" / f"stage-{ident}.json", stage)
    (output / "resource-fixture.json").unlink()
    write_json(output / "campaign-audit.json", {"tables": audit, "stage_limitations": limitations})
    write_json(output / "content.json", {"name": "S1", "entry_stage": 1, "available_stages": sorted(stages),
                                          "fresh_stages": sorted(set(stages) - {1}),
                                          "scope": "local campaign connectivity; combat not fully adapted"})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("export", "ne", "source_root", "output"):
        parser.add_argument(name, type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--local-preview", action="store_true", help="build the limited three-battle preview")
    mode.add_argument("--full-campaign", action="store_true", help="build all 52 stages for local flow verification")
    args = parser.parse_args()
    try:
        build(*(path.resolve() for path in (args.export, args.ne, args.source_root, args.output)),
              local_preview=args.local_preview, full_campaign=args.full_campaign)
    except (OSError, ValueError, KeyError) as error:
        parser.exit(1, f"{parser.prog}: {error}\n")
    label = "52-stage connectivity build" if args.full_campaign else "diagnostic fixture"
    if args.local_preview:
        label = "local three-battle preview"
    print(f"Assembled {label} in {args.output}; do not distribute")


if __name__ == "__main__":
    main()
