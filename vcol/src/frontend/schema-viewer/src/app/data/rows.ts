import { signal } from '@angular/core';
import { Answer, CODE, Connection, VcolError, messageOf } from '../wire/connection';
import { Batch, Cell, Column, T, ValueType } from '../wire/messages';
import { CUT } from './format';
import type { GridColumn } from './schema';
import { Filter, NO_FILTER, SortKey, orderBy, quote, selectList, where } from './sql';

/** Rows of one question. A screen has about 25, so three blocks cover it with one screen before and after. */
const BLOCK = 64;
/** So many blocks stay in memory for each table. */
const BLOCKS = 96;

interface Block {
  readonly rows: number;
  readonly columns: readonly Column[];
}

export interface Place {
  readonly database: string;
  readonly table: string;
}

/**
 * The rows of one table, as far as somebody looks at them.
 *
 * Without filter and sort each block is asked for by its place, and nothing is kept anywhere. With them the service sorts once and keeps the
 * result; blocks are pages of it. A result too large to keep is asked for in pieces, which is slower but works for every size.
 */
export class RowSource {
  /** One more whenever something to be drawn has changed. */
  readonly drawn = signal(0);
  readonly total = signal<number | null>(null);
  readonly columns = signal<readonly GridColumn[]>([], { equal: sameColumns });
  readonly problem = signal<string | null>(null);
  readonly busy = signal(false);
  /** How long the first answer took, with the way there and back. */
  readonly ms = signal<number | null>(null);
  readonly filter = signal<Filter>(NO_FILTER);
  readonly sort = signal<readonly SortKey[]>([]);

  private blocks = new Map<number, Block>();
  private older = new Map<number, Block>(); // of the state before: shown until the new ones are here
  private readonly asked = new Map<number, AbortController>();
  private round = 0;
  private stop = new AbortController();
  private kept: Promise<number> | null = null;
  private keptId = 0;
  private pieces = false;
  private first = 0;
  private count = 0;
  private file = 0;

  constructor(
    private readonly link: Connection,
    readonly place: Place,
    private readonly isView: boolean,
    /** A command of a person instead of a table; it only reads. */
    private readonly own: string | null = null,
  ) {}

  /** The table as the list of tables knows it. A view has no known columns and rows before its first answer. */
  set(file: number, columns: readonly GridColumn[], rows: number | null): void {
    const same = file === this.file;
    this.file = file;
    if (!same) this.keptId = 0; // it belonged to a connection or file that is gone
    const alike = this.isView || sameColumns(columns, this.columns());
    if (!this.isView) this.columns.set(columns);
    this.begin(alike); // the old rows belong below the old columns only
    if (!this.keeps && rows !== null) this.total.set(rows);
    else if (this.total() === 0) this.total.set(null); // an empty answer has no grid that would ask again
  }

  /** The connection is gone: the numbers of files and results may soon mean others. The rows stay visible until `set`. */
  pause(): void {
    this.keptId = 0;
    this.begin(true);
    this.file = 0;
  }

  /** Was it asked over a connection that is gone? */
  lostBefore(file: number): boolean {
    return file !== 0 && file !== this.file;
  }

  choose(filter: Filter, sort: readonly SortKey[], rows: number | null): void {
    this.filter.set(filter);
    this.sort.set(sort);
    this.begin(false);
    if (!this.keeps && rows !== null) this.total.set(rows);
    else this.total.set(null);
  }

  /** Is the order or the choice of the rows other than in the table? */
  get keeps(): boolean {
    const f = this.filter();
    return this.isView || this.sort().length > 0 || f.conditions.length > 0 || !!f.text?.trim();
  }

  private begin(showOld: boolean): void {
    this.round++;
    this.stop.abort();
    this.stop = new AbortController();
    this.asked.clear();
    if (this.keptId) this.link.forget(this.file, this.keptId);
    this.kept = null;
    this.keptId = 0;
    this.pieces = false;
    if (!showOld) this.older.clear();
    else if (this.blocks.size) this.older = this.blocks;
    this.blocks = new Map();
    this.problem.set(null);
    this.busy.set(false);
    this.draw();
  }

  /** Everything on the screen is of the newest state. */
  get calm(): boolean {
    return this.file !== 0 && !this.busy();
  }

  end(): void {
    this.begin(false);
    this.file = 0;
  }

  private draw(): void {
    this.drawn.update((n) => n + 1);
  }

  /** undefined: not here yet. */
  cell(row: number, column: number): Cell | undefined {
    const at = Math.floor(row / BLOCK);
    const b = this.blocks.get(at) ?? this.older.get(at);
    const k = row - at * BLOCK;
    return b && k < b.rows ? b.columns[column]?.values[k] : undefined;
  }

  typeAt(row: number, column: number): ValueType {
    const at = Math.floor(row / BLOCK);
    const c = (this.blocks.get(at) ?? this.older.get(at))?.columns[column];
    return c ? (c.types?.[row - at * BLOCK] ?? c.type) : T.NONE;
  }

