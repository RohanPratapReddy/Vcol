/** What `VDB_DO_TABLES` and `VDB_DO_DATABASES` say, and words for it. */

export interface FieldInfo {
  readonly name: string;
  readonly type: string;
  readonly unit?: string;
  readonly places?: number;
  readonly nullable?: boolean;
}

/** A rule in the block of a table: a small tree, `["ge", {"col": "amount"}, 1]`. */
export type Test = null | boolean | number | string | readonly Test[] | { readonly col: string; readonly path?: readonly (string | number)[] };

export interface ColumnRules {
  readonly not_null?: boolean;
  readonly default?: unknown;
  readonly values?: readonly unknown[];
  readonly ordered?: boolean;
  readonly shape?: readonly number[];
  /** What the stored values stand for where the file has no type of its own: bytes are a vector, a long decimal is a text. */
  readonly as?: string;
  /** The type as it was named when the table was made. */
  readonly source?: string;
  readonly identity?: unknown;
  readonly computed?: { readonly as?: string; readonly from?: readonly string[] };
}

export interface ForeignRule {
  readonly columns: readonly string[];
  readonly table: number | string;
  readonly to?: readonly string[];
  readonly on_delete?: string;
}

export interface TableRules {
  readonly key?: readonly string[];
  readonly unique?: readonly (readonly string[] | { readonly columns: readonly string[]; readonly test?: Test })[];
  readonly columns?: Readonly<Record<string, ColumnRules>>;
  readonly checks?: readonly { readonly name?: string; readonly test: Test }[];
  readonly foreign?: readonly ForeignRule[];
}

export interface TableInfo {
  readonly name: string;
  readonly number: number;
  readonly id: string;
  readonly rows: number;
  readonly bytes: number;
  readonly segments: number;
  readonly partitions: number;
  readonly version: number;
  readonly storage?: { readonly layout?: string; readonly by?: string; readonly kind?: string } | null;
  readonly columns: readonly FieldInfo[];
  readonly rules: TableRules | null;
  readonly read_only?: string;
}

export interface DatabaseInfo {
  readonly name: string;
  readonly number: number;
  readonly tables: number;
  readonly rows: number;
  readonly bytes: number;
}

/** What matters for showing, filtering and sorting a column. */
export type Kind = 'whole' | 'number' | 'bool' | 'date' | 'text' | 'json' | 'bytes' | 'other';

export interface GridColumn {
  readonly name: string;
  readonly kind: Kind;
  readonly type: string;
  readonly key: boolean;
  /** How wide it begins; without it that follows from its kind. */
  readonly width?: number;
  /** Only columns of a table: what a new value must look like, because the engine rounds and cuts without a word. */
  readonly input?: ColumnInput;
}

export interface ColumnInput {
  /** Digits behind the point; undefined: any number. */
  readonly places?: number;
  /** A date without a time. */
  readonly day?: boolean;
  readonly as?: string;
  /** null may not stand in it. */
  readonly need: boolean;
  /** What a new row gets without a value; null: nothing. */
  readonly start: string | null;
  /** Why nobody can write into it. */
  readonly locked?: string;
}

const KINDS: Readonly<Record<string, Kind>> = {
  decimal: 'number', fraction: 'number', bool: 'bool', datetime: 'date', text: 'text', char: 'text', enum: 'text',
  json: 'json', struct: 'json', bytes: 'bytes',
};

export function kindOf(f: FieldInfo, rules?: ColumnRules): Kind {
  if (rules?.as === 'bytes') return 'bytes';
  if (rules?.as === 'decimal') return 'number';
  if (/^[iu][1248]$/.test(f.type)) return 'whole';
  if (/^f[248]$/.test(f.type)) return 'number';
  return KINDS[f.type] ?? 'other';
}

export function typeOf(f: FieldInfo, rules?: ColumnRules): string {
  if (rules?.source) return rules.source.toUpperCase();
  if (rules?.as) return rules.as.toUpperCase();
  switch (kindOf(f)) {
    case 'whole':
      return 'INT';
    case 'number':
      return f.type.startsWith('f') && f.type !== 'fraction' ? 'FLOAT' : f.type.toUpperCase();
    case 'date':
      return f.unit !== undefined && 'YMWD'.includes(f.unit) ? 'DATE' : 'TIMESTAMP';
    default:
      return f.type.toUpperCase();
  }
}

export function gridColumns(t: TableInfo): GridColumn[] {
  const key = new Set(t.rules?.key ?? []);
  return t.columns.map((f) => {
    const c = t.rules?.columns?.[f.name];
    const kind = kindOf(f, c);
    const input: ColumnInput = {
      ...(f.type === 'decimal' && f.places !== undefined ? { places: f.places } : {}),
      ...(kind === 'date' && f.unit === 'D' ? { day: true } : {}),
      ...(c?.as ? { as: c.as } : {}),
      need: !!c?.not_null || key.has(f.name),
      start: c?.identity !== undefined ? 'next number' : c?.default !== undefined ? String(typeof c.default === 'object' ? JSON.stringify(c.default) : c.default) : null,
      ...(c?.computed ? { locked: 'It is calculated from other columns.' } : kind === 'bytes' || kind === 'other' ? { locked: `${typeOf(f, c)} cannot be typed.` } : {}),
    };
    return { name: f.name, kind, type: typeOf(f, c), key: key.has(f.name), input };
  });
}

/* ---- rules as words */

const value = (v: unknown): string => (typeof v === 'string' ? `'${v}'` : v === null ? 'null' : JSON.stringify(v));

