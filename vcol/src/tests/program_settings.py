"""settings.json and the command vcol settings (_safe/addons/src/settings.rs, utils/settings, utils/cmd/settings.c).

    python3 program_settings.py VCOL [GROUP ...]

That each kind of setting reaches the place it is for: output, log, database, saving, versions, history, permissions, switched-off parts; and what goes before the file."""
import glob, json, os, shutil, subprocess, sys, tempfile, threading, time

VCOL = os.path.realpath(sys.argv[1])
QUERY = os.path.join(os.path.dirname(VCOL), 'vcol-query')

class Place:
    def __init__(self, name):
        self.dir = tempfile.mkdtemp(prefix=f'set-{name}-'); self.conf = os.path.join(self.dir, 'conf'); os.mkdir(self.conf, 0o700); self.file = os.path.join(self.conf, 'settings.json')
        self.env = {k: v for k, v in os.environ.items() if not k.startswith('VCOL')}
        self.env.update(VCOL_CONFIG_DIR=self.conf, HOME=self.dir, XDG_STATE_HOME=self.dir + '/state', XDG_DATA_HOME=self.dir + '/data', XDG_CONFIG_HOME=self.dir + '/xdg', XDG_CACHE_HOME=self.dir + '/cache')
        self.run('import', '-', 'sales.vcol', '--from', 'csv', stdin='id,city,price\n1,Pune,10\n2,Goa,20\n3,Pune,30\n')
    def run(self, *w, rc=0, stdin=None, program=VCOL, env=None):
        p = subprocess.run([program, *w], cwd=self.dir, env=dict(self.env, **(env or {})), input=stdin, stdin=None if stdin is not None else subprocess.DEVNULL, capture_output=True, text=True, timeout=60)
        assert rc is None or p.returncode == rc, f'{w} ended with {p.returncode}, not {rc}\n{p.stdout}\n{p.stderr}'
        self.err = p.stderr; self.rc = p.returncode
        return p.stdout
    def set(self, *w, **k): return self.run('settings', 'set', *w, **k)
    def no(self, *w, says, rc=7, **k): self.run(*w, rc=rc, **k); assert says in self.err, (w, self.err)
    def put(self, text): open(self.file, 'w').write(text); os.chmod(self.file, 0o600)
    def text(self): return open(self.file).read()
    def tty(self, *w):                                               # what a person at a terminal sees
        import pty
        a, b = pty.openpty(); p = subprocess.Popen([VCOL, *w], cwd=self.dir, env=dict(self.env, TERM='xterm-256color'), stdin=subprocess.DEVNULL, stdout=b, stderr=subprocess.DEVNULL); os.close(b); t = b''
        while True:
            try: x = os.read(a, 65536)
            except OSError: break
            if not x: break
            t += x
        os.close(a); p.wait(60); return t.decode()

def command(p):
    l = json.loads(p.run('settings', '--json')); assert not l['wrong'] and not any(x['changed'] for x in l['settings']) and len(l['settings']) > 60
    p.set('appearance.theme', 'dark', 'log.keepDays', '90'); assert p.run('settings', 'get', 'log.keepDays') == '90\n' and p.run('settings', 'get', 'appearance.theme') == 'dark\n'
    assert '// ' in p.text() and set(p.run('settings', '--changed', '--names').split()) == {'appearance.theme', 'log.keepDays'}
    before = p.text(); p.set('log.keepDays', '5', 'appearance.theme', 'pink', rc=2); assert p.text() == before and 'light' in p.err, p.err      # all or none
    p.set('log.kepDays', '5', rc=2); assert 'log.keepDays' in p.err or 'log.kepDays' in p.err; p.set('log.keepDays', rc=2); p.run('settings', 'get', 'log', rc=2)
    p.run('settings', 'unset', 'log.keepDays'); assert p.run('settings', 'get', 'log.keepDays') == '30\n'
    p.run('settings', 'reset', rc=1); p.run('settings', 'reset', '--yes'); assert p.run('settings', 'get', 'appearance.theme') == 'system\n' and 'dark' in open(p.file + '.old').read()
    # by hand, like an editor leaves it
    p.put('{ // mine\n  "output.wide": true, /* x */\n  "log.keepDays": 7,\n}\n'); p.set('log.keepDays', '8'); assert p.text() == '{ // mine\n  "output.wide": true, /* x */\n  "log.keepDays": 8,\n}\n', p.text()
    p.run('settings', 'fill'); assert '// mine' in p.text() and '"database.checkpointMb": 4' in p.text() and p.run('settings', 'get', 'log.keepDays') == '8\n'

