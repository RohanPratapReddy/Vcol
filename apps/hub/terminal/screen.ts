import { signal } from '@angular/core';

/** Some characters that look the same. */
export interface Run {
  readonly text: string;
  readonly ink: string | null;
  readonly ground: string | null;
  readonly bold: boolean;
  readonly pale: boolean;
  readonly under: boolean;
  readonly cursor: boolean;
  readonly wide: boolean;
  /** A sign that the font may not have: it gets the room of one letter, whatever font it comes from. */
  readonly one: boolean;
  /** The lines of a frame are drawn, so that they meet: the picture of them, for so many letters. */
  readonly line: string | null;
  readonly long: number;
}
interface Look {
  ink: string | null;
  ground: string | null;
  bold: boolean;
  pale: boolean;
  under: boolean;
  turned: boolean;
}
interface Cell extends Look {
  /** '' is the second half of a wide character. */
  text: string;
}

const PLAIN: Look = { ink: null, ground: null, bold: false, pale: false, under: false, turned: false };
const blank = (l: Look = PLAIN): Cell => ({ ...PLAIN, ground: l.ground, text: ' ' });
const CUBE = [0, 95, 135, 175, 215, 255];
const FIRST = ['#1b1f23', '#b42318', '#2b611c', '#7a4b00', '#1d4ed8', '#7327b0', '#0a5f5a', '#ced4da', '#6c757d', '#ff9c94', '#a3db87', '#ffcf5c', '#8ab8ff', '#d6adff', '#56d6c9', '#f8f9fa'];
/** The six colours of old programs, dark ones on a light window and light ones on a dark one. */
const both = (n: number): string => `light-dark(${FIRST[n % 8]} ${FIRST[(n % 8) + 8]})`.replace(' ', ', ');
function colour(n: number, ink = false): string {
  if (n < 16) return ink && n % 8 && n % 8 < 7 ? both(n) : ink && n % 8 === 7 ? 'var(--ink)' : FIRST[n]!;
  if (n > 231) return `rgb(${[0, 0, 0].map(() => 8 + 10 * (n - 232)).join(' ')})`;
  const k = n - 16;
  return `rgb(${CUBE[Math.floor(k / 36)]} ${CUBE[Math.floor(k / 6) % 6]} ${CUBE[k % 6]})`;
}
/** Where the lines of a sign go: 1 left, 2 right, 4 up, 8 down. */
const ARMS: Readonly<Record<string, number>> = { '─': 3, '│': 12, '┌': 10, '┐': 9, '└': 6, '┘': 5, '├': 14, '┤': 13, '┬': 11, '┴': 7, '┼': 15, '╭': 10, '╮': 9, '╯': 5, '╰': 6 };
const STROKE = 'linear-gradient(currentColor, currentColor)';
function lines(arms: number): string {
  const across = arms & 3 ? `${STROKE} ${arms & 1 ? 'left' : 'right'} center / ${(arms & 3) === 3 ? '100%' : 'calc(50% + 0.5px)'} 1px no-repeat` : '';
  const down = arms & 12 ? `${STROKE} center ${arms & 4 ? 'top' : 'bottom'} / 1px ${(arms & 12) === 12 ? '100%' : 'calc(50% + 0.5px)'} no-repeat` : '';
  return [across, down].filter(Boolean).join(', ');
}
const ZERO = /^[\p{Mn}\p{Me}\p{Cf}]$/u;
/** How many places it takes: the ranges that terminals agree on. */
export function width(c: string): number {
  const n = c.codePointAt(0) ?? 0;
  if (n < 0x300) return 1;
  if (ZERO.test(c)) return 0;
  return (n >= 0x1100 && n <= 0x115f) || (n >= 0x2e80 && n <= 0xa4cf && n !== 0x303f) || (n >= 0xac00 && n <= 0xd7a3) || (n >= 0xf900 && n <= 0xfaff) || (n >= 0xfe30 && n <= 0xfe6f) || (n >= 0xff00 && n <= 0xff60) || (n >= 0xffe0 && n <= 0xffe6) || (n >= 0x1f300 && n <= 0x1faff) || (n >= 0x20000 && n <= 0x3fffd) ? 2 : 1;
}

