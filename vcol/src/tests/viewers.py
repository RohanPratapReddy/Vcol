"""viewers.py PROGRAM FOLDER [PART ..]: the viewers of utils/viewers, asked as the packages ask them (utils/viewing/viewing.h), through tests/viewers.c.

Nothing but Python itself is needed: the samples are made here. What other programs say about the results (ffmpeg, pdftotext, convert, pyarrow) is looked at where they are installed: see `other`.
FOLDER: a whole path to a folder of its own; settings and caches go there too. SAMPLES: a folder with files of any kind: every one is opened, asked for all it has, and opened again with bytes changed."""
import base64, hashlib, io, json, math, os, random, shutil, struct, subprocess, sys, threading, time, zipfile, zlib

PROG, DIR = os.path.abspath(sys.argv[1]), sys.argv[2]
assert os.path.isabs(DIR), 'a whole path, so that nothing of the user is touched'
os.makedirs(DIR, exist_ok=True)
SLOW = float(os.environ.get('SLOW', '1'))       # how many times slower this program may be: 20 with the address checker
good = bad = 0


def say(*a):
    print(*a, flush=True)


def ok(yes, what, *more):
    global good, bad
    if yes:
        good += 1
    else:
        bad += 1
        say('WRONG', what, *[str(m)[:600] for m in more])
    return yes


class Prog:
    """one process; its questions one after the other"""
    def __init__(self, env=None, vcol=None):
        e = dict(os.environ)
        for k in ('DATA', 'STATE', 'CACHE', 'CONFIG', 'RUN', 'LOG', 'TMP'):
            e[f'VCOL_{k}_DIR'] = os.path.join(DIR, 'own', k.lower())
            os.makedirs(e[f'VCOL_{k}_DIR'], mode=0o700, exist_ok=True)
        if os.environ.get('VCOL') and 'VCOL_BOX' not in e:
            e['VCOL_BOX'] = os.environ['VCOL']                        # LibreOffice and ffmpeg start behind the locks that the program vcol sets
        e.update(env or {})
        self.log = open(os.path.join(DIR, 'stderr.txt'), 'ab')
        self.p = subprocess.Popen([PROG], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=self.log, env=e)
        self.ms = 0
        self.last = ''

    def raw(self, line):
        self.last = line
        try:
            self.p.stdin.write(line.encode() + b'\n')
            self.p.stdin.flush()
            a = self.p.stdout.readline()
        except BrokenPipeError:
            a = b''
        if not a:
            self.p.wait()
            raise Gone(f'the program ended ({self.p.returncode}) at: {line[:500]}')
        rc, ms, rest = a.decode('utf-8', 'surrogateescape').rstrip('\n').split(' ', 2)
        self.ms = float(ms)
        if rc == '0':
            return 0, json.loads(rest) if rest else None
        return int(rc), rest

    def ask(self, q, sign=''):
        return self.raw(sign + json.dumps(q))

    def open(self, path, **o):
        rc, a = self.ask(dict(do='open', path=path, **o))
        return View(self, a, path) if not rc else (rc, a)

    def end(self):
        try:
            self.p.stdin.close()
        except BrokenPipeError:
            pass
        r = self.p.wait(timeout=60)
        self.log.close()
        ok(r == 0, 'the end of the program', r)


class Gone(Exception):
    pass


class View:
    def __init__(self, p, a, path):
        self.p, self.no, self.kind, self.state, self.path = p, a['view'], a['kind'], a['state'], path

    def __call__(self, do, **o):
        """the answer; an error is wrong"""
        rc, a = self.ask(do, **o)
        if not ok(rc == 0, f'{self.kind} {os.path.basename(self.path)}: {do} {json.dumps(o)[:200]}', rc, a):
            return {}
        return a

    def ask(self, do, **o):
        return self.p.ask({'do': 'ask', 'view': self.no, 'ask': dict(do=do, **o)})

    def no_(self, do, **o):
        """has to be refused"""
        rc, a = self.ask(do, **o)
        ok(rc != 0 and isinstance(a, str) and len(a) > 3, f'{self.kind}: {do} {json.dumps(o)[:200]} was taken', a)
        return a

    def close(self, drop=True):
        rc, a = self.p.ask({'do': 'close', 'view': self.no, 'drop': drop})
        ok(rc == 0, 'close', rc, a)


def put(name, data):
    p = os.path.join(DIR, name)
    os.makedirs(os.path.dirname(p), exist_ok=True)
    with open(p, 'wb') as f:
        f.write(data.encode() if isinstance(data, str) else data)
    return p


def get(p):
    with open(p, 'rb') as f:
        return f.read()


def plain(p, kind, do, **o):
    return p.ask({'do': 'ask', 'kind': kind, 'ask': dict(do=do, **o)})


def same(got, want, what):
    return ok(got == want, what, f'\n   got  {got!r}\n   want {want!r}')


# ================================================================ Markdown

def html_of(p, text):
    rc, a = plain(p, 'markdown', 'html', text=text)
    ok(rc == 0, 'html of ' + repr(text[:60]), a)
    if rc:
        return ''
    h = a['html']
    i = h.find('<body')
    return h[h.index('>', i) + 1:h.rindex('</body>')].strip() if i >= 0 else h


def md(p):
    for text, parts in [
        ('# Head *one*', ['<h1', 'Head <em>one</em>', '</h1>']), ('a **b** `c<d` ~~e~~', ['<strong>b</strong>', '<code>c&lt;d</code>', '<del>e</del>']),
        ('- a\n- b\n  1. c\n  2. d', ['<ul', '<ol', '<li']), ('> q\n> > r', ['<blockquote']), ('```c\nint x;\n```', ['<pre', 'int x;']),
        ('|a|b|\n|:-|-:|\n|1|2|', ['<table', '<th', '<td']), ('- [x] done\n- [ ] open', ['checkbox', 'checked']), ('[t](http://a.b/c "x")', ['href="http://a.b/c"', '>t<']),
        ('a\\*b\\*', ['a*b*']), ('Line one  \nline two', ['<br']), ('***', ['<hr']), ('Setext\n===', ['<h1', 'Setext']), ('x[^1]\n\n[^1]: note', ['note']),
        ('http://example.org/x', ['href="http://example.org/x"']), ('&amp; &copy; &#65;', ['&amp;', '©', 'A']), ('$x^2$ and\n\n$$\\frac{a}{b}$$', ['<math', '<mfrac', '<msup']),
    ]:
        h = html_of(p, text)
        for part in parts:
            ok(part in h, f'markdown {text!r} has {part!r}', h)
    # nothing of a stranger runs
    for text in ('<script>alert(1)</script>', '[x](javascript:alert(1))', '[x](JaVaScRiPt:alert(1))', '![x](javascript:alert(1))', '<img src=x onerror=alert(1)>', '[x](data:text/html,<script>1</script>)', '<a href="javascript:1">x</a>', '[a]( &#106;avascript:alert(1))', '[a](java\tscript:x)', '[x](vbscript:x)'):
        h = html_of(p, text).lower()
        ok('<script' not in h and 'href="javascript' not in h and 'src="javascript' not in h and '<img src=x' not in h and 'href="data:' not in h and 'href="vbscript' not in h, f'markdown {text!r} is dangerous', h)
    rc, a = plain(p, 'markdown', 'tree', text='# a\n\nb')
    ok(rc == 0 and len(a['blocks']) == 2 and a['lines'] == 3, 'tree', a)
    rc, a = plain(p, 'markdown', 'math', tex='\\sqrt{x_1}+\\sum_{i=0}^n i')
    ok(rc == 0 and a['ml'] and 'msqrt' in json.dumps(a['ml']) and 'munder' in json.dumps(a['ml']) or 'msub' in json.dumps(a), 'math', a)
    rc, a = plain(p, 'markdown', 'math', tex='\\frac{a}{')
    ok(rc == 0 and a.get('why') or rc != 0, 'broken math says why', a)
    rc, a = plain(p, 'markdown', 'signs', find='alpha')
    ok(rc == 0 and any(x['name'].strip('\\') == 'alpha' and x['sign'] == 'α' for x in a), 'signs', a)
    rc, a = plain(p, 'markdown', 'kinds')
    ok(rc == 0 and len(a) > 5 and all(plain(p, 'markdown', 'math', tex=i['tex'])[0] == 0 for g in a for i in g['items']), 'every kind can be read')
    rc, a = plain(p, 'markdown', 'linear', text='a/(b+c)')
    ok(rc == 0 and a['tex'].replace(' ', '') == '\\frac{a}{b+c}', 'linear', a)
    rc, a = plain(p, 'markdown', 'show', text='# T\n\n| a | b |\n|--|--|\n| 1 | 2 |\n\n\x1b[31mred', width=40, colour=False)
    ok(rc == 0 and '\x1b' not in a['text'] and 'T' in a['text'], 'show keeps control characters out', a)
    # a file
    f = put('md/a.md', '# One\r\n\r\ntwo ünd 𝄞 three\r\n\r\n- [ ] box\r\n')
    v = p.open(f, change=True)
    if not ok(isinstance(v, View) and v.kind == 'markdown', 'open md', v):
        return
    s = v.state
    ok(s['ends'] == 'crlf' and s['lines'] in (5, 6) and not s['changed'] and s['change'], 'state', s)
    t = v('text')['text']
    same(t, '# One\n\ntwo ünd 𝄞 three\n\n- [ ] box\n', 'text')
    at = len(t[:t.index('three')].encode('utf-16-le')) // 2
    s = v('change', changes=[{'at': at, 'n': 5, 'text': 'vier\nfünf'}])
    ok(s.get('changed') and s.get('undo'), 'changed', s)
    same(v('text')['text'], t.replace('three', 'vier\nfünf'), 'after a change')
    s = v('undo'); same(v('text')['text'], t, 'after undo'); v('redo')
    tr = v('tree'); a = v('tree', after=True)
    ok('keep' in a or a.get('whole'), 'tree after', a)
    v('tick', line=6)
    ok('- [x] box' in v('text')['text'], 'tick', v('text'))
    s = v('save', backup=True)
    ok(not s.get('changed'), 'saved', s)
    same(get(f), '# One\r\n\r\ntwo ünd 𝄞 vier\r\nfünf\r\n\r\n- [x] box\r\n'.encode(), 'file after save')
    same(get(f + '.bak'), '# One\r\n\r\ntwo ünd 𝄞 three\r\n\r\n- [ ] box\r\n'.encode(), 'the old one')
    put('md/a.md', 'other')
    ok(v('state')['outside'], 'outside')
    v('change', changes=[{'at': 0, 'n': 0, 'text': 'x'}])
    v.no_('save')
    rc, a = p.ask({'do': 'close', 'view': v.no})
    ok(rc != 0, 'close with changes', a)
    v('save', anyway=True)
    v.no_('change', changes=[{'at': 10 ** 9, 'n': 1, 'text': ''}])
    v.no_('nothing')
    v.no_('change', changes='x')
    rc, a = v.ask('beside', url='../../../etc/passwd')
    ok(rc != 0, 'beside leaves the folder', a)
    v.close()
    # the same text after many changes at once as a plain string has
    f = put('md/r.md', ''.join(random.Random(1).choice(['# h\n', 'a *b* c\n', '\n', '> q\n', '- l\n', '```\n', '$x$\n', '| a |\n', 'ü𝄞\n']) for _ in range(300)))
    v = p.open(f, change=True); r = random.Random(2); t = get(f).decode()
    for k in range(150):
        a = r.randrange(len(t) + 1); n = min(r.randrange(8), len(t) - a); new = r.choice(['', 'x', '\n', '```\n', 'ü', '𝄞𝄞', '\n\n- a\n', '**'])
        at = len(t[:a].encode('utf-16-le')) // 2; m = len(t[a:a + n].encode('utf-16-le')) // 2
        v('change', changes=[{'at': at, 'n': m, 'text': new}]); t = t[:a] + new + t[a + n:]
        if k % 10 == 0:
            d = v('tree', after=True)
            whole = plain(p, 'markdown', 'tree', text=t)[1]
            if d.get('whole'):
                blocks = d['blocks']
            else:
                blocks = blocks[:d['keep']] + d['blocks'] + shift(blocks[d['keep'] + d['drop']:], d['shift'])
            if not same(blocks, whole['blocks'], f'tree after change {k}'):
                break
    same(v('text')['text'], t, 'the text after 150 changes')
    while v('state')['undo']:
        v('undo')
    same(v('text')['text'], get(f).decode(), 'all undone'); v.close()
    for enc, name in [('utf-16', 'u16.md'), ('utf-8-sig', 'sig.md')]:
        f = put('md/' + name, 'häß\n'.encode(enc)); v = p.open(f, kind='markdown', change=True)
        same(v('text')['text'], 'häß\n', enc); v('change', changes=[{'at': 0, 'n': 1, 'text': 'H'}]); v('save'); same(get(f), 'Häß\n'.encode(enc), enc + ' saved'); v.close()
    # large and mean
    for name, t in [('deep', '>' * 20000 + 'a'), ('stars', '*a ' * 40000), ('brackets', '[' * 50000), ('links', '[a](' * 30000), ('ticks', ''.join('`' * (k % 300) + 'a' for k in range(3000))), ('tables', '|a|b|\n|-|-|\n' + '|1|2|\n' * 40000), ('under', '_a__b_' * 20000), ('lists', ''.join('  ' * k + '- a\n' for k in range(1500))), ('math', '$' + '{' * 20000 + '$'), ('frac', '$' + '\\frac{' * 5000 + '$'), ('amp', '&' * 100000), ('lt', '<' * 100000), ('html', '<a ' * 40000), ('notes', ''.join(f'[^{k}] ' for k in range(8000)) + '\n\n' + ''.join(f'[^{k}]: n\n\n' for k in range(8000))), ('defs', ''.join(f'[a{k}]: http://x/{k}\n' for k in range(20000)) + '[a1] ' * 20000), ('tilde', '~~a' * 40000), ('bang', '![' * 40000)]:
        f = put(f'md/{name}.md', t); v = p.open(f, kind='markdown')
        if isinstance(v, View):
            for do in ('html', 'show', 'tree'):
                v(do); ok(p.ms < 1500 * SLOW, f'markdown {name}: {do} took {p.ms:.0f} ms'); 
            v.close()


