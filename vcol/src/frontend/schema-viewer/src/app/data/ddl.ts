/** Commands that change the build of a table. What the person sees before it runs is exactly what runs. */
import { TableInfo, typeOf } from './schema';
import { WrongValue } from './sql';

/** Words that mean something else without quotes (tried in the engine, 2026-12-29), and some that other databases would read otherwise. */
const RESERVED = new Set(
  ('all and any as between case cast check collate constraint cross distinct else end except exists fetch for foreign from full group having ilike in inner intersect into is join ' +
    'left like limit natural not offset on or order outer over primary returning right select set then union unique using values when where window with ' +
    'array asc by column create current_date current_time current_timestamp default delete desc drop false grant index insert interval key lateral null references row rows table to true update user').split(' '),
);

export const name = (s: string): string => (/^[a-z_][a-z0-9_]*$/.test(s) && !RESERVED.has(s) ? s : `"${s.replaceAll('"', '""')}"`);
export const text = (s: string): string => `'${s.replaceAll("'", "''")}'`;

export const TYPES = [
  'INT', 'BIGINT', 'SMALLINT', 'DECIMAL(10,2)', 'NUMERIC', 'FLOAT', 'TEXT', 'BOOLEAN', 'DATE', 'TIMESTAMP', 'TIME', 'JSON', 'UUID', 'BLOB',
] as const;

export const NEXT = 'next number';

export type RuleKind = '' | 'unique' | 'link' | '>' | '>=' | '<' | '<=' | 'in';
export const RULE_WORDS: readonly (readonly [RuleKind, string])[] = [
  ['', ''], ['unique', 'each only once'], ['link', 'must be in'], ['>', 'more than'], ['>=', 'at least'], ['<', 'less than'], ['<=', 'at most'], ['in', 'one of'],
];

export interface Draft {
  readonly name: string;
  readonly type: string;
  readonly key: boolean;
  readonly empty: boolean;
  readonly start: string;
  readonly rule: RuleKind;
  /** Of a link `table.column` as JSON, else what was typed. */
  readonly value: string;
}

export const newDraft = (more: Partial<Draft> = {}): Draft => ({ name: '', type: 'TEXT', key: false, empty: true, start: '', rule: '', value: '', ...more });

/** `next number` means something only for a key that is a whole number. */
export function changed(d: Draft, more: Partial<Draft>): Draft {
  const now = { ...d, ...more };
  return now.start === NEXT && !(now.key && isWhole(now.type)) ? { ...now, start: '' } : now;
}

export const isNumber = (type: string): boolean => /^(INT|BIGINT|SMALLINT|DECIMAL|NUMERIC|FLOAT)/.test(type);
export const isWhole = (type: string): boolean => /^(INT|BIGINT|SMALLINT)$/.test(type);

/** A fixed value as the engine writes it. */
export function literal(typed: string, type: string, of: string): string {
  const s = typed.trim();
  if (/^null$/i.test(s)) return 'NULL';
  if (isNumber(type)) {
    if (!/^[+-]?(\d+\.?\d*|\.\d+)$/.test(s)) throw new WrongValue(`${of}: "${s}" is not a number`);
    if (isWhole(type) && !/^[+-]?\d+$/.test(s)) throw new WrongValue(`${of}: "${s}" is not a whole number`);
    return s;
  }
  if (type === 'BOOLEAN') {
    if (!/^(true|false)$/i.test(s)) throw new WrongValue(`${of}: true or false`);
    return s.toLowerCase();
  }
  if (type === 'BLOB') throw new WrongValue(`${of}: bytes have no value to begin with`);
  // 'open' and open mean the same here
  return text(/^'.*'$/s.test(s) ? s.slice(1, -1).replaceAll("''", "'") : s);
}

export interface LinkTarget {
  readonly table: string;
  readonly column: string;
}

function ruleText(d: Draft): string {
  const n = name(d.name);
  switch (d.rule) {
    case '':
      return '';
    case 'unique':
      return ' UNIQUE';
    case 'link': {
      if (!d.value) throw new WrongValue(`${d.name}: choose the table it belongs to`);
      const to = JSON.parse(d.value) as LinkTarget;
      return ` REFERENCES ${name(to.table)} (${name(to.column)})`;
    }
    case 'in': {
      const all = d.value.split(',').map((x) => x.trim()).filter((x) => x);
      if (!all.length) throw new WrongValue(`${d.name}: write the values with commas between them`);
      return ` CHECK (${n} IN (${all.map((x) => literal(x, d.type, d.name)).join(', ')}))`;
    }
    default:
      if (!d.value.trim()) throw new WrongValue(`${d.name}: the value of the rule is missing`);
      return ` CHECK (${n} ${d.rule} ${literal(d.value, d.type, d.name)})`;
  }
}

export function columnText(d: Draft, soleKey: boolean): string {
  if (!d.name.trim()) throw new WrongValue('A column has no name yet.');
  let s = `${name(d.name)} ${d.type}`;
  if (d.key && soleKey) s += ' PRIMARY KEY';
  const next = d.start.trim().toLowerCase() === NEXT;
  if (next) {
    if (!isWhole(d.type) || !d.key) throw new WrongValue(`${d.name}: "${NEXT}" works only for a key that is a whole number`);
    s += ' AUTO_INCREMENT';
  }
  if (!d.empty && !(d.key && soleKey)) s += ' NOT NULL';
  if (!next && d.start.trim()) s += ` DEFAULT ${literal(d.start, d.type, d.name)}`;
  return s + ruleText(d);
}