  /** Is only the beginning of this value here, or only its length? */
  isCut(row: number, column: number): boolean {
    const v = this.cell(row, column);
    return this.columns()[column]?.kind === 'bytes' ? v !== null : typeof v === 'string' && v.length > CUT;
  }

  /** These rows are on the screen: they and one screen on each side are wanted, nothing else. */
  want(first: number, count: number): void {
    this.first = first;
    this.count = count;
    if (!this.file || this.problem()) return;
    const total = this.total();
    const from = Math.floor(Math.max(0, first - count) / BLOCK);
    const last = total === null ? 0 : Math.floor(Math.max(0, Math.min(total, first + 2 * count) - 1) / BLOCK);
    for (const [at, stop] of this.asked) if (at < from || at > last) stop.abort();
    // what is on the screen first
    const mid = Math.floor(first / BLOCK);
    const order: number[] = [];
    for (let at = from; at <= last; at++) order.push(at);
    order.sort((a, b) => Math.abs(a - mid) - Math.abs(b - mid));
    for (const at of order) if (!this.blocks.has(at) && !this.asked.has(at) && total !== 0) void this.fetch(at);
  }

  private async fetch(at: number): Promise<void> {
    const round = this.round;
    const stop = new AbortController();
    this.asked.set(at, stop);
    this.busy.set(true);
    try {
      const batches = await this.ask(at, stop.signal, round);
      if (round !== this.round) return;
      if (batches) this.keep(at, joined(batches));
    } catch (e) {
      if (round !== this.round) return;
      if (e instanceof VcolError && e.code === CODE.LOST) this.file = 0; // nothing is asked before `set` names the file again
      else if (!(e instanceof VcolError && e.quiet)) this.problem.set(messageOf(e));
    } finally {
      if (round === this.round) {
        if (this.asked.get(at) === stop) this.asked.delete(at);
        this.busy.set(this.asked.size > 0);
        this.draw();
        // the view may have moved on while this was on its way
        if (!stop.signal.aborted) this.want(this.first, this.count);
      }
    }
  }

  private keep(at: number, b: Block): void {
    this.blocks.delete(at);
    this.blocks.set(at, b);
    this.older.delete(at);
    if (this.blocks.size > BLOCKS) {
      const mid = Math.floor(this.first / BLOCK);
      let far = at;
      for (const k of this.blocks.keys()) if (Math.abs(k - mid) > Math.abs(far - mid)) far = k;
      this.blocks.delete(far);
    }
  }

  private async ask(at: number, stop: AbortSignal, round: number): Promise<readonly Batch[] | null> {
    if (!this.keeps || this.pieces) return this.piece(at, stop);
    for (let again = 0; ; again++) {
      let id = 0;
      try {
        id = await (this.kept ??= this.sortOnce(round));
        if (round !== this.round || stop.aborted) return null;
        if (this.blocks.has(at)) return null; // it came with the first answer
        return await this.link.page(this.file, id, at * BLOCK, BLOCK, stop);
      } catch (e) {
        if (!(e instanceof VcolError) || round !== this.round) throw e;
        if (e.code === CODE.NOTFOUND && id && again < 2) {
          // the service keeps four results of a file; this one had to go. Another block may have noticed it before
          if (this.keptId === id) {
            this.kept = null;
            this.keptId = 0;
          }
          continue;
        }
        if (e.code === CODE.LIMIT) {
          await this.goPieces(round);
          return round === this.round && !stop.aborted ? this.piece(at, stop) : null;
        }
        throw e;
      }
    }
  }

  private counting: Promise<void> | null = null;

  private goPieces(round: number): Promise<void> {
    return (this.counting ??= (async () => {
      try {
        const n = await this.fits(this.filter(), this.stop.signal);
        if (round === this.round) {
          this.pieces = true;
          this.total.set(n);
        }
      } finally {
        this.counting = null;
      }
    })());
  }

  private select(rest: string): string {
    if (this.own !== null) return rest ? `SELECT * FROM (${this.own}\n) AS "result"${rest}` : this.own;
    return `SELECT ${selectList(this.isView ? [] : this.columns())} FROM ${quote(this.place.table)}${rest}`;
  }

  private async sortOnce(round: number): Promise<number> {
    const w = where(this.filter(), this.columns());
    const began = performance.now();
    const a = await this.link.query(this.file, this.select(w.sql + this.order), {
      params: w.params,
      database: this.place.database,
      first: BLOCK,
      keep: true,
      stop: this.stop.signal,
    });
    if (round !== this.round) return a.id;
    this.keptId = a.id;
    this.ms.set(performance.now() - began);
    if (a.head) {
      this.name(a);
      this.total.set(a.head.rows);
      if (a.batches.length) this.keep(0, joined(a.batches));
      this.draw();
    }
    return a.id;
  }

  /** The columns of a view are known from its answer only. */
  private name(a: Answer): void {
    if (this.isView && a.head && (a.batches.length || !this.columns().length)) this.columns.set(a.head.names.map((name, k) => viewColumn(name, a.batches[0]?.columns[k])));
  }