def shift(blocks, by):
    def go(x):
        if isinstance(x, dict):
            return {k: ([n + by for n in y] if isinstance(y, list) else y + by) if k in ('line', 'to', 'lines', 'from') and (isinstance(y, int) or isinstance(y, list) and all(isinstance(n, int) for n in y)) else go(y) for k, y in x.items()}
        return [go(y) for y in x] if isinstance(x, list) else x
    return go(blocks)


# ================================================================ bytes

def hexes(p):
    r = random.Random(3); data = bytes(range(256)) * 300 + b'needle' + bytes(r.randrange(256) for _ in range(5000)); f = put('hex/a.bin', data); v = p.open(f, kind='hex', change=True)
    if not ok(isinstance(v, View), 'open hex', v):
        return
    ok(v.state['size'] == len(data), 'size', v.state)
    a = v('rows', at=0, length=64); same(a['hex'].replace(' ', '').lower(), data[:64].hex(), 'rows'); ok(len(a['text']) == 64 and len(a['kinds']) == 64 and a['kinds'][0] == 'z' and a['kinds'][32] == 's' and a['kinds'][48] == 'p', 'kinds', a)
    a = v('find', pattern='6E 65 ?? 64 6C 65', at=0); same(a['at'], 256 * 300, 'find with a gap')
    a = v('find', text='needle', at=0, **{'as': 'ascii'}); same(a['at'], 256 * 300, 'find a text')
    a = v('find', pattern='00 01 02', at=len(data) - 5100, back=True); ok(a['at'] is not None and data[a['at']:a['at'] + 3] == b'\0\1\2' and a['at'] == data.rfind(b'\0\1\2', 0, len(data) - 5100 + 2), 'find back', a, data.rfind(b'\0\1\2', 0, len(data) - 5100 + 2))
    while True:
        a = v('sum', at=0, length=len(data))
        if a.get('ready', True):
            break
    same((a.get('crc32', '').lower(), a.get('adler32', '').lower(), a.get('sha256')), (f'{zlib.crc32(data):08x}', f'{zlib.adler32(data):08x}', hashlib.sha256(data).hexdigest()), 'sums')
    a = v('entropy', at=0, length=256 * 300); ok(a['ready'] and abs(a['entropy'] - 8) < 1e-6 and a['values'] == 256, 'entropy of all bytes', a)
    a = v('inspect', at=4); n = {x['type']: x for x in a['numbers']}
    for t, fmt in (('u8', 'B'), ('i16', 'h'), ('u16', 'H'), ('i32', 'i'), ('u32', 'I'), ('i64', 'q'), ('u64', 'Q')):
        if ok(t in n, 'inspect has ' + t, list(n)):
            w = struct.calcsize(fmt); ok(str(n[t]['le']) == str(struct.unpack('<' + fmt, data[4:4 + w])[0]) and (t == 'u8' or str(n[t]['be']) == str(struct.unpack('>' + fmt, data[4:4 + w])[0])), 'inspect ' + t, n[t])
    for t, fmt in (('f32', 'f'), ('f64', 'd'), ('f16', 'e')):
        if t in n:
            w = struct.calcsize(fmt); x = struct.unpack('<' + fmt, data[4:4 + w])[0]; ok(math.isclose(float(n[t]['le']), x, rel_tol=1e-3 if fmt == 'e' else 1e-6 if fmt == 'f' else 1e-14), 'inspect ' + t, n[t], x)
    want = bytearray(data)
    v('change', changes=[{'at': 0, 'hex': 'DEADBEEF'}, {'at': 10, 'n': 2, 'hex': '4142'}]); want[0:4] = bytes.fromhex('deadbeef'); want[10:12] = b'AB'
    v('change', changes=[{'at': 100, 'n': 0, 'hex': '00' * 7}], insert=True); want[100:100] = bytes(7)
    v('change', changes=[{'at': 200, 'n': 50, 'hex': ''}], insert=True); del want[200:250]
    v('change', changes=[{'at': 300, 'type': 'u32be', 'value': '305419896'}]); want[300:304] = bytes.fromhex('12345678')
    v('change', changes=[{'at': 310, 'text': 'hé', 'as': 'utf-16le'}]); want[310:314] = 'hé'.encode('utf-16-le')
    got = b''
    while len(got) < len(want):
        got += bytes.fromhex(v('rows', at=len(got), length=min(60000, len(want) - len(got)))['hex'].replace(' ', ''))
    same(hashlib.sha256(got).hexdigest(), hashlib.sha256(want).hexdigest(), 'bytes after changes')
    v('undo'); v('redo'); v('check'); v('save'); same(get(f) == bytes(want), True, 'saved bytes')
    v.no_('change', changes=[{'at': 10 ** 12, 'hex': '00'}]); v.no_('rows', at=-1, length=5); v.close()
    # many changes against a bytearray
    data = os.urandom(20000); f = put('hex/r.bin', data); v = p.open(f, kind='hex', change=True); want = bytearray(data)
    for k in range(300):
        at = r.randrange(len(want)); n = min(r.randrange(20), len(want) - at); new = os.urandom(r.randrange(20)); v('change', changes=[{'at': at, 'n': n, 'hex': new.hex()}], insert=True); want[at:at + n] = new
    v('save'); same(get(f) == bytes(want), True, '300 changes'); v.close()
    rc, a = plain(p, 'hex', 'views'); enc = a['encodings'] if not rc else []
    ok(rc == 0 and len(enc) > 15, 'views', a)
    py = {'utf-8': 'utf-8', 'utf-16le': 'utf-16-le', 'utf-16be': 'utf-16-be', 'shift-jis': 'cp932', 'euc-kr': 'cp949', 'gb18030': 'gb18030', 'big5': 'big5', 'windows-1252': 'cp1252', 'iso-8859-1': 'latin-1', 'windows-1251': 'cp1251', 'koi8-r': 'koi8-r', 'ebcdic-037': 'cp037', 'iso-8859-15': 'iso8859-15', 'euc-jp': 'euc-jp'}
    text = {'shift-jis': '日本語カナ', 'euc-kr': '한국어', 'gb18030': '中文字符𝄞', 'big5': '中文字', 'windows-1251': 'Привет', 'koi8-r': 'Привет', 'euc-jp': '日本語'}
    for e in enc:
        n = e if isinstance(e, str) else e.get('name'); k = py.get(n.lower())
        if k:
            t = text.get(n.lower(), 'Az9'); rc, a = plain(p, 'hex', 'make', text=t, **{'as': n}); ok(rc == 0 and a['hex'].replace(' ', '').lower() == t.encode(k).hex(), f'make {n}', a, t.encode(k).hex())
            rc, a = plain(p, 'hex', 'texts', hex=t.encode(k).hex(), **{'as': n}); a = a[0] if isinstance(a, list) and a else a; ok(rc == 0 and a['text'] == t, f'texts {n}', a)
    raw = b'Hello, W\x00rld\xff\xfe'
    for n, w in (('base64', base64.b64encode(raw)), ('base32', base64.b32encode(raw)), ('base85', base64.b85encode(raw)), ('hex-small', raw.hex().encode()), ('ascii85', None)):
        rc, a = plain(p, 'hex', 'write', hex=raw.hex(), **{'as': n}); t = a['text'] if not rc else ''
        ok(rc == 0 and (w is None or t.replace(' ', '').replace('\n', '') == w.decode()), f'write {n}', a, w); rc, b = plain(p, 'hex', 'make', text=t, **{'as': n}); ok(rc == 0 and b['hex'].replace(' ', '').lower() == raw.hex(), f'{n} back again', b)
    f = put('hex/large.bin', b''); 
    with open(f, 'r+b') as h:
        h.truncate(20 << 30); h.seek(15 << 30); h.write(b'here it is')
    v = p.open(f, kind='hex', change=True); ok(p.ms < 200 * SLOW, f'20 GB opened in {p.ms} ms'); a = v('rows', at=(15 << 30), length=10); same(a['hex'].replace(' ', '').lower(), b'here it is'.hex(), 'behind 15 GB'); ok(p.ms < 50 * SLOW, f'rows took {p.ms}')
    v('change', changes=[{'at': 5 << 30, 'n': 0, 'hex': '41'}], insert=True); a = v('rows', at=(15 << 30) + 1, length=4); same(a['hex'].replace(' ', '').lower(), b'here'.hex(), 'behind an insert'); a = v('find', at=0, pattern='68 65 72 65'); ok(p.ms < 1500 * SLOW, f'64 MB searched in {p.ms} ms'); v.close(); os.unlink(f)


# ================================================================ texts