def wrong(p):
    p.put('{\n  "log.keepDays": "many",\n  "nothing.here": 1,\n  "output.wide": true\n}\n'); p.run('cat', 'sales.vcol'); p.run('settings'); assert 'line 2' in p.err and 'line 3' in p.err, p.err
    p.put('{"permissions.readOnly": "yess"}'); p.no('set', 'sales.vcol', 'price=1', '-w', 'id = 1', '--yes', says='readOnly')      # a protection that is written wrong stays one
    p.put('{"utilities.network": 0}'); p.no('net', 'list', says='utilities.network')
    p.put('{"log.keepDays": 7\n "x": 1}'); p.no('cat', 'sales.vcol', says='line 2'); p.run('help'); p.run('lists'); p.run('settings', rc=2); assert 'reset' in p.err
    if os.path.exists(QUERY): p.no('sales.vcol', 'SELECT 1', says='settings.json', program=QUERY)
    p.run('settings', 'reset', '--yes'); p.run('cat', 'sales.vcol')
    if os.name != 'nt': os.chmod(p.file, 0o666); p.no('cat', 'sales.vcol', says='other accounts')

def output(p):
    p.set('output.format', 'json'); assert p.tty('cat', 'sales.vcol').startswith('{') and not p.run('cat', 'sales.vcol').startswith('{') and p.tty('cat', 'sales.vcol', '--csv').startswith('id,city')
    p.set('output.format', 'grid'); assert '\x1b[' in p.tty('cat', 'sales.vcol'); p.set('output.color', 'never'); assert '\x1b[' not in p.tty('cat', 'sales.vcol') and '\x1b[' in p.tty('cat', 'sales.vcol', '--color', 'always')

def log(p):
    logs = lambda: [f for f in glob.glob(p.dir + '/**/*', recursive=True) if '/state/' in f and os.path.isfile(f) and ('.log' in f or '.json' in f)]
    p.run('cat', 'sales.vcol'); assert not logs(), logs()
    p.set('log.level', 'trace', 'log.hideNames', 'true'); p.run('init', 'secretname.vcol'); p.run('sql', 'secretname.vcol', 'CREATE TABLE t (a int); INSERT INTO t VALUES (1)')
    t = ''.join(open(f).read() for f in logs()); assert t and all(json.loads(x) for x in t.splitlines()) and 'secretname' not in t, t[:600]
    p.set('log.folder', p.dir + '/mylogs', 'log.format', 'logfmt'); os.mkdir(p.dir + '/mylogs', 0o700); p.run('sql', 'secretname.vcol', 'SELECT 1'); t = ''.join(open(f).read() for f in glob.glob(p.dir + '/mylogs/*')); assert '=' in t and not t.startswith('{'), t[:300]
    p.run('sql', 'secretname.vcol', 'SELECT 1', env={'VCOL_LOG_DIR': p.dir + '/other'}); assert glob.glob(p.dir + '/other/*')      # a variable goes before the file
    n = len(''.join(open(f).read() for f in glob.glob(p.dir + '/mylogs/*'))); p.run('sql', 'secretname.vcol', 'SELECT 1', env={'VCOL_LOG': 'off'}); assert n == len(''.join(open(f).read() for f in glob.glob(p.dir + '/mylogs/*')))
    p.set('log.to', 'screen'); p.run('sql', 'secretname.vcol', 'SELECT 1'); assert p.err

def database(p):
    p.run('init', 's.vcol'); p.run('db', 's.vcol', 'wal', 'on'); q = lambda t, **k: p.run('sql', 's.vcol', t, **k); wal = p.dir + '/s.vcol.wal'
    q('CREATE TABLE t (a int, b text)'); size = lambda: os.path.getsize(wal) if os.path.exists(wal) else 0
    for k in range(4): q(f"INSERT INTO t VALUES ({k}, 'x')")
    many = size(); p.set('database.checkpointCommits', '1')
    for k in range(4): q(f"INSERT INTO t VALUES ({k}, 'x')")
    assert size() <= many and '8' in q('SELECT count(*) FROM t')
    p.set('database.memoryMb', '1'); q("INSERT INTO t SELECT g, repeat('y', 200) FROM generate_series(1, 40000) g", rc=None); r = p.rc; q('SELECT a, b, count(*) FROM t GROUP BY a, b ORDER BY b, a', rc=None); assert p.rc or r, 'one megabyte was enough'
    p.run('settings', 'unset', 'database.memoryMb')
    # another program holds the lock: how long is waited
    p.set('database.waitSeconds', '1', 'database.durability', 'normal'); q('INSERT INTO t VALUES (1, NULL)')

