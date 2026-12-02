"""Check original town-service gates using an isolated save directory."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import queue
import subprocess
import threading
import uuid


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--save", type=Path, required=True)
    parser.add_argument("--executable", type=Path, required=True)
    parser.add_argument("--village", action="store_true")
    args = parser.parse_args()
    source = args.save.resolve(strict=True)
    executable = args.executable.resolve(strict=True)
    original_hash = hashlib.sha256(source.read_bytes()).digest()
    root = Path(__file__).resolve().parents[2]
    run = root / "S2NE" / "out" / ("town-gate-test-" + uuid.uuid4().hex)
    run.mkdir(parents=True)
    responses: queue.Queue[str | None] = queue.Queue()
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    with (run / "interaction.jsonl").open("w", encoding="utf-8") as log, (
        run / "stderr.log"
    ).open("w", encoding="utf-8") as errors:
        process = subprocess.Popen(
            [str(executable), "--stdio", str(root), "--save-root", str(run / "session"),
             "--load", str(source), "--headless-speed"],
            cwd=root, env=env, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
            stderr=errors, text=True, encoding="utf-8",
        )
        assert process.stdout is not None and process.stdin is not None

        def receive() -> None:
            assert process.stdout is not None
            try:
                for line in process.stdout:
                    responses.put(line)
            finally:
                responses.put(None)

        reader = threading.Thread(target=receive, daemon=True)
        reader.start()
        sequence = 0
        responsive = True

        def send(command: str, **fields: object) -> dict:
            nonlocal sequence, responsive
            sequence += 1
            request = dict(cmd=command, id=sequence, **fields)
            assert process.stdin is not None
            process.stdin.write(json.dumps(request) + "\n")
            process.stdin.flush()
            try:
                line = responses.get(timeout=180)
            except queue.Empty as exc:
                responsive = False
                raise TimeoutError("No response; request must not be replayed") from exc
            if line is None:
                responsive = False
                raise RuntimeError(f"Game closed its response stream: {process.poll()}")
            response = json.loads(line)
            log.write(json.dumps(dict(request=request, response=response), ensure_ascii=False) + "\n")
            log.flush()
            if response.get("id") != sequence:
                responsive = False
                raise RuntimeError("Response identity mismatch; request must not be replayed")
            return response

        def state(command: str, **fields: object) -> dict:
            response = send(command, **fields)
            if not response.get("ok"):
                raise RuntimeError(f"{command}: {response.get('error')}")
            return response["state"]

        try:
            current = state("observe")
            options = current["interbattle_available_options"]
            if args.village:
                if not current["interbattle_services_allowed"] or len(options) != 4:
                    raise RuntimeError("Village observation gate mismatch")
                current = state("interbattle_select", index=2)
                if current["modal"] != "church":
                    raise RuntimeError("Original village church unavailable")
                state("church_revival")
                state("church_leave")
                current = state("save_checkpoint", slot=5)
                saved = run / "session" / "SAVE" / "UJ05.SAV"
                if not saved.is_file():
                    raise RuntimeError("Checkpoint acknowledged without the isolated save")
            else:
                if current["interbattle_services_allowed"] or options:
                    raise RuntimeError("No-village services advertised")
                for index in range(3):
                    before = state("observe")
                    if send("interbattle_select", index=index).get("ok"):
                        raise RuntimeError("No-village service accepted")
                    current = state("observe")
                    for field in ("units", "inventory"):
                        if before[field] != current[field]:
                            raise RuntimeError(f"Refusal mutated {field}")
            (run / "verified-state.json").write_text(
                json.dumps(current, ensure_ascii=False, indent=2), encoding="utf-8"
            )
        finally:
            try:
                if process.poll() is None and responsive:
                    send("quit")
                    process.wait(timeout=10)
            finally:
                if process.poll() is None:
                    process.kill()
                process.wait(timeout=10)
                reader.join(timeout=10)
                process.stdin.close()
                process.stdout.close()
                print(f"EVIDENCE={run}", flush=True)
                if hashlib.sha256(source.read_bytes()).digest() != original_hash:
                    raise RuntimeError("Source save changed during isolated regression")
    print(f"PASS village={args.village}: service gates and source save preserved")


if __name__ == "__main__":
    main()
