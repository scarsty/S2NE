"""Validate the authoritative S1 recruitable-character mapping against imported stages."""
import argparse
import json
from pathlib import Path


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def validate(mapping, source_root):
    characters = mapping["characters"]
    if len(characters) != 20 or len({row["id"] for row in characters}) != 20:
        raise ValueError("The mapping must contain exactly 20 distinct role slots")
    if sum(row.get("alias_of") is None for row in characters) != 19:
        raise ValueError("The mapping must contain one alias for the 19 recruitable people")
    for row in characters:
        if row["status"] not in {"fixed", "provisional"}:
            raise ValueError(f"Unsupported status for role {row['id']}")
        if row["route"][0] != row["initial_class"]:
            raise ValueError(f"Route does not start at the initial class for role {row['id']}")
        stage = load(source_root / "source-stages" / f"stage-{row['debut_stage']}.json")
        debut_units = [unit for unit in stage["units"] if unit["source_id"] == row["id"]]
        if not debut_units:
            raise ValueError(f"Role {row['id']} is absent from debut stage {row['debut_stage']}")
        source_class = debut_units[0]["source_class"]
        expected = row.get("legacy_initial_class", source_class)
        if source_class != expected:
            raise ValueError(f"Role {row['id']} legacy class is {source_class}, expected {expected}")
    runtime = mapping.get("runtime_mapping", {}).get("legacy_to_runtime", {})
    for row in characters:
        row["runtime_class_by_legacy"] = runtime
    return {row["id"]: row for row in characters}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("mapping", type=Path)
    parser.add_argument("source_root", type=Path)
    args = parser.parse_args()
    rows = validate(load(args.mapping), args.source_root)
    print(f"Validated {len(rows)} role slots; {sum(row.get('alias_of') is None for row in rows.values())} recruitable people")
    print("Provisional:", ", ".join(row["name"] for row in rows.values() if row["status"] == "provisional") or "none")


if __name__ == "__main__":
    main()