def seconds(p):                                                      # what lies in the WAL goes into the file by itself, in a program that stays
    p.run('init', 's.vcol'); p.run('db', 's.vcol', 'wal', 'on'); p.run('sql', 's.vcol', 'CREATE TABLE t (a int)'); p.set('database.checkpointSeconds', '1')
    if not os.path.exists(QUERY) or os.name == 'nt': return
    import pty
    a, b = pty.openpty(); x = subprocess.Popen([QUERY, 'shell', 's.vcol'], cwd=p.dir, env=dict(p.env, TERM='dumb'), stdin=b, stdout=b, stderr=b, start_new_session=True); os.close(b)
    wal = p.dir + '/s.vcol.wal'; size = lambda: os.path.getsize(wal) if os.path.exists(wal) else 0
    def until(what, s=20):
        e = time.time() + s
        while not what(): assert time.time() < e, size(); time.sleep(.02)
    try:
        for k in 1, 2, 3: os.write(a, b'INSERT INTO t VALUES (%d);\n' % k)
        until(lambda: size() > 64); until(lambda: size() <= 64)       # what lay in it is in the file now, and nobody asked
        p.run('sql', 's.vcol', 'INSERT INTO t VALUES (4)'); assert size() <= 64, size()      # a command that ends does not wait for the time, also when somebody else has the file open
        os.write(a, b'\\q\n'); x.wait(30)
    finally:
        if x.poll() is None: x.kill(); x.wait()
        os.close(a)
    assert '4' in p.run('sql', 's.vcol', 'SELECT count(*) FROM t')

def versions(p):
    p.set('versions.keepOldValues', 'true'); p.run('set', 'sales.vcol', 'price=99', '-w', 'id = 1'); assert '1' in p.run('log', 'sales.vcol')
    p.run('import', '-', 'b.vcol', '--from', 'csv', stdin='id,v\n1,2\n'); p.set('versions.keepOldValues', 'false'); p.run('set', 'b.vcol', 'v=3', '-w', 'id = 1')
    p.set('versions.author', 'Ann of the test'); p.run('ver', 'sales.vcol', 'init'); p.run('set', 'sales.vcol', 'price=98', '-w', 'id = 1'); p.run('ver', 'sales.vcol', 'commit', '-m', 'x'); assert 'Ann of the test' in p.run('ver', 'sales.vcol', 'log')
    p.run('set', 'sales.vcol', 'price=97', '-w', 'id = 1'); p.run('ver', 'sales.vcol', 'commit', '-m', 'y', env={'VCOL_AUTHOR': 'Ben'}); assert 'Ben' in p.run('ver', 'sales.vcol', 'log')
    p.set('history.always', 'true'); p.run('set', 'b.vcol', 'v=4', '-w', 'id = 1'); assert 'update' in p.run('history', 'b.vcol')
    p.set('versions.keepOldValues', 'true'); p.run('set', 'b.vcol', 'v=5', '-w', 'id = 1'); p.run('log', 'b.vcol', '--undo', '--yes', rc=None); assert 'nothing else' not in p.err

def saving(p):
    p.set('autosave.afterMs', '2500', 'autosave.on', 'false'); l = p.run('autosave', '--json'); assert '2500ms' in l and '"off"' in l, l
    p.run('autosave', 'on'); assert p.run('settings', 'get', 'autosave.on') == 'true\n'

