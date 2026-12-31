"""commands.json and the command vcol commands (_safe/addons/src/commands.rs, utils/cmd/commands.c).

    python3 own_commands.py VCOL [GROUP ...]

Names of somebody's own, several steps as one, values, what is frozen, in the program, in SQL, documents, keys, fs, dataset, ver and archive, and in vcol-query (when it lies beside vcol)."""
import json, os, shutil, subprocess, sys, tempfile, threading

VCOL = os.path.realpath(sys.argv[1])
QUERY = os.path.join(os.path.dirname(VCOL), 'vcol-query')

class Place:
    def __init__(self, name):
        self.dir = tempfile.mkdtemp(prefix=f'own-{name}-'); self.conf = os.path.join(self.dir, 'conf'); os.mkdir(self.conf, 0o700)
        self.env = dict(os.environ, VCOL_CONFIG_DIR=self.conf); self.env.pop('VCOL_COMMANDS', None)
        self.run('import', '-', 'sales.vcol', '--from', 'csv', stdin='id,city,price\n1,Pune,10\n2,Goa,20\n3,Pune,30\n')
    def run(self, *w, rc=0, stdin=None, program=VCOL, env=None):
        p = subprocess.run([program, *w], cwd=self.dir, env=dict(self.env, **(env or {})), input=stdin, stdin=None if stdin is not None else subprocess.DEVNULL, capture_output=True, text=True, timeout=60)
        assert rc is None or p.returncode == rc, f'{w} ended with {p.returncode}, not {rc}\n{p.stdout}\n{p.stderr}'
        self.err = p.stderr; self.rc = p.returncode
        return p.stdout
    def no(self, *w, says='frozen', **k):
        self.run(*w, rc=k.pop('rc', 7), **k); assert says in self.err, (w, self.err)
    def put(self, **k):
        p = os.path.join(self.conf, 'commands.json'); open(p, 'w').write(json.dumps({'version': 1, **k}, indent=1)); os.chmod(p, 0o600)
    def text(self): return open(os.path.join(self.conf, 'commands.json')).read()

def names(p):
    p.run('commands', 'add', 'show', 'cat')
    assert p.run('show', 'sales.vcol', '--csv') == p.run('cat', 'sales.vcol', '--csv')
    p.run('commands', 'add', '--note', 'the first ones', 'top', 'head', '{1}', '-n', '{2=1}', '{*}')
    assert len(p.run('top', 'sales.vcol').splitlines()) == 2
    assert len(p.run('top', 'sales.vcol', '2', '--csv').splitlines()) == 3
    assert 'the first ones' in p.run('top', '--help') and 'head {1}' in p.run('help', 'top') and 'Yours' in p.run('help') and 'top' in p.run('__complete', '=to')
    p.run('top', rc=2); assert 'vcol top VALUE1 [VALUE2=1]' in p.err, p.err
    p.run('commands', 'add', 'lists', 'cat', rc=2); p.run('commands', 'add', 'x', 'lists', 'reset', rc=2); p.run('commands', 'add', 'x', 'top', rc=2); p.run('commands', 'add', 'x', 'bash', '-c', 'ls', rc=2)
    p.run('commands', 'add', 'top', 'cat', rc=7)
    # nothing goes through a shell
    p.run('commands', 'add', 'out', 'export', '{1}', '{2}')
    p.run('out', 'sales.vcol', '$(touch bad); a.csv'); assert os.path.exists(os.path.join(p.dir, '$(touch bad); a.csv')) and not os.path.exists(os.path.join(p.dir, 'bad'))
    # a name of Vcol: asks, then counts; a program that reads what vcol writes gets the real one
    p.run('commands', 'add', 'ls', 'cat', rc=1); p.run('commands', 'add', '--yes', 'ls', 'cat')
    assert 'Goa' in p.run('ls', 'sales.vcol') and 'Goa' not in p.run('ls', 'sales.vcol', env={'VCOL_COMMANDS': 'plain'})
    p.run('commands', 'remove', 'ls'); assert 'Goa' not in p.run('ls', 'sales.vcol')
    p.run('commands', 'remove', 'cat'); assert 'no command of your own' in p.err
    l = json.loads(p.run('commands', '--json')); assert [c['name'] for c in l['commands']] == ['show', 'top', 'out'] and all(c['known'] for c in l['commands']), l

