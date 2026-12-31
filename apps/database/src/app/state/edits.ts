import { computed, signal } from '@angular/core';
import { count, plural, whole } from '../data/format';
import { NOTHING, alike } from '../data/input';
import type { RowSource } from '../data/rows';
import type { GridColumn, TableInfo } from '../data/schema';
import { quote } from '../data/sql';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';
import { Fault, Param, T } from '../wire/messages';
import type { Files, OpenFile } from './files';

export type Mark = 'changed' | 'new' | 'gone';

/** What a person wants to change in one row. Never altered: every step makes a new one, so that a step can be taken back. */
export interface RowEdit {
  readonly kind: Mark;
  readonly id: string;
  /** Where it stood when it was touched. */
  readonly row: number;
  /** Finds the row: its key, or all its values when the table has none. */
  readonly where: ReadonlyMap<string, Param>;
  /** The values that the person saw. If one is another now, somebody else was faster. */
  readonly old: ReadonlyMap<string, Param>;
  readonly now: ReadonlyMap<string, Param>;
}

export interface Refused {
  readonly edit: RowEdit | null;
  readonly column: string | null;
  readonly words: string;
  /** The message of the engine, when `words` is not the same. */
  readonly said: string;
}

export interface Conflict {
  readonly edit: RowEdit;
  /** The row is not there any more. */
  readonly gone: boolean;
  readonly columns: readonly { readonly name: string; readonly before: Param; readonly mine: Param | null; readonly theirs: Param }[];
}

interface Step {
  readonly rows: ReadonlyMap<string, RowEdit>;
  readonly added: readonly RowEdit[];
}

const EMPTY: Step = { rows: new Map(), added: [] };
const STEPS = 200;
const UNSURE = 'It is not known yet whether the last changes arrived. This is looked up as soon as the connection is back; until then nothing can be changed here.';
let numbers = 0;

export interface EditedTable {
  readonly file: OpenFile;
  readonly database: string;
  readonly name: string;
  readonly isView: boolean;
  readonly rows: RowSource;
  readonly info: () => TableInfo | undefined;
}

/**
 * The changes of one table until they are saved: collected here, then sent together in one transaction. All of them are saved, or none.
 *
 * "Saved" is said only when COMMIT was answered, and the service answers when it is on the disk. When the connection breaks in between, nobody
 * knows: then the rows are looked at after the next connection. A change is never simply sent again.
 */
export class Edits {
  private readonly step = signal<Step>(EMPTY);
  /** Saved already, but the rows with them are not here yet. */
  private readonly settled = signal<Step>(EMPTY);
  private back: Step[] = [];
  private pending: Promise<unknown> = Promise.resolve();
  private settling = false;
  private ended = false;
  // of saveWhen: the changes that it saw last and since when, since when something waits, and what it tried to save last
  private last: Step = EMPTY;
  private lastAt = 0;
  private since: number | null = null;
  private tried: Step | null = null;
  private triedAt = 0;

  readonly saving = signal(false);
  /** Sent, but the connection broke before the answer. Until that is known nothing can be changed. */
  readonly unsure = signal<readonly RowEdit[]>([]);
  readonly justSaved = signal(false);
  readonly refused = signal<readonly Refused[]>([]);
  readonly conflicts = signal<readonly Conflict[]>([]);
  readonly note = signal<string | null>(null);
  /** The open field of the grid holds something that is no value. */
  readonly typing = signal<string | null>(null);

  readonly added = computed(() => [...this.settled().added, ...this.step().added]);
  readonly count = computed(() => this.step().rows.size + this.step().added.length);
  readonly words = computed(() => {
    let changed = 0;
    let gone = 0;
    for (const e of this.step().rows.values()) e.kind === 'gone' ? gone++ : changed++;
    const n = this.step().added.length;
    return [changed && `${count(changed)} changed`, n && `${count(n)} new`, gone && `${count(gone)} deleted`].filter((x) => x).join(', ');
  });
  private readonly bad = computed(() => new Set(this.refused().map((r) => `${r.edit?.id ?? ''}\n${r.column ?? ''}`)));
  private readonly badRows = computed(() => new Set(this.refused().map((r) => r.edit?.id)));

