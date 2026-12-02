"""Interactive pipe controller; keeps the game's normal visible SDL window/audio."""
import pathlib
import subprocess
import sys
import threading

root = pathlib.Path(__file__).resolve().parents[2]
if len(sys.argv) not in (2, 3):
    raise SystemExit("Usage: play-stdio.py <new-save-root> [read-only-initial-save]")
args = [str(root / "S2NE" / "out" / "x64" / "Release" / "S2NE.exe"),
        "--stdio", str(root), "--save-root", sys.argv[1]]
if len(sys.argv) == 3:
    args += ["--load", sys.argv[2]]
with subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      text=True, encoding="utf-8", cwd=root) as game:
    def responses():
        for line in game.stdout:
            print(line, end="", flush=True)

    reader = threading.Thread(target=responses, daemon=True)
    reader.start()
    try:
        for line in sys.stdin:
            if game.poll() is not None:
                break
            game.stdin.write(line)
            game.stdin.flush()
    except (KeyboardInterrupt, BrokenPipeError):
        pass
    finally:
        try:
            game.stdin.close()
        except BrokenPipeError:
            pass
        try:
            game.wait(timeout=15)
        except subprocess.TimeoutExpired:
            game.kill()
            game.wait()
        reader.join(timeout=2)
    raise SystemExit(game.returncode)
