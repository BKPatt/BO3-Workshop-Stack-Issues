"""Verify read-only live DB snapshots from both selection orders."""
import json
from pathlib import Path

root=Path(__file__).resolve().parents[1]
expected={
    'a-first-core':{'shared':'A_core_mod','cross':'A_core_mod'},
    'a-first-zombies':{'shared':'A_core_mod','cross':'A_core_mod'},
    'b-first-core':{'shared':'B_core_mod','cross':'A_core_mod'},
    'b-first-zombies':{'shared':'B_core_mod','cross':'B_zm_mod'},
}
results={}
for case,wanted in expected.items():
    path=root/'dev'/f'priority-{case}-1.1.0.json'
    entries=json.loads(path.read_text())
    observed={Path(row['name']).stem:row.get('raw_text') for row in entries}
    assert observed==wanted,(case,observed,wanted)
    assert all(row['type']==47 and row['default']==0 for row in entries)
    results[case]={'passed':True,'active_values':observed,'evidence':str(path.relative_to(root))}
value={'version':'1.1.0','published':False,'scope':'Live same-phase and cross-phase duplicate asset priority with clear/reorder','cases':results}
(root/'dev/priority-fixture-verification-1.1.0.json').write_text(json.dumps(value,indent=2))
print(json.dumps(value,indent=2))
