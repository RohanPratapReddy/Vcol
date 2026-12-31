import { computed, signal } from '@angular/core';
import type { Column, Dataset, Format, Got, RowChange } from './model';
import { Val } from './values';

const PIECE = 200;
const KEPT = 40;
export type Row = readonly Val[];

/** The rows of a table or a sheet, fetched in pieces as they are looked at. */
export class Rows {
  readonly columns = signal<readonly Column[]>([]);
  readonly total = signal(0);
  readonly ready = signal(false);
  readonly wrong = signal('');
  readonly totals = signal<Got['totals']>(undefined);
  /** One more whenever a piece has come. */
  readonly state = signal(0);
  private readonly pieces = new Map<number, Got>();
  private readonly asked = new Set<number>();
  private stop = new AbortController();
  private table = '';
  private steps: readonly unknown[] = [];
  private formats: readonly Format[] = [];

  constructor(private readonly d: Dataset) {}

  async set(table: string, steps: readonly unknown[], formats: readonly Format[] = []): Promise<void> {
    this.stop.abort();
    const stop = (this.stop = new AbortController());
    this.table = table;
    this.steps = steps;
    this.formats = formats;
    this.asked.clear();
    try {
      const g = await this.d.rowsOf(table, steps, { start: 0, count: PIECE, total: true, stop: stop.signal, ...(formats.length ? { formats } : {}) });
      if (stop.signal.aborted) return;
      this.pieces.clear();
      this.pieces.set(0, g);
      this.columns.set(g.columns);
      this.total.set(g.total ?? g.rows.length);
      this.totals.set(g.totals);
      this.wrong.set('');
      this.ready.set(true);
      this.state.update((n) => n + 1);
    } catch (e) {
      if (stop.signal.aborted) return;
      this.wrong.set(e instanceof Error ? e.message : String(e));
    }
  }
  again(): Promise<void> {
    return this.set(this.table, this.steps, this.formats);
  }
  close(): void {
    this.stop.abort();
  }
  row(k: number): Row | null {
    const p = Math.floor(k / PIECE);
    const g = this.pieces.get(p);
    if (!g) {
      void this.fetch(p);
      return null;
    }
    return g.rows[k - p * PIECE] ?? null;
  }
  private async fetch(p: number): Promise<void> {
    if (this.asked.has(p) || p * PIECE >= this.total()) return;
    this.asked.add(p);
    const stop = this.stop.signal;
    try {
      const g = await this.d.rowsOf(this.table, this.steps, { start: p * PIECE, count: PIECE, stop, ...(this.formats.length ? { formats: this.formats } : {}) });
      if (stop.aborted) return;
      this.pieces.set(p, g);
      // the ones that were looked at longest ago go first
      if (this.pieces.size > KEPT) for (const k of this.pieces.keys()) if (k !== p && k !== 0) {
        this.pieces.delete(k);
        break;
      }
      this.state.update((n) => n + 1);
    } catch (e) {
      if (!stop.aborted) this.wrong.set(e instanceof Error ? e.message : String(e));
    } finally {
      if (!stop.aborted) this.asked.delete(p);
    }
  }
  /** Rows from..to, wherever they are now. */
  async read(from: number, to: number): Promise<readonly Row[]> {
    const out: Row[] = [];
    for (let k = from; k <= to; k += 10000) out.push(...(await this.d.rowsOf(this.table, this.steps, { start: k, count: Math.min(10000, to - k + 1), stop: this.stop.signal })).rows);
    return out;
  }
  /** What the colours of the sheet say about one cell. */
  paint(k: number, column: string): { readonly style?: Readonly<Record<string, Val>>; readonly part?: number; readonly kind: string } | null {
    const p = Math.floor(k / PIECE);
    for (const f of this.pieces.get(p)?.formats ?? []) {
      if (f.column !== null && f.column !== column) continue;
      const at = k - p * PIECE;
      const part = f.parts?.[at];
      if (f.rows?.includes(at) || (part !== undefined && part !== null)) return { kind: f.kind, ...(f.style ? { style: f.style } : {}), ...(part === undefined || part === null ? {} : { part }) };
    }
    return null;
  }
}

interface Cell {
  readonly row: number;
  readonly column: string;
  readonly old: Val;
  readonly now: Val;
}
interface StepOf {
  readonly word: string;
  readonly cells: readonly Cell[];
  readonly added: readonly number[];
  readonly gone: readonly number[];
}
/**
 * What was typed and is not saved yet. New rows have numbers below zero. Nothing reaches the file before "Save"; a row that somebody else has
 * changed meanwhile is refused by the service, because the old values go along.
 */
