"""What a person does, from the first key to the bytes in the file: python3 test_tui.py VCOL VCOL-TUI [NAME ..]
Every test has a folder and a terminal of its own; what it did is asked from vcol, not from the screen."""
import json, os, re, subprocess, sys, tempfile, time, traceback
from multiprocessing import Pool
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from drive import Tui
V, T, ONLY = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), sys.argv[3:]
class Place:
    def __init__(s, d): s.d = d; s.open = []; s.env = {'XDG_CONFIG_HOME': d + '/conf', 'XDG_DATA_HOME': d + '/data', 'XDG_STATE_HOME': d + '/state', 'HOME': d}   # nothing of the person who runs the tests is touched
    def vcol(s, *a, code=0, input=None):
        r = subprocess.run([V, *a], cwd=s.d, input=input, capture_output=True, text=True, timeout=30, env={**os.environ, **s.env}); assert code is None or r.returncode == code, (a, r.returncode, r.stdout[-300:], r.stderr[-300:]); return r.stdout
    def set(s, name): return s.vcol('settings', 'get', name).strip()
    def rows(s, *a): return [json.loads(l) for l in s.vcol(*a, '--json').splitlines()]
    def tui(s, *a, **k): t = Tui(T, V, *a, cwd=s.d, env={**s.env, **k.pop('env', {})}.items(), **k); s.open.append(t); return t
    def soon(s, t, what, most=6):
        end = time.time() + most
        while not re.search(what, t.text()): assert time.time() < end, (what, t.text()); t.read(.1)
    def write(s, n, t): open(os.path.join(s.d, n), 'w').write(t); return n
    def table(s, n='t.vcol', rows=50): s.write('t.csv', 'id,name,city,total\n' + ''.join(f'{i},n{i},{["Oslo", "Lima", ""][i % 3]},{i * 1.5}\n' for i in range(rows))); s.vcol('import', 't.csv', n); return n
    def base(s, n='s.vcol'): s.vcol('init', n); s.table('_t.vcol'); s.vcol('sql', n, 'CREATE TABLE orders (id BIGINT, name TEXT, city TEXT, total DOUBLE)'); s.vcol('append', n, 't.csv', '-t', 'orders'); return n
TESTS = []
def test(f): TESTS.append(f); return f

@test
def edit_and_undo(p):
    p.table(); t = p.tui('t.vcol'); t.has('Look only', 'rows 0-').press('right', 'e').type('X').press('enter').has('nothing can be changed'); assert p.rows('cat', 't.vcol', '--skip', '0', '--rows', '1')[0]['name'] == 'n0'
    t.press('stab').has('Ask first').press('e').type('X').press('enter').has('1 row would be changed', 'n0', '→', 'n0X', 'Yes', 'No'); assert p.rows('head', 't.vcol')[0]['name'] == 'n0'
    t.press('n').has('Nothing was done'); assert p.rows('head', 't.vcol')[0]['name'] == 'n0'
    t.press('e').type('X').press('enter', 'y').has('✓', 'n0X', 'Ctrl+Z'); assert p.rows('head', 't.vcol')[0]['name'] == 'n0X'
    t.press('ctrl+z').has('n0X').press('y').lacks('n0X │'); assert p.rows('head', 't.vcol')[0]['name'] == 'n0'
@test
def null_and_text_that_looks_like_null(p):
    p.table(); t = p.tui('t.vcol', '--ask').press('right', 'e').type('').press('tab', 'space', 'enter').has('null').press('enter'); assert p.rows('head', 't.vcol')[0]['name'] is None
    t.press('ctrl+z', 'enter'); assert p.rows('head', 't.vcol')[0]['name'] == 'n0'; t.press('e', 'ctrl+u').type('null').press('enter', 'enter'); assert p.rows('head', 't.vcol')[0]['name'] == 'null'
@test
def another_program_was_faster(p):
    p.table(); t = p.tui('t.vcol', '--ask').press('right', 'e').type('X'); p.vcol('set', 't.vcol', 'name=other', '--row', '0'); t.press('enter').has('no longer what is on the screen', 'other').lacks('Yes, and'); assert p.rows('head', 't.vcol')[0]['name'] == 'other'
@test
def delete_rows(p):
    p.table(); t = p.tui('t.vcol', '--ask').press('down', 'space', 'space', 'x').has('rm t.vcol --row 1,2 --keep-days 30', 'Yes, and for good').press('enter').has('48 rows', 'Ctrl+Z'); assert [x['id'] for x in p.rows('head', 't.vcol')][:3] == [0, 3, 4]; assert p.rows('log', 't.vcol')[0]['until']
    t.press('ctrl+z', 'enter').has('50 rows'); assert [x['id'] for x in p.rows('head', 't.vcol')][:3] == [0, 1, 2]
    p.write('m.csv', 'id,name,city,total\n7,x,y,1.5\n'); t.press('i').press('down').type('m.csv').press('enter', 'enter').has('51 rows', 'Ctrl+Z').press('ctrl+z', 'enter').has('50 rows')
@test
def deleted_rows_come_back_later(p):
    p.base(); t = p.tui('s.vcol', '--ask').has('orders').press('x').has('keep-days 30').press('enter').has('49 rows'); t.press('ctrl+q'); t = p.tui('s.vcol', '--ask').has('49 rows').press('alt+8')
    t.has('Delete the older ones').press('g').has('restore s.vcol 1').press('enter').has('✓'); assert len(p.rows('cat', 's.vcol', '-t', 'orders')) == 50