def steps(p):
    p.run('commands', 'add', 'neat', 'backup', '{1}', '{1}.bak.vcol', '--then', 'set', '{1}', 'price={2}', '-w', 'id = 1', '--then', 'cat', '{1}', '--csv')
    out = p.run('neat', 'sales.vcol', '99'); assert '1,Pune,99' in out and '1,Pune,10' in p.run('cat', 'sales.vcol.bak.vcol', '--csv')
    out = p.run('neat', 'sales.vcol', '100', rc=None); assert p.rc and 'step 1 of 3 (backup)' in p.err and 'the others were not run' in p.err and '1,Pune,99' in p.run('cat', 'sales.vcol', '--csv'), p.err
    p.run('commands', 'add', '--keep-going', 'both', 'cat', 'none.vcol', '--then', 'wc', '{1}'); p.run('both', 'sales.vcol', rc=4); assert 'step 1 of 2' in p.err and 'the others' not in p.err
    p.run('commands', 'ask', 'neat'); p.run('neat', 'sales.vcol', '5', rc=1); assert '1,Pune,99' in p.run('cat', 'sales.vcol', '--csv')
    os.unlink(os.path.join(p.dir, 'sales.vcol.bak.vcol')); p.run('neat', 'sales.vcol', '5', '--yes'); assert '1,Pune,5' in p.run('cat', 'sales.vcol', '--csv')
    p.run('commands', 'ask', 'wc'); p.run('wc', 'sales.vcol', rc=1); p.run('wc', 'sales.vcol', '--yes'); p.run('both', 'sales.vcol', rc=4)
    # entries that mean each other: a step is always a command of Vcol, so this ends
    p.put(vcol=[{'name': 'cat', 'run': ['wc']}, {'name': 'wc', 'run': ['cat']}]); assert 'Goa' in p.run('wc', 'sales.vcol') and 'Goa' not in p.run('cat', 'sales.vcol')

def frozen(p):
    p.run('commands', 'freeze', 'rm', '--note', 'ask Ann'); p.no('rm', 'sales.vcol', '-w', 'id = 1', '--yes', says='ask Ann'); assert 'Frozen: rm' in p.run('help')
    p.run('commands', 'freeze', 'db drop'); p.run('init', 's.vcol'); p.run('db', 's.vcol', 'create', 'x'); p.no('db', 's.vcol', 'drop', 'x', '--yes'); p.run('db', 's.vcol', 'list')
    p.run('commands', 'add', 'gone', 'rm', '{1}', '-w', 'id = 1'); p.no('gone', 'sales.vcol', '--yes'); assert '1,Pune,10' in p.run('cat', 'sales.vcol', '--csv')
    p.run('commands', 'freeze', 'remove', rc=2); assert 'no command' in p.err
    p.run('commands', 'freeze', 'commands', rc=2)
    p.run('commands', 'unfreeze', 'rm', rc=1); p.run('commands', 'unfreeze', 'rm', '--yes'); p.run('gone', 'sales.vcol', '--yes'); assert '1,Pune,10' not in p.run('cat', 'sales.vcol', '--csv')
    # only what stands there
    p.run('commands', 'defaultdeny', '--use', 'vcol'); p.no('cat', 'sales.vcol', says='only what stands'); p.run('commands'); p.run('help'); p.run('gone', 'sales.vcol', '--yes', rc=1); assert 'no rows' in p.err, p.err
    p.run('commands', 'allow', 'cat'); p.run('cat', 'sales.vcol'); p.no('wc', 'sales.vcol', says='only what')
    p.run('commands', 'defaultallow', rc=1); p.run('commands', 'defaultallow', '--yes'); p.run('wc', 'sales.vcol')
    # a file that cannot be understood
    p.put(vcol=[{'name': 'rm', 'frozn': True}]); p.no('cat', 'sales.vcol', says='line'); p.run('lists'); p.run('help'); p.run('commands', rc=None); assert 'reset' in p.err
    p.run('commands', 'freeze', 'rm', rc=2); p.run('commands', 'reset', '--yes'); p.run('cat', 'sales.vcol'); assert 'frozn' in open(os.path.join(p.conf, 'commands.json.old')).read()
    if os.name != 'nt': os.chmod(os.path.join(p.conf, 'commands.json'), 0o666); p.no('cat', 'sales.vcol', says='other accounts')