  private get order(): string {
    return orderBy(this.sort(), this.columns(), this.place.table);
  }

  private async piece(at: number, stop: AbortSignal): Promise<readonly Batch[]> {
    const w = where(this.filter(), this.columns());
    const sql = this.select(`${w.sql}${this.order} LIMIT ${BLOCK} OFFSET ${at * BLOCK}`);
    const a = await this.link.query(this.file, sql, { params: w.params, database: this.place.database, first: BLOCK, stop });
    this.name(a);
    return a.batches;
  }

  /** The first rows, each as a list of cells. */
  async firstRows(most: number, stop: AbortSignal): Promise<{ rows: Cell[][]; types: ValueType[][] }> {
    const rows: Cell[][] = [];
    const types: ValueType[][] = [];
    const n = Math.min(most, this.total() ?? 0);
    for (let at = 0; rows.length < n; at++) {
      const batches = this.blocks.get(at) ? null : await this.ask(at, stop, this.round);
      const b = this.blocks.get(at) ?? (batches && joined(batches));
      if (!b?.rows) break;
      for (let k = 0; k < b.rows && rows.length < n; k++) {
        rows.push(b.columns.map((c) => c.values[k] ?? null));
        types.push(b.columns.map((c) => c.types?.[k] ?? c.type));
      }
    }
    return { rows, types };
  }

  /** How many rows a filter lets through. */
  async fits(filter: Filter, stop?: AbortSignal): Promise<number> {
    const w = where(filter, this.columns());
    const a = await this.link.query(this.file, `SELECT count(*) FROM ${this.own === null ? quote(this.place.table) : `(${this.own}\n) AS "result"`}${w.sql}`, {
      params: w.params,
      database: this.place.database,
      ...(stop ? { stop } : {}),
    });
    return Number(a.batches[0]?.columns[0]?.values[0] ?? 0);
  }

  /** One value in full length; the grid has only the beginning of long ones. */
  async value(row: number, column: number, stop: AbortSignal): Promise<{ value: Cell; type: ValueType }> {
    const c = this.columns()[column];
    if (!c) return { value: null, type: T.NONE };
    const here = this.cell(row, column);
    if (here !== undefined && (this.own !== null || !this.isCut(row, column))) return { value: here, type: this.typeAt(row, column) };
    const w = where(this.filter(), this.columns());
    const sql = `SELECT ${quote(c.name)} FROM ${quote(this.place.table)}${w.sql}${this.order} LIMIT 1 OFFSET ${row}`;
    const a = await this.link.query(this.file, sql, { params: w.params, database: this.place.database, first: 1, stop });
    const got = a.batches[0]?.columns[0];
    const value = got?.values[0] ?? null;
    // rows with the same place in the order may change places between two questions: never show the value of another row
    const fits =
      here === undefined ||
      (typeof here === 'string' && typeof value === 'string' && value.startsWith(here)) ||
      (value instanceof Uint8Array && value.length === Number(here));
    if (!fits) throw new Error('This row has moved or changed. Refresh, and choose it again.');
    return { value, type: got ? (got.types?.[0] ?? got.type) : T.NONE };
  }
}

function sameColumns(a: readonly GridColumn[], b: readonly GridColumn[]): boolean {
  return a.length === b.length && a.every((c, k) => c.name === b[k]!.name && c.type === b[k]!.type && c.kind === b[k]!.kind && c.key === b[k]!.key && JSON.stringify(c.input) === JSON.stringify(b[k]!.input));
}

/** Large rows come in several parts; the type of a column may differ from part to part. */
function joined(batches: readonly Batch[]): Block {
  const one = batches[0];
  if (!one) return { rows: 0, columns: [] };
  if (batches.length === 1) return one;
  const columns = one.columns.map((c, k) => {
    const same = batches.every((b) => b.columns[k]?.type === c.type && !b.columns[k]?.types);
    return {
      type: same ? c.type : T.MIXED,
      values: batches.flatMap((b) => b.columns[k]?.values ?? []),
      types: same ? null : batches.flatMap((b) => b.columns[k]?.types ?? Array<ValueType>(b.rows).fill(b.columns[k]?.type ?? T.NONE)),
    };
  });
  return { rows: batches.reduce((n, b) => n + b.rows, 0), columns };
}

const VIEW_KINDS = {
  [T.NONE]: ['other', ''], [T.BOOL]: ['bool', 'BOOL'], [T.INT]: ['whole', 'INT'], [T.FLOAT]: ['number', 'FLOAT'], [T.DECIMAL]: ['number', 'DECIMAL'],
  [T.DATE]: ['date', 'DATE'], [T.TEXT]: ['text', 'TEXT'], [T.BYTES]: ['other', 'BYTES'], [T.JSON]: ['json', 'JSON'], [T.MIXED]: ['other', ''],
} as const;

function viewColumn(name: string, c: Column | undefined): GridColumn {
  const [kind, type] = VIEW_KINDS[c?.type ?? T.NONE];
  return { name, kind, type, key: false };
}
