#!/usr/bin/env python3
"""Reject per-case regressions against the previously validated official disks."""
import argparse, json
from pathlib import Path

p=argparse.ArgumentParser()
p.add_argument('--profile',required=True)
p.add_argument('--results',type=Path,required=True)
p.add_argument('--sha256',required=True)
a=p.parse_args()
baseline=json.loads(Path(__file__).with_name('basic-baseline.json').read_text())[a.profile]
rows=json.loads(a.results.read_text())
actual={r['path']:r['status'] for r in rows}
required={path for path,status in baseline['cases'].items() if status=='passed'}
lost=sorted(path for path in required if actual.get(path)!='passed')
errors=[]
if a.sha256!=baseline['disk_sha256']:errors.append('disk differs from baseline')
if len(actual)!=len(rows) or set(actual)!=set(baseline['cases']):errors.append('case identities differ')
if any(r['status'] in ('timeout','exec-failed') for r in rows):errors.append('timeout or exec failure')
if lost:errors.append('previously passing cases regressed')
report=dict(status='failed' if errors else 'passed',required=len(required),
            retained=len(required)-len(lost),regressions=lost,errors=errors)
a.results.with_name('regression.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
raise SystemExit(bool(errors))