export function createTable(table: string, drafts: readonly Draft[]): string {
  if (!table.trim()) throw new WrongValue('The table has no name yet.');
  if (!drafts.length) throw new WrongValue('A table needs a column.');
  const seen = new Set<string>();
  for (const d of drafts) {
    const n = d.name.toLowerCase();
    if (n && seen.has(n)) throw new WrongValue(`Two columns are called ${d.name}.`);
    seen.add(n);
  }
  const keys = drafts.filter((d) => d.key);
  const lines = drafts.map((d) => columnText(d, keys.length === 1));
  if (keys.length > 1) lines.push(`PRIMARY KEY (${keys.map((d) => name(d.name)).join(', ')})`);
  return `CREATE TABLE ${name(table)} (\n  ${lines.join(',\n  ')}\n)`;
}

/** Only what is different, one command each. `was` comes from `draftOf`. */
export function alterColumn(table: string, was: Draft, now: Draft): string[] {
  const t = `ALTER TABLE ${name(table)}`;
  const out: string[] = [];
  if (!now.name.trim()) throw new WrongValue('The column needs a name.');
  if (now.name !== was.name) out.push(`${t} RENAME COLUMN ${name(was.name)} TO ${name(now.name)}`);
  const c = `${t} ALTER COLUMN ${name(now.name)}`;
  if (now.type !== was.type) out.push(`${c} TYPE ${now.type}`);
  if (now.start.trim() !== was.start.trim()) out.push(now.start.trim() ? `${c} SET DEFAULT ${literal(now.start, now.type, now.name)}` : `${c} DROP DEFAULT`);
  if (now.empty !== was.empty) out.push(`${c} ${now.empty ? 'DROP' : 'SET'} NOT NULL`);
  return out;
}

const STORED: Readonly<Record<string, string>> = { i1: 'SMALLINT', i2: 'SMALLINT', i4: 'INT', i8: 'BIGINT', f2: 'FLOAT', f4: 'FLOAT', f8: 'FLOAT', bool: 'BOOLEAN', bytes: 'BLOB' };

export function draftOf(t: TableInfo, column: string): Draft {
  const f = t.columns.find((x) => x.name === column);
  const c = t.rules?.columns?.[column];
  const key = t.rules?.key?.includes(column) ?? false;
  const type = !f ? 'TEXT' : f.type === 'decimal' ? `DECIMAL(18,${f.places ?? 0})` : (STORED[c?.as ?? f.type] ?? typeOf(f, c));
  const start = c?.identity !== undefined ? NEXT : c?.default === undefined ? '' : typeof c.default === 'object' ? JSON.stringify(c.default) : String(c.default);
  return newDraft({ name: column, type, key, empty: !(c?.not_null || key), start });
}

/** Tables whose key is one column: only to those a column can be linked. */
export function targets(tables: readonly TableInfo[]): LinkTarget[] {
  return tables.flatMap((t) => (t.rules?.key?.length === 1 ? [{ table: t.name, column: t.rules.key[0]! }] : []));
}

export type NewRule =
  | { readonly kind: 'check'; readonly test: string }
  | { readonly kind: 'key' | 'unique'; readonly columns: readonly string[] }
  | { readonly kind: 'link'; readonly column: string; readonly to: LinkTarget | null };

export function addRule(t: TableInfo, r: NewRule): string {
  const s = `ALTER TABLE ${name(t.name)} ADD`;
  switch (r.kind) {
    case 'check': {
      if (!r.test.trim()) throw new WrongValue('Write the condition, for example: amount > 0');
      // a name of its own, or it could never be removed: the engine calls all others "check"
      const used = new Set(t.rules?.checks?.map((c) => c.name));
      let n = 1;
      while (used.has(`${t.name}_check_${n}`)) n++;
      return `${s} CONSTRAINT ${name(`${t.name}_check_${n}`)} CHECK (${r.test.trim()})`;
    }
    case 'link':
      if (!r.column || !r.to) throw new WrongValue('Choose the column and the table it belongs to.');
      return `${s} FOREIGN KEY (${name(r.column)}) REFERENCES ${name(r.to.table)} (${name(r.to.column)})`;
    default:
      if (!r.columns.length) throw new WrongValue('Choose at least one column.');
      return `${s} ${r.kind === 'key' ? 'PRIMARY KEY' : 'UNIQUE'} (${r.columns.map(name).join(', ')})`;
  }
}

export const dropRule = (t: TableInfo, constraint: string): string => `ALTER TABLE ${name(t.name)} DROP CONSTRAINT ${name(constraint)}`;
export const dropColumn = (t: TableInfo, column: string): string => `ALTER TABLE ${name(t.name)} DROP COLUMN ${name(column)}`;
export const renameTable = (from: string, to: string): string => `ALTER TABLE ${name(from)} RENAME TO ${name(to)}`;
/** What the table is now stays as a version. */
export const restoreTable = (table: string, version: number): string => `RESTORE TABLE ${name(table)} TO VERSION ${version} KEEP VERSION`;
export const dropTable = (table: string): string => `DROP TABLE ${name(table)}`;