  constructor(
    private readonly link: Connection,
    private readonly files: Files,
    private readonly t: EditedTable,
  ) {}

  /** For the drawing: one more whenever something looks different. */
  look(): unknown {
    return [this.step(), this.settled(), this.refused()];
  }

  end(): void {
    this.ended = true;
  }

  canUndo(): boolean {
    this.step();
    return this.back.length > 0;
  }

  /* ---- which row */

  private newRow(row: number): RowEdit | undefined {
    const n = this.t.rows.total();
    return n === null ? undefined : this.added()[row - n];
  }

  isNew(row: number): boolean {
    const n = this.t.rows.total();
    return n !== null && row >= n;
  }

  /** What stays the same for a row while others come and go above it; null: it is not loaded. */
  keyAt(row: number): string | null {
    return this.isNew(row) ? (this.newRow(row)?.id ?? null) : this.idAt(row);
  }

  /** Where a row stands now. It is looked for near the place where it was; null: not there. */
  rowOf(key: string, near: number): number | null {
    const total = this.t.rows.total() ?? 0;
    const k = this.added().findIndex((e) => e.id === key);
    if (k >= 0) return total + k;
    for (let away = 0; away <= 200; away++) {
      if (near - away >= 0 && near - away < total && this.idAt(near - away) === key) return near - away;
      if (near + away < total && this.idAt(near + away) === key) return near + away;
    }
    return null;
  }

  private idAt(row: number): string | null {
    const columns = this.t.rows.columns();
    const key = columns.some((c) => c.key);
    let id = '';
    for (const [k, c] of columns.entries()) {
      if (key && !c.key) continue;
      const v = this.t.rows.cell(row, k);
      if (v === undefined) return null;
      id += `${typeof v} ${String(v)}\u0000`;
    }
    return id;
  }

  /** What is to be drawn in place of the stored value. */
  at(row: number, column: string): { value: Param | null; mark: Mark | null; bad: boolean } | null {
    const step = this.step();
    const settled = this.settled();
    if (!step.rows.size && !settled.rows.size && !this.isNew(row)) return null;
    const e = this.isNew(row) ? this.newRow(row) : this.find(row, step);
    if (e) {
      const value = e.now.get(column) ?? null;
      const mine = e.kind === 'new' ? !settled.added.includes(e) : e.kind === 'gone' || value !== null;
      return { value, mark: mine ? e.kind : null, bad: this.bad().has(`${e.id}\n${column}`) };
    }
    const was = this.find(row, settled);
    return was ? { value: was.now.get(column) ?? null, mark: null, bad: false } : null;
  }

  private find(row: number, step: Step): RowEdit | undefined {
    if (!step.rows.size) return undefined;
    const id = this.idAt(row);
    return id === null ? undefined : step.rows.get(id);
  }

  markOf(row: number): Mark | 'bad' | null {
    const e = this.isNew(row) ? this.newRow(row) : this.find(row, this.step());
    if (!e || this.settled().added.includes(e)) return null;
    return this.badRows().has(e.id) ? 'bad' : e.kind;
  }

  /** Why this place cannot be changed; null: it can. */
  locked(row: number, column: GridColumn): string | null {
    const t = this.table();
    if (t) return t;
    if (column.input?.locked) return column.input.locked;
    if (this.markOf(row) === 'gone') return 'This row is marked to be deleted.';
    return null;
  }

  /** Why nothing in this table can be changed. */
  table(): string | null {
    if (this.t.isView) return 'A view shows rows of other tables. Change them there.';
    const info = this.t.info();
    if (!info) return 'The table is not there any more.';
    const reading = this.files.reading(this.t.file);
    if (reading) return reading;
    if (info.read_only) return `This table can only be read here: ${info.read_only}`;
    if (this.unsure().length) return UNSURE;
    return this.saving() ? 'The changes are being saved.' : null;
  }

  /* ---- changing */

  private put(next: Step): void {
    this.back.push(this.step());
    if (this.back.length > STEPS) this.back.shift();
    this.step.set(next);
    this.justSaved.set(false);
    this.note.set(null);
    // a message about a row that is another now helps nobody
    const all = new Set([...next.rows.values(), ...next.added]);
    this.refused.update((r) => r.filter((x) => x.edit && all.has(x.edit)));
  }

