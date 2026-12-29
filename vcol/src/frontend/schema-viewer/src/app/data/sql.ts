/** The reading commands of a table. Every value from a person goes into the parameters, never into the text. */
import { Param, T } from '../wire/messages';
import { CUT } from './format';
import type { GridColumn, Kind } from './schema';

export const quote = (name: string): string => `"${name.replaceAll('"', '""')}"`;

export type TestName =
  | 'is' | 'is not' | 'more' | 'least' | 'less' | 'most' | 'one of' | 'contains' | 'begins' | 'ends' | 'true' | 'false' | 'empty' | 'filled';

export interface Condition {
  readonly column: string;
  readonly test: TestName;
  readonly value: string;
}

export interface Filter {
  readonly any: boolean;
  readonly conditions: readonly Condition[];
  /** Written by hand instead of the conditions; null: the conditions count. */
  readonly text: string | null;
}

export interface SortKey {
  readonly column: string;
  readonly down: boolean;
}

export const NO_FILTER: Filter = { any: false, conditions: [], text: null };

export const TEST_WORDS: Readonly<Record<TestName, string>> = {
  is: 'is', 'is not': 'is not', more: 'is more than', least: 'is at least', less: 'is less than', most: 'is at most', 'one of': 'is one of',
  contains: 'contains', begins: 'begins with', ends: 'ends with', true: 'is true', false: 'is false', empty: 'is empty', filled: 'is not empty',
};

const ORDERED: readonly TestName[] = ['is', 'is not', 'more', 'least', 'less', 'most', 'one of', 'empty', 'filled'];
const TESTS: Readonly<Record<Kind, readonly TestName[]>> = {
  whole: ORDERED,
  number: ORDERED,
  date: ORDERED,
  text: ['is', 'is not', 'contains', 'begins', 'ends', 'one of', 'empty', 'filled'],
  bool: ['true', 'false', 'empty', 'filled'],
  json: ['empty', 'filled'],
  bytes: ['empty', 'filled'],
  other: ['is', 'is not', 'empty', 'filled'],
};

export const testsOf = (kind: Kind): readonly TestName[] => TESTS[kind];
export const needsValue = (t: TestName): boolean => !['true', 'false', 'empty', 'filled'].includes(t);

export function sortWords(kind: Kind): readonly [up: string, down: string] {
  if (kind === 'date') return ['oldest first', 'newest first'];
  if (kind === 'text') return ['A to Z', 'Z to A'];
  if (kind === 'bool') return ['false first', 'true first'];
  return ['smallest first', 'largest first'];
}

export const canSort = (kind: Kind): boolean => kind !== 'json' && kind !== 'bytes';

/** What a person typed cannot be a value of this column. */
export class WrongValue extends Error {}

const LEAST = -(2n ** 63n);
const MOST = 2n ** 63n - 1n;

function param(typed: string, c: GridColumn): Param {
  const s = typed.trim();
  switch (c.kind) {
    case 'whole':
    case 'number':
      if (/^[+-]?\d+$/.test(s)) {
        const v = BigInt(s);
        return v < LEAST || v > MOST ? { type: T.DECIMAL, value: v.toString() } : { type: T.INT, value: v };
      }
      if (/^[+-]?(\d+\.\d*|\.\d+)$/.test(s)) return { type: T.DECIMAL, value: s.replace(/^\+/, '') };
      if (/^[+-]?(\d+\.?\d*|\.\d+)e[+-]?\d+$/i.test(s)) return { type: T.FLOAT, value: Number(s) };
      throw new WrongValue(s ? `${c.name}: "${s}" is not a number` : `${c.name}: a number is missing`);
    case 'date':
      if (!/^-?\d{4,}-\d\d(-\d\d([ T]\d\d:\d\d(:\d\d(\.\d+)?)?.*)?)?$/.test(s)) throw new WrongValue(`${c.name}: a date looks like 2026-12-31`);
      return { type: T.DATE, value: s };
    default:
      return { type: T.TEXT, value: typed };
  }
}

const like = (s: string): string => s.replace(/[!%_]/g, '!$&');

