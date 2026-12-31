import { computed, signal } from '@angular/core';
import { CODE, VcolError } from '../../packages/common/wire/connection';
import type { Link, Place, UseOptions } from '../../packages/common/wire/link';
import { nameOf } from '../../packages/common/wire/link';
import { Cls, Look, Val } from './values';

export interface Column {
  readonly name: string;
  readonly type: Cls;
}
export interface Table {
  readonly name: string;
  readonly database: string;
  readonly rows: number;
  readonly columns: readonly Column[];
  /** What makes a row unique, as the file says it. */
  readonly key: readonly string[];
  /** Why its rows cannot be changed; '': they can. */
  readonly fixed: string;
  readonly bytes: number;
}
export interface Facts {
  /** A database can keep formulas up to date; a plain file cannot. */
  readonly database: boolean;
  readonly bytes: number;
  readonly tables: readonly Table[];
  readonly programs: readonly { readonly name: string; readonly kind: string; readonly approved: boolean }[];
}

export type KindOf = 'dataset' | 'table' | 'link' | 'summary' | 'input' | 'sheet' | 'page';
export type Far = readonly [table: string, column: string];
export type Cond =
  | { readonly column: string; readonly is: string; readonly value?: Val; readonly values?: readonly Val[]; readonly from?: Val; readonly to?: Val; readonly count?: number; readonly percent?: boolean }
  | { readonly all: readonly Cond[] }
  | { readonly any: readonly Cond[] }
  | { readonly not: Cond };
