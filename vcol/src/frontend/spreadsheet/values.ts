/** How values look, and what a person typed becomes. The engine works, this only writes down. */
export type Val = null | boolean | number | string | readonly Val[] | { readonly [name: string]: Val };
export type Cls = 'number' | 'text' | 'logical' | 'date' | 'datetime' | 'object' | 'list' | 'any';

export interface Look {
  readonly places?: number;
  readonly thousands?: boolean;
  readonly percent?: boolean;
  readonly unit?: string;
  readonly before?: string;
  readonly date?: 'day' | 'month' | 'quarter' | 'year' | 'time';
  readonly empty?: string;
}
export const MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July', 'August', 'September', 'October', 'November', 'December'] as const;
export const DAYS = ['Monday', 'Tuesday', 'Wednesday', 'Thursday', 'Friday', 'Saturday', 'Sunday'] as const;
export const asNumber = (v: Val | undefined): number => (typeof v === 'number' ? v : typeof v === 'string' && v.trim() !== '' ? Number(v) : NaN);
export const isError = (v: Val | undefined): string => (v !== null && typeof v === 'object' && !Array.isArray(v) && typeof (v as { error?: Val }).error === 'string' ? String((v as { error: Val }).error) : '');

const made = new Map<string, Intl.NumberFormat>();
function numberFormat(least: number, most: number, group: boolean): Intl.NumberFormat {
  const key = `${least},${most},${group}`;
  let f = made.get(key);
  if (!f) made.set(key, (f = new Intl.NumberFormat('en-US', { minimumFractionDigits: least, maximumFractionDigits: most, useGrouping: group })));
  return f;
}
export function numberText(n: number, look: Look = {}): string {
  if (!Number.isFinite(n)) return '';
  const x = look.percent ? n * 100 : n;
  const text = numberFormat(look.places ?? 0, look.places ?? 10, look.thousands !== false).format(x);
  return `${look.before ?? ''}${text === '-0' ? '0' : text}${look.percent ? ' %' : ''}`;
}
/** Without its unit: a head or a neighbour says that. */
export function bare(v: Val | undefined, cls: Cls | undefined, look: Look = {}): string {
  if (v === null || v === undefined) return look.empty ?? '';
  const bad = isError(v);
  if (bad) return bad;
  if (typeof v === 'boolean') return v ? 'yes' : 'no';
  if (typeof v === 'object') return JSON.stringify(v);
  if (cls === 'date' || cls === 'datetime') return dateText(String(v), look.date);
  if (typeof v === 'number') return numberText(v, look);
  // a number that JavaScript would round comes as a text and stays as it is
  if (cls === 'number' && look.places !== undefined && Math.abs(Number(v)) < 1e15) return numberText(Number(v), look);
  return v;
}
export function shown(v: Val | undefined, cls: Cls | undefined, look: Look = {}): string {
  const t = bare(v, cls, look);
  return t && v !== null && look.unit ? `${t} ${look.unit.trim()}` : t;
}
export function dateText(s: string, as: Look['date'] = 'day'): string {
  const [y, m, d] = [s.slice(0, 4), Number(s.slice(5, 7)), s.slice(8, 10)];
  if (as === 'year') return y;
  if (as === 'quarter') return `${y} Q${Math.ceil(m / 3)}`;
  if (as === 'month') return `${MONTHS[m - 1] ?? ''} ${y}`;
  if (as === 'time') return s.slice(11, 16) || s;
  return s.length > 10 ? s.slice(0, 16).replace('T', ' ') : `${y}-${s.slice(5, 7)}-${d}`;
}
/** A place along an axis: what a unit makes of a date, in words. `one`: all of them lie in one year. */
export function place(v: Val, unit?: string, one = false): string {
  if (v === null) return 'empty';
  if (typeof v === 'number') {
    if (unit === 'month_of_year') return (MONTHS[v - 1] ?? String(v)).slice(0, 3);
    if (unit === 'day_of_week') return (DAYS[v - 1] ?? String(v)).slice(0, 3);
    if (unit === 'hour_of_day') return `${v}:00`;
    return numberText(v);
  }
  if (typeof v === 'boolean') return v ? 'yes' : 'no';
  const s = String(v);
  if (!/^\d{4}-\d\d-\d\d/.test(s)) return s;
  const m = Number(s.slice(5, 7));
  if (unit === 'year') return s.slice(0, 4);
  if (unit === 'quarter') return one ? `Q${Math.ceil(m / 3)}` : `Q${Math.ceil(m / 3)} ${s.slice(0, 4)}`;
  if (unit === 'month') return one ? MONTHS[m - 1]!.slice(0, 3) : `${MONTHS[m - 1]!.slice(0, 3)} ${s.slice(0, 4)}`;
  if (unit === 'day' || unit === 'week') return one ? `${Number(s.slice(8, 10))} ${MONTHS[m - 1]!.slice(0, 3)}` : s.slice(0, 10);
  return dateText(s, unit === 'hour' || unit === 'minute' ? 'time' : 'day');
}
export const oneYear = (all: readonly Val[]): boolean => new Set(all.filter((v): v is string => typeof v === 'string').map((v) => v.slice(0, 4))).size <= 1;