  undo(): void {
    if (this.table()) return;
    const was = this.back.pop();
    if (!was) return;
    this.step.set(was);
    this.refused.set([]);
  }

  discard(): void {
    if (this.saving() || this.unsure().length) return;
    this.put(EMPTY);
    this.typing.set(null);
  }

  /** Takes back what was changed in one row. */
  revert(e: RowEdit): void {
    const s = this.step();
    const rows = new Map(s.rows);
    if (rows.get(e.id) === e) rows.delete(e.id);
    this.put({ rows, added: s.added.filter((x) => x !== e) });
  }

  private replace(e: RowEdit, now: RowEdit | null): void {
    const s = this.step();
    if (e.kind === 'new') {
      this.put({ rows: s.rows, added: s.added.flatMap((x) => (x.id !== e.id ? [x] : now ? [now] : [])) });
      return;
    }
    const rows = new Map(s.rows);
    if (now) rows.set(e.id, now);
    else rows.delete(e.id);
    this.put({ rows, added: s.added });
  }

  /** The row as it is now, for its first change. */
  private touch(row: number): RowEdit {
    const have = this.find(row, this.step());
    if (have) return have;
    const id = this.idAt(row);
    if (id === null) throw new Error('This row is not loaded yet.');
    const columns = this.t.rows.columns();
    const key = columns.some((c) => c.key);
    const where = new Map<string, Param>();
    for (const [k, c] of columns.entries()) {
      if (key && !c.key) continue;
      if (this.t.rows.isCut(row, k)) {
        throw new Error(
          key ? `The value of the key ${c.name} is too long to change this row here.` : 'This table has no key, and rows with long values cannot be told apart then. Add a key in "Rules" first.',
        );
      }
      where.set(c.name, { type: this.t.rows.typeAt(row, k), value: this.t.rows.cell(row, k) ?? null });
    }
    return { kind: 'changed', id, row, where, old: new Map(), now: new Map() };
  }

  /** The value as it will be: the changed one, else the stored one in full length. */
  async value(row: number, column: number, stop: AbortSignal): Promise<Param> {
    const c = this.t.rows.columns()[column];
    const mine = c ? this.at(row, c.name)?.value : null;
    if (mine) return mine;
    return this.isNew(row) ? NOTHING : this.t.rows.value(row, column, stop);
  }

  set(row: number, column: number, value: Param): void {
    const c = this.t.rows.columns()[column];
    if (!c || this.locked(row, c)) return;
    if (this.isNew(row)) {
      const e = this.newRow(row);
      if (e) this.replace(e, { ...e, now: new Map(e.now).set(c.name, value) });
      return;
    }
    let first: RowEdit;
    try {
      first = this.touch(row); // now: later another row may stand at this place
    } catch (e) {
      this.note.set(messageOf(e));
      return;
    }
    const put = (seen: Param): void => {
      const e = this.step().rows.get(first.id) ?? first;
      const old = new Map(e.old).set(c.name, seen);
      const now = new Map(e.now);
      if (alike(seen, value)) {
        now.delete(c.name);
        old.delete(c.name);
      } else now.set(c.name, value);
      if (now.size) this.replace(e, { ...e, old, now });
      else if (e.now.size) this.replace(e, null);
    };
    const known = first.old.get(c.name);
    if (known) put(known);
    else if (!this.t.rows.isCut(row, column)) put({ type: this.t.rows.typeAt(row, column), value: this.t.rows.cell(row, column) ?? null });
    else {
      // only the beginning of the old value is here, but all of it is compared when it is saved
      this.pending = this.pending
        .then(async () => put(await this.t.rows.value(row, column, new AbortController().signal)))
        .catch((e: unknown) => this.note.set(`The change was not taken: ${messageOf(e)}`));
    }
  }

  /** Gives the place of the new row in the grid. */
  add(): number {
    const s = this.step();
    this.put({ rows: s.rows, added: [...s.added, { kind: 'new', id: `new ${++numbers}`, row: 0, where: new Map(), old: new Map(), now: new Map() }] });
    return (this.t.rows.total() ?? 0) + this.added().length - 1;
  }

