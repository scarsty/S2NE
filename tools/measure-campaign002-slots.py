"""Read-only stage89 deployment upper bounds; not a promise of executable tactics."""

import argparse
import heapq
import json
from pathlib import Path


SLOTS = ((20, 48), (20, 50), (20, 46), (19, 50), (19, 48), (21, 48))


def distances(edges, start):
    adjacency = {}
    for x, y, nx, ny, cost in edges:
        if cost < 0:
            raise ValueError("Negative original movement cost")
        adjacency.setdefault((x, y), []).append(((nx, ny), cost))
    result = {start: 0}
    pending = [(0, start)]
    while pending:
        cost, point = heapq.heappop(pending)
        if cost != result[point]:
            continue
        for target, step in adjacency.get(point, ()):
            candidate = cost + step
            if candidate < result.get(target, float("inf")):
                result[target] = candidate
                heapq.heappush(pending, (candidate, target))
    return result


def measure(graphs, reserve):
    rows = []
    for actor, graph in enumerate(graphs):
        unit = graph["units"][actor]
        for slot in SLOTS:
            costs = distances(graph["movement_graph"], slot)
            for turn in (1, 2):
                budget = unit["ap"] - reserve
                if turn == 2:
                    budget = 2 * unit["ap"] + 5 - 8 - reserve
                for enemy in (7, 11):
                    ex, ey = graph["units"][enemy]["x"], graph["units"][enemy]["y"]
                    if turn == 2:
                        ex, ey = (11, 34) if enemy == 7 else (9, 30)
                    options = []
                    for (x, y), cost in costs.items():
                        if cost <= budget:
                            distance = max(abs(2 * (x - ex) + (y & 1) - (ey & 1)), abs(y - ey))
                            options.append((distance, cost, x, y))
                    best, path_cost, landing = 999, 999, ""
                    if options:
                        best, path_cost, x, y = min(options)
                        landing = f"{x},{y}"
                    rows.append(dict(actor=actor, slot=f"{slot[0]},{slot[1]}",
                                     automatic=slot == (unit["x"], unit["y"]), turn=turn,
                                     enemy=enemy, reserve=reserve, optimistic_budget=budget,
                                     min_distance=best, path_cost=path_cost, landing=landing))
    return rows


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--reserve", type=int, default=45)
    args = parser.parse_args()
    graphs = [json.loads((args.evidence / f"graph-{i}.json").read_text(encoding="utf-8-sig"))
              for i in range(6)]
    rows = measure(graphs, args.reserve)
    output = args.evidence / f"six-slot-reserve-{args.reserve}-bounds.json"
    output.write_text(json.dumps(rows, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    for actor in range(6):
        for turn in (1, 2):
            subset = [r for r in rows if r["actor"] == actor and r["turn"] == turn]
            best = min((r for r in subset if r["enemy"] == 7),
                       key=lambda r: (r["min_distance"], r["path_cost"]))
            automatic = [r["min_distance"] for r in subset if r["enemy"] == 7 and r["automatic"]]
            second = min(r["min_distance"] for r in subset if r["enemy"] == 11)
            print(f"actor{actor} T{turn} bestSlot={best['slot']} min7={best['min_distance']} "
                  f"min11={second} auto7={automatic} budget={best['optimistic_budget']} landing={best['landing']}")


if __name__ == "__main__":
    main()