def texts(p):
    f = put('text/a.log', 'first line\nsecond Line\r\nüml 𝄞 x\n\nlast without end'); v = p.open(f, change=True)
    if not ok(isinstance(v, View) and v.kind == 'text', 'open text', v):
        return
    a = v('lines', line=1, count=10); same([x['text'] for x in a['rows']], ['first line', 'second Line', 'üml 𝄞 x', '', 'last without end'], 'lines'); a = v('count'); ok(a['all'] and a['lines'] == 5, 'all lines', a)
    a = v('find', find='line'); same([a['from'], a['to']], [[1, 6], [1, 10]], 'find'); a = v('find', find='line', **{'from': [1, 7], 'case': False}); same(a['from'], [2, 7], 'find, any case'); a = v('find', find='^.*x$', regex=True); same(a['from'], [3, 0], 'find a pattern')
    a = v('find', find='line', **{'from': [5, 0], 'back': True, 'case': False}); same(a['from'], [2, 7], 'find back')
    a = v('measure'); ok(a['lines'] == 5 and a['words'] == 9 or a['words'] == 10, 'measure', a)
    v('change', changes=[{'from': [3, 4], 'to': [3, 6], 'text': 'note\nnew'}]); same(v('text', **{'from': [3, 0], 'to': [4, 5]})['text'], 'üml note\nnew x', 'change over a pair of units')
    v('undo'); v('redo'); a = v('replace', find='Line', **{'with': 'row', 'case': True}); same(a.get('n'), 1, 'replace'); a = v('replace', find='(\\w+) (\\w+)', **{'with': '\\2 \\1', 'regex': True, 'from': [1, 0], 'to': [1, 10]}); v('save')
    same(get(f), 'line first\nsecond row\r\nüml note\nnew x\n\nlast without end'.encode(), 'saved text')
    v('save', ends='lf', last=True); same(get(f), 'line first\nsecond row\nüml note\nnew x\n\nlast without end\n'.encode(), 'other ends'); v.close()
    raw = b'good\nbad \xff\xfe byte\nend\n'; f = put('text/b.txt', raw); v = p.open(f, kind='text', change=True, **{'as': 'utf-8'}); a = v('lines', line=2, count=1); ok(a['rows'][0]['wrong'], 'wrong bytes are said', a); v('change', changes=[{'from': [1, 0], 'to': [1, 1], 'text': 'G'}]); v('save'); same(get(f), b'G' + raw[1:], 'wrong bytes stay'); v.close()
    for e, k in (('windows-1252', 'cp1252'), ('utf-16le', 'utf-16-le'), ('shift-jis', 'cp932')):
        t = 'Straße\n' if k != 'cp932' else '日本\n'; f = put(f'text/{k}.txt', t.encode(k)); v = p.open(f, kind='text', change=True, **{'as': e}); same(v('text', **{'from': [1, 0], 'to': [2, 0]})['text'], t, k); v('change', changes=[{'from': [1, 0], 'to': [1, 0], 'text': 'x'}]); v('save'); same(get(f), ('x' + t).encode(k), k + ' saved'); v.close()
    f = put('text/n.txt', 'abc'); v = p.open(f, kind='text', change=True, **{'as': 'windows-1252'}); v.no_('change', changes=[{'from': [1, 0], 'to': [1, 0], 'text': '日'}]); v.close()
    # against a plain string
    r = random.Random(5); t = ''.join(r.choice(['ab', 'c\n', 'ü', '𝄞', '\n', 'longer words ']) for _ in range(3000)); f = put('text/r.txt', t); v = p.open(f, change=True, kind='text')
    def place(t, at):
        b = t.rfind('\n', 0, at) + 1; return [t.count('\n', 0, at) + 1, len(t[b:at].encode('utf-16-le')) // 2]
    for k in range(300):
        a = r.randrange(len(t) + 1); b = min(len(t), a + r.randrange(12)); new = r.choice(['', 'x', '\n', 'ü\nü', '𝄞', 'some words']); v('change', changes=[{'from': place(t, a), 'to': place(t, b), 'text': new}]); t = t[:a] + new + t[b:]
        if k % 50 == 0:
            same(v('text', **{'from': [1, 0], 'to': place(t, len(t))})['text'], t, f'text after {k} changes')
    v('save'); same(get(f).decode() == t, True, '300 changes in a text'); v.close()
    # a large one
    line = b'2026-12-30 14:05:09 INFO request %d from somewhere took 12 ms\n'; f = os.path.join(DIR, 'text/large.log')
    with open(f, 'wb') as h:
        for k in range(40):
            h.write(b''.join(line % (k * 40000 + i) for i in range(40000)))
        h.write(b'the needle\n')
    v = p.open(f, change=True); ok(p.ms < 100 * SLOW, f'100 MB opened in {p.ms} ms'); a = v('lines', line=1, count=50); ok(p.ms < 100 * SLOW, f'first lines in {p.ms} ms')
    t0 = 0
    while True:
        a = v('count'); t0 += p.ms
        if a['all']:
            break
    same(a['lines'], 1600002 if a['lines'] == 1600002 else 1600001, 'lines of the large one'); say(f'   100 MB: counted in {t0:.0f} ms')
    q, t0 = {'from': [1, 0]}, 0
    while True:
        a = v('find', find='needle', **q); t0 += p.ms
        if a['from'] or not a['next']:
            break
        q = {'from': a['next']}
    same(a['from'], [1600001, 4], 'found in the large one'); say(f'   100 MB: searched in {t0:.0f} ms'); ok(t0 < 1500 * SLOW, f'search took {t0}')
    v('change', changes=[{'from': [800000, 0], 'to': [800000, 4], 'text': 'YEAR'}]); ok(p.ms < 300 * SLOW, f'a change in the middle took {p.ms}'); a = v('lines', line=1600001, count=1); same(a['rows'][0]['text'], 'the needle', 'still there'); v('save'); say(f'   100 MB: saved in {p.ms:.0f} ms'); v.close(); os.unlink(f)
    f = put('text/one.txt', b'a' * (30 << 20)); v = p.open(f, kind='text'); a = v('lines', line=1, count=5); ok(p.ms < 1000 * SLOW, f'a line of 30 MB: {p.ms}'); a = v('lines', line=1, count=1, col=20 << 20, wide=10); ok(p.ms < 1500 * SLOW, f'its middle: {p.ms}'); same(a['rows'][0]['text'], 'a' * 10, 'middle of a long line'); v.close()
    for name, data, kind in (('x.pdf', b'%PDF-1.4\n', 'pdf'), ('x.md', b'# a\n', 'markdown'), ('x.bin', bytes(range(256)), 'hex'), ('x.c', b'int main(void) { return 0; }\n', 'text'), ('empty.txt', b'', 'text')):
        rc, a = p.ask({'do': 'kind', 'path': put('text/' + name, data)}); ok(rc == 0 and a['kind'] == kind, f'kind of {name}', a)


# ================================================================ Word

W = 'xmlns:w="http://schemas.openxmlformats.org/wordprocessingml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships" xmlns:m="http://schemas.openxmlformats.org/officeDocument/2006/math"'
REL = 'http://schemas.openxmlformats.org/officeDocument/2006/relationships/'
PNG1 = base64.b64decode('iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==')


def docx_of(body, extra=None, rels=''):
    b = io.BytesIO()
    with zipfile.ZipFile(b, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', '<?xml version="1.0" encoding="UTF-8" standalone="yes"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Default Extension="png" ContentType="image/png"/><Override PartName="/word/document.xml" ContentType="application/vnd.openxmlformats-officedocument.wordprocessingml.document.main+xml"/></Types>')
        z.writestr('_rels/.rels', f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}officeDocument" Target="word/document.xml"/></Relationships>')
        z.writestr('word/document.xml', f'<?xml version="1.0" encoding="UTF-8" standalone="yes"?><w:document {W}><w:body>{body}<w:sectPr><w:pgSz w:w="11906" w:h="16838"/><w:pgMar w:top="1440" w:right="1440" w:bottom="1440" w:left="1440"/></w:sectPr></w:body></w:document>')
        z.writestr('word/_rels/document.xml.rels', f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships">{rels}</Relationships>')
        z.writestr('odd/kept.bin', bytes(range(256)))
        for k, v in (extra or {}).items():
            z.writestr(k, v)
    return b.getvalue()


def wp(t, pr=''):
    return f'<w:p>{pr}<w:r><w:t xml:space="preserve">{t}</w:t></w:r></w:p>'


def docx(p):
    body = (wp('Title', '<w:pPr><w:pStyle w:val="Heading1"/></w:pPr>') + '<w:p><w:r><w:t xml:space="preserve">plain </w:t></w:r><w:r><w:rPr><w:b/><w:color w:val="FF0000"/><w:sz w:val="28"/></w:rPr><w:t>bold &amp; red</w:t></w:r><w:r><w:t xml:space="preserve"> end 𝄞ü</w:t></w:r></w:p>'
            + '<w:tbl><w:tblPr/><w:tblGrid><w:gridCol w:w="2000"/><w:gridCol w:w="2000"/></w:tblGrid><w:tr><w:tc><w:tcPr/>' + wp('a1') + '</w:tc><w:tc><w:tcPr/>' + wp('b1') + '</w:tc></w:tr><w:tr><w:tc><w:tcPr/>' + wp('a2') + '</w:tc><w:tc><w:tcPr/>' + wp('b2') + '</w:tc></w:tr></w:tbl>'
            + '<w:p><m:oMath><m:f><m:num><m:r><m:t>a</m:t></m:r></m:num><m:den><m:r><m:t>b</m:t></m:r></m:den></m:f></m:oMath></w:p>'
            + '<w:p><w:hyperlink r:id="rId5"><w:r><w:t>site</w:t></w:r></w:hyperlink><w:r><w:t xml:space="preserve"> and </w:t></w:r><w:del w:id="1" w:author="x"><w:r><w:delText>gone</w:delText></w:r></w:del><w:ins w:id="2" w:author="x"><w:r><w:t>new</w:t></w:r></w:ins></w:p>' + wp('Last <> line'.replace('<', '&lt;').replace('>', '&gt;')))
    raw = docx_of(body, {'word/styles.xml': f'<w:styles {W}><w:style w:type="paragraph" w:styleId="Heading1"><w:name w:val="heading 1"/><w:rPr><w:b/><w:sz w:val="32"/></w:rPr></w:style></w:styles>'}, f'<Relationship Id="rId5" Type="{REL}hyperlink" Target="javascript:alert(1)" TargetMode="External"/><Relationship Id="rId6" Type="{REL}styles" Target="styles.xml"/>')
    f = put('docx/a.docx', raw); v = p.open(f, change=True)
    if not ok(isinstance(v, View) and v.kind == 'docx', 'open docx', v):
        return
    t = v('text')['text']
    for x in ('Title', 'plain bold & red end 𝄞ü', 'a1', 'b2', 'site and', 'new', 'Last <> line'):
        ok(x in t, f'text has {x!r}', t)
    ok('gone' not in t, 'deleted text is not in it', t)
    tr = v('tree'); bl = tr['blocks']; same(len(bl), 6, 'blocks'); ok(bl[1]['p'][1].get('b') and bl[1]['p'][1]['colour'].upper() == 'FF0000' and bl[1]['p'][1]['size'] == 14, 'a run', bl[1]); ok('table' in bl[2] and len(bl[2]['table']) == 2, 'table', bl[2]); ok('frac' in json.dumps(bl[3]), 'formula', bl[3]); ok(abs(tr['page']['w'] - 595.3) < 0.1, 'page', tr['page'])
    h = v('html')['html'].lower(); ok('javascript:' not in h and '<script' not in h and 'bold &amp; red' in h, 'html', h[:300])
    s = v('change', block=bl[1]['block'], at=6, n=4, text='BOLD'); n1 = s['now'][0]; ok('plain BOLD & red' in v('text')['text'], 'changed text', v('text')); s = v('look', block=n1, at=0, n=5, set={'i': True, 'size': 20, 'colour': '00AA00'}); r = s['blocks'][0]['p'][0]; ok(r['text'] == 'plain' and r['i'] and r['size'] == 20, 'look', r)
    s = v('split', block=s['now'][0], at=11); ok(len(s['now']) == 2 and len(v('tree')['blocks']) == 7, 'split', s); s = v('join', block=s['now'][0]); ok('plain BOLD & red end' in v('text')['text'], 'join', s)
    s = v('para', block=s['now'][0], set={'align': 'center', 'list': 'bullet', 'depth': 1}); b = s['blocks'][0]; ok(b['align'] == 'center' and b.get('list'), 'para', b)
    v('add', block=s['now'][0], where='after', kind='para', text='Fresh <b> & ü'); v('add', block=bl[5]['block'], where='before', kind='table', rows=2, cols=3); v('add', block=bl[0]['block'], where='after', kind='formula', tex='\\sqrt{x}+\\frac{1}{2}')
    tb = [b for b in v('tree')['blocks'] if 'table' in b]; same(len(tb), 2, 'tables'); v('row', block=tb[0]['block'], row=1, what='add'); v('row', block=[b for b in v('tree')['blocks'] if 'table' in b][0]['block'], row=0, what='drop')
    cell = [b for b in v('tree')['blocks'] if 'table' in b][0]['table'][0]['cells'][0]['blocks'][0]['block']; v('change', block=cell, at=0, n=2, text='A2')
    before = v('tree'); v('save'); z = zipfile.ZipFile(f); same(z.testzip(), None, 'a whole archive'); same(z.read('odd/kept.bin'), bytes(range(256)), 'what is not known stays')
    import xml.dom.minidom as x
    for name in z.namelist():
        if name.endswith(('.xml', '.rels')):
            try:
                x.parseString(z.read(name))
            except Exception as e:
                ok(False, 'xml of ' + name, e)
    v2 = p.open(f); a, b = v('text')['text'], v2('text')['text']; same(b, a, 'the same after opening it again'); 
    def bare(q):
        return [{k: (bare(y) if isinstance(y, list) else y) for k, y in e.items() if k not in ('block', 'section')} if isinstance(e, dict) else bare(e) if isinstance(e, list) else e for e in q]
    same(json.dumps(bare(v2('tree')['blocks'])), json.dumps(bare(before['blocks'])), 'the same tree'); v2.close()
    n = 0
    while v('state')['undo']:
        v('undo'); n += 1
    if n:
        same(len(v('tree')['blocks']), 6, 'undone')
    v.no_('change', block=99999, at=0, n=0, text='x'); v.no_('look', block=bl[0]['block'], at=0, n=1, set={'colour': '"/><x'}); v.close()
    # new
    f = os.path.join(DIR, 'docx/new.docx'); v = p.open(f, new=True, kind='docx'); b = v('tree')['blocks']; ok(len(b) >= 1, 'an empty one has a paragraph', b); v('change', block=b[0]['block'], at=0, n=0, text='Hello\tworld'); v('save'); v.close(); v = p.open(f, change=True); ok(v('text')['text'].split() == ['Hello', 'world'], 'new file', v('text'))
    r = random.Random(4)
    for k in range(150):                      # any changes one after the other; then the file is still one, and all goes back
        bs = [b for b in v('tree')['blocks'] if 'p' in b]; b = r.choice(bs)['block']; what = r.randrange(9)
        if what < 3: v.ask('change', block=b, at=r.randrange(6), n=r.randrange(4), text=r.choice(['x', 'two words', '\n', '\t', 'ü𝄞', '']))
        elif what == 3: v.ask('split', block=b, at=r.randrange(8))
        elif what == 4: v.ask('join', block=b)
        elif what == 5: v.ask('look', block=b, at=r.randrange(5), n=r.randrange(1, 6), set=r.choice([{'b': True}, {'i': None}, {'size': 9}, {'font': 'Arial'}, {'mark': 'yellow'}]))
        elif what == 6: v.ask('para', block=b, set=r.choice([{'list': 'number'}, {'align': 'right'}, {'break': True}, {'list': None}]))
        elif what == 7: v.ask('add', block=b, where=r.choice(['before', 'after']), kind=r.choice(['para', 'table', 'break', 'formula']), text='t', tex='x^2', rows=2, cols=2)
        elif len(bs) > 2: v.ask('drop', block=b)
        if k % 25 == 24:
            v('save'); w = p.open(f)
            if ok(isinstance(w, View), f'open after {k} changes', w):
                same(w('text')['text'], v('text')['text'], f'text after {k} changes'); same(json.dumps(bare(w('tree')['blocks'])), json.dumps(bare(v('tree')['blocks'])), f'tree after {k} changes'); w.close()
    v.close()
    for name, data in (('bomb', docx_of('<w:p><w:r><w:t>' + 'a' * (300 << 20) + '</w:t></w:r></w:p>') if SLOW < 5 else b'PK'), ('deep', docx_of('<w:tbl><w:tr><w:tc>' * 3000 + wp('x') + '</w:tc></w:tr></w:tbl>' * 3000)), ('open', docx_of('<w:p>')), ('sheet', docx_of('').replace(b'document', b'dokument')), ('cut', raw[:len(raw) // 2]), ('dtd', docx_of('').replace(b'<w:body>', b'<!DOCTY>'))):
        rc = p.open(put(f'docx/{name}.docx', data), kind='docx'); ok(p.ms < 3000 * SLOW, f'{name} took {p.ms}')
        if isinstance(rc, View):
            rc('html'); ok(p.ms < 5000 * SLOW, f'{name} html took {p.ms}'); rc.close()


# ================================================================ PDF

def pdf_of(pages, extra='', packed=True, info=''):
    """pages: contents of pages. A small PDF with Helvetica as F1"""
    o, at = bytearray(b'%PDF-1.7\n%\xe2\xe3\xcf\xd3\n'), {}
    def obj(k, body):
        at[k] = len(o); o.extend(f'{k} 0 obj\n'.encode() + body + b'\nendobj\n')
    n = len(pages); kids = ' '.join(f'{10 + 2 * k} 0 R' for k in range(n))
    obj(1, f'<</Type/Catalog/Pages 2 0 R{extra}>>'.encode()); obj(2, f'<</Type/Pages/Kids[{kids}]/Count {n}/MediaBox[0 0 612 792]/Resources<</Font<</F1 3 0 R>>>>>>'.encode()); obj(3, b'<</Type/Font/Subtype/Type1/BaseFont/Helvetica/Encoding/WinAnsiEncoding>>'); obj(4, f'<</Title(A \\(small\\) file){info}>>'.encode())
    obj(5, b'<</Type/Annot/Subtype/Widget/FT/Tx/T(name)/V(old)/Rect[100 500 300 520]/DA(/F1 12 Tf 0 g)/P 10 0 R>>'); obj(6, b'<</Type/Annot/Subtype/Widget/FT/Btn/T(box)/V/Off/AS/Off/AP<</N<</Yes 7 0 R/Off 7 0 R>>>>/Rect[100 460 115 475]/P 10 0 R>>'); obj(7, b'<</Type/XObject/Subtype/Form/BBox[0 0 15 15]/Length 0>>\nstream\n\nendstream')
    for k, c in enumerate(pages):
        c = c.encode('latin-1'); z = zlib.compress(c) if packed else c
        obj(10 + 2 * k, f'<</Type/Page/Parent 2 0 R/Contents {11 + 2 * k} 0 R{"/Annots[5 0 R 6 0 R]" if not k and "AcroForm" in extra else ""}>>'.encode()); obj(11 + 2 * k, f'<</Length {len(z)}{"/Filter/FlateDecode" if packed else ""}>>\nstream\n'.encode() + z + b'\nendstream')
    top = max(at) + 1; x = len(o); o.extend(f'xref\n0 {top}\n0000000000 65535 f \n'.encode())
    for k in range(1, top):
        o.extend(f'{at[k]:010d} 00000 n \n'.encode() if k in at else b'0000000000 00000 f \n')
    o.extend(f'trailer\n<</Size {top}/Root 1 0 R/Info 4 0 R>>\nstartxref\n{x}\n%%EOF\n'.encode()); return bytes(o)


def other(*cmd, data=None):
    """what another program prints; None: it is not installed"""
    if not shutil.which(cmd[0]):
        return None
    r = subprocess.run(cmd, input=data, capture_output=True, timeout=60); return r.stdout if r.returncode == 0 else b'FAILED ' + r.stderr


def pdf(p):
    raw = pdf_of(['BT /F1 24 Tf 100 700 Td (Hello World) Tj 0 -30 Td [(Se)-20(cond)] TJ ET 1 0 0 rg 100 600 50 40 re f', 'BT /F1 12 Tf 72 720 Td (Page two \\251) Tj ET', 'q 0.5 0 0 0.5 0 0 cm BT /F1 12 Tf 72 720 Td (third) Tj ET Q'], '/AcroForm<</Fields[5 0 R 6 0 R]/DR<</Font<</F1 3 0 R>>>>/DA(/F1 12 Tf 0 g)>>')
    f = put('pdf/a.pdf', raw); v = p.open(f, change=True)
    if not ok(isinstance(v, View) and v.kind == 'pdf', 'open pdf', v):
        return
    ok(v.state['pages'] == 3 and v.state['title'] == 'A (small) file' and not v.state['repaired'], 'state', v.state); same(v('sizes')[0], [612, 792], 'size')
    a = v('page', page=1); sp = a['spans']; ok(''.join(s['text'] for s in sp).replace(' ', '').startswith('HelloWorld') and abs(sp[0]['x'] - 100) < .5 and abs(sp[0]['y'] - 92) < .5, 'spans', sp); ok('<svg' in a['svg'] and '<script' not in a['svg'] and not a['missing'], 'svg', a['svg'][:200])
    import xml.dom.minidom as x
    x.parseString(a['svg'])
    same(v('text', page=2)['text'].strip(), 'Page two ©', 'text of page 2'); q = v('find', find='second'); ok(len(q) == 1 and q[0]['page'] == 1 and len(q[0]['quads'][0]) == 8, 'find', q); v('mark', page=1, quads=q[0]['quads'], colour='FFFF00'); v('note', page=1, x=300, y=300, text='Notiz ü', colour='FF0000'); v('write', page=2, x=100, y=200, w=200, h=50, text='written (here)', size=14, colour='0000FF'); v('ink', page=2, lines=[[10, 10, 50, 50, 90, 10]], colour='00FF00', width=2)
    n = v('notes'); ok(len(n) >= 3 and any(y['text'] == 'Notiz ü' and y['mine'] for y in n), 'notes', n); note = [y for y in n if y['text'] == 'Notiz ü'][0]; v('edit', id=note['id'], text='anders'); fl = v('fields'); same([(y['name'], y['kind'], y['value']) for y in fl], [('name', 'text', 'old'), ('box', 'check', False)], 'fields'); v('fill', id=fl[0]['id'], value='Neu (1)'); v('fill', id=fl[1]['id'], value=True); v('turn', page=3, by=90); v('blank', page=3); v('move', page=2, to=1)
    same(v('text', page=1)['text'].strip().split('\n')[0], 'Page two ©', 'moved'); v('save'); d = get(f); ok(d.startswith(raw), 'the old bytes are still in front'); w = p.open(f)
    if ok(isinstance(w, View), 'open again', w):
        same(w.state['pages'], 4, 'pages'); same([(y['name'], y['value']) for y in w('fields')], [('name', 'Neu (1)'), ('box', True)], 'filled'); ok(any(y['text'] == 'anders' for y in w('notes')), 'note again', w('notes')); same(w('sizes')[2], [792, 612], 'turned'); w.close()
    t = other('pdftotext', '-layout', f, '-')
    if t is not None:
        ok(b'Hello World' in t and b'Page two' in t and t.index(b'Page two') < t.index(b'Hello'), 'pdftotext reads it', t)
    g = other('gs', '-q', '-dNOPAUSE', '-dBATCH', '-sDEVICE=nullpage', f)
    if g is not None:
        ok(b'rror' not in g and b'FAILED' not in g, 'gs reads it', g)
    while v('state')['undo']:
        v('undo')
    v('remove', page=1); v.no_('remove', page=9); v.no_('turn', page=1, by=45); v.no_('fill', id=77777, value='x'); v.close()
    f = put('pdf/big.pdf', pdf_of([f'BT /F1 12 Tf 72 720 Td (page {k}) Tj ET' for k in range(3000)])); v = p.open(f, change=True); ok(p.ms < 500 * SLOW, f'3000 pages opened in {p.ms}'); v('page', page=2999); ok(p.ms < 100 * SLOW, f'a page of many: {p.ms}'); same(len(v('text')['text'].split('page')), 3001, 'text of all'); v('remove', page=1500); v('save'); w = p.open(f); same(w.state['pages'], 2999, 'one less'); w.close(); v.close()
    # broken in every way
    f = put('pdf/norefs.pdf', raw.replace(b'startxref', b'startxxxx')); v = p.open(f)
    if ok(isinstance(v, View), 'without its table', v):
        ok(v.state['repaired'] and 'Hello' in v('text')['text'], 'repaired', v.state); v.close()
    loops = [('kids', raw.replace(b'/Kids[10 0 R', b'/Kids[2 0 R ')), ('parent', raw.replace(b'/Contents 11 0 R', b'/Contents 10 0 R')), ('q', pdf_of(['q ' * 300000, 'Q ' * 300000])), ('many', pdf_of(['0 0 m 1 1 l S ' * 200000])), ('nest', pdf_of(['[' * 100000])), ('dict', pdf_of([''], '/X' + '<</A ' * 50000 + '>>' * 50000)), ('zip', pdf_of([' ' * (200 << 20)])), ('neg', raw.replace(b'/Count 3', b'/Count -3')), ('huge', raw.replace(b'/Count 3', b'/Count 999999999'))]
    for name, d in loops:
        v = p.open(put(f'pdf/{name}.pdf', d), kind='pdf'); ok(p.ms < 2000 * SLOW, f'{name} opened in {p.ms}')
        if isinstance(v, View):
            for do, o in (('page', {'page': 1}), ('text', {}), ('outline', {}), ('fields', {})):
                v.ask(do, **o); ok(p.ms < 4000 * SLOW, f'{name}: {do} took {p.ms}')
            v.close()


# ================================================================ tables of other programs

def xlsx_of(rows, more=None):
    b = io.BytesIO(); col = lambda k: chr(65 + k)
    def cell(r, k, x):
        at = f'{col(k)}{r + 1}'
        if x is None:
            return ''
        if isinstance(x, bool):
            return f'<c r="{at}" t="b"><v>{int(x)}</v></c>'
        if isinstance(x, tuple):
            return f'<c r="{at}"><f>{x[0]}</f><v>{x[1]}</v></c>'
        if isinstance(x, (int, float)):
            return f'<c r="{at}"><v>{x}</v></c>'
        return f'<c r="{at}" t="inlineStr"><is><t>{x}</t></is></c>'
    with zipfile.ZipFile(b, 'w', zipfile.ZIP_DEFLATED) as z:
        z.writestr('[Content_Types].xml', '<?xml version="1.0"?><Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types"><Default Extension="rels" ContentType="application/vnd.openxmlformats-package.relationships+xml"/><Default Extension="xml" ContentType="application/xml"/><Override PartName="/xl/workbook.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.sheet.main+xml"/><Override PartName="/xl/worksheets/sheet1.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/><Override PartName="/xl/worksheets/sheet2.xml" ContentType="application/vnd.openxmlformats-officedocument.spreadsheetml.worksheet+xml"/></Types>')
        z.writestr('_rels/.rels', f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}officeDocument" Target="xl/workbook.xml"/></Relationships>')
        z.writestr('xl/workbook.xml', '<workbook xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main" xmlns:r="http://schemas.openxmlformats.org/officeDocument/2006/relationships"><sheets><sheet name="One" sheetId="1" r:id="rId1"/><sheet name="Two" sheetId="2" r:id="rId2"/></sheets></workbook>')
        z.writestr('xl/_rels/workbook.xml.rels', f'<Relationships xmlns="http://schemas.openxmlformats.org/package/2006/relationships"><Relationship Id="rId1" Type="{REL}worksheet" Target="worksheets/sheet1.xml"/><Relationship Id="rId2" Type="{REL}worksheet" Target="worksheets/sheet2.xml"/></Relationships>')
        sheet = lambda rows: '<worksheet xmlns="http://schemas.openxmlformats.org/spreadsheetml/2006/main"><sheetData>' + ''.join(f'<row r="{r + 1}">' + ''.join(cell(r, k, x) for k, x in enumerate(row)) + '</row>' for r, row in enumerate(rows)) + '</sheetData></worksheet>'
        z.writestr('xl/worksheets/sheet1.xml', sheet(rows)); z.writestr('xl/worksheets/sheet2.xml', sheet([['x', 'y'], [7, 8]])); z.writestr('odd/kept.bin', b'keep me')
    return b.getvalue()


def data(p):
    raw = b'id,name,price\r\n1,"a, ""b""",1.50\r\n2,\xc3\xbcber,2.00\r\n003,,3\r\n'; f = put('data/a.csv', raw); v = p.open(f, change=True)
    if not ok(isinstance(v, View) and v.kind == 'data', 'open csv', v):
        return
    s = v.state; same((s['rows'], [c['name'] for c in s['columns']], s['separator'], s['header']), (3, ['id', 'name', 'price'], ',', True), 'state'); a = v('rows', at=0, count=10)['rows']; ok([str(r[1]) for r in a][:2] == ['a, "b"', 'über'], 'rows', a)
    v('change', cells=[{'row': 1, 'column': 'name', 'value': 'x,y'}]); v('save'); same(get(f), raw.replace(b'\xc3\xbcber', b'"x,y"'), 'only that cell is other'); v('change', add=[{'id': 4, 'name': 'new', 'price': 9}], remove=[0]); v('save'); d = get(f); ok(b'"a, ' not in d and b'new' in d and d.startswith(b'id,name,price\r\n2,"x,y",2.00\r\n003,,3\r\n'), 'a row more, a row less', d)
    v('undo'); same(v('state')['rows'], 3, 'undo'); v('column', add='note'); v('change', cells=[{'row': 0, 'column': 'note', 'value': 'N'}]); v('column', drop='price'); v('column', rename='name', to='title'); c = v('check'); ok(not c['wrong'], 'check', c); v('save'); ok(get(f).startswith(b'id,title,note\r\n'), 'columns', get(f)); v.no_('change', cells=[{'row': 99, 'column': 'id', 'value': 1}]); v.no_('change', cells=[{'row': 0, 'column': 'zzz', 'value': 1}]); v.close()
    for t, sep, n in ((b'a;b\n1;2\n', ';', 2), (b'a\tb\n1\t2\n', '\t', 2), (b'a|b|c\n1|2|3\n', '|', 3)):
        v = p.open(put('data/s.csv', t)); ok(isinstance(v, View) and v.state['separator'] == sep and len(v.state['columns']) == n, f'separator {sep!r}', v if isinstance(v, tuple) else v.state); v.close() if isinstance(v, View) else 0
    v = p.open(put('data/latin.csv', 'näme,x\nß,1\n'.encode('cp1252')), change=True, **{'as': 'windows-1252'}); same(v.state['columns'][0]['name'], 'näme', 'as'); v('change', cells=[{'row': 0, 'column': 'x', 'value': 2}]); v('save'); same(get(v.path), 'näme,x\nß,2\n'.encode('cp1252'), 'saved in its encoding'); v.close()
    v = p.open(put('data/nohead.csv', '1,2\n3,4\n'), header=False); same(v.state['rows'], 2, 'no header'); v.close()
    # JSON
    raw = b'[\n  {"id": 1, "n": "a", "x": {"k": [1,2]}},\n  {"id": 2,   "n": null, "x": 1.50},\n  {"id": 3}\n]\n'; f = put('data/a.json', raw); v = p.open(f, change=True); ok(isinstance(v, View) and v.kind == 'data' and v.state['rows'] == 3, 'json', v if isinstance(v, tuple) else v.state)
    v('change', cells=[{'row': 1, 'column': 'id', 'value': 22}]); v('save'); same(get(f), raw.replace(b'"id": 2,', b'"id": 22,'), 'json keeps its form'); v('change', add=[{'id': 4, 'n': 'z'}], remove=[2]); v('save'); same([x['id'] for x in json.loads(get(f))], [1, 22, 4], 'json rows'); v.close()
    f = put('data/a.jsonl', b'{"a":1}\n{"a":2,"b":"x"}\n'); v = p.open(f, change=True); v('change', cells=[{'row': 0, 'column': 'b', 'value': 'new'}]); v('save'); same([json.loads(x) for x in get(f).splitlines()], [{'a': 1, 'b': 'new'}, {'a': 2, 'b': 'x'}], 'jsonl'); v.close()
    v = p.open(put('data/conf.json', b'{"name": "x", "list": [1, 2]}')); ok(isinstance(v, View), 'json that is no table opens', v); v.close() if isinstance(v, View) else 0
    # Excel
    raw = xlsx_of([['id', 'name', 'sum', 'on'], [1, 'a &amp; b', ('A2*2', 2), True], [2, 'c', ('A3*2', 4), False]]); f = put('data/a.xlsx', raw); v = p.open(f, change=True)
    if ok(isinstance(v, View) and v.kind == 'data', 'xlsx', v):
        same((v.state['sheets'] if not isinstance(v.state['sheets'][0], dict) else [x['name'] for x in v.state['sheets']], v.state['rows']), (['One', 'Two'], 2), 'sheets'); r = v('rows', at=0, count=5)['rows']; ok(r[0][1] == 'a & b', 'xlsx rows', r); v('change', cells=[{'row': 1, 'column': 'name', 'value': 'c < d'}, {'row': 0, 'column': 'id', 'value': 11}]); v('save'); z = zipfile.ZipFile(f); s = z.read('xl/worksheets/sheet1.xml').decode(); same(z.testzip(), None, 'zip'); ok('c &lt; d' in s and '<v>11</v>' in s and 'A3*2' in s and z.read('odd/kept.bin') == b'keep me', 'xlsx saved', s); v.close()
        v = p.open(f, sheet='Two'); same((v.state['rows'], v.state['columns'][0]['name']), (1, 'x'), 'the other sheet'); v.close(); v = p.open(f, sheet=2); same(v.state['rows'], 1, 'by number'); v.close(); ok(not isinstance(p.open(f, sheet='None'), View), 'no such sheet')
    # large
    f = os.path.join(DIR, 'data/large.csv')
    with open(f, 'w') as h:
        h.write('id,name,value\n')
        for k in range(20):
            h.write(''.join(f'{k * 50000 + i},name {i % 977},{i * 0.25}\n' for i in range(50000)))
    v = p.open(f, change=True); say(f'   {os.path.getsize(f) >> 20} MB of CSV, a million rows: opened in {p.ms:.0f} ms'); ok(p.ms < 8000 * SLOW, f'took {p.ms}'); same(v.state['rows'], 1000000, 'rows'); a = v('rows', at=999999, count=1); ok(str(a['rows'][0][1]) == 'name 172', 'the last', a); ok(p.ms < 300 * SLOW, f'rows took {p.ms}'); v('change', cells=[{'row': 500000, 'column': 'name', 'value': 'changed'}]); say(f'   one cell changed in {p.ms:.0f} ms'); v('save'); say(f'   saved in {p.ms:.0f} ms'); same(open(f).read().count('changed'), 1, 'saved large'); v.close(); os.unlink(f)
    for name, d in (('q.csv', b'a,b\n"' + b'x' * 100000), ('nul.csv', b'a\0b\n1\0'), ('wide.csv', b','.join(b'c%d' % k for k in range(5000)) + b'\n' + b','.join([b'1'] * 5000)), ('empty.csv', b''), ('one.csv', b'a'), ('deep.json', b'[' * 100000), ('objs.json', b'[' + b'{"a":' * 50000), ('dup.json', b'[{"a":1,"a":2}]'), ('cut.xlsx', raw[:900]), ('bad.parquet', b'PAR1' + b'\0' * 100 + b'PAR1'), ('uneven.csv', b'a,b\n1\n1,2,3,4\n'), ('same.csv', b'a,a\n1,2\n')):
        v = p.open(put('data/' + name, d), kind='data', change=True); ok(p.ms < 4000 * SLOW, f'{name} took {p.ms}')
        if isinstance(v, View):
            v('rows', at=0, count=10); v.close()
    left = p.ask({'do': 'list'}); same(left, (0, []), 'nothing is open')
    ok(not [x for _, d, _ in os.walk(os.path.join(DIR, 'own/cache')) for x in d if len(x) == 16], 'no private folder is left', os.listdir(os.path.join(DIR, 'own/cache')))


# ================================================================ pictures, sound, film

def png_of(w, h, px, depth=8, kind=2):
    """px(x, y) -> a tuple"""
    raw = b''.join(b'\0' + b''.join(struct.pack('>' + ('H' if depth == 16 else 'B') * len(px(0, 0)), *px(x, y)) for x in range(w)) for y in range(h)); ch = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d))
    return b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', w, h, depth, kind, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw)) + ch(b'IEND', b'')


def png_px(d):
    """(w, h, rows of tuples) of an 8 bit PNG; every filter"""
    at, z, w = 8, b'', 0
    while at < len(d):
        n, t = struct.unpack('>I4s', d[at:at + 8])
        if t == b'IHDR': w, h, depth, kind = struct.unpack('>IIBB', d[at + 8:at + 18])
        if t == b'IDAT': z += d[at + 8:at + 8 + n]
        if t == b'PLTE': pal = d[at + 8:at + 8 + n]
        at += 12 + n
    c = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}[kind]; raw = zlib.decompress(z)
    assert depth in (8, 16), depth
    b = c * depth // 8; s = w * b; up = bytes(s); out = []
    for y in range(h):
        f, line = raw[y * (s + 1)], bytearray(raw[y * (s + 1) + 1:(y + 1) * (s + 1)])
        for i in range(s):
            l = line[i - b] if i >= b else 0; u = up[i]; q = up[i - b] if i >= b else 0
            if f == 1: g = l
            elif f == 2: g = u
            elif f == 3: g = (l + u) >> 1
            elif f == 4: e = l + u - q; g = min((abs(e - l), 0, l), (abs(e - u), 1, u), (abs(e - q), 2, q))[2]
            else: g = 0
            line[i] = (line[i] + g) & 255
        up = bytes(line); n = [struct.unpack('>H', up[k:k + 2])[0] >> 8 for k in range(0, s, 2)] if depth == 16 else up
        out.append([tuple(pal[3 * n[x]:3 * n[x] + 3]) if kind == 3 else tuple(n[x * c:x * c + c]) for x in range(w)])
    return w, h, out


def shown(p, v, **o):
    """the bytes that a browser would get"""
    a = v('show', **o); out = b''
    while a and len(out) < a['size']:
        b = v('bytes', at=len(out), length=1 << 20)
        if not b.get('data'):
            break
        out += base64.b64decode(b['data'])
    return out


def wav_of(rate, ch, samples, bits=16):
    d = b''.join(struct.pack('<h', int(s)) for s in samples); return b'RIFF' + struct.pack('<I', 36 + len(d)) + b'WAVEfmt ' + struct.pack('<IHHIIHH', 16, 1, ch, rate, rate * ch * 2, ch * 2, bits) + b'data' + struct.pack('<I', len(d)) + d


def wav_in(d):
    at = 12
    while at + 8 <= len(d):
        t, n = struct.unpack('<4sI', d[at:at + 8])
        if t == b'fmt ': f, ch, rate, _, _, bits = struct.unpack('<HHIIHH', d[at + 8:at + 24])
        if t == b'data':
            raw = d[at + 8:at + 8 + n]
            if bits == 16: s = struct.unpack(f'<{len(raw) // 2}h', raw[:len(raw) // 2 * 2])
            elif bits == 24: s = [int.from_bytes(raw[k:k + 3], 'little', signed=True) >> 8 for k in range(0, len(raw) - 2, 3)]
            elif bits == 32 and f != 3: s = [x >> 16 for x in struct.unpack(f'<{len(raw) // 4}i', raw)]
            elif bits == 32: s = [int(x * 32767) for x in struct.unpack(f'<{len(raw) // 4}f', raw)]
            else: s = [(b - 128) << 8 for b in raw]
            return rate, ch, s
        at += 8 + n + (n & 1)


def media(p):
    # a picture whose bytes could be letters: its first bytes say what it is
    v = p.open(put('letters.qoi', b'qoif' + struct.pack('>IIBB', 640, 480, 3, 0) + b'U' * (640 * 480) + b'\0' * 7 + b'\1'))
    ok(isinstance(v, View) and v.kind == 'media' and v.state['w'] == 640, 'a picture in qoi was taken for a text', v)
    if isinstance(v, View):
        v.close()
    px = lambda x, y: (x * 7 % 256, y * 11 % 256, (x * y) % 256); raw = png_of(40, 30, px); f = put('media/a.png', raw); v = p.open(f, change=True); want = [[px(x, y) for x in range(40)] for y in range(30)]
    if not ok(isinstance(v, View) and v.kind == 'media', 'open png', v):
        return
    s = v.state; same((s['kind'], s['w'], s['h'], s['type']), ('picture', 40, 30, 'image/png'), 'state'); same(shown(p, v), raw, 'shown as it is')
    def now():
        w, h, r = png_px(shown(p, v)); return [[q[:3] if len(q) > 2 else (q[0],) * 3 for q in row] for row in r]
    def step(do, f, **o):
        nonlocal want
        v(do, **o); want = f(want); same(now(), want, do)
    step('crop', lambda a: [r[5:25] for r in a[3:23]], left=5, top=3, width=20, height=20); step('turn', lambda a: [list(r) for r in zip(*a)][::-1], degrees=90); step('flip', lambda a: [r[::-1] for r in a], way='h'); step('flip', lambda a: a[::-1], way='v'); step('invert', lambda a: [[tuple(255 - c for c in q) for q in r] for r in a]); step('turn', lambda a: [r[::-1] for r in a[::-1]], degrees=180); v('grey'); ok(all(q[0] == q[1] == q[2] for r in now() for q in r), 'grey'); v('undo'); same(now(), want, 'undo grey')
    v('resize', width=10, height=10); same((v('state')['w'], v('state')['h']), (10, 10), 'resize'); v('undo')
    for do, o in (('light', {'by': 20}), ('contrast', {'by': 20}), ('colours', {'by': -50}), ('sharpen', {'by': 50}), ('blur', {'by': 2}), ('box', dict(x=2, y=2, width=5, height=5, colour=[255, 0, 0], thick=0)), ('line', dict(x1=0, y1=0, x2=19, y2=19, colour=[0, 255, 0], thick=2)), ('ellipse', dict(x=10, y=10, across=8, down=4, colour=[0, 0, 255], thick=1)), ('letters', dict(x=1, y=1, text='Ab1', colour=[0, 0, 0], size=8)), ('turn', {'degrees': 30, 'whole': True})):
        b = now(); v(do, **o); ok(now() != b, do + ' changes something')
        if do == 'box': same(now()[3][3], (255, 0, 0), 'a filled box')
    while v('state')['undo']: v('undo')
    same(now(), [[px(x, y) for x in range(40)] for y in range(30)], 'all undone'); base = now()
    for end in ('png', 'webp', 'tiff', 'bmp', 'ppm', 'pam', 'ff', 'qoi', 'tga', 'gif', 'jpg'):                       # written and read again
        g = os.path.join(DIR, 'media/out.' + end); v2 = p.open(f, change=True); rc, a = v2.ask('save', path=g, loss=True, quality=95)
        if ok(rc == 0, 'save ' + end, a):
            w = p.open(g)
            if ok(isinstance(w, View) and w.kind == 'media', 'open ' + end, w):
                r = [[q[:3] for q in row] for row in png_px(shown(p, w) if w.state['type'] == 'image/png' else base64.b64decode(w('frame', at_ms=0)['data']))[2]] if end != 'jpg' else None
                if end not in ('gif', 'jpg'): same(r == base, True, end + ' has the same points')
                w.close()
            c = other('convert', g, '-depth', '8', 'rgb:-') if end not in ('ff', 'pam') else None
            if c is not None:
                flat = bytes(x for r in base for q in r for x in q); d = sum(abs(a - b) for a, b in zip(c, flat)) / len(flat) if len(c) == len(flat) else 999; ok(d <= (0 if end not in ('gif', 'jpg') else 12), f'convert reads {end}: {d}', c[:200] if d == 999 else '')
        v2.close()
    v('tags', set={'title': 'Ein ü'}); v('save'); same(v('notes')['tags'].get('title'), 'Ein ü', 'tags'); ok(b'Ein' in get(f), 'tags are in the file'); v('strip'); v('save'); ok(b'Ein' not in get(f), 'stripped'); v.close()
    v = p.open(put('media/deep.png', png_of(20, 10, lambda x, y: (x * 3000, y * 6000, 65535 - x * y), 16)), change=True); v('flip', way='h'); same([q[:3] for q in png_px(shown(p, v))[2][1]], [((19 - x) * 3000 >> 8, 6000 >> 8, (65535 - (19 - x)) >> 8) for x in range(20)], '16 bits'); v.close()
    # what convert writes
    for end, opt in (('jpg', []), ('jpg', ['-interlace', 'JPEG']), ('gif', []), ('tiff', ['-compress', 'lzw']), ('tiff', ['-compress', 'zip']), ('bmp', []), ('tga', []), ('pcx', []), ('sgi', []), ('ras', []), ('ico', []), ('hdr', []), ('pfm', []), ('webp', ['-define', 'webp:lossless=true'])):
        g = os.path.join(DIR, f'media/c{len(opt)}.{end}'); src = put('media/src.png', raw)
        if other('convert', src, *opt, g) is None: break
        if not os.path.exists(g): continue
        w = p.open(g)
        if ok(isinstance(w, View) and w.kind == 'media' and (w.state['w'], w.state['h']) == (40, 30), f'convert wrote {end} {opt}', w if isinstance(w, tuple) else w.state):
            c = other('convert', g, *(['-set', 'colorspace', 'RGB', '-colorspace', 'sRGB'] if end in ('hdr', 'pfm') else []), '-depth', '8', 'rgb:-'); fr = w('frame', at_ms=0); fd = base64.b64decode(fr['data']) if fr else b''
            if fd[:4] == b'\x89PNG': r = bytes(x for row in png_px(fd)[2] for q in row for x in (q if len(q) >= 3 else (q[0],) * 3)[:3]); d = sum(abs(a - b) for a, b in zip(c, r)) / len(r) if len(c) == len(r) else 999; ok(d < (2.0 if end in ('jpg', 'hdr', 'pfm') else 0.01), f'{end} {opt}: the same points as convert: {d}')
            w.close()
    # sound
    n = 44100; tone = [int(12000 * math.sin(2 * math.pi * 440 * k / 44100)) if c == 0 else int(8000 * math.sin(2 * math.pi * 1000 * k / 44100)) for k in range(n) for c in (0, 1)]; raw = wav_of(44100, 2, tone); f = put('media/a.wav', raw); v = p.open(f, change=True); s = v.state; same((s['kind'], s['rate'], s['channels'], s['ms']), ('sound', 44100, 2, 1000), 'wav'); a = v('wave', columns=10); ok(len(a['peaks']) == 10 and 11000 < a['peaks'][5][1] <= 12000, 'wave', a)
    v('keep', **{'from': 0.25, 'to': 0.75}); r = wav_in(shown(p, v)); same((r[0], r[1], list(r[2])), (44100, 2, tone[22050:66150]), 'keep'); v('cut', **{'from': 0.1, 'to': 0.2}); same(v('state')['ms'], 400, 'cut'); v('backwards'); v('undo'); v('undo'); v('undo')
    v('gain', by=6); g = wav_in(shown(p, v))[2]; ok(abs(max(g) / 12000 - 10 ** .3) < .01, 'gain', max(g)); v('undo'); v('mono'); same(v('state')['channels'], 1, 'mono'); v('undo'); v('fade', **{'in': .2, 'out': .2}); g = wav_in(shown(p, v))[2]; ok(max(g[:200]) < 300 and max(g[40000:44000]) > 11000, 'fade'); v('undo'); v('rate', to=22050); g = wav_in(shown(p, v)); ok(g[0] == 22050 and abs(len(g[2]) - 44100) < 50, 'rate', g[0], len(g[2])); v('undo'); v('speed', by=2); ok(abs(v('state')['ms'] - 500) < 30, 'speed', v('state')); v('undo'); v('level', to=-20); v('undo')
    ff = os.environ.get('FFMPEG') or shutil.which('ffmpeg')
    def rms(a, b, lag=3000):                  # how far apart, at the best shift
        a, b = a[2000:22000:2], b[2000 - lag // 2 * 0:]; best = 1e9; step = 1
        for at in range(0, lag * 2, 2):
            c = b[at:at + 2 * len(a):2]
            if len(c) < len(a): break
            e = sum((x - y) ** 2 for x, y in zip(a[::97], c[::97]))
            if e < best: best, bat = e, at
        c = b[bat:bat + 2 * len(a):2]; return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, c)) / len(a))
    for end in ('wav', 'flac', 'aiff', 'au', 'caf', 'mp3'):
        g = os.path.join(DIR, 'media/s.' + end); w = p.open(f, change=True); rc, a = w.ask('save', path=g)
        if ok(rc == 0, 'save ' + end, a):
            u = p.open(g)
            if ok(isinstance(u, View) and u.state['kind'] == 'sound' and u.state['rate'] == 44100, 'open ' + end, u):
                r = wav_in(shown(p, u))
                if r and end != 'mp3': same(list(r[2]) == tone, True, end + ': the same samples')
                elif r: e = rms(tone, r[2]); ok(e < 200, f'mp3 is near: {e}')
                u.close()
            if ff:
                d = other(ff, '-v', 'error', '-i', g, '-f', 's16le', '-ac', '2', '-ar', '44100', '-'); d = struct.unpack(f'<{len(d) // 2}h', d[:len(d) // 2 * 2]); ok(end == 'mp3' and rms(tone, d) < 200 or list(d) == tone, f'ffmpeg reads {end}', len(d), rms(tone, d) if len(d) > 60000 else '')
        w.close()
    v.close()
    # a film of our own
    gif = os.path.join(DIR, 'media/f.gif')
    if other('convert', '-delay', '10', *[f'xc:rgb({k * 25},0,0)[32x24!]' for k in range(10)], gif) is not None and os.path.exists(gif):
        v = p.open(gif, change=True)
        if ok(isinstance(v, View) and v.state['kind'] == 'film' and v.state['frames'] == 10, 'gif', v if isinstance(v, tuple) else v.state):
            for end in ('mov', 'avi', 'y4m', 'apng', 'png', 'webp', 'tiff', 'gif'):
                g = os.path.join(DIR, 'media/film.' + end); w = p.open(gif, change=True); rc, a = w.ask('save', path=g, loss=True)
                if ok(rc == 0 or end == 'png', 'film as ' + end, a) and rc == 0:
                    u = p.open(g); ok(isinstance(u, View) and (u.state.get('frames') or 1) == (10 if end != 'png' else u.state.get('frames') or 1), 'open film ' + end, u if isinstance(u, tuple) else u.state)
                    if isinstance(u, View): fr = u('frame', at_ms=500); u.close()
                    if ff and end not in ('tiff', 'webp', 'png'):
                        d = other(ff, '-v', 'error', '-i', g, '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-'); ok(len(d) == 10 * 32 * 24 * 3 and abs(d[32 * 24 * 3 * 5 + 3 * 100] - 125) < 12, f'ffmpeg reads the film as {end}', len(d), d[:120])
                w.close()
            v('part', **{'from': .2, 'to': .6}); same(v('state')['frames'], 4, 'part'); v('speed', by=2); v('backwards'); v('turn', degrees=90); same(v('state')['w'], 24, 'turned film'); v.close()
    for name, d in (('bomb.png', png_of(1, 1, lambda x, y: (0, 0, 0)).replace(struct.pack('>II', 1, 1), struct.pack('>II', 60000, 60000), 1)), ('cut.png', raw[:300]), ('zero.wav', wav_of(0, 0, [])), ('cut.wav', raw[:60]), ('gif', b'GIF89a' + b'\xff' * 60), ('jpg', b'\xff\xd8\xff\xe0' + b'\0' * 50), ('mp4', struct.pack('>I4s', 1 << 31, b'ftyp') + b'isom' * 10), ('mkv', b'\x1a\x45\xdf\xa3' + b'\xff' * 100)):
        v = p.open(put('media/bad_' + name, d), kind='media'); ok(p.ms < 1000 * SLOW, f'{name} took {p.ms}')
        if isinstance(v, View): v.ask('show'); v.ask('frame', at_ms=0); v.close()


# ---- files that are damaged, or that somebody has made to do harm

QUESTIONS = {
    'markdown': [dict(do='state'), dict(do='html'), dict(do='text'), dict(do='show', width=60), dict(do='outline')],
    'hex': [dict(do='state'), dict(do='show', at=0, length=600), dict(do='sum'), dict(do='entropy'), dict(do='find', pattern='00 ??', at=0)],
    'text': [dict(do='state'), dict(do='lines', line=1, count=200), dict(do='show', line=1, count=50), dict(do='find', find='e'), dict(do='find', find='[a-c]+', regex=True)],
    'docx': [dict(do='state'), dict(do='tree'), dict(do='html'), dict(do='text'), dict(do='show', width=70), dict(do='styles')],
    'pdf': [dict(do='state'), dict(do='page', page=1), dict(do='page', page=2), dict(do='text'), dict(do='outline'), dict(do='fields'), dict(do='find', find='e')],
    'data': [dict(do='state'), dict(do='rows', at=0, count=100), dict(do='check'), dict(do='change', add=[{}]), dict(do='undo')],
    'media': [dict(do='state'), dict(do='notes'), dict(do='cover'), dict(do='show'), dict(do='bytes', at=0, length=5000), dict(do='frame', at_ms=0, width=50), dict(do='frame', at_ms=300), dict(do='wave', columns=50),
              dict(do='flip', way='h'), dict(do='mono'), dict(do='show')],
}
SAVES = {'markdown': 'md', 'text': 'txt', 'docx': 'docx', 'pdf': 'pdf'}


def samples(p):
    """name, bytes: small files of every kind that is read"""
    out = [('a.md', '# T\n\n| a | b |\n|---|--:|\n| 1 | $x^2$ |\n\n- [ ] x\n  1. y\n\n```c\nint a;\n```\n> *q* **b** [l](http://a.b) ![i](p.png)\n\n[^1]: n\n'.encode() * 3),
           ('a.txt', 'zeile eins\r\nzwei ä\n\tdrei\n'.encode() * 40), ('u16.txt', 'text é 漢\n'.encode('utf-16') * 1),
           ('a.docx', docx_of(wp(t='one') + '<w:tbl><w:tr><w:tc>' + wp(t='cell') + '</w:tc></w:tr></w:tbl>' + wp(t='two', pr='<w:jc w:val="center"/>'))),
           ('a.pdf', pdf_of(['BT /F1 12 Tf 72 700 Td (Hello there) Tj ET 10 10 50 50 re f', 'BT /F1 9 Tf 72 700 Td (Second page) Tj ET'])),
           ('raw.pdf', pdf_of(['BT /F1 12 Tf 72 700 Td (Hello) Tj ET 0 0 m 10 90 200 5 30 30 c S'], packed=False)),
           ('a.csv', b'id,name,x\n' + b''.join(b'%d,"n ""%d""",%d.5\n' % (k, k, k) for k in range(60))), ('a.json', json.dumps([{'id': k, 'n': 'a', 'x': {'k': [k]}} for k in range(30)], indent=1).encode()),
           ('a.jsonl', b''.join(b'{"id":%d,"n":"q\\u00e9"}\n' % k for k in range(40))), ('a.xlsx', xlsx_of([['id', 'n'], [1, 'a'], [2, 'b']]))]
    png = png_of(24, 18, lambda x, y: (x * 9, y * 9, (x * y) & 255)); out += [('a.png', png), ('a.wav', wav_of(8000, 2, [9000 * math.sin(k / 9) for k in range(3000)]))]
    a, b = put('damage/src.png', png), put('damage/src.wav', out[-1][1])
    for end in ('jpg', 'webp', 'gif', 'tiff', 'bmp', 'ppm', 'pam', 'ff', 'qoi', 'tga', 'flac', 'mp3', 'aiff', 'au', 'caf'):
        v = p.open(b if end in ('flac', 'mp3', 'aiff', 'au', 'caf') else a, change=True); g = os.path.join(DIR, 'damage/src.' + end); os.path.exists(g) and os.remove(g)
        if isinstance(v, View):
            if v.ask('save', path=g)[0] == 0: out.append(('a.' + end, open(g, 'rb').read()))
            v.ask('undo'); p.ask({'do': 'close', 'view': v.no, 'drop': True})
    w, h = 16, 12; out.append(('a.y4m', b'YUV4MPEG2 W16 H12 F10:1 Ip A1:1 C420jpeg\n' + b''.join(b'FRAME\n' + bytes([30 * k % 255] * (w * h * 3 // 2)) for k in range(6))))
    f = put('damage/film.y4m', out[-1][1])
    for end in ('avi', 'mov', 'gif', 'webp', 'tiff', 'png'):
        v = p.open(f, change=True); g = os.path.join(DIR, 'damage/film.' + end); os.path.exists(g) and os.remove(g)
        if isinstance(v, View):
            if v.ask('save', path=g)[0] == 0: out.append(('film.' + end, open(g, 'rb').read()))
            p.ask({'do': 'close', 'view': v.no, 'drop': True})
    more = os.environ.get('SAMPLES')
    if more:
        for n in sorted(os.listdir(more)):
            if os.path.isfile(os.path.join(more, n)): out.append((n, open(os.path.join(more, n), 'rb').read()))
    return out


def hurt(d, r):
    """one way to damage it"""
    d = bytearray(d); how = r.randrange(6); n = len(d)
    if how == 0: return bytes(d[:r.randrange(n)])
    if how == 1:
        for _ in range(r.choice((1, 3, 30))): d[r.randrange(n)] = r.randrange(256)
    elif how == 2:
        for _ in range(r.choice((1, 4))): i = r.randrange(n); d[i:i + 4] = r.choice((b'\xff\xff\xff\xff', b'\0\0\0\0', b'\x7f\xff\xff\xff', b'\0\0\0\x80', b'\x01\0\0\0'))
    elif how == 3: i, k = r.randrange(n), r.randrange(1, 40); del d[i:i + k]
    elif how == 4: i, k = r.randrange(n), r.randrange(1, 200); d[i:i] = d[i:i + k] * r.choice((1, 5))
    else:
        i, k = r.randrange(n), r.randrange(n); m = r.randrange(1, 60); d[i:i + m] = d[k:k + m]
    return bytes(d)


def rezip(d, r):
    """a .docx or .xlsx whose parts are damaged, in a ZIP that is whole"""
    z = zipfile.ZipFile(io.BytesIO(d)); o = io.BytesIO(); names = z.namelist(); hit = r.choice(names)
    with zipfile.ZipFile(o, 'w', zipfile.ZIP_DEFLATED) as w:
        for n in names: w.writestr(n, hurt(z.read(n), r) if n == hit else z.read(n))
    return o.getvalue()


def damage(p, only=None):
    """every kind of file, damaged in many ways: nothing may crash, hang or take much memory. ROUNDS: how often each one, SEED: which ones"""
    r = random.Random(int(os.environ.get('SEED', '1'))); rounds = int(os.environ.get('ROUNDS', '25')); worst = (0, ''); n = opened = 0; most = 0
    for name, d in samples(p):
        end = name.rsplit('.', 1)[-1]
        if only and not only(end): continue
        for k in range(rounds + 1):
            x = d if not k else rezip(d, r) if end in ('docx', 'xlsx') and k % 4 else hurt(d, r); f = put('damage/x_' + name, x); n += 1
            try:
                for kind in (None, 'hex' if k % 8 == 1 else 'text' if k % 8 == 5 else None):
                    v = p.open(f, change=True, **({'kind': kind} if kind else {})); worst = max(worst, (p.ms, f'open {name} {k}'))
                    if not isinstance(v, View):
                        if not k: ok(False, 'a whole sample does not open', name, v)
                        break
                    opened += 1
                    for q in QUESTIONS[v.kind]: p.ask({'do': 'ask', 'view': v.no, 'ask': q}); worst = max(worst, (p.ms, f"{q['do']} {name} {k}"))
                    if v.kind in SAVES: v.ask('save', path=os.path.join(DIR, 'damage/out.' + SAVES[v.kind]), replace=True)
                    p.ask({'do': 'close', 'view': v.no, 'drop': True})
                    if not k: break
            except Gone as e:
                g = put(f'crash/{k}_{name}', x); ok(False, 'the program ended', g, e); p.log.close(); p = Prog()
            if p.ms > 3000 * SLOW: put(f'slow/{k}_{name}', x)
        most = max(most, p.raw('=')[1]['kb'])
    ok(worst[0] < 3000 * SLOW, 'one question took', worst); ok(most < 1500000 or SLOW > 1, 'memory in kB', most); ok(p.ask({'do': 'list'}) == (0, []), 'all are closed', p.ask({'do': 'list'}))
    say(f'   {n} files, {opened} opened; the slowest: {worst[1]}, {worst[0]:.0f} ms; {most // 1024} MB')
    return p


PICTURES = ('png', 'jpg', 'webp', 'gif', 'tiff', 'bmp', 'ppm', 'pam', 'ff', 'qoi', 'tga')
SOUNDS = ('flac', 'mp3', 'aiff', 'au', 'caf', 'wav')
def damage_notes(p): return damage(p, lambda e: e in ('md', 'txt', 'docx', 'pdf'))
def damage_tables(p): return damage(p, lambda e: e in ('csv', 'json', 'jsonl', 'xlsx', 'parquet'))
def damage_pictures(p): return damage(p, lambda e: e in PICTURES)
def damage_sounds(p): return damage(p, lambda e: e not in PICTURES + ('md', 'txt', 'docx', 'pdf', 'csv', 'json', 'jsonl', 'xlsx', 'parquet'))


def search(p):
    """patterns (viewers/regex): the same hits as Python's re finds, the time that never explodes, many threads, odd questions"""
    import re
    R = random.Random(int(os.environ.get('SEED', '5'))); end = time.time() + 12; n = hits = 0

    def atom(d):
        r = R.random()
        if d and r < .3:
            x = 'abcé'[R.randrange(4)] + cat(d - 1); return ('(%s)' if r < .15 else '(?:%s)') % (x + '|' + cat(d - 1) + R.choice('abc') if R.random() < .5 else x)
        return R.choice(['a', 'b', 'c', 'é', '€', '😀', '.', '[ab]', '[^a]', '[a-c]', r'\d', r'\w', r'\W', '[é-€]', r'[^b\s]', 'ß', 'K'])

    def cat(d):
        o = ''
        for _ in range(R.randint(1, 3)):
            if R.random() < .15: o += R.choice([r'\b', r'\B', '(?=a)', '(?!b)', '(?<=a)', '(?<!b)'])
            if rich and R.random() < .3: o += R.choice(['(?=ab|c.b)', '(?!b.*c)', '(?<=ab)', '(?<!c.)', r'(?=\w+ )', r'(\w)\%d', '(?>a+|ab)', 'a*+', '[ab]++', '(?:ab?){1,3}+'])
            o += atom(d)
            if R.random() < .4: o += R.choice(['*', '+', '?', '{2}', '{1,3}', '{0,2}', '{2,}', '{3,7}']) + ('?' if R.random() < .3 else '')
        return o
    while time.time() < end and bad < 20:
        rich = n % 3 == 2; pat = '|'.join(cat(2) for _ in range(R.choice([1, 1, 2]))); parts = pat.split('\\%d')
        for k in range(1, len(parts)): parts[0] += '\\%d' % len(re.findall(r'(?<!\\)\((?!\?)', parts[0])) + '(?:)' + parts[k]
        pat = parts[0]; pat = R.choice(['', '', '^']) + '(?:' + pat + ')' + R.choice(['', '', '$']); case = R.random() < .6
        text = '\n'.join(''.join(R.choice('aaaabbbbcc  1_éßS€😀ABK') for _ in range(R.choice([1, 5, 20, 40]))) for _ in range(R.randint(1, 4)))
        want, at = [], 0; rx = re.compile(pat, 0 if case else re.I)
        for no, line in enumerate(text.split('\n')):
            pos, last = 0, -1
            while pos <= len(line):
                m = rx.search(line, pos)
                if not m: break
                if m.end() == m.start() == last: pos = last + 1; continue
                want.append([no + 1, at + len(line[:m.start()].encode()), len(m.group().encode())]); last = m.end(); pos = m.end() + (m.end() == m.start())
            at += len(line.encode()) + 1
        rc, a = p.ask({'do': 'find', 'pattern': pat, 'case': case, 'on': text, 'per_line': False}, '/'); n += 1; hits += len(want)
        ok(rc == 0 and [[h['line'], h['at'], h['n']] for h in a['hits']] == want, 'as Python', pat, case, text, want, a)
    for pat, text in ((r'(a+)+$', 'a' * 50000 + 'b'), (r'(a|aa)+c', 'a' * 50000), ('(x+x+)+y', 'x' * 20000), ('a?' * 200 + 'a' * 200, 'a' * 200), ('(.*)(.*)(.*)(.*)(.*)z', 'y' * 20000)):
        rc, a = p.ask({'do': 'find', 'pattern': pat, 'on': text}, '/'); ok(rc == 0 and p.ms < 1500 * SLOW, 'no explosion', pat[:30], p.ms, a)
    for pat, text in ((r'(a*)*\1b', 'a' * 30000), (r'(.*)(.*)\2\1x', 'ab' * 5000), (r'(?>a*)*(?=(a+)+$)b', 'a' * 20000), (r'(\w+)\s+\1\b.*z', 'word words ' * 3000)):
        rc, a = p.ask({'do': 'find', 'pattern': pat, 'on': text}, '/'); ok(p.ms < 3000 * SLOW, 'counted steps', pat, p.ms, rc, a)
    f = put('search/a.log', ''.join('line %d %s\n' % (k, 'needle %d' % k if k % 50 == 7 else 'hay ' * 9) for k in range(60000)).encode())
    rc, a = p.ask({'do': 'count', 'pattern': r'needle \d+$', 'path': f}, '/'); ok(rc == 0 and a['hits'] == 1200, 'a file', a)
    q = [json.dumps({'do': d, 'pattern': x, 'path': f, 'most': 50, 'threads': t}) for d in ('find', 'count') for x in (r'needle \d+', 'e.*5', ['hay', 'needle 7'], '(?i)LINE 5') for t in (0, 1)]
    rc, a = p.raw('&8' + '\t'.join('/' + x for x in q)); ok(rc == 0 and a == {'ok': 160, 'no': 0}, 'eight threads', a)
    V = [None, True, False, 0, -1, 7, 1 << 62, '', 'x', '(', 'é', [], ['a', 'b'], {}, {'path': 'zz', 'at': 5, 'line': 1}, 'a{1000}{1000}', r'\p{Nope}', '[z-a]', '\x00']
    K = 'do pattern case word regex ascii dotall spaced across hex encoding on text with path archive disk table tables columns in name user version versions most bytes next binary per_line groups wide size threads program'.split()
    for _ in range(int(3000 / min(SLOW, 5))):
        o = {k: R.choice(V) for k in R.sample(K, R.randint(0, 5))}; o.setdefault('do', R.choice(['find', 'count', 'check', 'replace'])); o.setdefault('pattern', R.choice(['a', 'needle', '^x', ['a', 'b(c)']])); o.setdefault(R.choice(['path', 'archive', 'disk', 'table']), f); p.ask(o, '/')
    say(f'   {n} patterns, {hits} hits')


def threads(p):
    """many threads: in one view, in views of their own, and opening and closing while the others ask"""
    all_ = samples(p); q = []; J = json.dumps
    for name, d in all_:
        f = put('damage/t_' + name, d); v = p.open(f, change=True)
        if not ok(isinstance(v, View), 'opens', name, v): continue
        q += [J({'do': 'ask', 'view': v.no, 'ask': a}) for a in QUESTIONS[v.kind]]
    for k in range(0, len(q), 40):
        rc, a = p.raw('&12' + '\t'.join(q[k:k + 40])); ok(rc == 0 and a['ok'] > 0, 'twelve threads in the same views', a)
    n = 0
    for name, d in all_:
        f = os.path.join(DIR, 'damage/t_' + name); v = p.open(f); kind = v.kind if isinstance(v, View) else 'hex'
        if isinstance(v, View): v.close()
        line = [J({'do': 'open', 'path': f, 'change': True})] + [J({'do': 'ask', 'view': 9999999, 'ask': a}).replace('9999999', '$') for a in QUESTIONS[kind][:4]] + ['{"do":"list"}', '{"do":"close","view":$,"drop":true}']
        rc, a = p.raw('@8' + '\t'.join(line)); ok(rc == 0 and a['ok'] >= 8 * 3 * 4, 'eight threads with views of their own: ' + name, a); n += 1
    rc, a = p.ask({'do': 'list'}); ids = [x['view'] for x in a]; line = [J({'do': 'close', 'view': i, 'drop': True}) for i in ids]; rc, b = p.raw('&12' + '\t'.join(line[:60] + ['{"do":"list"}'])); ok(rc == 0, 'closed by twelve threads at once', b)
    for i in ids: p.ask({'do': 'close', 'view': i, 'drop': True})
    ok(p.ask({'do': 'list'}) == (0, []), 'nothing is open'); say(f'   {len(q)} questions, {n} kinds of files')


def leaks(p):
    """the memory after many views is the same as before"""
    for name, d in samples(p):
        f = put('damage/l_' + name, d); kb = []
        for k in range(3):
            for _ in range(15):
                v = p.open(f, change=True)
                if not isinstance(v, View): break
                for a in QUESTIONS[v.kind]: p.ask({'do': 'ask', 'view': v.no, 'ask': a})
                p.ask({'do': 'close', 'view': v.no, 'drop': True})
            kb.append(p.raw('=')[1]['kb'])
        ok(kb[2] - kb[1] < 3000 or SLOW > 1, 'memory grows with ' + name, kb)


# ---- LibreOffice and ffmpeg of the user, files in a .vcol, other programs. Needed: OFFICE and FFMPEG, whole paths of them; VCOL, the program vcol. What is not there is said and left out

def office(p):
    exe = os.environ.get('OFFICE') or shutil.which('soffice')
    rc, a = p.ask({'do': 'state'}, '?'); ok(rc == 0 and a['on'] is False, 'off as long as the user has not switched it on', a)
    d = put('office/brief.docx', docx_of(wp(t='Dear reader') + wp(t='second line'))); o = lambda n: os.path.join(DIR, 'office', n)
    rc, a = p.ask({'do': 'convert', 'path': d, 'out': o('no.odt')}, '?'); ok(rc != 0 and not os.path.exists(o('no.odt')), 'nothing is started while it is off', a)
    for bad_ in ('/bin/ls', o('none'), 'soffice', DIR): rc, a = p.ask({'do': 'on', 'path': bad_}, '?'); ok(rc != 0, 'no LibreOffice', bad_, a)
    if not exe: return say('   no LibreOffice here: OFFICE')
    rc, a = p.ask({'do': 'on', 'path': exe}, '?')
    if not ok(rc == 0 and a['on'] is True and a['version'], 'on', a): return
    say('  ', a['version'], f'{p.ms:.0f} ms'); q = Prog(); rc, a = q.ask({'do': 'state'}, '?'); ok(a['on'] is True, 'it stays on for this account', a); q.end()
    rc, a = p.ask({'do': 'kinds'}, '?'); ok(rc == 0 and 'odt' in a['text']['read'] and 'pdf' in a['text']['write'], 'kinds', a)
    for end in ('odt', 'doc', 'rtf', 'pdf', 'txt', 'html'):
        rc, a = p.ask({'do': 'convert', 'path': d, 'out': o('brief.' + end)}, '?'); ok(rc == 0 and os.path.getsize(o('brief.' + end)) > 20, 'docx to ' + end, rc, a)
    rc, a = p.ask({'do': 'convert', 'path': d, 'out': o('brief.odt')}, '?'); ok(rc != 0, 'a file that is there stays', a); rc, a = p.ask({'do': 'convert', 'path': d, 'out': o('brief.odt'), 'replace': True}, '?'); ok(rc == 0, 'replace', a)
    for end in ('odt', 'doc', 'rtf'):
        v = p.open(o('brief.' + end))
        if ok(isinstance(v, View) and v.kind == 'pdf', end + ' is shown', v if isinstance(v, tuple) else v.kind): ok('Dear reader' in v('text')['text'], 'its text', v('text')); v.close()
        rc, a = p.ask({'do': 'kind', 'path': o('brief.' + end)}); ok(rc == 0 and a['program'] == 'libreoffice' and a['on'], 'kind', a)
    x = put('office/t.xlsx', xlsx_of([['id', 'n'], [1, 'a'], [2, 'b']]))
    rc, a = p.ask({'do': 'convert', 'path': x, 'out': o('t.ods')}, '?'); ok(rc == 0, 'xlsx to ods', a); v = p.open(o('t.ods'))
    if ok(isinstance(v, View) and v.kind == 'data', 'an .ods is a table', v if isinstance(v, tuple) else v.kind): same(v('rows', at=0, count=9)['rows'], [[1, 'a'], [2, 'b']], 'its rows'); v.close()
    v = p.open(o('t.ods'), program='none'); ok(isinstance(v, tuple) or v.kind == 'hex', 'program none: nothing is started', v if isinstance(v, tuple) else v.kind)
    if isinstance(v, View): v.close()
    b = put('office/bad.odt', b'PK\x03\x04' + b'\0' * 400); rc, a = p.ask({'do': 'convert', 'path': b, 'out': o('bad.pdf')}, '?'); ok(not os.path.exists(o('bad.pdf')) or rc == 0, 'a damaged file', rc, a)
    t = time.time(); rc, a = p.ask({'do': 'convert', 'path': d, 'out': o('late.odt'), 'limit_s': 0}, '?'); ok(time.time() - t < 20 * SLOW, 'a limit', a)
    n = p.ask({'do': 'view', 'path': o('brief.odt')}, '?'); ok(n[0] == 0 and os.path.exists(n[1]['path']) and p.ask({'do': 'close', 'id': n[1]['id']}, '?')[0] == 0 and not os.path.exists(n[1]['path']), 'a private copy goes with close', n)
    J = json.dumps; rc, a = p.raw('?' + J({'do': 'state'})); r = [None] * 4; ps = [Prog() for _ in r]
    def one(k): r[k] = ps[k].ask({'do': 'convert', 'path': d, 'out': o(f'same{k}.pdf')}, '?')
    th = [threading.Thread(target=one, args=(k,)) for k in range(4)]; [t.start() for t in th]; [t.join() for t in th]; ok(all(x[0] == 0 for x in r), 'four at the same time', r); [q.end() for q in ps]
    rc, a = p.ask({'do': 'off'}, '?'); ok(rc == 0 and a['on'] is False, 'off', a); v = p.open(o('brief.odt')); ok(not (isinstance(v, View) and v.kind == 'pdf'), 'off is off')
    if isinstance(v, View): v.close()


def films(p):
    exe = os.environ.get('FFMPEG') or shutil.which('ffmpeg'); f = put('films/a.y4m', b'YUV4MPEG2 W64 H48 F10:1 Ip A1:1 C420jpeg\n' + b''.join(b'FRAME\n' + bytes([20 * k] * (64 * 48)) + bytes([128] * (64 * 48 // 2)) for k in range(12))); o = lambda n: os.path.join(DIR, 'films', n)
    s = put('films/a.wav', wav_of(44100, 2, [16000 * math.sin(k / 20) for k in range(2 * 52920)]))
    rc, a = p.ask({'do': 'state'}, '%'); ok(rc == 0 and a['on'] is False, 'off at first', a); rc, a = p.ask({'do': 'info', 'path': f}, '%'); ok(rc != 0, 'nothing is started', a)
    for bad_ in ('/bin/ls', 'ffmpeg', DIR): rc, a = p.ask({'do': 'on', 'path': bad_}, '%'); ok(rc != 0, 'no ffmpeg', a)
    if not exe: return say('   no ffmpeg here: FFMPEG')
    rc, a = p.ask({'do': 'on', 'path': exe}, '%')
    if not ok(rc == 0 and a['on'], 'on', a): return
    rc, a = p.ask({'do': 'codecs'}, '%'); have = {x['name'] for x in a['video'] + a['audio']} if rc == 0 else set(); ok({'mpeg4', 'flac'} <= have, 'codecs', len(have))
    rc, a = p.ask({'do': 'info', 'path': f}, '%'); ok(rc == 0 and a['streams'][0]['w'] == 64 and abs(a['ms'] - 1200) < 120, 'info', a)
    rc, a = p.ask({'do': 'wave', 'path': s, 'columns': 20}, '%'); ok(rc == 0 and len(a['peaks']) == 20 and max(x[1] for x in a['peaks']) > 15000, 'wave', a)
    rc, a = p.ask({'do': 'frame', 'path': f, 'at_ms': 500, 'width': 32}, '%'); ok(rc == 0 and open(a['path'], 'rb').read()[:4] == b'\x89PNG', 'frame', a); rc or p.ask({'do': 'close', 'id': a['id']}, '%')
    other(exe, '-v', 'error', '-y', '-i', f, '-i', s, '-shortest', '-c:v', 'mpeg4', '-c:a', 'aac', o('both.mp4'))
    for end, more in (('mp4', {'video': 'mpeg4'}), ('mkv', {'video': 'libx264'}), ('webm', {}), ('avi', {}), ('mkv', {'video': 'libx265', 'fps': 5}), ('gif', {'width': 32})):
        g = o(f'out{len(more)}.{end}'); 
        if more.get('video') and more['video'] not in have: continue
        rc, a = p.ask({'do': 'convert', 'path': o('both.mp4'), 'out': g, 'replace': True, **more}, '%')
        if ok(rc == 0 and os.path.getsize(g) > 100, f'to {end} {more}', rc, a): rc, a = p.ask({'do': 'info', 'path': g}, '%'); ok(rc == 0 and abs(a['ms'] - 1200) < 450, 'its length', a)
    for end in ('mp3', 'flac', 'ogg', 'm4a', 'opus'):
        rc, a = p.ask({'do': 'convert', 'path': s, 'out': o('s.' + end), 'from_ms': 200, 'length_ms': 500}, '%')
        if ok(rc == 0, 'sound to ' + end, rc, a): rc, a = p.ask({'do': 'info', 'path': o('s.' + end)}, '%'); ok(rc == 0 and abs(a['ms'] - 500) < 80, 'its length', a['ms'] if rc == 0 else a)
    for n, kind in (('both.mp4', 'film'), ('s.opus', 'sound'), ('s.m4a', 'sound')):
        v = p.open(o(n), change=True)
        if ok(isinstance(v, View) and v.kind == 'media' and v.state['kind'] == kind, n + ' opens', v if isinstance(v, tuple) else v.state): v('show'); v.ask('frame', at_ms=500); p.ask({'do': 'close', 'view': v.no, 'drop': True})
    for name, text in (('l.m3u8', '#EXTM3U\n#EXTINF:1,\nhttp://127.0.0.1:1/a.ts\n'), ('l.txt', "ffconcat version 1.0\nfile '/etc/passwd'\n"), ('l.sdp', 'v=0\nm=video 5004 RTP/AVP 96\n')):
        rc, a = p.ask({'do': 'info', 'path': put('films/' + name, text.encode())}, '%'); ok(rc != 0, 'a list is no film: ' + name, a)
    films_copied(p, exe, o, have)
    rc, a = p.ask({'do': 'off'}, '%'); ok(rc == 0 and not a['on'], 'off')


def films_copied(p, exe, o, have):
    """what is done without decoding, judged by ffmpeg: cut, mute, turn, tags of MP4, MOV, Matroska, WebM"""
    for end, codec, sound, extra in (('mp4', 'libx264', 'aac', ['-bf', '2', '-g', '10']), ('mov', 'mpeg4', 'aac', []), ('mkv', 'libx264', 'flac', ['-g', '10']), ('webm', 'libvpx-vp9', 'libopus', ['-g', '10']), ('mp4', 'libx265', 'aac', ['-g', '10', '-x265-params', 'log-level=none']), ('mkv', 'libaom-av1', 'libopus', ['-g', '10', '-cpu-used', '8'])):
        if codec not in have: continue
        g = o(f'in_{codec}.{end}'); other(exe, '-v', 'error', '-y', '-f', 'lavfi', '-i', 'testsrc=size=128x96:rate=20:duration=4', '-f', 'lavfi', '-i', 'sine=frequency=500:duration=4', '-pix_fmt', 'yuv420p', '-c:v', codec, *extra, '-c:a', sound, '-strict', '-2', g)
        count = lambda f, k: other(exe, '-v', 'error', '-i', f, '-map', f'0:{k}:0', '-f', 'framemd5', '-')
        frames = lambda f: [l.split(b',')[-1].strip() for l in count(f, 'v').splitlines() if l and l[0] != 35]
        seconds = lambda f: len(other(exe, '-v', 'error', '-i', f, '-map', '0:a:0', '-f', 's16le', '-ac', '1', '-ar', '8000', '-')) / 16000
        full = frames(g); same(len(full), 80, 'the sample itself')
        def do(name, step, save=end, **kw):
            v = p.open(g, change=True, program='none')
            if not ok(isinstance(v, View), f'opens {g}', v): return None
            out = o(f'{codec}_{name}.{save}'); v(step, **kw); r = v.ask('save', path=out, replace=True, loss=True); ok(r[0] == 0, f'{codec} {end} {name}', r); p.ask({'do': 'close', 'view': v.no, 'drop': True}); return out if r[0] == 0 else None
        c = do('part', 'part', **{'from': 1, 'to': 3})
        if c:
            f = frames(c); at = full.index(f[0]) if f and f[0] in full else -1; ok(f and at >= 0 and f == full[at:at + len(f)] and (38 <= len(f) <= 52), f'{codec} {end}: the part has the pictures of the whole', len(f), at); ok(abs(seconds(c) - len(f) / 20) < .15, 'and its sound', seconds(c), len(f) / 20)
            r = p.ask({'do': 'info', 'path': c}, '%'); ok(r[0] == 0 and abs(r[1]['ms'] - len(f) * 50) < 150, 'its length', r[1]['ms'] if not r[0] else r)
        c = do('mute', 'mute')
        if c: same(frames(c), full, f'{codec} {end}: without sound the same pictures'); r = p.ask({'do': 'info', 'path': c}, '%'); ok(r[0] == 0 and [x['kind'] for x in r[1]['streams']] == ['video'], 'one stream', r)
        if end in ('mp4', 'mov'):
            c = do('turn', 'turn', degrees=90)
            if c: w = other(exe, '-v', 'error', '-i', c, '-frames:v', '1', '-f', 'image2pipe', '-c:v', 'ppm', '-'); ok(w[:9] == b'P6\n96 128', f'{codec} {end}: turned', w[:12])
        c = do('tags', 'tags', set={'title': 'Übung 1'}) if end in ('mp4', 'mov') else None
        if c: same(frames(c), full, 'tags: the same pictures'); r = p.ask({'do': 'info', 'path': c}, '%'); ok(r[0] == 0 and r[1]['tags'].get('title') == 'Übung 1', f'{codec} {end}: the title', r[1].get('tags') if not r[0] else r)


def inside(p):
    """files that lie in an archive, a file system or a cell of a .vcol"""
    exe = os.environ.get('VCOL')
    if not exe: return say('   VCOL: the program vcol')
    e = {**os.environ, **{f'VCOL_{k}_DIR': os.path.join(DIR, 'own', k.lower()) for k in ('DATA', 'STATE', 'CACHE', 'CONFIG', 'RUN', 'LOG', 'TMP')}}
    vc = lambda *a: subprocess.run([exe, *a], env=e, capture_output=True, stdin=subprocess.DEVNULL); d = os.path.join(DIR, 'in'); shutil.rmtree(d, ignore_errors=True)
    for name, x in (('notes/a.md', b'# One\n\ntext\n'), ('b.docx', docx_of(wp(t='word'))), ('c.csv', b'id,n\n1,a\n2,b\n'), ('p.png', png_of(8, 6, lambda x, y: (x * 9, y * 9, 7))), ('f.pdf', pdf_of(['BT /F1 12 Tf 72 700 Td (Hello) Tj ET'])), ('t.txt', b'line\n')): put('in/' + name, x)
    A, F, C = (os.path.join(DIR, n) for n in ('arc.vcol', 'fs.vcol', 'cells.vcol')); [os.path.exists(x) and os.remove(x) for x in (A, F, C)]
    r = [vc('archive', A, 'pack', d), vc('fs', F, 'make'), vc('import', put('cells.csv', b'id,note\n1,"# Cell\n\nabc"\n2,plain\n'), C)] + [vc('fs', F, 'put', os.path.join(d, n), '/' + os.path.basename(n)) for n in ('notes/a.md', 'b.docx', 'c.csv', 'p.png', 'f.pdf', 't.txt')]
    ok(all(x.returncode == 0 for x in r), 'made', [x.stderr for x in r if x.returncode])
    for host, names in ((A, ('notes/a.md', 'b.docx', 'c.csv', 'p.png', 'f.pdf', 't.txt')), (F, ('a.md', 'b.docx', 'c.csv', 'p.png', 'f.pdf', 't.txt'))):
        for n, kind in zip(names, ('markdown', 'docx', 'data', 'media', 'pdf', 'text')):
            v = p.open(host, place=n)
            if not ok(isinstance(v, View) and v.kind == kind, f'{n} in {os.path.basename(host)}', v if isinstance(v, tuple) else v.kind): continue
            v('state'); v.close(); ok(p.ms < 1000 * SLOW, 'time', p.ms)
    def change(host, place, do, back, **kw):
        v = p.open(host, place=place, change=True)
        if not ok(isinstance(v, View), 'opens ' + place, v): return
        v(do, **kw); r = p.ask({'do': 'list'}); ok(r[1][0]['unsaved'], 'unsaved', r); ok(p.ask({'do': 'close', 'view': v.no})[0] == -5 or p.ask({'do': 'list'})[1], 'close keeps what is not saved'); a = v('save'); v.close()
        w = p.open(host, place=place); ok(isinstance(w, View) and back(w), f'{place} in {os.path.basename(host)}: the change is there', a); isinstance(w, View) and w.close()
    for host, md_ in ((A, 'notes/a.md'), (F, 'a.md')):
        change(host, 't.txt', 'change', lambda w: 'Xline' in w('show', line=1, count=1)['text'], changes=[{'from': [1, 0], 'to': [1, 0], 'text': 'X'}])
        change(host, 'c.csv', 'change', lambda w: w('rows', at=0, count=9)['rows'][1] == [2, 'zz'], cells=[{'row': 1, 'column': 'n', 'value': 'zz'}])
        change(host, 'p.png', 'turn', lambda w: w('state')['w'] == 6, degrees=90)
    # searching inside: Word and PDF by their words, as on the disk, and no copy stays behind
    cache = os.path.join(DIR, 'own', 'cache'); had = sorted(x for x, _, _ in os.walk(cache))
    for host, how in ((A, 'archive'), (F, 'disk')):
        for word, name in (('word', 'b.docx'), ('Hello', 'f.pdf')):
            rc, a = p.ask({'do': 'find', 'pattern': word, how: host, 'name': '*' + name[1:]}, '/'); rc2, b = p.ask({'do': 'find', 'pattern': word, 'path': os.path.join(d, name)}, '/')
            ok(rc == rc2 == 0 and len(a['hits']) == len(b['hits']) > 0 and [h['text'] for h in a['hits']] == [h['text'] for h in b['hits']], 'the words of ' + name + ' inside', a, b)
    left = [os.path.join(x, n) for x, _, names in os.walk(cache) for n in names if n.endswith(('.docx', '.pdf'))]; ok(not left, 'no copies', left)
    T = os.path.join(DIR, 'nums.vcol'); os.path.exists(T) and os.remove(T); r = vc('import', put('nums.csv', b'id,day,x,yes\n1,2026-12-30,1.25,true\n2,2025-01-07,77.5,false\n312,2024-02-29,0.5,true\n'), T); ok(r.returncode == 0, 'made', r)
    for pat, rows in ((r'^2026-12', [0]), (r'^77\.5', [1]), (r'^31\d$', [2]), ('false', [1]), ('nothing', [])):
        rc, a = p.ask({'do': 'find', 'pattern': pat, 'table': T}, '/'); ok(rc == 0 and [h['row'] for h in a['hits']] == rows, 'numbers and dates', pat, a)
    v = p.open(C, place='note[0]')
    if ok(isinstance(v, View), 'a cell', v): ok('Cell' in v('text')['text'], 'its text'); v.close()
    v, w = p.open(A, place='t.txt', change=True), p.open(A, place='t.txt', change=True)                  # two at once: the second one must not write over the first
    if ok(isinstance(v, View) and isinstance(w, View), 'two', v, w):
        v('change', changes=[{'from': [1, 0], 'to': [1, 0], 'text': 'first '}]); w('change', changes=[{'from': [1, 0], 'to': [1, 0], 'text': 'second '}]); ok(v.ask('save')[0] == 0, 'the first one is saved'); r = w.ask('save'); ok(r[0] != 0, 'the second one is refused', r)
        for x in (v, w): p.ask({'do': 'close', 'view': x.no, 'drop': True})
    for place in ('none.txt', '../t.txt', '', '/etc/passwd', 'notes', 'note[99]', 'a\x01b'): v = p.open(A, place=place); ok(isinstance(v, tuple) or place == '', f'no such place {place!r}', v); isinstance(v, View) and v.close()
    ok(vc('archive', A, 'test').returncode == 0 and vc('fs', F, 'check').returncode == 0, 'both files are whole'); ok(p.ask({'do': 'list'}) == (0, []), 'all closed')
    rc, a = p.ask({'do': 'apps', 'name': 'a.png'}, '!'); ok(rc == 0 and isinstance(a['apps'], list), 'apps', a); rc, a = p.ask({'do': 'list'}, '!'); ok((rc, a) == (0, []), 'no copies', a)
    for q in ({'do': 'open', 'app': 'none', 'path': os.path.join(d, 't.txt')}, {'do': 'open', 'app': 'sh', 'archive': A, 'entry': 't.txt'}, {'do': 'take', 'id': '../x'}, {'do': 'close', 'id': 'nope'}): rc, a = p.ask(q, '!'); ok(rc != 0, 'refused', q, a)


PARTS = {'md': md, 'hex': hexes, 'text': texts, 'docx': docx, 'pdf': pdf, 'data': data, 'media': media, 'damage_notes': damage_notes, 'damage_tables': damage_tables, 'damage_pictures': damage_pictures, 'damage_sounds': damage_sounds,
         'search': search, 'threads': threads, 'leaks': leaks, 'office': office, 'films': films, 'inside': inside}

if __name__ == '__main__':
    for name in sys.argv[3:] or list(PARTS):
        p = Prog()
        try:
            p = PARTS[name](p) or p
            p.end()
        except Gone as e:
            ok(False, name, e)
        say(f'{name}: {good} good, {bad} wrong')
    sys.exit(1 if bad else 0)