  /** Marks a row to be deleted; once more takes it back. A new row simply goes. */
  remove(row: number): void {
    try {
      if (this.isNew(row)) {
        const e = this.newRow(row);
        if (e && this.step().added.includes(e)) this.replace(e, null);
        return;
      }
      const e = this.touch(row);
      if (e.kind === 'gone') {
        this.replace(e, null);
        return;
      }
      // everything the person saw is compared, so that nobody deletes a row that says something else by now
      const old = new Map<string, Param>();
      for (const [k, c] of this.t.rows.columns().entries()) {
        if (!this.t.rows.isCut(row, k)) old.set(c.name, { type: this.t.rows.typeAt(row, k), value: this.t.rows.cell(row, k) ?? null });
      }
      this.replace(e, { ...e, kind: 'gone', old, now: new Map() });
    } catch (e) {
      this.note.set(messageOf(e));
    }
  }

  /* ---- saving */

  async save(): Promise<void> {
    await this.pending;
    if (this.saving() || !this.count()) return;
    if (this.unsure().length) {
      this.note.set(UNSURE);
      return;
    }
    if (this.typing()) {
      this.note.set(`Nothing was saved: ${this.typing()}`);
      return;
    }
    if (!this.files.up(this.t.file)) {
      this.note.set('Without a connection nothing can be saved. The changes are kept here.');
      return;
    }
    const list = this.inOrder();
    const missing = this.missing(list);
    this.refused.set(missing);
    if (missing.length) return;
    this.note.set(null);
    this.saving.set(true);
    try {
      await this.send(list);
    } catch (e) {
      // before COMMIT nothing has happened: the service takes back what an ended connection left open
      if (e instanceof VcolError && e.quiet) this.note.set('The connection was lost before anything was saved. The changes are kept here.');
      else if (e instanceof VcolError && e.code === CODE.BUSY) this.note.set('Another program is changing this file at the moment. Nothing was saved; try again.');
      else this.note.set(`Nothing was saved: ${messageOf(e)}`);
    } finally {
      this.saving.set(false);
    }
  }

  /**
   * Saves without being asked, once the times are over. What cannot be saved yet waits without a word: a row without its needed values, a refused
   * value, a question that is open. The same changes are tried again only after half a minute. still: asked right before, may it be saved?
   */
  saveWhen(after: number, every: number, still: () => Promise<boolean>): void {
    const s = this.step();
    const now = performance.now();
    if (!this.count()) {
      this.since = null;
      this.last = s;
      return;
    }
    if (s !== this.last) {
      this.last = s;
      this.lastAt = now;
      this.since ??= now;
    }
    if (!(after && now - this.lastAt >= after) && !(every && this.since !== null && now - this.since >= every)) return;
    if (this.tried === s && now - this.triedAt < 30_000) return;
    if (this.stuck()) return;
    this.tried = s;
    this.triedAt = now;
    void still().then((yes) => {
      if (this.step() === s && yes && !this.stuck()) void this.save();
      else if (this.tried === s) this.tried = null;
    });
  }

  private stuck(): boolean {
    return !!this.table() || !!this.typing() || !!this.refused().length || !!this.conflicts().length || !this.files.up(this.t.file) || !!this.missing(this.inOrder()).length;
  }

  private inOrder(): RowEdit[] {
    const rows = [...this.step().rows.values()];
    // a deleted row makes room for a new one with the same key
    return [...rows.filter((e) => e.kind === 'gone'), ...rows.filter((e) => e.kind === 'changed'), ...this.step().added];
  }

  private missing(list: readonly RowEdit[]): Refused[] {
    const need = this.t.rows.columns().filter((c) => c.input?.need);
    return list.flatMap((edit) =>
      need
        .filter((c) => {
          const v = edit.now.get(c.name);
          return v ? v.value === null && !(edit.kind === 'new' && c.input?.start === 'next number') : edit.kind === 'new' && c.input?.start === null;
        })
        .map((c) => ({ edit, column: c.name, words: 'must not be empty', said: '' })),
    );
  }