@test
def for_good(p):
    p.base(); t = p.tui('s.vcol', '--ask').press('space', 'space', 'x', 'g').has('For good?', 'type 2').type('3').press('enter').has('For good?'); assert len(p.rows('cat', 's.vcol', '-t', 'orders')) == 50; t.press('esc').has('Nothing was done'); assert len(p.rows('cat', 's.vcol', '-t', 'orders')) == 50
    t.press('x', 'g').type('2').press('enter').has('48 rows'); assert len(p.rows('cat', 's.vcol', '-t', 'orders')) == 48 and not [x for x in p.rows('log', 's.vcol', '-t', 'orders') if x.get('version')]
@test
def what_cannot_be_kept(p):
    p.base(); n = lambda t='orders': len(p.rows('cat', 's.vcol', '-t', t)); p.write('z.csv', 'id,x\n1,p\n2,q\n3,r\n'); p.vcol('import', 'z.csv', 's.vcol', '-t', 'z'); p.vcol('fold', 's.vcol', '-t', 'z', '--storage', '{"safe":true}')
    t = p.tui('s.vcol', '--ask').press('alt+3').type('DELETE FROM z WHERE id = 1').press('f5').has('--keep-days 30').press('enter').has('For good?', 'holds no old values').press('esc'); assert n('z') == 3; t.press('f5', 'enter').has('For good?').press('y').press('enter').has('✓'); assert n('z') == 2
    # several: the first is not done twice, and what can be kept is kept
    t = p.tui('s.vcol', '--ask').press('alt+3').type("UPDATE orders SET total = total + 1 WHERE id = 1; DELETE FROM z WHERE id = 2; UPDATE orders SET total = 0 WHERE id = 2").press('f5', 'enter').has('For good?', 'This is command 2', 'is not done again').press('y').press('enter').has('✓')
    r = p.rows('cat', 's.vcol', '-t', 'orders'); assert r[1]['total'] == 2.5 and r[2]['total'] == 0 and n('z') == 1 and len([x for x in p.rows('log', 's.vcol', '-t', 'orders') if x.get('until')]) == 2, r[:3]
    t = p.tui('s.vcol', '--ask').press('alt+3').type("BEGIN; UPDATE orders SET total = 7 WHERE id = 3; DELETE FROM z WHERE id = 3; COMMIT").press('f5', 'enter').has('For good?', 'transaction').press('esc'); assert n('z') == 1 and p.rows('cat', 's.vcol', '-t', 'orders')[3]['total'] == 4.5
@test
def every_row_comes_back(p):
    p.base(); n = lambda: len(p.rows('cat', 's.vcol', '-t', 'orders')); t = p.tui('s.vcol', '--ask').press('tab').type('rm s.vcol -t orders --all').press('enter').has('--keep-days 30').press('enter').has('✓').lacks('For good?'); assert n() == 0
    p.vcol('restore', 's.vcol', '1', '-t', 'orders', '--keep'); assert n() == 50
    p.table('p.vcol'); t = p.tui('p.vcol', '--ask').press('tab').type('rm p.vcol --all').press('enter', 'enter').has('✓').lacks('For good?'); assert p.rows('cat', 'p.vcol') == []; p.vcol('restore', 'p.vcol', '1', '--yes'); assert len(p.rows('cat', 'p.vcol')) == 50
@test
def keeping_is_a_setting(p):
    os.makedirs(p.d + '/conf/vcol'); p.write('conf/vcol/tui.conf', 'old values = not at all\nbegins = ask first\n'); p.base(); t = p.tui('s.vcol').press('x').has('rm s.vcol', 'keep the old values').lacks('keep-days').press('k').has('49 rows'); assert p.rows('log', 's.vcol', '-t', 'orders')[0]['until'] is None; t.press('x', 'n')
    t.press('f9', 'end', 'up', 'up').has('(•) not at all').press('space').has('(•) 30 days'); assert p.set('terminal.oldValues') == '30 days' and p.set('terminal.start') == 'ask' and not os.path.exists(p.d + '/conf/vcol/tui.conf')   # the old file went over
@test
def grid_lines(p):
    p.base(); t = p.tui('s.vcol').has('│ Oslo'); c = lambda: p.set('terminal.tableLines'); t.press('ctrl+g').has('no lines').lacks('│ Oslo'); assert c() == 'none'; t.press('ctrl+g').has('│ Oslo', 'all lines'); assert c() == 'all'
    t.press('tab').type('lines off').press('enter').lacks('│ Oslo'); t.press('tab').type('lines columns').press('enter').has('only between', '│ Oslo'); t.press('ctrl+g').has('no lines').press('ctrl+g').has('only between columns'); t.press('/').type('lines').has('This program').press('enter').has('no lines'); t = p.tui('s.vcol').has('n0').lacks('│ Oslo')
@test
def percent(p):
    fake = p.write('vcol', f"""#!/bin/sh
case "$1" in vacuum|cat) for i in 1 2 3 4 5 6 7 8; do echo '{{"progress":"packing","done":'$i',"total":10,"whole":'$i'0.5}}' >&2; sleep .3; done;; esac
[ "$1" = vacuum ] || exec {V} "$@"
"""); os.chmod(p.d + '/' + fake, 0o755); p.base(); t = p.tui('.', '--ask', env={'VCOL': p.d + '/vcol'}); t.press('tab').type('vacuum s.vcol').press('enter'); os.write(t.fd, b'\r'); p.soon(t, r'  [1-6]0 %, packing(.|\n)*vacuum s.vcol  [1-6]0 %, packing')
    os.write(t.fd, b'\x0f\x1b[B\x1b[B\r'); p.soon(t, r'│ [3-8]0 %, packing'); p.soon(t, r'│ done'); t.lacks('{"progress"')
    t = p.tui('s.vcol', env={'VCOL': p.d + '/vcol'}); os.write(t.fd, b'\x0c'); p.soon(t, r'\d0 %, packing   Esc stops'); os.write(t.fd, b'\x1b'); p.soon(t, 'stopped')
