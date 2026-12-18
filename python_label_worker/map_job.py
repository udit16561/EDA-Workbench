"""Entry point for 2-D maps: python -I -X utf8 map_job.py <manifest.json> (see eda_label_worker/maps.py)."""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # -I leaves the script folder off sys.path

from eda_label_worker.maps import run_file  # noqa: E402

if __name__ == "__main__":
    if len(sys.argv) != 2:
        print("usage: python -I map_job.py <manifest.json>", file=sys.stderr)
        sys.exit(2)
    sys.exit(run_file(sys.argv[1]))
