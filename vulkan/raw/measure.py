"""Compare STATUS samples around one run, including initialization submissions."""
import json
from pathlib import Path
import sys


def summarize(before, cube, after):
    if before["lost"] or after["lost"] or cube["first_error"] is not None:
        raise ValueError("failed trial")
    count = after["batches"] - before["batches"]
    frames = cube["frames"]
    if frames <= 0 or count < frames or cube["elapsed_ms"] <= 0:
        raise ValueError("missing frames or submissions")
    delta = {}
    for key in ("scanned_bytes", "upload_bytes", "merge_bytes", "upload_ns", "merge_ns"):
        value = after["total"][key] - before["total"][key]
        if value < 0:
            raise ValueError("counter reset during trial")
        delta[key] = value
    fps = frames * 1000 / cube["elapsed_ms"]
    return {"frames": frames, "fps": fps, "reached_30_fps": fps >= 30,
            "reached_60_fps": fps >= 60,
            "batches_including_setup": count,
            "per_batch": {k: v / count for k, v in delta.items()},
            "submit_ms_per_frame": cube["submit_ms"] / frames,
            "shadow_ms_including_setup": (delta["upload_ns"] + delta["merge_ns"]) / 1e6}


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit("usage: python3 raw/measure.py before.json cube.json after.json")
    print(json.dumps(summarize(*(json.loads(Path(p).read_bytes()) for p in sys.argv[1:]))))