@test
def add_a_row(p):
    p.base(); t = p.tui('s.vcol', '--ask').press('a').type('99').press('tab').type("O'Hara \"x\" --yes; \\").press('tab', 'tab').type('2.5').press('enter').has('append').press('enter').has('51 rows'); r = p.rows('cat', 's.vcol', '-t', 'orders')[-1]; assert r == {'id': 99, 'name': "O'Hara \"x\" --yes; \\", 'city': None, 'total': 2.5}, r
@test
def filter_sort_goto(p):
    p.base(); t = p.tui('s.vcol').press('right', 'right', 'f').has('Oslo', 'Lima', 'null').press('esc', 'f').press('w').type("city = 'Oslo'").press('enter').has("where city = 'Oslo'", 'fit: 17 rows').lacks('Lima'); t.press('esc').lacks('where').has('50 rows')
    t.press('s').press('home', 'up', 'up', 'up').press('space', 'space', 'enter').has('largest first', 'n49').press('g').type('10').press('enter').has('n39'); t.press('f', 'w').type("bad ((").press('enter'); assert not t.screen.bad; t.has('Esc takes the filter away').press('esc').has('50 rows')
@test
def query_reads_and_asks(p):
    p.base(); t = p.tui('s.vcol').press('alt+3').has('SELECT * FROM orders LIMIT 100').press('f5').has('50 rows', 'n3'); t.press('esc', 'e', 'ctrl+a')
    t = p.tui('s.vcol').press('alt+3').type("UPDATE orders SET name = 'z' WHERE id = 1").press('f5').has('nothing can be changed'); assert p.rows('sql', 's.vcol', 'SELECT name FROM orders WHERE id = 1')[0]['name'] == 'n1'
    t.press('stab', 'f5').has('Yes', 'UPDATE').press('enter').has('✓'); assert p.rows('sql', 's.vcol', 'SELECT name FROM orders WHERE id = 1')[0]['name'] == 'z'
@test
def triggers(p):
    p.base(); p.vcol('sql', 's.vcol', 'CREATE TABLE seen (n BIGINT)'); p.vcol('sql', 's.vcol', 'CREATE TRIGGER tg AFTER UPDATE ON orders FOR EACH ROW BEGIN INSERT INTO seen VALUES (NEW.id); END'); p.vcol('programs', 's.vcol', '--approve', '--yes'); t = p.tui('s.vcol', '--ask').has('n0').press('down', 'right', 'e').type("'s").press('enter').has('keep-days').press('enter').has('✓', "n1's"); assert p.rows('cat', 's.vcol', '-t', 'orders')[1]['name'] == "n1's" and p.rows('cat', 's.vcol', '-t', 'seen') == [{'n': 1}]
    t.press('x', 'enter').has('49 rows'); assert len(p.rows('log', 's.vcol', '-t', 'orders')) == 2; t.press('ctrl+z', 'enter').has('50 rows', "n1's"); assert p.rows('cat', 's.vcol', '-t', 'orders')[1]['name'] == "n1's"
@test
def query_values_are_not_text(p):
    p.base(); t = p.tui('s.vcol').press('alt+3').type('SELECT count(*) AS n FROM orders WHERE name = $1').press('tab').type("n1' OR '1'='1").press('f5').has('✓').lacks("OR '1'='1' "); assert re.search(r'│\s+0 │', t.text()), t.text()
@test
def other_languages(p):
    p.base(); t = p.tui('s.vcol', '--ask').press('alt+3', 'f4').type('db.people.insertOne({"name": "Ann"})').press('f5').has('Yes').press('enter').has('✓'); t.press('f4').type('SET a:1 hello').press('f5').has('--keep-days 30').press('enter').has('✓'); assert 'hello' in p.vcol('key', 's.vcol', 'GET a:1'); assert 'Ann' in p.vcol('doc', 's.vcol', 'db.people.find()')
    t.press('f4').has('"do": "run"').press('f5').has('vcol blocks')
@test
def line_and_history(p):
    p.table(); t = p.tui('t.vcol', '--ask').press('tab').type('stat t.vcol').press('enter').has('vcol stat t.vcol').press('esc', 'tab', 'up').has('› stat t.vcol').press('ctrl+u').type('set t.vcol name=q --row 3').press('enter').has('Yes').press('n'); assert p.rows('cat', 't.vcol')[3]['name'] == 'n3'
    t.press('tab').type('sql t.vcol -p secretword "SELECT $1 AS a"').press('enter', 'esc', 'tab', 'up').lacks('secretword').has('set t.vcol')
@test
def nothing_else_is_started(p):
    p.table(); t = p.tui('t.vcol', '--ask'); [t.press('tab', 'ctrl+u').type(x).press('enter', 'esc', 'esc') for x in ('! touch gone', '$(touch gone)', 'cat `touch gone`', 'cat t.vcol; touch gone', 'cat t.vcol | touch gone', 'cat t.vcol > gone')]; assert not os.path.exists(p.d + '/gone')