export interface Where {
  readonly sql: string;
  readonly params: readonly Param[];
}

const NOWHERE: Where = { sql: '', params: [] };

export function where(f: Filter, columns: readonly GridColumn[]): Where {
  if (f.text !== null) return f.text.trim() ? { sql: ` WHERE (${f.text}\n)`, params: [] } : NOWHERE; // the new line ends a comment
  const params: Param[] = [];
  const put = (p: Param): string => `$${params.push(p)}`;
  const parts = f.conditions.map((k) => {
    const c = columns.find((x) => x.name === k.column);
    if (!c) throw new WrongValue(`there is no column ${k.column} any more`);
    const q = quote(c.name);
    const v = k.value;
    switch (k.test) {
      case 'is':
        return `${q} = ${put(param(v, c))}`;
      case 'is not':
        return `${q} IS DISTINCT FROM ${put(param(v, c))}`;
      case 'more':
        return `${q} > ${put(param(v, c))}`;
      case 'least':
        return `${q} >= ${put(param(v, c))}`;
      case 'less':
        return `${q} < ${put(param(v, c))}`;
      case 'most':
        return `${q} <= ${put(param(v, c))}`;
      case 'one of': {
        const all = v.split(',').map((x) => x.trim()).filter((x) => x);
        if (!all.length) throw new WrongValue(`${c.name}: write the values with commas between them`);
        return `${q} IN (${all.map((x) => put(param(x, c))).join(', ')})`;
      }
      case 'contains':
        return `${q} ILIKE ${put({ type: T.TEXT, value: `%${like(v)}%` })} ESCAPE '!'`;
      case 'begins':
        return `${q} ILIKE ${put({ type: T.TEXT, value: `${like(v)}%` })} ESCAPE '!'`;
      case 'ends':
        return `${q} ILIKE ${put({ type: T.TEXT, value: `%${like(v)}` })} ESCAPE '!'`;
      case 'true':
        return `${q} = true`;
      case 'false':
        return `${q} = false`;
      case 'empty':
        return `${q} IS NULL`;
      case 'filled':
        return `${q} IS NOT NULL`;
    }
  });
  return parts.length ? { sql: ` WHERE ${parts.join(f.any ? ' OR ' : ' AND ')}`, params } : NOWHERE;
}

/** The conditions as somebody would write them, to go on from there by hand. */
export function whereText(f: Filter, columns: readonly GridColumn[]): string {
  const w = where({ ...f, text: null }, columns);
  return w.sql.replace(/^ WHERE /, '').replace(/"(?:[^"]|"")*"|\$(\d+)/g, (all: string, no?: string) => {
    if (no === undefined) return all; // a name in quotes
    const p = w.params[Number(no) - 1];
    if (!p) return all;
    return p.type === T.TEXT || p.type === T.DATE ? `'${String(p.value).replaceAll("'", "''")}'` : String(p.value);
  });
}

/**
 * The key goes behind the chosen columns, so that rows with the same values always come in the same order.
 * The names carry the table: without it they would mean the shortened texts of `selectList`.
 */
export function orderBy(sort: readonly SortKey[], columns: readonly GridColumn[], table: string): string {
  if (!sort.length) return '';
  const at = (name: string): string => `${quote(table)}.${quote(name)}`;
  const used = new Set(sort.map((s) => s.column));
  const keys = columns.filter((c) => c.key && !used.has(c.name)).map((c) => at(c.name));
  return ` ORDER BY ${[...sort.map((s) => at(s.column) + (s.down ? ' DESC' : '')), ...keys].join(', ')}`;
}

/** The columns for the grid: of long texts only the beginning, of bytes only how many. No columns known: all of a view. */
export function selectList(columns: readonly GridColumn[]): string {
  if (!columns.length) return '*';
  return columns
    .map((c) => {
      const q = quote(c.name);
      if (c.kind === 'text') return `left(${q}, ${CUT + 1}) AS ${q}`;
      if (c.kind === 'bytes') return `octet_length(${q}) AS ${q}`;
      return q;
    })
    .join(', ');
}
