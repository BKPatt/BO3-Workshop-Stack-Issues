"""Save the current append-only loader session without copying historical runs."""
import argparse
import json
import re
from pathlib import Path

p = argparse.ArgumentParser()
p.add_argument('label')
a = p.parse_args()
assert re.fullmatch(r'[a-z0-9-]+', a.label)
root = Path(__file__).resolve().parents[1]
source = Path(r'C:\Program Files (x86)\Steam\steamapps\workshop\content\311210\3798094543\bo3_stack.log')
data = source.read_text(errors='replace')
sessions = list(re.finditer(r'^.*\bVERSION 1\.1\.0.*$', data, re.MULTILINE))
assert sessions, 'No current 1.1.0 session found'
session = data[sessions[-1].start():]
path = root / 'dev' / (a.label + '-1.1.0.log')
path.write_text(session)
result = {
    'log': str(path.relative_to(root)),
    'lines': len(session.splitlines()),
    'precache_unions': re.findall(r'PRECACHE combined[^\n]+', session),
    'startup_adapters': [line for line in session.splitlines() if 'STARTUP ' in line and 'source ' not in line],
    'weapon_none_errors': [line for line in session.splitlines() if 'SCRIPT ERROR' in line and 'weapon none' in line.lower()],
    'priority_decisions': [line for line in session.splitlines() if 'PRIORITY type=' in line],
    't7_ready': [line for line in session.splitlines() if 'T7 COMPAT' in line or 'COMPAT verified' in line or 'HOOKS ready' in line],
}
path.with_suffix('.json').write_text(json.dumps(result, indent=2))
print(json.dumps(result, indent=2))