export class Edits {
  private readonly cells = signal<ReadonlyMap<string, Cell>>(new Map());
  readonly added = signal<readonly number[]>([]);
  readonly gone = signal<ReadonlySet<number>>(new Set());
  private readonly past = signal<readonly StepOf[]>([]);
  private readonly later = signal<readonly StepOf[]>([]);
  /** Rows as they were read, for their keys. */
  private readonly rows = new Map<number, Row>();
  private next = -1;
  readonly undoes = computed(() => this.past().at(-1)?.word ?? '');
  readonly redoes = computed(() => this.later().at(-1)?.word ?? '');
  readonly count = computed(() => this.cells().size + this.gone().size + this.added().filter((r) => ![...this.cells().values()].some((c) => c.row === r)).length);

  get(row: number, column: string): Cell | undefined {
    return this.cells().get(`${row}:${column}`);
  }
  /** Values of one new row, by the names of the columns. */
  values(row: number): Readonly<Record<string, Val>> {
    return Object.fromEntries([...this.cells().values()].filter((c) => c.row === row).map((c) => [c.column, c.now]));
  }
  private run(s: StepOf, back: boolean): void {
    this.cells.update((m) => {
      const n = new Map(m);
      for (const c of back ? [...s.cells].reverse() : s.cells) {
        const key = `${c.row}:${c.column}`;
        const first = n.get(key)?.old ?? c.old;
        const now = back ? c.old : c.now;
        if (JSON.stringify(first) === JSON.stringify(now) && c.row >= 0) n.delete(key);
        else if (back && c.row < 0 && c.old === null) n.delete(key);
        else n.set(key, { ...c, old: first, now });
      }
      return n;
    });
    this.added.update((a) => (back ? a.filter((r) => !s.added.includes(r)) : [...a, ...s.added]));
    this.gone.update((g) => {
      const n = new Set(g);
      for (const r of s.gone) if (back) n.delete(r);
        else n.add(r);
      return n;
    });
  }
  private does(s: StepOf): void {
    this.run(s, false);
    this.past.update((p) => [...p, s].slice(-200));
    this.later.set([]);
  }
  put(word: string, cells: readonly Cell[], rows: ReadonlyMap<number, Row>): void {
    rows.forEach((r, k) => this.rows.set(k, r));
    const real = cells.filter((c) => JSON.stringify(c.old) !== JSON.stringify(c.now));
    if (real.length) this.does({ word, cells: real, added: [], gone: [] });
  }
  add(count = 1): readonly number[] {
    const added = Array.from({ length: count }, () => this.next--);
    this.does({ word: count === 1 ? 'new row' : `${count} new rows`, cells: [], added, gone: [] });
    return added;
  }
  remove(rows: ReadonlyMap<number, Row>): void {
    rows.forEach((r, k) => k >= 0 && this.rows.set(k, r));
    const gone = [...rows.keys()].filter((r) => !this.gone().has(r));
    if (gone.length) this.does({ word: gone.length === 1 ? 'deleted row' : `${gone.length} deleted rows`, cells: [], added: [], gone });
  }
  undo(): void {
    const s = this.past().at(-1);
    if (!s) return;
    this.run(s, true);
    this.past.update((p) => p.slice(0, -1));
    this.later.update((l) => [...l, s]);
  }
  redo(): void {
    const s = this.later().at(-1);
    if (!s) return;
    this.run(s, false);
    this.later.update((l) => l.slice(0, -1));
    this.past.update((p) => [...p, s]);
  }
  clear(): void {
    this.cells.set(new Map());
    this.added.set([]);
    this.gone.set(new Set());
    this.past.set([]);
    this.later.set([]);
    this.rows.clear();
  }
  /** What goes to the service. `key`: columns that make a row unique; without them its place counts, and all of its old values. */
  changes(columns: readonly Column[], key: readonly string[]): readonly RowChange[] {
    const by = new Map<number, Cell[]>();
    for (const c of this.cells().values()) by.set(c.row, [...(by.get(c.row) ?? []), c]);
    const found = (row: number): Partial<RowChange> => {
      const r = this.rows.get(row);
      const all = Object.fromEntries(columns.map((c, k) => [c.name, r?.[k] ?? null]));
      return key.length ? { key: Object.fromEntries(key.map((k) => [k, all[k] ?? null])) } : { old: all };
    };
    const out: RowChange[] = [];
    for (const row of this.gone()) if (row >= 0) out.push({ row, what: 'gone', ...found(row) });
    for (const [row, cells] of by) {
      if (row < 0 || this.gone().has(row)) continue;
      const at = found(row);
      out.push({ row, what: 'changed', ...at, old: { ...(at.old ?? {}), ...Object.fromEntries(cells.map((c) => [c.column, c.old])) }, now: Object.fromEntries(cells.map((c) => [c.column, c.now])) });
    }
    for (const row of this.added()) if (!this.gone().has(row)) out.push({ row, what: 'new', now: this.values(row) });
    return out;
  }
}