export class Unfit extends Error {}
const DATE = /^(\d{4})-(\d\d)-(\d\d)$/;
export function isDate(s: string): boolean {
  const m = DATE.exec(s);
  if (!m) return false;
  const d = new Date(Date.UTC(Number(m[1]), Number(m[2]) - 1, Number(m[3])));
  return d.getUTCMonth() === Number(m[2]) - 1 && d.getUTCDate() === Number(m[3]);
}
/** What was typed or pasted, as a value of this kind. Nothing is rounded or cut in silence. Numbers stay the text that they are: the engine reads them exactly. */
export function take(typed: string, cls: Cls): Val {
  const s = typed.trim();
  if (cls === 'text') return typed;
  if (!s) return null;
  const no = (what: string): never => {
    throw new Unfit(`"${typed.length > 40 ? `${typed.slice(0, 40)}..` : typed}" is ${what}`);
  };
  switch (cls) {
    case 'number': {
      const t = s.replace(/^=/, '').replace(/(?<=\d),(?=\d{3}(\D|$))/g, '');
      if (!/^[+-]?(\d+\.?\d*|\.\d+)(e[+-]?\d+)?$/i.test(t)) return no('not a number');
      return Number.isSafeInteger(Number(t)) || String(Number(t)) === t ? Number(t) : t.replace(/^\+/, '');
    }
    case 'logical':
      if (/^(yes|true|1)$/i.test(s)) return true;
      return /^(no|false|0)$/i.test(s) ? false : no('neither yes nor no');
    case 'date':
      return isDate(s) ? s : no('no date such as 2026-03-17');
    case 'datetime':
      return isDate(s.slice(0, 10)) && /^.{10}([ T]([01]\d|2[0-3]):[0-5]\d(:[0-5]\d(\.\d+)?)?)?$/.test(s) ? s : no('no date and time such as 2026-03-17 14:30');
    case 'object':
    case 'list':
      try {
        return JSON.parse(s) as Val;
      } catch {
        return no('no JSON');
      }
    default:
      return typed;
  }
}
/** A number that stands in a text with something else: "8 pcs". */
export function numberIn(typed: string): number | null {
  const m = /[+-]?\d+(\.\d+)?/.exec(typed.replace(/(?<=\d),(?=\d{3}(\D|$))/g, ''));
  return m && Number.isFinite(Number(m[0])) ? Number(m[0]) : null;
}
/** Cells of a spreadsheet or a CSV that somebody has pasted. */
export function pasted(text: string): readonly (readonly string[])[] {
  const t = text.replace(/\r\n?/g, '\n').replace(/\n$/, '');
  if (!t) return [];
  const first = t.split('\n', 1)[0]!;
  const by = first.includes('\t') ? '\t' : first.includes(';') && !first.includes(',') ? ';' : t.includes('\t') ? '\t' : first.includes(',') ? ',' : '\t';
  const rows: string[][] = [];
  let row: string[] = [];
  let cell = '';
  let quoted = false;
  for (let k = 0; k < t.length; k++) {
    const c = t[k]!;
    if (quoted) {
      if (c === '"' && t[k + 1] === '"') (cell += '"'), k++;
      else if (c === '"') quoted = false;
      else cell += c;
    } else if (c === '"' && !cell) quoted = true;
    else if (c === by) row.push(cell), (cell = '');
    else if (c === '\n') row.push(cell), rows.push(row), (row = []), (cell = '');
    else cell += c;
  }
  row.push(cell);
  rows.push(row);
  const n = Math.max(...rows.map((r) => r.length));
  return rows.map((r) => [...r, ...Array<string>(n - r.length).fill('')]);
}
export const asCells = (rows: readonly (readonly string[])[]): string => rows.map((r) => r.map((c) => (/[\t\n"]/.test(c) ? `"${c.replaceAll('"', '""')}"` : c)).join('\t')).join('\n');
export const asCsv = (rows: readonly (readonly string[])[]): string => `${rows.map((r) => r.map((c) => (/[,\n"]/.test(c) ? `"${c.replaceAll('"', '""')}"` : c)).join(',')).join('\r\n')}\r\n`;
/** Which kind all of these are, as far as their looks tell. */
export function guess(cells: readonly string[]): Cls {
  const all = cells.map((c) => c.trim()).filter((c) => c);
  const fits = (cls: Cls): boolean => all.every((c) => {
    try {
      return take(c, cls) !== null;
    } catch {
      return false;
    }
  });
  // a number with a zero in front is a code: 00431
  if (!all.length) return 'text';
  if (!all.some((c) => /^0\d/.test(c)) && fits('number')) return 'number';
  if (fits('date')) return 'date';
  if (fits('datetime')) return 'datetime';
  return all.every((c) => /^(yes|no|true|false)$/i.test(c)) ? 'logical' : 'text';
}
/** A name for formulas out of what people read. */
export function nameFrom(title: string): string {
  const n = title.trim().toLowerCase().replace(/[^\p{L}\p{N}_.]+/gu, '_').replace(/^_+|_+$/g, '');
  return /^[\p{L}_]/u.test(n) ? n : `n_${n}`;
}
export const SIGN: Readonly<Record<Cls, string>> = { number: 'number', text: 'text', logical: 'yes or no', date: 'date', datetime: 'date and time', object: 'JSON', list: 'list', any: 'mixed' };