  private command(e: RowEdit): { sql: string; params: Param[] } {
    const params: Param[] = [];
    const put = (p: Param): string => `$${params.push(p)}`;
    const table = quote(this.t.name);
    if (e.kind === 'new') {
      const names = [...e.now.keys()];
      if (!names.length) return { sql: `INSERT INTO ${table} DEFAULT VALUES`, params };
      return { sql: `INSERT INTO ${table} (${names.map(quote).join(', ')}) VALUES (${names.map((n) => put(e.now.get(n)!)).join(', ')})`, params };
    }
    const sets = [...e.now].map(([n, p]) => `${quote(n)} = ${put(p)}`).join(', ');
    const tests = [...new Map([...e.where, ...e.old])].map(([n, p]) => `${quote(n)} IS NOT DISTINCT FROM ${put(p)}`).join(' AND ');
    return { sql: e.kind === 'gone' ? `DELETE FROM ${table} WHERE ${tests}` : `UPDATE ${table} SET ${sets} WHERE ${tests}`, params };
  }

  private async send(list: readonly RowEdit[], again = true): Promise<void> {
    let missed: RowEdit[] = [];
    const saved = await this.files.change(this.t.file, this.t.database, async (run) => {
      // a setting of the file (state/file-settings.ts). An older Vcol on a server does not know it
      const keep = await run('SHOW VERSIONS KEEP').then((a) => a.batches[0]?.columns[0]?.values[0] === 'on').catch((e: unknown) => {
        if (e instanceof VcolError && e.quiet) throw e;
        return false;
      });
      await run('BEGIN IMMEDIATE');
      const answers = await Promise.allSettled(
        list.map((e) => {
          const c = this.command(e);
          return run(keep ? `${c.sql} KEEP VERSION` : c.sql, c.params);
        }),
      );
      const bad = answers.findIndex((a) => a.status === 'rejected');
      if (bad >= 0) {
        const why = (answers[bad] as PromiseRejectedResult).reason as unknown;
        await run('ROLLBACK').catch(() => undefined);
        if (!(why instanceof VcolError) || why.quiet) throw why;
        this.refused.set(why.faults.length ? this.explain(why, list) : [this.plainly(list[bad]!, why)]);
        return false;
      }
      const touched = answers.map((a) => (a.status === 'fulfilled' ? (a.value.tail?.changed ?? 0) : 0));
      const several = touched.findIndex((n) => n > 1);
      missed = list.filter((_, k) => touched[k] === 0);
      if (several >= 0 || missed.length) {
        await run('ROLLBACK');
        if (several >= 0) {
          missed = [];
          const words = `${plural(touched[several]!, 'row')} are exactly alike, and without a key nobody can tell them apart`;
          this.refused.set([{ edit: list[several]!, column: null, words, said: '' }]);
        }
        return false;
      }
      try {
        await run('COMMIT');
        return true;
      } catch (e) {
        if (!(e instanceof VcolError)) throw e;
        if (e.sure) throw e; // the other side knows that it was not done
        if (e.quiet) {
          this.unsure.set(list);
          this.note.set('The connection was lost while saving. As soon as it is back, the rows show whether the changes arrived.');
        } else this.refused.set(this.explain(e, list));
        return false;
      }
    });
    if (saved) await this.done();
    else if (missed.length) await this.compare(missed, again);
  }

  private async done(): Promise<void> {
    const step = this.step();
    this.settled.set(step);
    this.step.set(EMPTY);
    this.back = [];
    this.refused.set([]);
    this.conflicts.set([]);
    this.justSaved.set(true);
    setTimeout(() => this.justSaved.set(false), 4000);
    void this.files.refresh(this.t.file, { file: 0, tables: [{ database: this.t.database, table: this.t.name }], other: false }).then(async () => {
      if (!this.t.rows.keeps) this.settled.update((s) => (s === step ? { rows: s.rows, added: [] } : s));
      // the old rows stay on the screen until the new ones are here, and so do the saved values over them
      do await new Promise((r) => setTimeout(r, 50));
      while (!this.ended && this.settled() === step && !this.t.rows.calm);
      this.settled.update((s) => (s === step ? EMPTY : s));
    });
  }