@test
def forms(p):
    p.base(); t = p.tui('.').press('/').type('backu').has('backup').press('enter').has('vcol backup FILE NEW', 'needed').press('enter').has('needed').type('s.vcol').press('tab').type('b.vcol').has('runs  vcol backup s.vcol b.vcol').press('enter').has('nothing can be changed'); assert not os.path.exists(p.d + '/b.vcol')
    t.press('stab', '/').type('backup').press('enter').type('s.vcol').press('tab').type('b.vcol').press('enter', 'enter').has('✓', 'b.vcol'); assert len(p.rows('cat', 'b.vcol', '-t', 'orders')) == 50
@test
def import_a_file(p):
    p.table(); t = p.tui('.', '--ask').press('/').type('import').press('enter').type('t.csv').press('tab').type('new.vcol').press('enter', 'enter').has('✓', 'new.vcol'); assert len(p.rows('cat', 'new.vcol')) == 50
@test
def versions(p):
    p.table(); p.vcol('ver', 't.vcol', 'init'); t = p.tui('t.vcol', '--ask').has('Branches', 'main')
    t.press('b').type('dev').press('enter').has('ver t.vcol', 'dev').press('enter').has('✓'); assert 'dev' in p.vcol('ver', 't.vcol', 'branch'); p.vcol('ver', 't.vcol', 'switch', 'dev'); p.vcol('set', 't.vcol@dev:work', 'name=changed', '--row', '2')
    t.press('ctrl+l', 'tab', 'tab').press('home', 'down'); t = p.tui('t.vcol', '--ask').press('alt+2').has('changed', 'n2').press('c').type('a note').press('enter', 'enter').has('✓'); assert 'a note' in p.vcol('ver', 't.vcol', 'log', 'dev')
    t.press('alt+3').has('changed', 'n2'); assert p.rows('cat', 't.vcol@main')[2]['name'] == 'n2'
@test
def file_system(p):
    p.write('hello.txt', 'hello there\n'); p.vcol('fs', 'f.vcol', 'make'); t = p.tui('.', '--ask').has('file system'); t = p.tui('f.vcol', '--ask').has('Files', 'Rights').press('n').type('docs').press('enter', 'enter').has('✓', 'docs'); assert 'docs' in p.vcol('fs', 'f.vcol', 'ls', '/')
    p.vcol('fs', 'f.vcol', 'put', 'hello.txt', '/hello.txt'); t.press('ctrl+l', 'end', 'enter').has('hello there').press('x').has('rm').press('enter').lacks('hello.txt │'); assert 'hello.txt' not in p.vcol('fs', 'f.vcol', 'ls', '/')
@test
def archive(p):
    os.makedirs(p.d + '/dir/sub'); p.write('dir/a.txt', 'first words\n'); p.write('dir/sub/b.txt', 'find me\n'); p.vcol('archive', 'a.vcol', 'pack', 'dir'); t = p.tui('a.vcol').has('sub', 'a.txt').press('end').has('first words').press('home', 'enter').has('b.txt', 'find me').press('back').has('a.txt')
    t.press('alt+2', 'f').type('find me').press('enter').has('b.txt'); t.press('stab', 'alt+1', 'U'); assert not t.screen.bad
@test
def dataset_and_set(p):
    os.mkdir(p.d + '/ds'); p.table('ds/a.vcol'); p.table('ds/b.vcol', 30); p.vcol('dataset', 'ds', 'add', 'a.vcol'); t = p.tui('ds', '--ask').has('a.vcol', 'b.vcol', 'States').press('alt+2').has('50 rows', 'n1').lacks('e edit'); p.vcol('dataset', 'ds', 'add', 'b.vcol'); t.press('ctrl+l').has('80 rows').press('end').has('n29', '79')
    find = lambda t: (t.press('home', 'right', 'right', 'f').has("city = 'Oslo'").press('enter').has('fit: ', "where city = 'Oslo'").lacks('Lima'), t.press('f', 'ctrl+u').type('total >= 60 and total < 63').press('enter').has('n41').lacks('n39', 'n42'), t.press('esc').lacks('where'), t.press('s').press('home', 'up', 'up', 'up').press('space', 'space', 'enter').has('sort id (largest first)', 'n49').press('end').has('n0').press('home'))
    find(t); t.press('f').has("city = '").press('ctrl+u').type('nosuch = 1').press('enter').has('nosuch', 'Esc takes the filter away').press('esc').has('80 rows'); t.press('alt+1', 'tab', 'tab'); t.press('end', 'enter').press('alt+2').has('50 rows', 'n1')
    p.table('w.vcol'); p.vcol('partitions', 'pack', 's.ptn.lku', 'w.vcol'); t = p.tui('s.ptn.lku').has('Files').press('alt+2').has('50 rows', 'n1'); find(t)
@test
def sealed(p):
    p.table(); p.vcol('seal', 't.vcol', 'x.vcolx', '--hide', '--password-file', '-', input='a long password 123\n'); t = p.tui('x.vcolx').has('encrypted', 'Password').type('a long password 123').lacks('a long password').press('enter').has('n1', '50 rows').lacks('a long password'); assert b'a long password' not in t.raw
@test
def file_with_bad_text(p):
    bad = 'a\x1b]52;c;ZXZpbA==\x07\x1b[2Jb\x9b31mc\u202eabc'; p.write('b.jsonl', json.dumps({'id': 1, 'x\x1b[31m': bad}) + '\n'); p.vcol('import', 'b.jsonl', 'b.vcol'); t = p.tui('b.vcol'); t.has('1 row').press('right', 'enter', 'esc', 'alt+2', 'alt+3', 'f5'); assert not t.screen.bad and not t.screen.copied and b'\x1b]52' not in t.raw
