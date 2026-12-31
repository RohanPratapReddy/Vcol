import type { GridColumn, TableInfo } from './schema';
import { gridColumns } from './schema';
import { quote } from './sql';
import type { JsonValue } from '../state/runner';

/** A command of a query that is tried. */
export interface Part {
  readonly kind: string;
  readonly sql: string;
}

/** The table whose rows a command changes. */
export interface Target {
  readonly table: string;
  /** null: the one that is in use then. */
  readonly database: string | null;
}

/** What a command would do to one row. */
export interface RowEffect {
  readonly what: 'added' | 'changed' | 'deleted' | 'same';
  readonly now: readonly JsonValue[];
  /** As it was before the command; null: it was not there, or nobody can say which one it was. */
  readonly was: readonly JsonValue[] | null;
}

export interface Effect {
  readonly columns: readonly GridColumn[];
  readonly rows: readonly RowEffect[];
  /** How many rows it would be; only the first ones are here. */
  readonly all: number;
}

/** So many rows of a command are shown before and after. */
export const SHOWN = 200;

const NAME = String.raw`(?:"(?:[^"]|"")+"|[\p{L}_][\p{L}\p{N}_$]*)`;
const CHANGE = new RegExp(String.raw`^(?:UPDATE|DELETE\s+FROM|INSERT\s+(?:OR\s+\w+\s+)?INTO|REPLACE\s+INTO)\s+(${NAME})(?:\s*\.\s*(${NAME}))?(?=[\s(;]|$)`, 'iu');
const USE = new RegExp(String.raw`^USE\s+(${NAME})\s*$`, 'iu');
const plain = (s: string): string => (s.startsWith('"') ? s.slice(1, -1).replaceAll('""', '"') : s);

/** Commands whose rows can be asked for by RETURNING. Everything unusual is left as it is: then only the number of rows is shown. */
export function targetOf(p: Part): Target | null {
  if (!/^(update|delete|insert|replace)\b/.test(p.kind) || /\bRETURNING\b|\bKEEP\s+VERSION\b/i.test(p.sql)) return null;
  const m = CHANGE.exec(p.sql);
  if (!m) return null;
  return m[2] ? { database: plain(m[1]!), table: plain(m[2]) } : { database: null, table: plain(m[1]!) };
}

export function usedBy(p: Part): string | null {
  const m = USE.exec(p.sql);
  return m ? plain(m[1]!) : null;
}

export const withRows = (p: Part): string => `${p.sql}\nRETURNING *`;

const text = (s: string): string => `'${s.replaceAll("'", "''")}'`;

function literalOf(v: JsonValue | undefined, c: GridColumn): string | null {
  if (typeof v === 'boolean') return v ? 'TRUE' : 'FALSE';
  if (typeof v === 'number') return String(v);
  if (typeof v !== 'string' || c.kind === 'json' || c.kind === 'bytes') return null;
  // a whole number that JavaScript would round comes as a text
  return (c.kind === 'whole' || c.kind === 'number') && /^-?\d+(\.\d+)?$/.test(v) ? v : text(v);
}

/** The rows that a command gave, cut to the columns of its table: UPDATE .. FROM gives those of the other tables behind them. */
export function own(info: TableInfo, columns: readonly string[], rows: readonly (readonly JsonValue[])[]): readonly (readonly JsonValue[])[] | null {
  const n = info.columns.length;
  return info.columns.every((c, k) => columns[k] === c.name) ? rows.slice(0, SHOWN).map((r) => r.slice(0, n)) : null;
}

/** Asks for the same rows by their key, to be run right before the command. null: the table has no key. */
export function before(t: Target, info: TableInfo, rows: readonly (readonly JsonValue[])[]): string | null {
  const all = gridColumns(info);
  const keys = all.flatMap((c, k) => (c.key ? [{ c, k }] : []));
  if (!keys.length || !rows.length) return null;
  const lines: string[] = [];
  for (const r of rows) {
    const values = keys.map(({ c, k }) => literalOf(r[k], c));
    if (values.some((v) => v === null)) return null;
    lines.push(keys.length === 1 ? values[0]! : `(${keys.map(({ c }, k) => `${quote(c.name)} = ${values[k]}`).join(' AND ')})`);
  }
  const name = `${t.database === null ? '' : `${quote(t.database)}.`}${quote(t.table)}`;
  return `SELECT * FROM ${name} WHERE ${keys.length === 1 ? `${quote(keys[0]!.c.name)} IN (${lines.join(', ')})` : lines.join(' OR ')}`;
}

export function effectOf(kind: string, info: TableInfo, now: readonly (readonly JsonValue[])[], was: readonly (readonly JsonValue[])[] | null, all: number): Effect {
  const columns = gridColumns(info);
  if (kind.startsWith('delete')) return { columns, all, rows: now.map((r) => ({ what: 'deleted', now: r, was: null })) };
  const keys = columns.flatMap((c, k) => (c.key ? [k] : []));
  const keyOf = (r: readonly JsonValue[]): string => JSON.stringify(keys.map((k) => r[k]));
  const old = new Map((was ?? []).map((r) => [keyOf(r), r] as const));
  return {
    columns,
    all,
    rows: now.map((r) => {
      const o = keys.length ? (old.get(keyOf(r)) ?? null) : null;
      const same = o !== null && o.every((v, k) => JSON.stringify(v) === JSON.stringify(r[k]));
      return { what: same ? 'same' : o || kind.startsWith('update') ? 'changed' : 'added', now: r, was: o };
    }),
  };
}