export interface Step {
  readonly do: string;
  readonly off?: boolean;
  readonly [name: string]: unknown;
}
export type By = string | { readonly column: string; readonly unit?: string; readonly step?: number; readonly name?: string };
export type Measure = { readonly summary: number; readonly name?: string } | { readonly column?: string; readonly do: string; readonly name?: string } | { readonly formula: string; readonly name?: string };
export interface ChartOf {
  readonly kind: string;
  readonly x?: By;
  readonly y?: Measure | readonly (Measure | { readonly column: string })[];
  readonly series?: By;
  readonly size?: string;
  readonly limit?: number;
  readonly count?: number;
  readonly step?: number;
  readonly sort?: string;
  readonly compare?: Cond;
}
/** What the engine does not know, and only the drawing: it stands beside the chart. */
export interface Drawn {
  readonly names?: 'end' | 'list' | 'none';
  readonly zero?: boolean;
  readonly grid?: boolean;
  readonly thousands?: boolean;
  readonly from?: number;
  readonly to?: number;
  readonly look?: Look;
  readonly pattern?: boolean;
  readonly words?: boolean;
  readonly note?: string;
  readonly ends?: boolean;
  readonly gap?: 'gap' | 'zero' | 'join';
  readonly running?: boolean;
  readonly shares?: 'place' | 'all';
  readonly small?: boolean;
  readonly before?: boolean;
  readonly mean?: boolean;
  readonly goal?: number;
  readonly trend?: boolean;
  readonly band?: readonly [number, number];
  readonly moving?: number;
  readonly median?: boolean;
  readonly year?: boolean;
  readonly ahead?: number;
  /** The other way round: smallest first, Z to A. */
  readonly turned?: boolean;
  readonly said?: readonly { readonly at: Val; readonly text: string }[];
}
export interface Dim {
  readonly column: string;
  readonly unit?: string;
}
export interface Block {
  readonly id: number;
  readonly width: number;
  readonly kind: string;
  readonly title?: string;
  readonly about?: string;
  readonly without?: readonly number[];
  readonly marks?: 'part' | 'filter' | 'stay';
  readonly summary?: number;
  readonly compare?: 'before' | Cond;
  readonly line?: string;
  readonly date?: string;
  readonly table?: string;
  readonly steps?: readonly Step[];
  readonly chart?: ChartOf;
  readonly drawn?: Drawn;
  readonly sheet?: number;
  readonly count?: number;
  readonly down?: readonly (string | Dim)[];
  readonly across?: readonly (string | Dim)[];
  readonly values?: readonly Measure[];
  readonly totals?: boolean;
  /** How a pivot table looks: member of this app, kept by the engine. */
  readonly cross?: CrossLook;
  readonly input?: number;
  readonly lines?: readonly LineOf[];
  readonly rows?: Axis;
  readonly columns?: Axis;
  readonly of?: number;
  readonly text?: string;
  readonly column?: string;
  readonly row?: Readonly<Record<string, Val>>;
}
export interface CrossLook {
  readonly shown?: 'numbers' | 'row' | 'all';
  readonly right?: boolean;
  readonly below?: boolean;
  readonly share?: boolean;
  readonly colours?: 'none' | 'scale' | 'bar';
  readonly closed?: boolean;
  readonly shows?: readonly ShowsOf[];
}
/** How one value of a pivot table is shown beside the number itself. */
export interface ShowsOf {
  readonly name: string;
  readonly as: 'value' | 'all' | 'row' | 'column' | 'level' | 'difference' | 'change' | 'running' | 'moving' | 'place';
  readonly against?: 'before' | 'first' | 'year';
}
export interface LineOf {
  readonly name: string;
  readonly title?: string;
  readonly look?: Look;
  readonly formula?: string;
  readonly summary?: number;
  readonly value?: Val;
}
export interface Axis {
  readonly input: number;
  readonly values?: readonly Val[];
  readonly from?: number;
  readonly to?: number;
  readonly step?: number;
}
export interface ChoiceOf {
  readonly id: number;
  readonly kind: 'list' | 'buttons' | 'period' | 'range' | 'search';
  readonly column: Far;
  readonly title?: string;
  readonly start?: Val;
  readonly pages?: 'one' | 'all';
  /** Only one value at a time. */
  readonly single?: boolean;
}
export interface PageOf {
  readonly title?: string;
  readonly about?: string;
  readonly rows: readonly (readonly Block[])[];
  readonly choices?: readonly ChoiceOf[];
  readonly inputs?: readonly number[];
}
export interface SheetOf {
  readonly title?: string;
  readonly about?: string;
  readonly table: string;
  readonly steps?: readonly Step[];
  readonly formats?: readonly Format[];
  readonly look?: Readonly<Record<string, Look>>;
  readonly chart?: ChartOf;
}
export interface Format {
  readonly kind: 'rule' | 'scale' | 'bar' | 'icons';
  readonly columns?: readonly string[];
  readonly where?: Cond;
  readonly style?: Readonly<Record<string, Val>>;
  readonly off?: boolean;
  readonly stop?: boolean;
}
export interface SummaryOf {
  readonly title?: string;
  readonly about?: string;
  readonly table: string;
  readonly formula: string;
  readonly look?: Look;
}
export interface InputOf {
  readonly title?: string;
  readonly about?: string;
  readonly value: Val;
  readonly min?: number;
  readonly max?: number;
  readonly step?: number;
  readonly values?: readonly Val[];
  readonly look?: Look;
}
export interface LinkOf {
  readonly title?: string;
  readonly about?: string;
  readonly from: Far;
  readonly to: Far;
}
export interface TableOf {
  readonly title?: string;
  readonly about?: string;
  readonly columns: readonly (readonly [string, Cls])[];
  readonly key?: readonly string[];
  readonly label?: string;
  readonly look?: Readonly<Record<string, Look>>;
}
export interface DatasetOf {
  readonly title?: string;
  readonly about?: string;
  readonly database?: string;
  readonly first?: number;
  readonly pages?: readonly number[];
  readonly colours?: Readonly<Record<string, Readonly<Record<string, number>>>>;
  readonly sets?: readonly { readonly name: string; readonly values: Readonly<Record<string, Val>> }[];
}
export interface Texts {
  dataset: DatasetOf;
  table: TableOf;
  link: LinkOf;
  summary: SummaryOf;
  input: InputOf;
  sheet: SheetOf;
  page: PageOf;
}
export interface Obj<K extends KindOf = KindOf> {
  readonly number: number;
  readonly kind: K;
  readonly name: string;
  readonly text: Texts[K];
}
export interface Missing {
  readonly number: number;
  readonly table: string;
  readonly column?: string;
  readonly state: 'missing' | 'renamed' | 'type';
  readonly to?: string;
  readonly perhaps?: string;
  readonly was?: string;
  readonly is?: string;
}
export interface Trouble {
  readonly number: number;
  readonly kind: KindOf;
  readonly name: string;
  readonly why: string;
  readonly stops: boolean;
}
interface Listed {
  readonly revision: number;
  readonly next: number;
  readonly writable: boolean;
  readonly other_file?: boolean;
  readonly objects: readonly { readonly number: number; readonly kind: KindOf; readonly name: string }[];
  readonly missing: readonly Missing[];
  readonly problems?: readonly Trouble[];
}

