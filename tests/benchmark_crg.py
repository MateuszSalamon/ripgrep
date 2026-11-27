import subprocess
import tempfile
import time
from pathlib import Path

CRG = Path(__file__).resolve().parents[1] / "crg"

TEXT = ("prefix nomatch xyz abcde " * 200000) + "needle"


def run(pattern):
    with tempfile.NamedTemporaryFile(mode="w", delete=False) as f:
        f.write(TEXT)
        path = f.name
    start = time.perf_counter()
    r = subprocess.run([str(CRG), pattern, path], capture_output=True, text=True)
    elapsed = time.perf_counter() - start
    Path(path).unlink()
    return r, elapsed


for pattern in ("nomatch", "abcd.*needle", "a^b"):
    r, elapsed = run(pattern)
    print(f"{pattern:12} {elapsed:.6f}s rc={r.returncode}")
