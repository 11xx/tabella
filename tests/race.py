import sys, math, collections
kind = {l.split('\t')[0].split('/')[-1]: l.split('\t')[1].strip() for l in open(sys.argv[2]) if '\t' in l}
D = collections.defaultdict(dict)
for l in open(sys.argv[1]):
    n, who, size, w, r, same = l.split('\t'); D[n][who] = (int(size), float(w), float(r), int(same))
gm = lambda v: math.exp(sum(map(math.log, v)) / len(v))
full = [n for n in D if all(v[3] for v in D[n].values())]
print(len(D), 'pictures,', len(full), 'that all can write; not:', [n for n in D if n not in full])
for k in ['ALL'] + sorted(set(kind[n] for n in full)):
    P = [n for n in full if k in ('ALL', kind[n])]
    print(f'{k} ({len(P)})'); 
    for who in D[full[0]]: print(f"   {who:10s} size {gm([D[n][who][0]/D[n]['titellus'][0] for n in P]):5.2f}  {gm([D[n][who][0] for n in P])/1e3:6.0f} kB  write {gm([D[n][who][1] for n in P]):6.1f} ms  read {gm([D[n][who][2] for n in P]):5.1f} ms")