/**
 * What a program for terminals draws, as rows of characters. It knows the signs that `vcol tui` uses, and passes over all others without
 * showing them. Nothing in them is ever done: no title, no address, nothing for the clipboard.
 */
export class Screen {
  readonly rows = signal<readonly (readonly Run[])[]>([]);
  private cells: Cell[][] = [];
  private x = 0;
  private y = 0;
  private look: Look = { ...PLAIN };
  private shown = true;
  /** Between the two signs of one picture nothing is drawn. */
  private held = false;
  private rest = '';
  private frame = 0;
  private readonly decoder = new TextDecoder();
  private kept: readonly [number, number] = [0, 0];
  mouse = false;
  pastes = false;

  constructor(
    private cols: number,
    private high: number,
    /** Answers to questions of the program. */
    private readonly answer: (t: string) => void,
    private readonly ground: () => string,
  ) {
    this.cells = this.empty();
  }
  private empty(): Cell[][] {
    return Array.from({ length: this.high }, () => Array.from({ length: this.cols }, () => blank()));
  }
  size(cols: number, rows: number): void {
    this.cells = Array.from({ length: rows }, (_, y) => Array.from({ length: cols }, (_, x) => this.cells[y]?.[x] ?? blank()));
    this.cols = cols;
    this.high = rows;
    this.x = Math.min(this.x, cols - 1);
    this.y = Math.min(this.y, rows - 1);
    this.draw();
  }

