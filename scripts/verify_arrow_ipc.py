"""Cross-language check of an Arrow IPC file written by the native app.

    python -I scripts/verify_arrow_ipc.py <file.arrow> <expected_rows> <expected_columns>

Memory-maps the file with pyarrow (zero-copy), validates it fully and checks
its shape. This is the read path the Phase 6 Python ML worker will use.
"""
import sys

import pyarrow as pa
import pyarrow.ipc as ipc


def main() -> int:
    path, rows, cols = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
    with pa.memory_map(path, "r") as source:
        reader = ipc.open_file(source)
        table = reader.read_all()
    table.validate(full=True)
    print(f"pyarrow {pa.__version__}: {table.num_rows} rows x {table.num_columns} cols, "
          f"{reader.num_record_batches} batches")
    if table.num_rows != rows or table.num_columns != cols:
        print(f"shape mismatch: expected {rows} x {cols}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
