"""Run native checks from the repository root. Set HOST_SANITIZE=1 on Linux."""
import os
from pathlib import Path
import subprocess
import sys

build = Path("build/host").resolve()
build.mkdir(parents=True, exist_ok=True)
for counters in build.glob("*.gcda"):
    counters.unlink()
os.environ["COVERAGE_DIR"] = str(build)
for suite in ['tools', 'tests']:
    subprocess.run([sys.executable, "-m", "unittest", "discover", "-v", "-s", suite], check=True)
for notes in sorted(build.glob("*.gcno")):
    subprocess.run(["gcov", "-n", str(notes)], check=True)