def db(p):
    p.run('init', 's.vcol'); q = lambda *w, **k: p.run('sql', 's.vcol', *w, **k)
    q("CREATE TABLE t (id int, name text); INSERT INTO t VALUES (1, 'Ann'), (2, 'Bob')")
    p.run('commands', 'add', '--use', 'sql', 'by_name', 'SELECT id FROM t WHERE name = $1'); p.run('commands', 'add', '--use', 'sql', 'twice', "INSERT INTO t VALUES (8, 'x')", 'SELECT count(*) AS n FROM t')
    assert q('by_name', 'Ann', '--csv').split() == ['id', '1'] and q('by_name', "x' OR '1'='1", '--csv').split() == ['id']
    assert q("by_name 'Bob'; SELECT 5 AS five", '--csv').split() == ['id', '2', 'five', '5'] and q('twice', '--csv').split() == ['n', '3']
    q('by_name', rc=2); assert 'takes 1 value' in p.err; q('by_name 1 2', rc=2)
    assert '2' in p.run('shell', 's.vcol', stdin='by_name Bob;\n')
    p.run('commands', 'add', '--use', 'sql', 'select', 'SELECT 1', rc=2); p.run('commands', 'add', '--use', 'sql', 'x', 'SELECT {1}', rc=2)
    p.run('commands', 'freeze', '--use', 'sql', 'delete'); p.run('commands', 'freeze', '--use', 'sql', 'drop table')
    for s in ['DELETE FROM t', 'WITH a AS (SELECT 1) DELETE FROM t', 'SELECT 1; DELETE FROM t', 'DROP TABLE t', 'EXPLAIN DELETE FROM t']: p.no('sql', 's.vcol', s); p.no('query', 's.vcol', s)
    p.no('shell', 's.vcol', stdin='delete from t;\n'); q("SELECT 'delete from t'"); q('CREATE TABLE u (a int)')
    if os.path.exists(QUERY): p.no('s.vcol', 'DELETE FROM t', program=QUERY); assert p.run('sql', 's.vcol', 'by_name', 'Ann', '--csv', program=QUERY).split() == ['id', '1']
    p.run('write', 's.qvcol', 'DELETE FROM t'); p.run('run', 's.qvcol', rc=None); assert p.rc, 'vcol run'; assert q('SELECT count(*) AS n FROM t', '--csv').split() == ['n', '3']
    # documents
    d = lambda *w, **k: p.run('doc', 's.vcol', *w, **k)
    d('db.c.insertMany([{a: 1}, {a: 5}, {a: "x"}])'); p.run('commands', 'add', '--use', 'doc', 'over', 'db.c.find({a: {$gt: {1}}}, {_id: 0})')
    assert '5' in d('over', '2') and '1' not in d('over', '2') and d('over', '{"$gt": 0}').strip() == '' and '5' in p.run('query', 's.vcol', 'over 2')
    p.run('commands', 'freeze', '--use', 'doc', 'deleteMany')
    for s in ['db.c.deleteMany({a: 1})', 'db.c.deleteOne({a: 1})', "{delete: 'c', deletes: [{q: {}, limit: 0}]}", 'db.c.findOneAndDelete({a: 1})', 'db.c.bulkWrite([{deleteOne: {filter: {a: 1}}}])']: p.no('doc', 's.vcol', s)
    n = d('db.c.countDocuments({})'); assert '3' in n, n
    p.run('commands', 'freeze', '--use', 'sql', 'call'); p.no('sql', 's.vcol', 'CALL f()')
    # keys
    k = lambda *w, **x: p.run('key', 's.vcol', *w, **x)
    k('SET', 'a', '1'); p.run('commands', 'add', '--use', 'key', 'put2', 'SET', '{1}', '{2}', '--then', 'GET', '{1}'); assert 'v w' in k('put2', 'b', 'v w')
    p.run('commands', 'freeze', '--use', 'key', 'FLUSHALL'); p.no('key', 's.vcol', 'flushall'); p.no('key', 's.vcol', 'FLUSHALL ASYNC'); assert '1' in k('GET a')
    p.run('commands', 'defaultdeny', '--use', 'sql'); p.no('sql', 's.vcol', 'SELECT 1', says='only what'); assert '1' in q('by_name', 'Ann'); p.run('commands', 'allow', '--use', 'sql', 'select'); q('SELECT 1'); p.no('sql', 's.vcol', "UPDATE t SET id = 1", says='only what')