def permissions(p):
    rows = lambda: p.run('cat', 'sales.vcol', '--csv').count('\n')
    p.run('rm', 'sales.vcol', '-w', 'id = 1', rc=None); assert p.rc and rows() == 4
    p.set('permissions.confirm', 'never', rc=1); p.set('permissions.confirm', 'never', '--yes'); p.run('rm', 'sales.vcol', '-w', 'id = 1'); assert rows() == 3
    p.run('lists', 'defaultallow', rc=1); p.run('settings', 'reset', rc=1)                 # what lets more start or run is asked all the same
    p.run('cp', 'sales.vcol', 'v.vcol'); p.run('ver', 'v.vcol', 'init'); p.run('init', 'd.vcol'); p.run('sql', 'd.vcol', 'CREATE TABLE t (a int)'); p.run('fs', 'f.vcol', 'make'); p.set('permissions.readOnly', 'true'); p.no('rm', 'sales.vcol', '-w', 'id = 2', '--yes', says='readOnly'); assert rows() == 3
    p.no('sql', 'd.vcol', 'INSERT INTO t VALUES (9)', says='readOnly'); p.run('sql', 'd.vcol', 'SELECT 1'); p.run('cp', 'sales.vcol', 'copy.vcol')
    for w in ['init', 'n.vcol'], ['fs', 'n.vcol', 'make'], ['ver', 'v.vcol', 'branch', 'x'], ['ver', 'v.vcol', 'label', 'y'], ['ver', 'sales.vcol', 'init'], ['history', 'sales.vcol', 'on'], ['filelog', 'sales.vcol', 'on'], ['config', 'tidy'], ['fs', 'f.vcol', 'mkdir', '/a']: p.no(*w, says='readOnly', rc=None); assert p.rc
    p.no('import', '-', 'n.vcol', '--from', 'csv', says='readOnly', rc=None, stdin='a\n1\n'); assert not os.path.exists(p.dir + '/n.vcol') and rows() == 3
    p.run('settings', 'unset', 'permissions.readOnly', rc=1); p.run('settings', 'unset', 'permissions.readOnly', '--yes'); p.run('rm', 'sales.vcol', '-w', 'id = 2'); assert rows() == 2

def parts(p):
    for part, w in {'app': ['app', '--no-browser'], 'terminal': ['tui'], 'network': ['net', 'list'], 'git': ['external', 'link', 'git'], 'code': ['dev', 'list'], 'mount': ['mount', 'sales.vcol', 'm'], 'addons': ['addon', 'run', 'x', 'y', 'z']}.items():
        p.set('utilities.' + part, 'false'); p.run(*w, rc=None); assert p.rc and 'utilities.' + part in p.err or part == 'addons' and p.rc, (part, p.rc, p.err)
    p.set('utilities.git', 'true', rc=1); p.set('utilities.git', 'true', '--yes'); p.run('external', rc=None); assert 'utilities.git' not in p.err
    p.run('cat', 'sales.vcol')

def service(p):                                                      # what the pages ask
    sys.path.insert(0, os.path.dirname(os.path.realpath(__file__))); keep = sys.argv; sys.argv = [keep[0], VCOL]
    from app_use import Use, begin, refused
    sys.argv = keep; old = os.environ.get('VCOL_CONFIG_DIR'); os.environ['VCOL_CONFIG_DIR'] = p.conf
    try:
        s, page, _ = begin(p.dir); q = Use(page, 'settings'); l = {x['key']: x for x in q('show')['settings']}; assert l['appearance.theme']['value'] == 'system'
        assert q('set', set={'appearance.theme': 'dark', 'terminal.mouse': False, 'appearance.ownColors': {'command': '#7a3ff2'}})['changed'] == 3 and '"dark"' in p.text() and p.run('settings', 'get', 'terminal.mouse') == 'false\n'
        q('set', set={'appearance.theme': None}); assert p.run('settings', 'get', 'appearance.theme') == 'system\n' and {x['key'] for x in q('show', only='appearance')['settings']} < set(l)
        for w in {'permissions.confirm': 'never'}, {'utilities.git': True}, {'log.level': 'off'}, {'appearance.theme': 'pink'}, {}: refused(q, 'set', set=w)
        p.set('appearance.theme', 'light', 'utilities.git', 'false'); assert {x['key']: x['value'] for x in q('show')['settings']}['appearance.theme'] == 'light'      # changed outside, while the service runs
        good = p.text(); p.put('{"appearance.theme": '); assert {x['key']: x['value'] for x in q('show')['settings']}['appearance.theme'] == 'light'; p.put(good)      # half written: what was read before counts
        s.end()
    finally:
        if old is None: del os.environ['VCOL_CONFIG_DIR']
        else: os.environ['VCOL_CONFIG_DIR'] = old

GROUPS = {f.__name__: f for f in (command, wrong, output, log, database, seconds, versions, saving, permissions, parts, service)}
def main():
    bad = []
    def one(n):
        p = None
        try: p = Place(n); GROUPS[n](p); print(f'{n:11} ok', flush=True)
        except BaseException:
            import traceback; bad.append(n); print(f'{n:11} FAILED\n{traceback.format_exc()}', flush=True)
        finally:
            if p: shutil.rmtree(p.dir, ignore_errors=True)
    t = [threading.Thread(target=one, args=(n,)) for n in (sys.argv[2:] or GROUPS)]
    for x in t: x.start()
    for x in t: x.join()
    if bad: sys.exit(1)
    print('settings.json: all right')
main()
