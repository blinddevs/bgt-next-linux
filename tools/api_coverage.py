"""Audit registration names/arity; registration alone does not prove compatibility."""
from pathlib import Path
from collections import Counter
import json
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
compiler = ROOT / 'build/Release/bgt-next.exe'
run = subprocess.run([str(compiler), '--api'], capture_output=True, timeout=20, check=True)
registered = []
for line in run.stdout.decode().splitlines():
    scope, name, count, declaration = line.split('\t', 3)
    registered.append({'scope': scope, 'name': name, 'arity': int(count), 'declaration': declaration})
keys = {(entry['scope'], entry['name'], entry['arity']) for entry in registered}
original = json.loads((ROOT / 'research/compiler-api-bindings.json').read_text())
audit = []
for item in original:
    match = re.search(r'([A-Za-z_][A-Za-z0-9_]*)\((.*)\)', item['signature'])
    if not match or match.group(1) == 'f':
        continue
    scope = item['object_name']
    if not scope:
        if item['registration_vtable_offset'] != '0x24':
            continue
        scope = 'global'
    parameters = match.group(2).strip()
    arity = len(parameters.split(',')) if parameters else 0
    key = (scope, match.group(1), arity)
    audit.append({'scope': scope, 'signature': item['signature'], 'registered_name_and_arity': key in keys})
report = {'scope': 'Names and parameter counts only; native signatures, semantics and unextracted APIs need separate verification',
          'registered': registered, 'original': audit,
          'matched': sum(item['registered_name_and_arity'] for item in audit), 'audited': len(audit),
          'missing_by_type': dict(Counter(item['scope'] for item in audit if not item['registered_name_and_arity']))}
(ROOT / 'research/api-coverage.json').write_text(json.dumps(report, indent=2) + '\n', encoding='utf-8')
print(json.dumps({key: report[key] for key in ['matched', 'audited', 'missing_by_type']}, indent=2))
for item in audit:
    if not item['registered_name_and_arity']:
        print(item['scope'], item['signature'])
