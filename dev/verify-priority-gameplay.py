"""Verify recorded current-candidate gameplay data against the Nacht control."""
import json
from pathlib import Path

root = Path(__file__).resolve().parents[1]
dev = root / 'dev'
dll_sha256 = '6d0092090aaa9aed2d96f625b3b39cd821fdeed7b370300fb7df621fc31d3a4d'
control = json.loads((dev / 'nacht-control-weapon-registry-1.1.0.json').read_text())
def registered_names(value):
    return [w['name'] for w in value['weapons'] if w['index'] <= value['registered_count']]

results = {}
for order in ('reverse', 'forward'):
    prefix = f'priority-t7-{order}'
    weapons = json.loads((dev / f'{prefix}-weapons-1.1.0.json').read_text())
    caches = json.loads((dev / f'{prefix}-precache-1.1.0.json').read_text())
    modules = json.loads((dev / f'{prefix}-modules-1.1.0.json').read_text())
    assert modules['continuation_matches_os_export']
    assert any(m['name'] == 'bo3_stack.dll' and m['sha256'] == dll_sha256 for m in modules['modules'])
    log = (dev / f'{prefix}-exit-1.1.0.log').read_text()
    assert weapons['registered_count'] == control['registered_count'] == 174
    assert registered_names(weapons) == registered_names(control), order
    combined = [c for c in caches if c['name'] == 'zm_mod' and c['count'] == 484]
    assert combined, order
    for cache in combined:
        requests = [(r['type'], r['name']) for r in cache['entries']]
        assert len(requests) == len(set(requests)) == 484
        assert sum(t == 7 for t, _ in requests) == 35
    assert not any('SCRIPT ERROR' in line and 'weapon none' in line.lower()
                   for line in log.splitlines())
    assert 'PRIORITY type=' in log and 'COMPAT verified 1365 sites; applied=0 reused=1365' in log
    results[order] = {'registered_weapons': 174, 'names_match_control': True,
                      'unique_precache_requests': 484, 'weapon_precache_requests': 35,
                      'weapon_none_errors': 0}

result = {'version': '1.1.0', 'published': False,
          'dll_sha256': dll_sha256,
          'cases': results}
(dev / 'priority-gameplay-verification-1.1.0.json').write_text(json.dumps(result, indent=2))
print(json.dumps(result, indent=2))