  feed(b: Uint8Array): void {
    const t = this.rest + this.decoder.decode(b, { stream: true });
    this.rest = '';
    let k = 0;
    while (k < t.length) {
      const c = t[k]!;
      if (c === '\x1b') {
        const n = this.sign(t, k);
        if (!n) {
          // the end of it comes with the next piece; what never ends is thrown away
          this.rest = t.length - k > 65536 ? '' : t.slice(k);
          break;
        }
        k += n;
      } else if (c < ' ' || c === '\x7f') {
        if (c === '\r') this.x = 0;
        else if (c === '\n') this.down();
        else if (c === '\b') this.x = Math.max(0, this.x - 1);
        else if (c === '\t') this.x = Math.min(this.cols - 1, (this.x | 7) + 1);
        k++;
      } else {
        const ch = String.fromCodePoint(t.codePointAt(k)!);
        this.put(ch);
        k += ch.length;
      }
    }
    if (!this.held) this.soon();
  }
  private down(): void {
    if (this.y < this.high - 1) this.y++;
    else {
      this.cells.shift();
      this.cells.push(Array.from({ length: this.cols }, () => blank()));
    }
  }
  private put(c: string): void {
    const w = width(c);
    if (!w) {
      const before = this.cells[this.y]?.[Math.max(0, this.x - 1)];
      if (before && before.text.length < 16) before.text += c;
      return;
    }
    if (this.x + w > this.cols) {
      this.x = 0;
      this.down();
    }
    const row = this.cells[this.y]!;
    row[this.x] = { ...this.look, text: c };
    if (w === 2) row[this.x + 1] = { ...this.look, text: '' };
    this.x += w;
  }
  /** How long the sign at `k` is; 0: it is not whole yet. */
  private sign(t: string, k: number): number {
    const c = t[k + 1];
    if (c === undefined) return 0;
    if (c === '[') {
      const m = /^[0-?]*[ -/]*[@-~]/.exec(t.slice(k + 2, k + 130));
      if (!m) return t.length - k > 128 ? 2 : 0;
      this.control(m[0].slice(0, -1), m[0].at(-1)!);
      return 2 + m[0].length;
    }
    if (c === ']' || c === 'P' || c === '_' || c === '^') {
      const bell = t.indexOf('\x07', k);
      const end = t.indexOf('\x1b\\', k + 2);
      if (bell < 0 && end < 0) return 0;
      const at = bell >= 0 && (end < 0 || bell < end) ? bell : end;
      if (c === ']' && t.slice(k + 2, at) === '11;?') this.tellGround();
      return at + (at === bell ? 1 : 2) - k;
    }
    if (c === '7') this.kept = [this.x, this.y];
    else if (c === '8') [this.x, this.y] = this.kept;
    return c === '(' || c === ')' ? 3 : 2;
  }
  private tellGround(): void {
    const n = parseInt(this.ground().slice(1), 16);
    this.answer(`\x1b]11;rgb:${[16, 8, 0].map((s) => ((n >> s) & 255).toString(16).padStart(2, '0').repeat(2)).join('/')}\x1b\\`);
  }
  private control(args: string, end: string): void {
    if (args.startsWith('?')) {
      if (end !== 'h' && end !== 'l') return;
      const on = end === 'h';
      for (const n of args.slice(1).split(';')) {
        if (n === '25') this.shown = on;
        else if (n === '2026') {
          this.held = on;
        } else if (n === '1049') {
          this.cells = this.empty();
          this.x = this.y = 0;
        } else if (n === '1000') this.mouse = on;
        else if (n === '2004') this.pastes = on;
      }
      return;
    }
    if (end === 'm') return this.paint(args);
    const v = args.split(';').map((n) => parseInt(n, 10) || 0);
    const n = Math.max(1, v[0] ?? 1);
    if (end === 'H' || end === 'f') {
      this.y = Math.min(this.high, Math.max(1, v[0] || 1)) - 1;
      this.x = Math.min(this.cols, Math.max(1, v[1] || 1)) - 1;
    } else if (end === 'A') this.y = Math.max(0, this.y - n);
    else if (end === 'B') this.y = Math.min(this.high - 1, this.y + n);
    else if (end === 'C') this.x = Math.min(this.cols - 1, this.x + n);
    else if (end === 'D') this.x = Math.max(0, this.x - n);
    else if (end === 'G') this.x = Math.min(this.cols, n) - 1;
    else if (end === 'J' || end === 'K') {
      const how = v[0] ?? 0;
      const here = this.y * this.cols + this.x;
      const [from, to] = end === 'K' ? [how ? this.y * this.cols : here, how === 1 ? here + 1 : (this.y + 1) * this.cols] : [how ? 0 : here, how === 1 ? here + 1 : this.high * this.cols];
      for (let k = from; k < to; k++) this.cells[Math.floor(k / this.cols)]![k % this.cols] = blank(this.look);
    }
  }
  private paint(args: string): void {
    // a colon belongs to its number: 4:3 is a line below, whatever its form
    const v = args.split(';').map((n) => n.split(':').map(Number));
    for (let k = 0; k < v.length; k++) {
      const n = v[k]![0] ?? 0;
      const l = this.look;
      if (!n) this.look = { ...PLAIN };
      else if (n === 1) l.bold = true;
      else if (n === 2) l.pale = true;
      else if (n === 4) l.under = v[k]![1] !== 0;
      else if (n === 7) l.turned = true;
      else if (n === 22) l.bold = l.pale = false;
      else if (n === 24) l.under = false;
      else if (n === 27) l.turned = false;
      else if (n >= 30 && n <= 37) l.ink = colour(n - 30, true);
      else if (n >= 90 && n <= 97) l.ink = colour(n - 82, true);
      else if (n >= 40 && n <= 47) l.ground = colour(n - 40);
      else if (n >= 100 && n <= 107) l.ground = colour(n - 92);
      else if (n === 39) l.ink = null;
      else if (n === 49) l.ground = null;
      else if (n === 38 || n === 48 || n === 58) {
        const own = v[k]!.length > 1;
        const p = own ? v[k]!.slice(1) : v.slice(k + 1, k + 5).map((x) => x[0] ?? 0);
        const c = p[0] === 5 ? colour(Math.min(255, Math.max(0, p[1] ?? 0)), n === 38) : `rgb(${p.slice(own && p.length > 4 ? 2 : 1, own && p.length > 4 ? 5 : 4).map((x) => Math.min(255, Math.max(0, x || 0))).join(' ')})`;
        if (n === 38) l.ink = c;
        else if (n === 48) l.ground = c;
        if (!own) k += p[0] === 5 ? 2 : 4;
      }
    }
  }