/** Rows of a question to the engine. */
export interface Got {
  readonly columns: readonly Column[];
  readonly rows: readonly (readonly Val[])[];
  readonly more?: boolean;
  readonly total?: number;
  readonly totals?: readonly { readonly name: string; readonly column: string | null; readonly value: Val }[];
  readonly formats?: readonly { readonly format: number; readonly kind: string; readonly column: string | null; readonly style: Readonly<Record<string, Val>> | null; readonly rows?: readonly number[]; readonly parts?: readonly (number | null)[] }[];
}
export interface Drawing {
  readonly kind: string;
  readonly x?: { readonly name: string; readonly type: Cls; readonly values: readonly Val[] };
  readonly series?: readonly { readonly name: Val; readonly values: readonly Val[] }[];
  readonly steps?: readonly (readonly [number, number])[];
  readonly more?: boolean;
  readonly fields?: readonly string[];
  readonly names?: readonly string[];
  readonly points?: readonly (readonly Val[])[];
  readonly all?: number;
  readonly name?: string;
  readonly step?: number;
  readonly edges?: readonly number[];
  readonly counts?: readonly number[];
  readonly boxes?: readonly (readonly Val[])[];
  readonly value?: Val;
  readonly compare?: Val;
  readonly change?: number | null;
}
export interface Ran<A = unknown> {
  readonly revision: number;
  readonly block?: number;
  readonly kind?: string;
  readonly answer: A;
  readonly part?: A;
  readonly not_reached?: readonly { readonly choice: string; readonly why: string }[];
}
export interface Fn {
  readonly name: string;
  readonly group: string;
  readonly args: readonly { readonly name: string; readonly type: string; readonly optional?: boolean; readonly repeat?: number }[];
  readonly returns: string;
  readonly text: string;
}
export interface Catalog {
  readonly functions: readonly Fn[];
  readonly steps: readonly { readonly name: string; readonly text: string }[];
  readonly aggregates: readonly { readonly name: string; readonly text: string }[];
}
export interface Checked {
  readonly ok: boolean;
  readonly type?: Cls;
  readonly error?: string;
  readonly at?: number | null;
}
/** A row that is changed, as it goes to the service: found by its key, or by its place, and only when it still says `old`. */
export interface RowChange {
  readonly row: number;
  readonly key?: Readonly<Record<string, Val>>;
  readonly old?: Readonly<Record<string, Val>>;
  readonly now?: Readonly<Record<string, Val>>;
  readonly what: 'changed' | 'new' | 'gone';
}

export const nameOfBy = (b: By): string => (typeof b === 'string' ? b : (b.name ?? b.column));
export const columnOfBy = (b: By): string => (typeof b === 'string' ? b : b.column);
export const unitOf = (b?: By): string | undefined => (b && typeof b === 'object' ? b.unit : undefined);
export const listOf = <T>(x: T | readonly T[] | undefined): readonly T[] => (x === undefined ? [] : Array.isArray(x) ? (x as readonly T[]) : [x as T]);

/** One data file, and what is said about it. */
export class Dataset {
  readonly name: string;
  readonly facts = signal<Facts | null>(null);
  readonly revision = signal(0);
  readonly next = signal(1);
  readonly writable = signal(true);
  readonly foreign = signal(false);
  readonly missing = signal<readonly Missing[]>([]);
  readonly problems = signal<readonly Trouble[]>([]);
  readonly objects = signal<readonly Obj[]>([]);
  readonly catalog = signal<Catalog | null>(null);
  /** What this reader has set in place of the values that are kept. */
  readonly tried = signal<Readonly<Record<string, Val>>>({});
  /** One more whenever the data may have changed. */
  readonly state = signal(0);
  readonly tables = computed(() => this.facts()?.tables ?? []);
  readonly rows = computed(() => this.tables().reduce((a, t) => a + t.rows, 0));
  readonly summaries = computed(() => this.of('summary'));
  readonly inputs = computed(() => this.of('input'));
  readonly links = computed(() => this.of('link'));
  readonly sheets = computed(() => this.of('sheet'));
  readonly self = computed(() => this.of('dataset')[0] ?? null);
  readonly pages = computed(() => {
    const at = new Map((this.self()?.text.pages ?? []).map((n, k) => [n, k]));
    return [...this.of('page')].sort((a, b) => (at.get(a.number) ?? 1e9 + a.number) - (at.get(b.number) ?? 1e9 + b.number));
  });
  /** Values of the inputs: `parameters` of every question. */
  readonly parameters = computed<Readonly<Record<string, Val>>>(() => Object.fromEntries(this.inputs().map((i) => [i.name, this.tried()[i.name] ?? i.text.value])));

