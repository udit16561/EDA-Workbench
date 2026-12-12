"""The shipped exe must not contain the paths of the development PC that the app would use (docs/TEST_PLAN.md S12):
on another PC anyone who can create such a folder could make the app start their program.

    python -I check_no_dev_paths.py <EDAWorkbench.exe> <path>...
"""
import sys
from pathlib import Path

data = Path(sys.argv[1]).read_bytes().lower()
bad = []
for raw in sys.argv[2:]:
    for text in {raw.replace("\\", "/").lower(), raw.replace("/", "\\").lower()}:
        for encoding in ("utf-8", "utf-16-le"):
            if text.encode(encoding) in data:
                bad.append(f"{text} ({encoding})")
print("\n".join(f"in {Path(sys.argv[1]).name}: {b}" for b in bad) or "ok")
sys.exit(1 if bad else 0)