  private soon(): void {
    this.frame ||= requestAnimationFrame(() => {
      this.frame = 0;
      this.draw();
    });
  }
  private draw(): void {
    const was = this.rows();
    this.rows.set(this.cells.map((row, y) => {
      const out: Run[] = [];
      let last = '';
      for (const [x, c] of row.entries()) {
        if (!c.text) continue;
        const cursor = this.shown && y === this.y && x === this.x;
        const wide = width(c.text) === 2;
        const [ink, ground] = c.turned ? [c.ground ?? 'var(--surf)', c.ink ?? 'var(--ink)'] : [c.ink, c.ground];
        const key = `${ink}|${ground}|${c.bold}|${c.pale}|${c.under}|${cursor}`;
        const arms = ARMS[c.text] ?? 0;
        const one = !wide && !arms && c.text >= '\u2190';
        const o = out.at(-1);
        if (key === last && arms === 3 && o!.text.startsWith('─')) out[out.length - 1] = { ...o!, text: o!.text + c.text, long: o!.long + 1 };
        else if (key === last && !wide && !one && !arms && !o!.wide && !o!.one && !o!.line) out[out.length - 1] = { ...out.at(-1)!, text: out.at(-1)!.text + c.text };
        else out.push({ text: c.text, ink, ground, bold: c.bold, pale: c.pale, under: c.under, cursor, wide, one, line: arms ? `${lines(arms)}${ground ? `, ${ground}` : ''}` : null, long: 1 });
        last = key;
      }
      const old = was[y];
      return old && old.length === out.length && JSON.stringify(old) === JSON.stringify(out) ? old : out;
    }));
  }
  /** What stands there, without its colours. */
  text(): string {
    return this.cells.map((r) => r.map((c) => c.text).join('').trimEnd()).join('\n').trimEnd();
  }
}

const LETTER: Readonly<Record<string, string>> = { ArrowUp: 'A', ArrowDown: 'B', ArrowRight: 'C', ArrowLeft: 'D', Home: 'H', End: 'F', F1: 'P', F2: 'Q', F3: 'R', F4: 'S' };
const NUMBER: Readonly<Record<string, number>> = { Insert: 2, Delete: 3, PageUp: 5, PageDown: 6, F5: 15, F6: 17, F7: 18, F8: 19, F9: 20, F10: 21, F11: 23, F12: 24 };
/** A key as terminals send it; null: it is text, or no key of a terminal. */
export function keyOf(e: KeyboardEvent): string | null {
  const m = 1 + (e.shiftKey ? 1 : 0) + (e.altKey ? 2 : 0) + (e.ctrlKey ? 4 : 0);
  const alt = e.altKey ? '\x1b' : '';
  const letter = LETTER[e.key];
  if (letter) return m > 1 ? `\x1b[1;${m}${letter}` : `\x1b${e.key.startsWith('F') ? 'O' : '['}${letter}`;
  const n = NUMBER[e.key];
  if (n) return m > 1 ? `\x1b[${n};${m}~` : `\x1b[${n}~`;
  if (e.key === 'Enter') return m > 1 ? `\x1b[27;${m};13~` : '\r';
  if (e.key === 'Tab') return e.shiftKey ? '\x1b[Z' : '\t';
  if (e.key === 'Escape') return '\x1b';
  if (e.key === 'Backspace') return `${alt}\x7f`;
  // AltGr is a way to write letters, not a key for commands
  if (e.key.length > 2 || e.getModifierState('AltGraph')) return null;
  if (e.ctrlKey) {
    const c = e.key.toLowerCase();
    if (c >= 'a' && c <= 'z') return `${alt}${String.fromCharCode(c.charCodeAt(0) - 96)}`;
    return c === ' ' ? '\0' : `\x1b[27;${m};${c.codePointAt(0)}~`;
  }
  return e.altKey ? `\x1b${e.key}` : null;
}
