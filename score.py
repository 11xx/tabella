#!/usr/bin/env python3
"""score.py [-t] [-w] [-jN] [NAME=VALUE ...]: writes all tuning pictures, checks them, and compares with libwebp level 6 and titellus.
Sizes come from eight runs at a time, or N; with -t one picture at a time, for times worth reading. -w takes the pictures
of the web that bench/pictures.py of pagella fetches, with the results of their own race."""
import sys, os, subprocess, math, concurrent.futures as cf
home = os.path.expanduser('~')
env = dict(os.environ); timed = '-t' in sys.argv; short = '-s' in sys.argv; web = '-w' in sys.argv
jobs = next((int(a[2:]) for a in sys.argv if a[:2] == '-j'), 8)
for a in sys.argv[1:]:
    if '=' in a: k, v = a.split('=', 1); env[k] = v
R = {}
base = os.environ.get('XDG_CACHE_HOME', home + '/.cache') + '/titellus/results/'
for f in ['web-rivals-tune.tsv'] if web else ['rivals-tune-again.tsv', 'rivals-tune-fast.tsv', 'rivals-tune-slow.tsv', 'quiet-tune.tsv']:
    for l in open(base + f):
        p = l.rstrip('\n').split('\t')
        if l[0] == '#': continue
        if p[0] == 'picture': h = p; continue
        d = dict(zip(h, p))
        if d['status'] == 'ok': R[d['codec'] + '@' + d['threads'], d['picture']] = (int(d['bytes']), float(d['write']), float(d['read']))
lines = [l.split('\t') for l in open(base + ('web-tune-list.txt' if web else 'tune-list.txt')).read().split('\n') if l]
kind = {os.path.basename(p): k.strip() for p, k in lines}
def run(p):
    return subprocess.run([os.path.dirname(os.path.abspath(__file__)) + '/' + env.get('TRY', 'build/tests/try'), '-n', env.get('N', '4') if timed else '1', p], env=env, capture_output=True, text=True).stdout.strip().split('\t')
with cf.ThreadPoolExecutor(1 if timed else jobs) as ex: rows = list(ex.map(run, [p for p, _ in lines]))
gm = lambda v: math.exp(sum(map(math.log, v)) / len(v)) if v else float('nan')
S = {}
for r in rows:
    if len(r) < 5: print('FAILED', r); continue
    n, size, ms, ok, rd = r[0], int(r[1]), float(r[2]), r[3], float(r[5])
    if ok == 'unsupported': continue
    if ok != 'same': print('BAD', r)
    w = R.get(('webp-z6@1', n)); m0 = R.get(('zenwebp-m0@1', n)); t = R['titellus@1', n]
    if not short: print(f"{n:32s} {kind[n]:10s} {size/1e3:7.1f}k {ms:6.1f}ms read {rd:5.1f} | z6 {w[0]/1e3:7.1f}k {w[1]:5.0f}ms {size/w[0]:.3f} | tit {size/t[0]:.2f}")
    for k in (kind[n], 'ALL'): S.setdefault(k, []).append((size / w[0], size / t[0], ms, rd, size/m0[0]))
for k, v in S.items(): c = list(zip(*v)); print(f"{k:12s} {len(v):3d}  to z6 {gm(c[0]):.3f}  to zen-m0 {gm(c[4]):.3f}  to titellus {gm(c[1]):.3f}  write {gm(c[2]):6.2f} ms  read {gm(c[3]):.2f} ms")