  constructor(
    readonly link: Link,
    readonly place: Place,
  ) {
    this.name = nameOf(place.path);
  }
  private of<K extends KindOf>(kind: K): readonly Obj<K>[] {
    return this.objects().filter((o): o is Obj<K> => o.kind === kind);
  }
  ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, o?: UseOptions): Promise<R> {
    return this.link.use<R>('pages', this.place, q, o);
  }
  blocks<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, o?: UseOptions): Promise<R> {
    return this.link.use<R>('blocks', this.place, { parameters: this.parameters(), ...q }, o);
  }
  rowsOf(table: string, steps: readonly unknown[], o: { start?: number; count?: number; total?: boolean; formats?: readonly Format[]; stop?: AbortSignal } = {}): Promise<Got> {
    const { stop, ...q } = o;
    return this.blocks<Got>({ do: 'run', table, steps: this.whole(steps), ...q, ...(q.formats ? { formats: q.formats } : {}) }, { stop });
  }
  async load(): Promise<void> {
    const [facts] = await Promise.all([this.ask<Facts>({ do: 'facts' }), this.loadPages(), this.catalog() ? null : this.link.use<Catalog>('blocks', this.place, { do: 'catalog' }).then((c) => this.catalog.set(c))]);
    this.facts.set(facts);
    this.state.update((n) => n + 1);
  }
  async loadPages(): Promise<void> {
    const l = await this.ask<Listed>({ do: 'list', check: true });
    const had = new Map(this.objects().map((o) => [o.number, o]));
    const same = l.revision === this.revision() && l.objects.every((o) => had.has(o.number));
    let all: readonly Obj[] = this.objects();
    if (!same) {
      const out: Obj[] = [];
      for (let k = 0; k < l.objects.length; k += 8) out.push(...(await Promise.all(l.objects.slice(k, k + 8).map(async (o) => ({ number: o.number, kind: o.kind, name: o.name, text: (await this.ask<{ text: Texts[KindOf] }>({ do: 'get', number: o.number })).text }) as Obj))));
      all = out;
    }
    this.objects.set(all);
    this.revision.set(l.revision);
    this.next.set(l.next);
    this.writable.set(l.writable);
    this.foreign.set(!!l.other_file);
    this.missing.set(l.missing);
    this.problems.set(l.problems ?? []);
  }
  /** All of them or none. A number of 0 is a new one; its real number comes back in the same place. */
  async save(objects: readonly { readonly number: number; readonly kind: KindOf; readonly name?: string; readonly text: object }[], belongs = false): Promise<readonly number[]> {
    const r = await this.ask<{ revision: number; numbers: readonly number[] }>({ do: 'save', revision: this.revision(), objects, ...(belongs ? { belongs: true } : {}) });
    await this.loadPages();
    return r.numbers;
  }
  async drop(numbers: readonly number[], anyway = false): Promise<void> {
    await this.ask({ do: 'drop', revision: this.revision(), numbers, ...(anyway ? { anyway: true } : {}) });
    await this.loadPages();
  }
  async rename(q: { readonly number?: number; readonly table?: string; readonly column?: string; readonly to: string }): Promise<void> {
    await this.ask({ do: 'rename', revision: this.revision(), ...q });
    await this.loadPages();
  }
  uses(number: number): Promise<readonly { readonly number: number; readonly kind: KindOf; readonly name: string }[]> {
    return this.ask<{ uses: readonly { number: number; kind: KindOf; name: string }[] }>({ do: 'uses', number }).then((r) => r.uses);
  }
  object<K extends KindOf>(kind: K, number: number): Obj<K> | null {
    return (this.objects().find((o) => o.number === number && o.kind === kind) as Obj<K> | undefined) ?? null;
  }
  table(name: string): Table | null {
    return this.tables().find((t) => t.name === name) ?? null;
  }
  tableObj(name: string): Obj<'table'> | null {
    return this.of('table').find((o) => o.name === name) ?? null;
  }
  key(table: string): readonly string[] {
    const t = this.table(table);
    return t?.key.length ? t.key : (this.tableObj(table)?.text.key ?? []);
  }
  look(table: string, column: string): Look {
    const own = this.tableObj(table)?.text.look?.[column];
    if (own) return own;
    // a column that came through a link looks as at home
    for (const l of this.links()) if (l.text.from[0] === table) {
      const far = this.tableObj(l.text.to[0])?.text.look?.[column];
      if (far && !this.table(table)?.columns.some((c) => c.name === column)) return far;
    }
    // a column of groups that a summary has worked out
    const s = this.table(table)?.columns.some((c) => c.name === column) ? undefined : this.summaries().find((o) => o.name === column);
    return s ? measureLook(this, table, { summary: s.number }) : {};
  }
  title(o: Obj): string {
    return o.text.title || o.name;
  }
  /** Tables that a row of this one leads to, with the link. */
  reached(table: string): readonly { readonly link: Obj<'link'>; readonly table: Table }[] {
    return this.links().flatMap((link) => {
      const t = link.text.from[0] === table ? this.table(link.text.to[0]) : null;
      return t ? [{ link, table: t }] : [];
    });
  }
  /** All columns that a row of this table knows: its own, and those through one link. */
  known(table: string): readonly (Column & { readonly from: string })[] {
    return [...(this.table(table)?.columns ?? []).map((c) => ({ ...c, from: table })), ...this.reached(table).flatMap((r) => r.table.columns.filter((c) => c.name !== r.link.text.to[1]).map((c) => ({ ...c, from: r.table.name })))];
  }
  /** The steps that fetch far columns which the rest needs. */
  fetch(table: string, columns: readonly string[]): readonly Step[] {
    const own = new Set(this.table(table)?.columns.map((c) => c.name));
    return this.reached(table).flatMap((r) => {
      const take = [...new Set(columns)].filter((c) => !own.has(c) && c !== r.link.text.to[1] && r.table.columns.some((x) => x.name === c));
      take.forEach((c) => own.add(c));
      return take.length ? [{ do: 'lookup', table: r.table.name, on: [[r.link.text.from[1], r.link.text.to[1]]], take }] : [];
    });
  }
  /** Numbers of summaries become their formulas: what the page tries out before it is saved goes to the engine without the .dvcol. */
  formula(number: number): string {
    const s = this.object('summary', number);
    if (!s) return '';
    const names = new Map(this.summaries().filter((x) => x.text.table === s.text.table && x.number !== number).map((x) => [x.name.toLowerCase(), x]));
    const open = (f: string, deep: number): string => f.replace(/^=/, '').replace(/"(?:[^"]|"")*"|\[[^\]]*\]|[\p{L}_][\p{L}\p{N}_.]*(?!\s*[(\[\p{L}\p{N}_.])/gu, (w) => {
      const x = deep < 8 && !/^["[]/.test(w) ? names.get(w.toLowerCase()) : undefined;
      return x ? `(${open(x.text.formula, deep + 1)})` : w;
    });
    return open(s.text.formula, 0);
  }
  measure(m: Measure): object {
    if (!('summary' in m)) return m;
    return { formula: this.formula(m.summary), name: m.name ?? this.object('summary', m.summary)?.name ?? '' };
  }
  whole(steps: readonly unknown[]): readonly unknown[] {
    const go = (v: unknown): unknown => {
      if (Array.isArray(v)) return v.map(go);
      if (!v || typeof v !== 'object') return v;
      if (typeof (v as { summary?: unknown }).summary === 'number') return this.measure(v as Measure);
      return Object.fromEntries(Object.entries(v).map(([k, x]) => [k, go(x)]));
    };
    return steps.map(go);
  }
  chart(table: string, steps: readonly unknown[], chart: ChartOf, stop?: AbortSignal): Promise<Drawing> {
    return this.blocks<Drawing>({ do: 'chart', table, steps: this.whole(steps), chart: this.whole([chart])[0] }, { stop });
  }
  value(table: string, formula: string, steps: readonly unknown[] = [], stop?: AbortSignal): Promise<Val> {
    return this.blocks<{ value: Val }>({ do: 'value', table, steps: this.whole(steps), formula }, { stop }).then((r) => r.value);
  }
  check(table: string, formula: string, steps: readonly unknown[] = [], group = false, stop?: AbortSignal): Promise<Checked> {
    return this.blocks<Checked>({ do: 'check', table, steps: this.whole(steps), formula, ...(group ? { group: true } : {}) }, { stop });
  }
  sql(table: string, steps: readonly unknown[]): Promise<string> {
    return this.blocks<{ sql: string }>({ do: 'sql', table, steps: this.whole(steps) }).then((r) => r.sql);
  }
  values(table: string, column: string, steps: readonly unknown[] = [], search = '', count = 200, stop?: AbortSignal): Promise<{ readonly type: Cls; readonly values: readonly (readonly [Val, number])[]; readonly more: boolean }> {
    return this.blocks({ do: 'values', table, column, steps: this.whole(steps), count, ...(search ? { search } : {}) }, { stop });
  }
  /** The place in the palette, from 1; 0: none is given. */
  colour(table: string, column: string, value: Val): number {
    return this.self()?.text.colours?.[`${table}.${column}`]?.[String(value)] ?? 0;
  }
  /** Colours that a value gets for good, so that it looks the same on every page. */
  async keepColours(table: string, column: string, values: readonly Val[]): Promise<void> {
    const key = `${table}.${column}`;
    const d = this.self();
    const have = { ...(d?.text.colours?.[key] ?? {}) };
    const fresh = values.filter((v) => v !== null && !have[String(v)]);
    if (!fresh.length || values.length > 12) return;
    let n = Math.max(0, ...Object.values(have));
    for (const v of fresh) have[String(v)] = ++n;
    await this.save([{ number: d?.number ?? 0, kind: 'dataset', name: 'dataset', text: { ...(d?.text ?? {}), colours: { ...(d?.text.colours ?? {}), [key]: have } } }]);
  }
}
export const isConflict = (e: unknown): boolean => e instanceof VcolError && e.code === CODE.CONFLICT;

