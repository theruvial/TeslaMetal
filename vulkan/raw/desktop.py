"""Measure all completed desktop batches during a fixed interval, excluding boot."""
import json
from pathlib import Path
import subprocess
import time


def snapshot():
    raw = Path(__file__).resolve().parents[1] / "build/tvk-raw"
    return json.loads(subprocess.check_output([raw, "--status"]))


def per_batch(first, last):
    count = last["batches"] - first["batches"]
    if first["lost"] or last["lost"] or count <= 0:
        raise ValueError("device lost, reset or no completed batches")
    result = {"batches": count}
    for key in ("scanned_bytes", "upload_bytes", "merge_bytes", "upload_ns", "merge_ns"):
        delta = last["total"][key] - first["total"][key]
        if delta < 0:
            raise ValueError("counter reset")
        scale = 1000000 if key.endswith("_ns") else 1
        result[key.replace("_ns", "_ms")] = round(delta / (count * scale), 4)
    return result


if __name__ == "__main__":
    before = snapshot()
    time.sleep(15)
    print(json.dumps(per_batch(before, snapshot())))
