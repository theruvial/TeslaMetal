"""Use the unmodified oracle on both linear captures before step 7."""
import json, struct, sys
from pathlib import Path
from analyse import compare

results = {}
for target in ('clear', 'triangle'):
    data = (Path(sys.argv[1]) / ('raw-' + target + '.bin')).read_bytes()
    results[target] = compare(struct.unpack('<65536I', data), target == 'clear')
print(json.dumps(results))
sys.exit(int(any(row['exact'] != 65536 for row in results.values())))
