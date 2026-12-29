import { Cell, T, ValueType } from '../wire/messages';
import type { GridColumn } from './schema';

const counts = new Intl.NumberFormat('en');
const days = new Intl.DateTimeFormat('en-GB', { day: 'numeric', month: 'long' });
const years = new Intl.DateTimeFormat('en-GB', { day: 'numeric', month: 'long', year: 'numeric' });
const clock = new Intl.DateTimeFormat('en-GB', { hour: '2-digit', minute: '2-digit' });

export const count = (n: number): string => counts.format(n);
export const plural = (n: number, one: string, many = `${one}s`): string => `${count(n)} ${n === 1 ? one : many}`;

export function size(bytes: number): string {
  if (bytes < 1000) return plural(bytes, 'byte');
  let v = bytes;
  let k = -1;
  while (v >= 999.5 && k < 4) {
    v /= 1000;
    k++;
  }
  return `${v < 9.95 ? v.toFixed(1).replace(/\.0$/, '') : Math.round(v)} ${['KB', 'MB', 'GB', 'TB', 'PB'][k]}`;
}

export function when(ms: number, now = Date.now()): string {
  if (!ms) return '';
  const d = new Date(ms);
  const midnight = new Date(now).setHours(0, 0, 0, 0);
  if (ms >= midnight && ms < midnight + 86_400_000) return `today, ${clock.format(d)}`;
  if (ms >= midnight - 86_400_000 && ms < midnight) return `yesterday, ${clock.format(d)}`;
  return d.getFullYear() === new Date(now).getFullYear() ? days.format(d) : years.format(d);
}

/** So many characters of a text come with the rows; the whole value is loaded when it is opened. */
export const CUT = 200;

/** Colours by meaning; the names are classes in grid.css. */
export type Look = 'num' | 'text' | 'mid' | 'null';

export interface Shown {
  readonly text: string;
  readonly look: Look;
}

const NULL: Shown = { text: 'null', look: 'null' };

export function show(v: Cell, type: ValueType, column: GridColumn): Shown {
  if (v === null) return NULL;
  if (v instanceof Uint8Array) return { text: size(v.length), look: 'mid' };
  if (column.kind === 'bytes') return { text: size(Number(v)), look: 'mid' }; // only their length was asked for
  if (typeof v !== 'string') return { text: String(v), look: 'num' };
  const text = v.length > CUT ? `${v.slice(0, CUT)}…` : v;
  if (type === T.DECIMAL || type === T.DATE) return { text, look: 'num' };
  return { text: oneLine(text), look: column.kind === 'json' || type === T.JSON ? 'mid' : 'text' };
}

const oneLine = (s: string): string => (/[\n\r\t]/.test(s) ? s.replace(/\r\n|[\n\r]/g, ' ⏎ ').replaceAll('\t', ' ') : s);

/** The whole value, for the pane at the right and for copying. */
export function whole(v: Cell, type: ValueType): string {
  if (v === null) return '';
  if (v instanceof Uint8Array) return hex(v);
  if (type === T.JSON && typeof v === 'string') {
    try {
      // only the layout: numbers that JavaScript would round stay as they are
      return layJson(v);
    } catch {
      return v;
    }
  }
  return String(v);
}

function hex(b: Uint8Array): string {
  const lines: string[] = [];
  const most = Math.min(b.length, 4096);
  for (let at = 0; at < most; at += 16) {
    const part = b.subarray(at, Math.min(at + 16, most));
    let bytes = '';
    let signs = '';
    for (const x of part) {
      bytes += `${x.toString(16).padStart(2, '0')} `;
      signs += x > 31 && x < 127 ? String.fromCharCode(x) : '.';
    }
    lines.push(`${at.toString(16).padStart(6, '0')}  ${bytes.padEnd(49)}${signs}`);
  }
  if (b.length > most) lines.push(`… ${size(b.length - most)} more`);
  return lines.join('\n');
}

function layJson(s: string): string {
  let out = '';
  let deep = 0;
  let k = 0;
  const line = (): string => `\n${'  '.repeat(deep)}`;
  while (k < s.length) {
    const c = s[k]!;
    if (c === '"') {
      const from = k++;
      while (k < s.length && s[k] !== '"') k += s[k] === '\\' ? 2 : 1;
      out += s.slice(from, ++k);
      continue;
    }
    k++;
    if (c === ' ' || c === '\n' || c === '\r' || c === '\t') continue;
    if (c === '{' || c === '[') {
      const next = /\S/.exec(s.slice(k, k + 64))?.[0];
      if (next === '}' || next === ']') {
        out += c + next;
        k = s.indexOf(next, k) + 1;
        continue;
      }
      deep++;
      out += c + line();
    } else if (c === '}' || c === ']') {
      deep = Math.max(0, deep - 1);
      out += line() + c;
    } else if (c === ',') out += c + line();
    else if (c === ':') out += ': ';
    else out += c;
  }
  return out;
}
