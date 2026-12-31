"""Runs vcol-tui in a terminal of its own, presses keys and reads the screen. For tests; pictures only where Pillow is there."""
import codecs, fcntl, os, pty, re, select, signal, struct, termios, time, unicodedata
class Screen:
    """The few sequences that vcol-tui writes; any other one is an error, so nothing from a file can hide there"""
    def __init__(s, w, h): s.w, s.h = w, h; s.r = s.c = 0; s.pen = ('d', 'd', 0, 0, 0); s.b = ''; s.bad = []; s.cursor = False; s.copied = []; s.clear()
    def clear(s): s.g = [[(' ', ('d', 'd', 0, 0, 0)) for _ in range(s.w)] for _ in range(s.h)]
    def feed(s, t):
        s.b += t
        while s.b:
            if s.b[0] != '\x1b':
                ch = s.b[0]; s.b = s.b[1:]
                if ord(ch) < 32: s.bad.append(repr(ch)); continue
                if unicodedata.combining(ch): continue
                n = 2 if unicodedata.east_asian_width(ch) in 'WF' else 1
                if s.c + n > s.w or s.r >= s.h: s.bad.append(('outside', s.r, s.c, ch)); continue
                s.g[s.r][s.c] = (ch, s.pen)
                if n == 2: s.g[s.r][s.c + 1] = ('', s.pen)
                s.c += n; continue
            m = re.match(r'\x1b\](.*?)(\x07|\x1b\\)', s.b, re.S)
            if m: s.b = s.b[m.end():]; (s.copied.append(m[1]) if m[1].startswith('52;') else None if m[1] == '11;?' else s.bad.append(m[1])); continue
            if re.match(r'\x1b\[[05] q', s.b): s.b = s.b[5:]; continue
            m = re.match(r'\x1b\[([?0-9;:]*)([A-Za-z])', s.b)
            if not m:
                if len(s.b) < 40 or s.b.startswith('\x1b]'): return
                s.bad.append(s.b[:10]); s.b = s.b[1:]; continue
            s.b = s.b[m.end():]; a, k = m[1], m[2]
            if k == 'H': s.r, s.c = (int(x) - 1 for x in a.split(';'))
            elif k == 'J': s.clear()
            elif k == 'm': s.style(a)
            elif k in 'hl' and a[1:] in ('25', '1049', '2004', '1000', '1006', '2026'): s.cursor = k == 'h' if a == '?25' else s.cursor
            else: s.bad.append(m[0])
    def style(s, a):
        f, b, w, u, i = s.pen
        if a.startswith('58:'): return
        v = [int(x or 0) for x in a.split(';')]; n = 0
        while n < len(v):
            x = v[n]
            if x == 0: f, b, w, u, i = 'd', 'd', 0, 0, 0
            elif x == 1: w = 1
            elif x == 4: u = 1
            elif x == 7: i = 1
            elif x == 2: pass
            elif x in (38, 48):
                if v[n + 1] == 2: c = tuple(v[n + 2:n + 5]); n += 4
                else: c = v[n + 2]; n += 2
                if x == 38: f = c
                else: b = c
            else: s.bad.append(('style', a))
            n += 1
        s.pen = (f, b, w, u, i)
    def text(s): return '\n'.join(''.join(q[0] for q in r).rstrip() for r in s.g)