/** Which objects a formula, step or block names is asked of the engine; here only the words for people. */
const TESTS: Readonly<Record<string, readonly [string, string]>> = {
  equals: ['is', '='], not_equals: ['is not', '≠'], greater: ['more than', '>'], at_least: ['at least', '≥'], less: ['less than', '<'], at_most: ['at most', '≤'], between: ['between', 'two values'], not_between: ['not between', 'two values'],
  top: ['among the largest', 'first 10, or 10 %'], bottom: ['among the smallest', 'last 10, or 10 %'], above_average: ['above the mean', ''], below_average: ['below the mean', ''], in: ['is one of', 'a list'], not_in: ['is none of', 'a list'], blank: ['is empty', ''], not_blank: ['is not empty', ''],
  contains: ['contains', 'part of a text'], not_contains: ['does not contain', ''], begins: ['begins with', ''], ends: ['ends with', ''], matches: ['fits the signs', '* and ?'], duplicate: ['is there twice', ''], single: ['is there once', ''], true: ['is yes', ''], false: ['is no', ''], period: ['is in the time', 'this year, last 30 days'],
};
export const testWord = (is: string): string => TESTS[is]?.[0] ?? is;
export const testNote = (is: string): string => TESTS[is]?.[1] ?? '';
export function testsFor(cls: Cls | undefined): readonly (readonly [string, readonly string[]])[] {
  const any: readonly [string, readonly string[]] = ['Any type', ['in', 'not_in', 'blank', 'not_blank', 'duplicate', 'single']];
  if (cls === 'number') return [['Numbers', ['equals', 'not_equals', 'greater', 'at_least', 'less', 'at_most', 'between', 'top', 'bottom', 'above_average', 'below_average']], any];
  if (cls === 'date' || cls === 'datetime') return [['Dates', ['period', 'equals', 'greater', 'at_least', 'less', 'at_most', 'between']], any];
  if (cls === 'logical') return [['Yes or no', ['true', 'false']], ['Any type', ['blank', 'not_blank']]];
  return [['Texts', ['equals', 'not_equals', 'contains', 'not_contains', 'begins', 'ends', 'matches']], any];
}
export function say(c: Cond, look: (column: string) => Look = () => ({})): string {
  if ('all' in c) return c.all.map((x) => say(x, look)).join(' and ');
  if ('any' in c) return c.any.map((x) => say(x, look)).join(' or ');
  if ('not' in c) return `not (${say(c.not, look)})`;
  const v = (x: Val | undefined): string => (x === null || x === undefined ? 'empty' : String(x));
  if (c.is === 'in' || c.is === 'not_in') {
    const l = c.values ?? [];
    return `${c.column} is ${c.is === 'in' ? '' : 'not '}${l.length > 4 ? `one of ${l.length}` : l.map(v).join(c.is === 'in' ? ' or ' : ' nor ')}`;
  }
  if (c.is === 'between' || c.is === 'not_between') return `${c.column} ${c.is === 'between' ? '' : 'not '}from ${v(c.from)} to ${v(c.to)}`;
  if (c.is === 'top' || c.is === 'bottom') return `${c.column} among the ${c.count ?? 10}${c.percent ? ' %' : ''} ${c.is === 'top' ? 'largest' : 'smallest'}`;
  if (c.is === 'period') return `${c.column} in ${periodWord({ value: c.value ?? '', ...(c.count ? { count: c.count } : {}) })}`;
  return `${c.column} ${testWord(c.is)}${c.value === undefined ? '' : ` ${v(c.value)}`}`;
}
export function periodWord(v: Val): string {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return 'all';
  const p = v as { value?: string; count?: number; from?: string; to?: string };
  if (p.value) return p.value === 'last_days' ? `last ${p.count ?? 7} days` : p.value === 'next_days' ? `next ${p.count ?? 7} days` : p.value === 'year_to_date' ? 'this year until today' : p.value.replaceAll('_', ' ');
  if (p.from && p.to) {
    const [a, b] = [new Date(`${p.from}T00:00Z`), new Date(`${p.to}T00:00Z`)];
    const next = new Date(b.getTime() + 864e5);
    if (a.getUTCDate() === 1 && next.getUTCDate() === 1) {
      if (a.getUTCFullYear() === b.getUTCFullYear() && a.getUTCMonth() === 0 && b.getUTCMonth() === 11) return `${p.from.slice(0, 4)}, whole year`;
      if (a.getUTCMonth() === b.getUTCMonth() && a.getUTCFullYear() === b.getUTCFullYear()) return a.toLocaleDateString('en', { month: 'long', year: 'numeric', timeZone: 'UTC' });
    }
    return `${p.from} to ${p.to}`;
  }
  return p.from ? `from ${p.from}` : p.to ? `until ${p.to}` : 'all';
}
const DOES: Readonly<Record<string, string>> = { sum: 'sum of', average: 'mean', median: 'median', min: 'smallest', max: 'largest', count: 'number of rows', count_values: 'number of', count_unique: 'different', stdev: 'spread of', percent_of_total: 'share of' };
export const doesWord = (d: string): string => DOES[d] ?? d.replaceAll('_', ' ');
export function measureWord(d: Dataset, m: Measure): string {
  if ('summary' in m) return m.name ?? (d.object('summary', m.summary) ? d.title(d.object('summary', m.summary)!) : 'a summary that is gone');
  if ('formula' in m) return m.name ?? m.formula;
  return m.name ?? (m.do === 'count' ? 'Number of rows' : `${doesWord(m.do)} ${m.column ?? ''}`);
}
export function measureLook(d: Dataset, table: string, m: Measure | undefined): Look {
  if (!m) return {};
  if ('summary' in m) {
    const s = d.object('summary', m.summary)?.text;
    // what comes out of a division has no end: two places, unless it was said
    return s?.look ?? (/\/|AVERAGE|MEAN|STDEV|VAR/i.test(s?.formula ?? '') ? { places: 2 } : {});
  }
  if ('do' in m) return m.do.startsWith('count') ? {} : m.do === 'percent_of_total' ? { percent: true, places: 1 } : { places: 2, ...d.look(table, m.column ?? '') };
  return { places: 2 };
}
/** A column with its unit, as people say it: "month of day". */
export const dimWord = (b: By | Dim): string => (typeof b === 'string' ? b : b.unit ? (b.unit.endsWith('_of_year') || b.unit.includes('_of_') ? b.unit.replaceAll('_', ' ') : `${b.unit} of ${b.column}`) : b.column);