def uses(p):
    os.mkdir(os.path.join(p.dir, 'folder')); open(os.path.join(p.dir, 'folder', 'a.txt'), 'w').write('hello\n')
    p.run('fs', 'd.vcol', 'make'); p.run('fs', 'd.vcol', 'mkdir', '/in')
    p.run('commands', 'add', '--use', 'fs', 'drop-off', 'put', '{1}', '/in/{2=new.txt}', '--then', 'ls', '/in'); assert 'new.txt' in p.run('fs', 'd.vcol', 'drop-off', 'folder/a.txt')
    p.run('commands', 'freeze', '--use', 'fs', 'rm'); p.no('fs', 'd.vcol', 'rm', '/in/new.txt'); p.run('fs', 'd.vcol', 'cat', '/in/new.txt')
    p.run('archive', 'x.vcol', 'pack', 'folder'); p.run('commands', 'add', '--use', 'archive', 'show', 'cat', '{1}'); assert p.run('archive', 'x.vcol', 'show', 'a.txt') == 'hello\n'
    p.run('commands', 'freeze', '--use', 'archive', 'rm'); p.no('archive', 'x.vcol', 'rm', 'a.txt', '--yes')
    p.run('ver', 'sales.vcol', 'init'); p.run('commands', 'add', '--use', 'ver', 'save', 'commit', '-m', '{1}'); p.run('set', 'sales.vcol', 'price=1', '-w', 'id = 1'); p.run('ver', 'sales.vcol', 'save', 'one less'); assert 'one less' in p.run('ver', 'sales.vcol', 'log')
    p.run('commands', 'freeze', '--use', 'ver', 'reset'); p.no('ver', 'sales.vcol', 'reset', '1'); p.run('commands', 'freeze', 'ver discard'); p.no('ver', 'sales.vcol', 'discard')
    p.run('commands', 'freeze', '--use', 'dataset', 'vacuum'); p.no('dataset', 'folder', 'vacuum'); p.run('commands', 'add', '--use', 'dataset', 'show', 'list'); a = p.run('dataset', 'folder', 'show', rc=None); r = p.rc; assert (a, r) == (p.run('dataset', 'folder', 'list', rc=None), p.rc)

def known(p):
    """every name that vcol commands known shows is one that Vcol has, and none is missing that its messages show"""
    lines = dict(l.split(' ', 1) for l in p.run('commands', 'known').splitlines()); assert set(lines) == {'vcol', 'fs', 'dataset', 'ver', 'archive'}
    for u in ['dataset', 'archive', 'fs', 'ver']:
        for w in lines[u].split(): p.run(u, 'none.vcol', w, rc=None); assert 'is none of' not in p.err and 'nothing that' not in p.err and 'no command' not in p.err, (u, w, p.err)
        p.run(u, 'none.vcol', 'no-such-thing', rc=2)
        said = p.err.split(' is none of ')[-1].splitlines()[0] if ' is none of ' in p.err else None
        if said: assert {w.strip(' .\n') for w in said.split(',')} <= set(lines[u].split()) , said
    assert set(lines['vcol'].split()) >= {'cat', 'commands', 'lists', 'sql'}

def setup(p):
    p.run('commands', 'freeze', 'rm'); before = p.text(); env = {'VCOL_CONFIG_DIR': p.conf}
    p.run('setup', 'inst', env=env); assert open(os.path.join(p.dir, 'inst', 'config', 'commands.json')).read() == before
    q = Place('fresh'); q.run('setup', 'inst'); t = open(os.path.join(q.dir, 'inst', 'config', 'commands.json')).read(); shutil.rmtree(q.dir)
    assert set(json.loads(t)) == {'version', 'default', 'vcol', 'sql', 'doc', 'key', 'fs', 'dataset', 'ver', 'archive'}

GROUPS = {f.__name__: f for f in (names, steps, frozen, db, uses, known, setup)}
def main():
    bad = []
    def one(n):
        p = None
        try: p = Place(n); GROUPS[n](p); print(f'{n:10} ok', flush=True)
        except Exception as e:
            import traceback; bad.append(n); print(f'{n:10} FAILED\n{traceback.format_exc()}', flush=True)
        finally:
            if p: shutil.rmtree(p.dir, ignore_errors=True)
    t = [threading.Thread(target=one, args=(n,)) for n in (sys.argv[2:] or GROUPS)]
    for x in t: x.start()
    for x in t: x.join()
    if bad: sys.exit(1)
    print('commands.json: all right')
main()