KEYS = dict(sf3='\x1b[13;2~', **{'alt+left': '\x1b[1;3D', 'alt+right': '\x1b[1;3C'}, **{f'alt+{c}': '\x1b' + c for c in 'ekj.'}, enter='\r', esc='\x1b', tab='\t', stab='\x1b[Z', up='\x1b[A', down='\x1b[B', right='\x1b[C', left='\x1b[D', home='\x1b[H', end='\x1b[F', pgup='\x1b[5~', pgdn='\x1b[6~', back='\x7f', delete='\x1b[3~', space=' ', **{f'f{i}': f'\x1b[{n}~' for i, n in zip(range(1, 11), (11, 12, 13, 14, 15, 17, 18, 19, 20, 21))}, **{f'ctrl+{chr(96 + i)}': chr(i) for i in range(1, 27)}, **{f'alt+{i}': f'\x1b{i}' for i in range(1, 10)})
class Tui:
    def __init__(s, program, vcol, *args, cwd='.', w=120, h=32, env=(), ground='1515/1818/1b1b'):
        s.screen = Screen(w, h); s.raw = b''; s.code = None; s.dec = codecs.getincrementaldecoder('utf-8')(); s.ground = ground
        e = {**{k: v for k, v in os.environ.items() if k != 'NO_COLOR'}, 'VCOL': vcol, 'TERM': 'xterm-256color', 'COLORTERM': 'truecolor', **dict(env)}; s.pid, s.fd = pty.fork()
        if s.pid == 0:
          try: os.chdir(cwd); fcntl.ioctl(0, termios.TIOCSWINSZ, struct.pack('4H', h, w, 0, 0)); os.execve(program, [program, *args], e)
          finally: os._exit(99)
        fcntl.ioctl(s.fd, termios.TIOCSWINSZ, struct.pack('4H', h, w, 0, 0)); s.wait()
    def read(s, t):
        if not select.select([s.fd], [], [], t)[0]: return False
        try: b = os.read(s.fd, 65536)
        except OSError: b = b''
        if not b: s.code = s.code if s.code is not None else os.waitstatus_to_exitcode(os.waitpid(s.pid, 0)[1]); return False
        s.raw += b
        if b'\x1b]11;?' in b and s.ground: os.write(s.fd, f'\x1b]11;rgb:{s.ground}\x1b\\'.encode())
        s.screen.feed(s.dec.decode(b)); return True
    def wait(s, quiet=.25, most=15):
        end = time.time() + most
        while s.code is None and time.time() < end and s.read(quiet) or (s.code is None and time.time() < end and re.search(r'reading \.\.|it runs \.\.|… vcol', s.screen.text())): pass
        return s
    def press(s, *keys):
        for k in keys:
            if s.code is not None: raise AssertionError('it has ended')
            os.write(s.fd, KEYS.get(k, k).encode()); s.wait(.12)
        return s.wait(.2)
    def type(s, t): os.write(s.fd, t.encode()); return s.wait(.15)
    def size(s, w, h): s.screen.w, s.screen.h = w, h; s.screen.clear(); fcntl.ioctl(s.fd, termios.TIOCSWINSZ, struct.pack('4H', h, w, 0, 0)); time.sleep(.4); return s.wait()
    def text(s): return s.screen.text()
    def has(s, *t):
        for x in t: assert x in s.text(), f'{x!r} is not on the screen:\n{s.text()}'
        assert not s.screen.bad, s.screen.bad[:5]; return s
    def lacks(s, *t):
        for x in t: assert x not in s.text(), f'{x!r} is on the screen:\n{s.text()}'
        return s
    def end(s):
        if s.code is None:
            os.kill(s.pid, signal.SIGTERM); t = time.time()
            while s.code is None and time.time() - t < 8: s.read(.2)
        os.close(s.fd); return s.code
    def picture(s, name):
        from PIL import Image, ImageDraw, ImageFont
        F = [ImageFont.truetype(f'/usr/share/fonts/truetype/dejavu/DejaVuSansMono{b}.ttf', 15) for b in ('', '-Bold')]; im = Image.new('RGB', (s.screen.w * 9, s.screen.h * 20)); d = ImageDraw.Draw(im); B = {'─': 'lr', '│': 'ud', '┌': 'rd', '┐': 'ld', '└': 'ru', '┘': 'lu', '├': 'udr', '┤': 'udl', '┬': 'lrd', '┴': 'lru', '┼': 'lrud'}
        for r, row in enumerate(s.screen.g):
            for c, (ch, (f, b, w, u, i)) in enumerate(row):
                f = f if isinstance(f, tuple) else (230, 230, 230); b = b if isinstance(b, tuple) else (20, 20, 20); f, b = (b, f) if i else (f, b); x, y = c * 9, r * 20; d.rectangle((x, y, x + 8, y + 19), fill=b)
                if ch in B: [d.line({'l': (x, y + 10, x + 4, y + 10), 'r': (x + 4, y + 10, x + 9, y + 10), 'u': (x + 4, y, x + 4, y + 10), 'd': (x + 4, y + 10, x + 4, y + 20)}[k], fill=f) for k in B[ch]]
                elif ch.strip(): d.text((x, y + 1), ch, font=F[w], fill=f)
                if u: d.line((x, y + 19, x + 8, y + 19), fill=(111, 121, 130))
        im.save(name)