  /* ---- when it did not work */

  private plainly(edit: RowEdit, why: VcolError): Refused {
    const said = messageOf(why);
    const column = [...edit.now.keys()].find((n) => said.includes(`'${n}'`)) ?? null;
    const words = why.code === CODE.EXISTS ? 'this value of the key is there already' : /does not fit the type/.test(said) ? 'this value is too large for the column' : said;
    return { edit, column, words, said: words === said ? '' : said };
  }

  private explain(why: VcolError, list: readonly RowEdit[]): Refused[] {
    const said = messageOf(why).replace(/, row \d+/, ''); // the engine counts from 0; the row stands beside it
    if (!why.faults.length) return [{ edit: null, column: null, words: said, said: '' }];
    return why.faults.map((f) => {
      const edit = this.editOf(f, list);
      const column = f.columns?.find((c) => edit?.now.has(c)) ?? f.columns?.[0] ?? null;
      return { edit, column, words: wordsOf(f, column), said };
    });
  }

  /** The row that a message is about: by its key, or by the refused value itself. */
  private editOf(f: Fault, list: readonly RowEdit[]): RowEdit | null {
    const v = f.values;
    if (!v) return null;
    const same = (e: RowEdit, c: string): boolean => {
      const p = e.now.get(c) ?? e.where.get(c) ?? e.old.get(c);
      if (!p || !(c in v)) return false;
      const given = v[c] ?? null;
      return given === null ? p.value === null : p.value !== null && alike({ type: p.type, value: given }, { type: p.type, value: String(p.value) });
    };
    const keys = this.t.rows.columns().filter((c) => c.key).map((c) => c.name);
    if (keys.length && keys.every((k) => k in v)) {
      const e = list.find((x) => keys.every((k) => same(x, k)));
      if (e) return e;
    }
    const about = f.columns ?? [];
    return list.find((e) => (e.kind === 'gone' ? f.kind === 'referenced' : about.some((c) => e.now.has(c))) && about.every((c) => same(e, c))) ?? null;
  }

  /** Rows that were not found with the values the person had seen: what do they say now? */
  private async compare(missed: readonly RowEdit[], again: boolean): Promise<void> {
    const found: Conflict[] = [];
    for (const edit of missed) {
      const names = [...edit.old.keys()];
      const theirs = this.t.rows.columns().some((c) => c.key) ? await this.now(edit, names) : null;
      if (!theirs) {
        found.push({ edit, gone: true, columns: [] });
        continue;
      }
      const columns = names.flatMap((name, k) => {
        const before = edit.old.get(name)!;
        const mine = edit.now.get(name) ?? null;
        const now = theirs[k]!;
        return alike(now, before) || (mine && alike(now, mine)) ? [] : [{ name, before, mine, theirs: now }];
      });
      if (columns.length) found.push({ edit, gone: false, columns });
      else {
        // the other person has made the same change
        const old = new Map(names.map((n, k) => [n, theirs[k]!]));
        this.replaceQuietly(edit, { ...edit, old });
      }
    }
    if (found.length) this.conflicts.set(found);
    else if (again) await this.send(this.inOrder(), false);
    else this.note.set('Nothing was saved: the rows change all the time. Try again.');
  }

  private async now(edit: RowEdit, names: readonly string[]): Promise<Param[] | null> {
    const params: Param[] = [];
    const tests = [...edit.where].map(([n, p]) => `${quote(n)} IS NOT DISTINCT FROM $${params.push(p)}`).join(' AND ');
    const a = await this.link.query(this.t.file.no(), `SELECT ${names.map(quote).join(', ')} FROM ${quote(this.t.name)} WHERE ${tests}`, { params, database: this.t.database, first: 1 });
    const b = a.batches[0];
    if (!b?.rows) return null;
    return b.columns.map((c) => ({ type: c.types?.[0] ?? c.type, value: c.values[0] ?? null }));
  }

  private replaceQuietly(e: RowEdit, now: RowEdit | null): void {
    this.step.update((s) => {
      const rows = new Map(s.rows);
      if (now) rows.set(e.id, now);
      else rows.delete(e.id);
      return { rows, added: s.added };
    });
  }