@test
def damaged(p):
    p.table(); b = bytearray(open(p.d + '/t.vcol', 'rb').read()); b[len(b) // 2:] = b'\0' * (len(b) - len(b) // 2); open(p.d + '/t.vcol', 'wb').write(b); t = p.tui('t.vcol'); assert t.code is None and not t.screen.bad; assert '✗' in t.text() or 'damaged' in t.text() or 'again' in t.text(), t.text()
@test
def sizes(p):
    p.base(); t = p.tui('s.vcol')
    for w, h in ((80, 24), (60, 18), (31, 9), (20, 5), (250, 70), (100, 30), (120, 32)): t.size(w, h); assert not t.screen.bad, (w, h, t.screen.bad[:3]); [t.press(f'alt+{i}') for i in (2, 3, 7, 1)]; assert not t.screen.bad, (w, h, t.screen.bad[:3])
    t.has('orders', '50 rows')
@test
def look_without_colours(p):
    p.base(); t = p.tui('s.vcol', env={'NO_COLOR': '1'}).has('Look only'); assert not re.search(rb'\x1b\[[0-9;]*[34]8;', t.raw); os.makedirs(p.d + '/conf/vcol', exist_ok=True); p.write('conf/vcol/tui.conf', 'signs = only ASCII\nbegins = ask first\n'); t = p.tui('s.vcol').has('Ask first'); assert t.text().isascii(), [c for c in t.text() if ord(c) > 127]
    t = p.tui('.', ground='ffff/ffff/ffff'); assert t.screen.g[31][60][1][1] == 'd' or sum(t.screen.g[0][0][1][1]) > 600, t.screen.g[0][0]
@test
def settings_are_kept(p):
    t = p.tui('.').press('f9').has('Colours').press('down', 'down', 'space').has('(•) only between columns'); assert p.set('terminal.tableLines') == 'columns'
@test
def ends_well(p):
    p.table(); t = p.tui('t.vcol').press('ctrl+q'); t.wait(); assert t.code == 0 and b'\x1b[?1049l' in t.raw and b'\x1b[?25h' in t.raw; t = p.tui('t.vcol'); assert t.end() is not None and b'\x1b[?1049l' in t.raw
@test
def two_changes_in_order(p):
    p.base(); t = p.tui('s.vcol', '--ask'); t.press('stab'); [t.press('tab').type(f'sql s.vcol "UPDATE orders SET total = total * 2 + {i} WHERE id = 1"').press('enter') for i in range(4)]; t.wait(.5); x = 1.5
    for i in range(4): x = x * 2 + i
    assert p.rows('sql', 's.vcol', 'SELECT total FROM orders WHERE id = 1')[0]['total'] == x; t.press('ctrl+o', 'down', 'down', 'enter').has('done', '0 run or wait')
@test
def plain(p):
    p.base(); run = lambda t, *a: subprocess.run([T, 's.vcol', *a], cwd=p.d, input=t, capture_output=True, text=True, timeout=30, errors='replace', env={**os.environ, 'VCOL': V, 'HOME': p.d}); r = run('tables\nrows\nset s.vcol name=zz --row 0 -t orders\nmode ask\nset s.vcol name=zz --row 0 -t orders\nn\nset s.vcol name=yy --row 1 -t orders\ny\nend\n'); o = r.stdout; assert r.returncode == 0 and '\x1b' not in o, (r.returncode, o, r.stderr)
    for x in ('orders 50', 'Row 0 of 50.', 'name n0', 'Nothing can be changed', 'This would run', 'Nothing was done'): assert x in o, (x, o)
    r = p.rows('cat', 's.vcol', '-t', 'orders'); assert r[0]['name'] == 'n0' and r[1]['name'] == 'yy', r[:2]
@test
def as_a_command_of_vcol(p):
    import shutil
    os.mkdir(p.d + '/bin'); shutil.copy(V, p.d + '/bin/vcol'); p.table(); no = subprocess.run([p.d + '/bin/vcol', 'tui'], env={'PATH': '/nosuch', 'HOME': p.d}, capture_output=True, text=True); assert no.returncode == 4 and 'vcol-tui is not there' in no.stderr, no
    shutil.copy(T, p.d + '/bin/vcol-tui'); t = Tui(p.d + '/bin/vcol', '/nosuch/vcol', 'tui', 't.vcol', '--ask', cwd=p.d, env=p.env.items()); p.open.append(t); t.has('50 rows', 'Ask first').press('tab').type('vcol tui').press('enter').has('This is vcol tui').press('ctrl+q'); t.wait(); assert t.code == 0
@test
def plain_more(p):
    p.base(); os.mkdir(p.d + '/ds'); p.table('ds/a.vcol'); p.vcol('dataset', 'ds', 'add', 'a.vcol'); run = lambda f, t: subprocess.run([T, f, '--plain'], cwd=p.d, input=t, capture_output=True, text=True, timeout=30, errors='replace', env={**os.environ, 'VCOL': V, **p.env}).stdout
    o = run('ds', "rows\nfilter city = 'Lima'\nrows\nsort id desc\nrows\nsort nothing\nfilter\n")
    for x in ('Row 0 of 50.', '17 rows. Type rows.', 'Row 1 of 17.', 'Row 49 of 17.', 'The columns are: id, name, city, total.', '50 rows. Type rows.'): assert x in o, (x, o)
    o = run('s.vcol', 'mode ask\nrm s.vcol -t orders --row 0\ny\nundo\ny\nrm s.vcol -t orders --row 1,2\ng\n2\n'); assert 'g for yes and gone for good' in o and 'Type 2' in o, o; assert [r['id'] for r in p.rows('cat', 's.vcol', '-t', 'orders')][:3] == [0, 3, 4], o
@test
def words(p):
    r = subprocess.run([T, '--help'], capture_output=True, text=True); assert 'vcol tui [FOLDER|FILE]' in r.stdout and r.returncode == 0; assert subprocess.run([T, '--nosuch'], capture_output=True).returncode == 2; assert subprocess.run([T, 'nosuch'], capture_output=True).returncode == 4
    p.table(); t = p.tui('t.vcol', env={'VCOL': '/nosuch/vcol'}); assert t.code is None; t.has('✗')

@test
def jobs_run_and_stop(p):
    p.base(); p.vcol('keygen', 'me', '--pq'); p.write('clients.txt', ''); t = p.tui('.', '--ask').press('ctrl+o', 'down', 'enter', 'alt+2', 's').type('.').press('tab').type('me.key').press('tab').type('clients.txt').press('tab', 'ctrl+u').type('127.0.0.1:0').press('enter', 'enter'); t.press('ctrl+o', 'down', 'down', 'enter').has('net serve', 'runs'); t.press('ctrl+q').has('Leave?', '1 job runs').press('esc', 'x'); time.sleep(1); t.wait().has('stopped')
@test
def keys_at_the_bottom(p):
    p.base(); t = p.tui('s.vcol'); b = '\n'.join(t.text().split('\n')[-7:]); assert all(x in b for x in ('F1 Help', '^Q Quit', '^P All commands', 'F9 Settings', 'f Filter', 's Sort', 'x Delete')), b
    t.press('alt+3'); b = '\n'.join(t.text().split('\n')[-7:]); assert 'F5 Run it' in b and 'f Filter' not in b, b
    t.press('ctrl+p').has('Commands', 'Esc close').press('esc').press('f1').has('Database, tab Query', 'On every screen'); t.press('alt+2').has('Where', 'On every screen')
    t.press('f').type('unpack').press('enter').has('Archive, Contents', 'only with unpack'); t.press('alt+3').has('Commands', 'only with unpack').press('home').has('vcol '); t.press('f').press('enter').has('ls').press('enter').has('vcol ls').press('esc')
    t.press('f1', 'alt+4').has('I want to ..', 'change something, not only look').press('down').has('find a command')
    t.press('f9').has('Bar of keys').press('down', 'down', 'down', 'space').has('(•) two lines').press('down', 'space').has('(•) Ctrl+Q', 'Ctrl+Q Quit').press('left').has('(•) ^Q'); assert p.set('terminal.keyBar') == 'two'; t.press('r').has('(•) ^Q', 'all keys')
    for w, h in ((120, 40), (80, 24), (60, 16), (40, 10), (30, 8)): t = p.tui('s.vcol', w=w, h=h); assert not t.screen.bad and 'F1' in t.text().split('\n')[-1] + t.text().split('\n')[-2] + t.text(), (w, h, t.text()); t.press('ctrl+p', 'esc', 'f1', 'f9'); assert not t.screen.bad, (w, h)
def click(t, what, by=0):
    for y, l in enumerate(t.text().split('\n')):
        if what in l: os.write(t.fd, f'\x1b[<0;{l.index(what) + 1 + by};{y + 1}M\x1b[<0;{l.index(what) + 1 + by};{y + 1}m'.encode()); t.wait(); return
    assert 0, (what, t.text())
@test
def to_the_tabs(p):
    p.base(); t = p.tui('.'); b = lambda: '\n'.join(t.text().split('\n')[-7:]); assert 'Alt+1..7 Choose a tab' in b() and '] Next tab' in b(), b(); t.has(' 1 All ', ' 3 Databases ')
    x = p.tui('s.vcol').has('1 Rows', '9 History')
    for w, h in ((200, 40), (120, 32), (100, 24), (80, 24), (60, 20), (31, 9)):
        x = p.tui('s.vcol', w=w, h=h); l = x.text().split('\n')[2 if w >= 80 and h >= 24 else 1]; assert not x.screen.bad and len(l) <= w, l
        c = [len(q) for q in l.strip('│').split('│')]; assert '1 Rows' in l and max(c[:-1] or c) - min(c[:-1] or c) <= 1, (w, c, l)
        x.press('alt+9').has('9 History'); x.press('alt+5').has('5 Users'); assert not x.screen.bad
    t.press('up').has('◂ 1 All ▸'); assert 'Left Tab before' in b(), b(); t.press('right', 'right').has('◂ 3 Databases ▸', 's.vcol').press('down').lacks('◂').press('enter').has('n1'); t.press('up', 'right').has('◂', 'Type').press('right').has('Answer').press('down').type('SELECT 7 AS seven').press('f5').has('seven'); t.press('alt+3', 'tab', 'tab') ; t.press('alt+1').has('n1').press('up', '2').has('Type')
@test
def the_cursor_goes_anywhere(p):
    p.base(); t = p.tui('s.vcol', '--ask').press(':').type('wc s.vol'); assert t.screen.cursor; click(t, 's.vol', 3); t.type('c').press('enter').has('vcol wc s.vcol', '50').press('esc'); assert not t.screen.bad
    t.press(':').type('hexx s').press('left', 'left', 'back', 'back', 'home').type('a').has('ahe s').press('end', 'back', 'esc')
    t.press('alt+3').type('SELEC 41 AS n'); click(t, 'SELEC ', 5); t.type('T'); click(t, '41', 1); t.press('delete').type('2').press('f5').has('42').lacks('41')
    t.press('ctrl+p').type('exort'); click(t, 'exort', 2); t.type('p').has('.vcol -> CSV').press('enter').has('vcol export'); click(t, '│ s.vcol  ', 3); t.type('x').has('sx.vcol')
@test
def typed_before(p):
    p.base(); H = p.d + '/conf/vcol/'; t = p.tui('s.vcol'); say = lambda t, l: t.press(':').type(l).press('enter')
    say(t, 'wc s.vcol --json').has('✓' if 0 else 'rows').press('esc'); say(t, ' stat s.vcol').press('esc'); say(t, 'grep password s.vcol -t orders').press('esc'); k = open(H + 'tui.typed').read(); assert k == ': wc s.vcol --json\n', k; assert os.stat(H + 'tui.typed').st_mode & 0o777 == 0o600
    t.press('ctrl+q'); t = p.tui('s.vcol'); t.press(':').type('wc').has('wc s.vcol --json').press('right', 'enter').has('vcol wc').press('esc'); say(t, '!!').has('Enter runs it', 'wc s.vcol --json').press('ctrl+u').type('head !$ -t orders').press('enter').has('head --json -t orders').press('ctrl+u').type('!zz').press('enter').has('No earlier command for !zz').press('ctrl+u', 'esc')
    t.press('ctrl+r').has('Earlier commands').type('json wc').has('wc s.vcol').type('q').has('Nothing has these letters').press('esc'); t = p.tui('s.vcol').has('n1'); t.press('alt+3').type('SELECT 7 AS seven').press('f5').has('seven').press('ctrl+q'); t = p.tui('s.vcol').press('alt+3', 'ctrl+r').has('Earlier ones', 'SELECT 7').press('enter', 'f5').has('seven')
    t.press('ctrl+q'); t = p.tui('.').press('ctrl+e').has('Recent files', 's.vcol').press('enter').has('n1'); say(t, 'forget').has('forgotten'); assert not os.path.exists(H + 'tui.typed') and not os.path.exists(H + 'tui.opened'); assert not t.screen.bad
@test
def finishing_words(p):
    p.base(); t = p.tui('s.vcol'); t.press(':').type('cat s.v').press('tab').has('cat s.vcol').type(' -t or').press('tab').has('-t orders').type(' --num').press('tab').has('--number').type('--').press('tab').has('Go on with', '--where').type('wher').press('enter').has('--where').type("total > 70").press('ctrl+u', 'esc')
    t.press(':').type('un').press('tab').has('Go on with', 'unseal').press('esc', 'ctrl+u').type('cat s.vcol -t orders -c n').press('tab').has('-c name').press('enter').has('n1'); assert not t.screen.bad
@test
def short_names(p):
    p.base(); t = p.tui('s.vcol'); say = lambda t, l: t.press(':').type(l).press('enter')
    say(t, 'alias big = cat s.vcol -t orders -w "total > 70"').has('now stands for'); say(t, 'alias cat = wc x').has('is a command already'); say(t, 'alias p = seal x --password y').has('may have a secret'); say(t, 'big -c name').has('n47', 'n49').lacks('n46').press('esc')
    t.press('ctrl+q'); t = p.tui('s.vcol'); say(t, 'big').has('n47').press('esc'); t.press('ctrl+p').type('big').has('your own').press('esc'); say(t, 'alias').has('Short names', 'total > 70').press('esc'); say(t, 'unalias big').has('gone'); say(t, 'big').has('There is no command big')
    say(t, 'alias w = set s.vcol -t orders name=Z --row 1').has('stands for'); say(t, 'w').has('nothing can be changed'); assert p.rows('head', 's.vcol', '-t', 'orders')[1]['name'] == 'n1'
@test
def undo_in_a_text(p):
    p.base(); t = p.tui('s.vcol', '--ask').press(':').type('wc one two').press('ctrl+w').lacks('two').press('ctrl+z').has('wc one two').press('ctrl+u').lacks('wc one').press('ctrl+y').has('wc one two').press('ctrl+z', 'ctrl+z', 'ctrl+z').lacks('two').press('alt+e').has('two').press('ctrl+u', 'esc')
    t.press('alt+3').type('SELECT 1').press('ctrl+z').has('SELECT').lacks('SELECT 1').has('Undo typing')
@test
def find_here(p):
    p.table('t.vcol', 900); t = p.tui('t.vcol').has('n1').press('ctrl+f').has('Find on this screen').type('n85').press('enter').has('1 of 11', 'n85').press('f3').has('2 of 11', 'n850').press('sf3', 'sf3').has('11 of 11', 'n859')
    t.press('ctrl+f', 'ctrl+u').type('nowhere').press('enter').has('Nowhere in this table'); t.press('alt+2', 'ctrl+f', 'ctrl+u').type('CITY').press('enter').has('1 of 1'); t = p.tui('.').press('ctrl+f').type('t.vcol').press('enter').has('1 of 1'); assert not t.screen.bad
@test
def same_value_again(p):
    p.table(); t = p.tui('t.vcol', '--ask').has('n1').press('right', '.').has('Change a value with e first').press('e', 'ctrl+u').type('same').press('enter', 'y').has('✓').press('down', 'down', '.').has('1 row would be changed', 'n2').press('y').has('✓'); p.soon(t, 'same'); r = p.rows('head', 't.vcol'); assert [x['name'] for x in r[:4]] == ['same', 'n1', 'same', 'n3'], r[:4]
@test
def back_and_forward(p):
    p.base(); t = p.tui('.').press('ctrl+f').type('s.vcol').press('enter', 'enter').has('1 Rows', 'n1').press('alt+left').has('1 All').press('alt+right').has('1 Rows', 'n1').press('alt+right').has('no screen to go forward')
    t.press(*['ctrl+d'] * 8).lacks(' 0 │ n0').press(*['ctrl+u'] * 8).has(' 0 │ n0'); assert not t.screen.bad
@test
def moves_as_in_vim(p):
    p.table(); os.makedirs(p.d + '/conf/vcol'); p.write('conf/vcol/tui.conf', 'moves = arrows and h j k l\n'); t = p.tui('t.vcol', '--ask').has('n1').press('j', 'j', 'l', 'e').has('name, row 2').type('hjkl').press('enter').has('n2hjkl').press('n').press('G', 'e').has('row 49').press('esc'); t = p.tui('.').has('Alt+k', 'Alt+j').press('ctrl+f').type('t.vcol').press('enter', 'alt+k').has('1 State')
@test
def change_mode_and_always(p):
    p.base(); t = p.tui('s.vcol', '--ask').press('right', 'e').type('A').press('enter', 'a').has('◆ Change', 'n0A').press('e').type('B').press('enter').has('✓', 'n0AB'); assert p.rows('head', 's.vcol', '-t', 'orders')[0]['name'] == 'n0AB'
@test
def join_two_files(p):
    os.mkdir(p.d + '/j'); p.table('j/a.vcol'); p.table('j/b.vcol'); t = p.tui('j', '--ask').press('home', 'down', 'space', 'space', 'j').has('merge', 'pack').press('enter').has('vcol merge', 'a.vcol', 'b.vcol').press('enter', 'enter').has('✓', 'all.vcol'); assert len(p.rows('cat', 'all.vcol')) == 100
@test
def import_from_the_list(p):
    p.write('x.csv', 'a,b\n1,2\n'); t = p.tui('x.csv').has('vcol import', 'x.csv')
@test
def mouse(p):
    p.base(); t = p.tui('s.vcol'); L = t.text().split('\n'); x = L[2].index('Columns') + 2; t.type(f'\x1b[<0;{x + 1};3M\x1b[<0;{x + 1};3m').has('Largest'); t.type('\x1b[<0;5;3M').has('rows 0-'); t.type('\x1b[<65;50;10M' * 20).lacks(' 0 │  0 │'); assert not t.screen.bad
@test
def wide_and_odd_names(p):
    n = 60; p.write('w.csv', ','.join(f'column{i}' for i in range(n)) + '\n' + ''.join(','.join(f'v{r}x{i}' for i in range(n)) + '\n' for r in range(20))); p.vcol('import', 'w.csv', 'a b \'c" $(x).vcol'); os.remove(p.d + '/w.csv'); t = p.tui('.', '--ask').press('end', 'enter').has('20 rows', 'v0x0'); [t.press('right') for _ in range(45)]; t.has('column45', 'v0x45').lacks('column0 '); t.press('down', 'e').type('Z').press('enter', 'enter').has('✓'); assert p.rows('cat', 'a b \'c" $(x).vcol')[1]['column45'] == 'v1x45Z'
    os.rename(p.d + '/a b \'c" $(x).vcol', p.d + '/--yes.vcol'); t = p.tui('.').press('end', 'enter').has('20 rows', 'v0x0')
@test
def keys_at_random(p):
    import random
    p.base(); r = random.Random(7); t = p.tui('.'); K = ['f1', 'f9', 'ctrl+p', 'up', 'down', 'left', 'right', 'enter', 'esc', 'tab', 'space', 'home', 'end', 'pgdn', 'back', '/', '?', '[', ']', 'ctrl+o', 'ctrl+b', 'ctrl+r', 'f2', 'f3', 'f4', 'f5', 'f6', 'alt+2', 'alt+3', 'alt+4'] + list('abcdefgijklmnprstuvwyz123=')
    from drive import KEYS
    for i in range(150): os.write(t.fd, ''.join(KEYS.get(k, k) for k in r.choices(K, k=12)).encode()); t.read(.05); assert t.code is None and not t.screen.bad, (i, t.code, t.screen.bad[:3], t.text())
    t.wait(.3); assert t.code is None, t.text(); t.press('esc', 'esc', 'esc', 'ctrl+q'); assert len(p.rows('cat', 's.vcol', '-t', 'orders')) == 50

def one(i):
    f = TESTS[i]; b = time.time()
    with tempfile.TemporaryDirectory(prefix='tui-') as d:
        p = Place(d)
        try: f(p); e = ''
        except Exception: e = traceback.format_exc()[-6000:]
        for t in p.open:
            try: t.end()
            except OSError: pass
    return f.__name__, e, time.time() - b
if __name__ == '__main__':
    n = [i for i, f in enumerate(TESTS) if not ONLY or f.__name__ in ONLY]; bad = 0
    with Pool(min(8, os.cpu_count() or 2)) as q:
        for name, e, s in q.imap_unordered(one, n): bad += bool(e); print(f'{"FAILED" if e else "ok":7}{name}  {s:.1f} s' + (f'\n{e}' if e else ''), flush=True)
    print(f'{len(n) - bad} of {len(n)} good'); sys.exit(bad > 0)