const SIGNS: Readonly<Record<string, string>> = { eq: '=', ne: '<>', lt: '<', le: '<=', gt: '>', ge: '>=' };

export function testText(t: Test, inside = false): string {
  if (Array.isArray(t)) {
    const [op, ...args] = t as unknown as readonly [string, ...Test[]];
    const a = args.map((x) => testText(x, true));
    if (op in SIGNS) return `${a[0]} ${SIGNS[op]} ${a[1]}`;
    switch (op) {
      case 'and':
      case 'or': {
        const s = a.join(` ${op.toUpperCase()} `);
        return inside && a.length > 1 ? `(${s})` : s;
      }
      case 'not':
        return `NOT (${a[0]})`;
      case 'between':
        return `${a[0]} BETWEEN ${a[1]} AND ${a[2]}`;
      case 'in':
        return `${a[0]} IN (${a.slice(1).join(', ')})`;
      case 'is_null':
        return `${a[0]} IS NULL`;
      case 'not_null':
        return `${a[0]} IS NOT NULL`;
      case 'prefix':
        return `${a[0]} begins with ${a[1]}`;
      default:
        return `${op}(${a.join(', ')})`;
    }
  }
  if (t !== null && typeof t === 'object') {
    const c = t as { col: string; path?: readonly (string | number)[] };
    return [c.col, ...(c.path ?? [])].join('.');
  }
  return value(t);
}

export interface RuleLine {
  readonly kind: 'Key' | 'Unique' | 'Link' | 'Check' | 'Default' | 'Calculated';
  /** The name for DROP CONSTRAINT; missing: it cannot be removed as a rule. */
  readonly constraint?: string;
  readonly columns: string;
  readonly rule: string;
}

export function ruleLines(t: TableInfo, tables: readonly TableInfo[]): RuleLine[] {
  const r = t.rules;
  if (!r) return [];
  const out: RuleLine[] = [];
  if (r.key?.length) out.push({ kind: 'Key', constraint: `${t.name}_pkey`, columns: r.key.join(', '), rule: `each ${r.key.join(' and ')} only once` });
  for (const u of r.unique ?? []) {
    const plain = Array.isArray(u);
    const columns = (plain ? u : (u as { columns: readonly string[] }).columns) as readonly string[];
    const test = plain ? undefined : (u as { test?: Test }).test;
    out.push({ kind: 'Unique', constraint: `${t.name}_${columns.join('_')}_key`, columns: columns.join(', '), rule: 'each value only once' + (test === undefined ? '' : ` where ${testText(test)}`) });
  }
  for (const f of r.foreign ?? []) {
    out.push({ kind: 'Link', constraint: `${t.name}_${f.columns.join('_')}_fkey`, columns: f.columns.join(', '), rule: `must be ${linkWords(f)} ${linkedTable(f, tables)}` });
  }
  const columns = Object.entries(r.columns ?? {});
  for (const [name, c] of columns) {
    if (c.values) out.push({ kind: 'Check', columns: name, rule: `${name} IN (${c.values.map(value).join(', ')})` });
    if (c.shape) out.push({ kind: 'Check', columns: name, rule: `shape ${c.shape.join(' x ')}` });
  }
  for (const c of r.checks ?? []) out.push({ kind: 'Check', ...(c.name ? { constraint: c.name } : {}), columns: testColumns(c.test).join(', '), rule: testText(c.test) });
  for (const [name, c] of columns) {
    if (c.identity !== undefined) out.push({ kind: 'Default', columns: name, rule: 'next number' });
    else if (c.default !== undefined) out.push({ kind: 'Default', columns: name, rule: value(c.default) });
    if (c.computed) out.push({ kind: 'Calculated', columns: name, rule: c.computed.as ?? '' });
  }
  return out;
}

function linkWords(f: ForeignRule): string {
  const to = f.to?.join(', ');
  return to ? `${/^[aeiou]/i.test(to) ? 'an' : 'a'} ${to} of` : 'in';
}

function linkedTable(f: ForeignRule, tables: readonly TableInfo[]): string {
  return typeof f.table === 'string' ? f.table : (tables.find((t) => t.number === f.table)?.name ?? `table ${f.table}`);
}

function testColumns(t: Test, into = new Set<string>()): string[] {
  if (Array.isArray(t)) for (const x of t as readonly Test[]) testColumns(x, into);
  else if (t !== null && typeof t === 'object') into.add((t as { col: string }).col);
  return [...into];
}

export interface ColumnLine {
  readonly name: string;
  readonly type: string;
  readonly key: string;
  readonly empty: string;
  readonly default: string;
  readonly rule: string;
}

export function columnLines(t: TableInfo, tables: readonly TableInfo[]): ColumnLine[] {
  const key = new Set(t.rules?.key ?? []);
  const rules = ruleLines(t, tables);
  return t.columns.map((f) => {
    const mine = rules.filter((r) => r.columns === f.name);
    const c = t.rules?.columns?.[f.name];
    return {
      name: f.name,
      type: typeOf(f, c),
      key: key.has(f.name) ? 'yes' : '',
      empty: key.has(f.name) || c?.not_null ? 'no' : 'yes',
      default: mine.find((r) => r.kind === 'Default')?.rule ?? '',
      rule: mine
        .filter((r) => r.kind !== 'Default' && r.kind !== 'Key')
        .map((r) => (r.kind === 'Unique' ? 'unique' : r.rule))
        .join('; '),
    };
  });
}