  /** `mine` says for a column that both have changed whether the own value counts. */
  async resolve(mine: (c: Conflict, column: string) => boolean, save: boolean): Promise<void> {
    for (const c of this.conflicts()) {
      const e = c.edit;
      if (c.gone || (e.kind === 'gone' && !mine(c, ''))) this.replaceQuietly(e, null);
      else {
        const old = new Map(e.old);
        const now = new Map(e.now);
        for (const x of c.columns) {
          if (e.kind === 'gone' || mine(c, x.name)) old.set(x.name, x.theirs);
          else {
            old.delete(x.name);
            now.delete(x.name);
          }
        }
        this.replaceQuietly(e, now.size || e.kind === 'gone' ? { ...e, old, now } : null);
      }
    }
    this.back = []; // the steps before stand on values that are not there any more
    this.conflicts.set([]);
    if (save) await this.save();
  }

  /** After a connection that broke during COMMIT: all of it is there, or nothing. */
  async settle(): Promise<void> {
    const list = this.unsure();
    if (this.settling || this.ended || !list.length || !this.t.file.no()) return;
    this.settling = true;
    const keys = this.t.rows.columns().filter((c) => c.key).map((c) => c.name);
    let known = 0;
    let there = 0;
    try {
      // a COMMIT that was sent before the connection broke may still run: it holds the right to write, so whoever gets it next sees the end of it
      await this.files.change(this.t.file, this.t.database, async (run) => {
        await run('BEGIN IMMEDIATE');
        for (const e of list) {
          const where = new Map(e.kind === 'new' ? e.now : e.kind === 'gone' ? [...e.where, ...e.old] : [...e.where, ...e.now]);
          if (e.kind === 'new' && !(keys.length && keys.every((k) => e.now.get(k)?.value != null))) continue;
          const params: Param[] = [];
          const tests = [...where].map(([n, p]) => `${quote(n)} IS NOT DISTINCT FROM $${params.push(p)}`).join(' AND ');
          const a = await run(`SELECT count(*) FROM ${quote(this.t.name)} WHERE ${tests}`, params);
          const n = Number(a.batches[0]?.columns[0]?.values[0] ?? 0);
          known++;
          if (e.kind === 'gone' ? n === 0 : n > 0) there++;
        }
        await run('ROLLBACK');
      });
    } catch (e) {
      // no connection: the next one asks again. Something else: a while later
      if (!(e instanceof VcolError && e.quiet)) {
        this.note.set(`It is not known yet whether the changes arrived: ${messageOf(e)}`);
        setTimeout(() => void this.settle(), 3000);
      }
      return;
    } finally {
      this.settling = false;
    }
    this.unsure.set([]);
    if (known && there === known) {
      this.note.set('The connection is back: the changes had arrived and are saved.');
      await this.done();
    } else if (known && !there) this.note.set('The connection is back: the changes had not arrived. They are kept here; save again.');
    else if (known) this.note.set('The connection is back, but some of these rows are different by now. Compare them before you save again.');
    else this.note.set('The connection is back. Whether the new rows had arrived cannot be told: look for them at the end of the table before you save again.');
  }
}

export function wordsOf(f: Fault, column: string | null): string {
  const value = column ? (f.values?.[column] ?? null) : null;
  switch (f.kind) {
    case 'not_null':
      return 'must not be empty';
    case 'check':
    case 'values':
    case 'shape':
      return f.test ? `does not fit the rule ${f.test.replace(/^\((.*)\)$/s, '$1').replaceAll('"', '')}` : f.text;
    case 'key':
    case 'unique':
      return value === null ? 'this value is there already' : `${value} is there already`;
    case 'foreign':
      return value === null ? f.text : `there is no ${value} in ${f.other ?? 'the other table'}`;
    case 'referenced':
      return `rows of ${f.other ?? 'another table'} still point to it`;
    default:
      return f.text;
  }
}

export const textOf = (p: Param | null): string => (p === null ? '–' : p.value === null ? 'null' : whole(p.value, p.type === T.JSON ? T.TEXT : p.type));
