"""Every command behind a key must exist in vcol, with its words and options: python3 check_commands.py VCOL"""
import os, re, subprocess, sys
V = sys.argv[1]; d = os.path.dirname(os.path.dirname(os.path.abspath(__file__))) + '/src/'; src = ''.join(open(d + f).read() for f in ('view.rs', 'app.rs', 'rows.rs')); helps = {}; bad = n = 0
def text(c, w):
    k = (c, w) if c == 'ver' else (c, '')
    if k not in helps: r = subprocess.run([V, 'ver', 'x', w, '--help'] if c == 'ver' and w else [V, 'help', c], capture_output=True, text=True); helps[k] = r.stdout if r.returncode == 0 else ''
    return helps[k]
names = set(re.findall(r'^\s+([a-z-]+) ', subprocess.run([V, 'help'], capture_output=True, text=True).stdout, re.M))
for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', src):
    t = m[1].replace('\\"', '"'); w = t.split()
    if not w or w[0] not in names or not re.search(r'\{|--', t) or 'vcol' in t: continue
    n += 1; q = re.sub(r'"[^"]*"', 'X', t); q = re.sub(r'<\{\w+\}', '', q); sub = ''
    if w[0] == 'ver' and len(w) > 2: sub = w[2]
    h = text(w[0], sub)
    if not h: bad += 1; print('no help:', t); continue
    for o in re.findall(r'(?<![\w-])(--?[a-z][\w-]*)', re.sub(r'\{[^}]*\}', '', q)):
        if not re.search(r'(?<![\w-])' + re.escape(o) + r'(?![\w-])', h): bad += 1; print(f'{o} is not in the help of {w[0]} {sub}: {t}')
    if w[0] in ('fs', 'archive', 'dataset', 'partitions', 'net', 'addon', 'app'):
        i = 2 if w[0] in ('fs', 'archive', 'dataset') else 1
        if len(w) > i and re.fullmatch(r'[a-z-]+', w[i]) and not re.search(r'(?<![\w-])' + w[i] + r'(?![\w-])', h): bad += 1; print(f'{w[i]} is nothing of {w[0]}: {t}')
print(n, 'commands,', bad, 'wrong'); sys.exit(bad > 0)
