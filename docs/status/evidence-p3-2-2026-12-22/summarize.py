#!/usr/bin/env python3
"""Summarize P3-2 LP-thread A/B evidence stored next to this script.

Layout: <variant>/run{1,2}_{perf_probe.json,perf_probe.csv,summary.json,
report.txt,serial.log,...}.  Writes summary_runs.json/csv and summary_means.json
in this directory.  Variants without run results are reported as MISSING.
"""
import csv
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
variants = [
    ('control_lp1_fresh', 'control_lp1_fresh'),
    ('lp2', 'lp2'),
    ('auto', 'auto'),
    ('noshadow', 'noshadow'),
    ('res640', 'res640'),
]


def read_run(label, variant, run):
    wd = ROOT / variant
    pf = wd / f'run{run}_perf_probe.json'
    sm = wd / f'run{run}_summary.json'
    ser = wd / f'run{run}_serial.log'
    if not (pf.exists() and sm.exists()):
        return None
    p = json.loads(pf.read_text())
    s = json.loads(sm.read_text())
    text = ser.read_bytes().decode('utf-8', 'replace').replace('\r', '') if ser.exists() else ''
    fs = p.get('framestat', {})
    gp = fs.get('by_phase', {}).get('gameplay', {})
    ml = fs.get('by_phase', {}).get('map_load', {})
    phases = p.get('phases', {})
    chk = s.get('checks', [])
    checks_ok = all(c.get('pass') for c in chk)
    forb = s.get('metrics', {}).get('forbidden_counts', {})
    forbidden_sum = sum(forb.values()) if forb else None
    arg_m = re.search(r'\[XASH-SESSION\] launching xash3d args=(.*)', text)
    threads = re.findall(r'\[UTHREAD\] created tid=(0x[0-9A-Fa-f]+|\d+)', text)
    lines = text.splitlines()
    return {
        'label': label, 'variant': variant, 'run': run,
        'result': s.get('result'),
        'duration_s': s.get('duration_seconds'),
        'checks_ok': checks_ok,
        'failed_checks': [c.get('name') for c in chk if not c.get('pass')],
        'forbidden_sum': forbidden_sum,
        'error': s.get('error', ''),
        'frames_total': fs.get('frames'),
        'gameplay_frames': gp.get('frames'),
        'gameplay_span_s': round(gp.get('span_ms', 0) / 1000.0, 2) if gp else None,
        'gameplay_fps_mean': gp.get('fps_mean') if gp else None,
        'gameplay_period_p50': gp.get('period_ms', {}).get('p50_ms') if gp else None,
        'gameplay_period_p95': gp.get('period_ms', {}).get('p95_ms') if gp else None,
        'gameplay_period_mean': gp.get('period_ms', {}).get('mean_ms') if gp else None,
        'gameplay_swap_p50': gp.get('swap_ms', {}).get('p50_ms') if gp else None,
        'gameplay_swap_p95': gp.get('swap_ms', {}).get('p95_ms') if gp else None,
        'gameplay_swap_mean': gp.get('swap_ms', {}).get('mean_ms') if gp else None,
        'map_load_frames': ml.get('frames') if ml else None,
        'map_load_period_p50': ml.get('period_ms', {}).get('p50_ms') if ml else None,
        'map_load_swap_p50': ml.get('swap_ms', {}).get('p50_ms') if ml else None,
        'desktop_to_xorg_s': round(phases.get('desktop_to_xorg', {}).get('duration_s', 0), 1),
        'map_load_s': round(phases.get('map_load', {}).get('duration_s', 0), 1),
        'gameplay_s': round(phases.get('gameplay', {}).get('duration_s', 0), 1),
        'vcpu0_overall_pct': p.get('overall_vCPU_pct_of_one_core', {}).get('0'),
        'vcpu1_overall_pct': p.get('overall_vCPU_pct_of_one_core', {}).get('1'),
        'vcpu0_gameplay_pct': phases.get('gameplay', {}).get('vCPU_pct', {}).get('0'),
        'vcpu1_gameplay_pct': phases.get('gameplay', {}).get('vCPU_pct', {}).get('1'),
        'uthreads_serial': len(threads),
        'uthread_tids': ','.join(threads),
        'guest_smpstat': p.get('guest_smpstat', {}),
        'xash_args': arg_m.group(1).strip() if arg_m else '',
        'serial_lines': len(lines),
        'serial_bytes_raw': len(text.encode()),
        'workdir': str(wd),
    }


rows = []
for label, variant in variants:
    for run in (1, 2):
        r = read_run(label, variant, run)
        if r:
            rows.append(r)
        else:
            print(f'MISSING {label} run{run}', file=sys.stderr)

out_json = ROOT / 'summary_runs.json'
out_json.write_text(json.dumps(rows, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')

if rows:
    cols = ['label', 'run', 'result', 'duration_s', 'checks_ok', 'forbidden_sum',
            'frames_total', 'gameplay_frames', 'gameplay_period_p50', 'gameplay_period_p95',
            'gameplay_swap_p50', 'gameplay_swap_p95', 'gameplay_span_s',
            'desktop_to_xorg_s', 'map_load_s', 'gameplay_s',
            'vcpu0_overall_pct', 'vcpu1_overall_pct', 'vcpu0_gameplay_pct', 'vcpu1_gameplay_pct',
            'uthreads_serial', 'serial_lines', 'serial_bytes_raw', 'xash_args', 'error']
    with open(ROOT / 'summary_runs.csv', 'w', newline='', encoding='utf-8') as f:
        w = csv.DictWriter(f, fieldnames=cols)
        w.writeheader()
        for r in rows:
            w.writerow({k: r.get(k) for k in cols})
    print(f'wrote {out_json} with {len(rows)} runs')
    for r in rows:
        print(r['label'], r['run'], r['result'], r['duration_s'],
              'gp', r['gameplay_frames'], 'period', r['gameplay_period_p50'], r['gameplay_period_p95'],
              'swap', r['gameplay_swap_p50'], r['gameplay_swap_p95'],
              'ml', r['map_load_s'], 'vcpu0_gp', r['vcpu0_gameplay_pct'], 'ut', r['uthreads_serial'])

    mean_keys = ['duration_s', 'gameplay_period_p50', 'gameplay_period_p95',
                 'gameplay_swap_p50', 'gameplay_swap_p95', 'map_load_s', 'gameplay_s',
                 'vcpu0_gameplay_pct', 'vcpu1_gameplay_pct']
    means = {}
    for label, _variant in variants:
        vr = [r for r in rows if r['label'] == label and r['result'] == 'PASS']
        if len(vr) != 2:
            continue
        means[label] = {k: round(sum(r[k] for r in vr) / len(vr), 2) for k in mean_keys}
    (ROOT / 'summary_means.json').write_text(
        json.dumps(means, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
    print('means:', json.dumps(means, ensure_ascii=False))
else:
    print('no complete runs yet')