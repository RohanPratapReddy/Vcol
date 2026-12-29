import { Injectable, computed, inject, signal } from '@angular/core';
import { plural } from '../data/format';
import type { TableInfo } from '../data/schema';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';
import type { Fault } from '../wire/messages';
import type { OpenFile } from './files';
import { Job, Jobs, soon } from './jobs';
import { Workspace } from './workspace';

export const FORMATS = [
  ['csv', 'CSV'], ['jsonl', 'JSON lines'], ['xlsx', 'Excel'], ['postgres', 'PostgreSQL dump'], ['mysql', 'MySQL dump'], ['sqlite', 'SQLite dump'], ['mongo', 'MongoDB dump'], ['redis', 'Redis dump'],
] as const;

export interface FoundColumn {
  readonly name: string;
  readonly type: string;
  readonly first: unknown;
}

/** A table of a dump, as the service lists tables. */
export type FoundTable = Pick<TableInfo, 'name' | 'rows' | 'columns' | 'rules'>;

/** What the service has found in the file. */
export interface Found {
  readonly format: string;
  readonly rows?: number;
  readonly errors?: number;
  readonly sheets?: readonly { readonly name: string }[] | readonly string[] | null;
  readonly columns?: readonly FoundColumn[];
  readonly databases?: readonly { readonly name: string; readonly tables: readonly FoundTable[] }[];
  readonly report?: {
    readonly tables?: readonly { readonly table: string; readonly changed?: readonly unknown[]; readonly not_carried_over?: readonly unknown[] }[];
    readonly other_statements?: number;
  } | null;
  /** The commands of the dump that make no table: views, functions, triggers. */
  readonly other?: string;
}

/** Where a column of the file goes; empty: it is left out. */
export interface Way {
  readonly from: string;
  readonly to: string;
}

/** One import from the choice of the file to its end. It stays while other pages are shown. */
export class ImportDraft {
  readonly source = signal<File | null>(null);
  readonly format = signal('');
  readonly sheet = signal('');
  readonly names = signal(true);
  readonly found = signal<Found | null>(null);
  /** What happens to the file right now. */
  readonly busy = signal<string | null>(null);
  readonly problem = signal<string | null>(null);
  readonly faults = signal<readonly Fault[]>([]);
  readonly into = signal<'new' | 'add'>('new');
  readonly database = signal('');
  readonly table = signal('');
  readonly name = signal('');
  readonly replace = signal(false);
  readonly strict = signal(false);
  readonly ways = signal<readonly Way[]>([]);
  readonly job = signal<Job | null>(null);
  readonly running = computed(() => !!this.job() && !this.job()!.over());
  /** Its number in the service, and in which connection. */
  take = 0;
  epoch = 0;
  stop = new AbortController();
  readonly dump = computed(() => this.found()?.format === 'dump');
  readonly target = computed(() => this.file.table(this.database(), this.table()) ?? null);
  /** The column that tells the rows of the table apart, when it is one alone and the file has it. */
  readonly key = computed(() => {
    const key = this.target()?.rules?.key;
    return key?.length === 1 && this.ways().some((w) => w.to === key[0]) ? key[0]! : null;
  });

  constructor(readonly file: OpenFile) {}
}

const low = (s: string): string => s.toLowerCase().replace(/[\s_-]+/g, '');

@Injectable({ providedIn: 'root' })
export class Imports {
  private readonly link = inject(Connection);
  private readonly jobs = inject(Jobs);
  private readonly work = inject(Workspace);
  readonly now = signal<ImportDraft | null>(null);

  /** The page for it, into this table when one is named. */
  open(table = ''): void {
    const f = this.work.files.active();
    if (!f) {
      this.work.area.set('new-file');
      return;
    }
    const was = this.now();
    if (!was || was.file !== f || was.running() || (table && was.table() !== table)) {
      if (was) this.forget(was);
      const d = new ImportDraft(f);
      const t = this.work.tab();
      d.database.set(t?.file === f ? t.database : (f.databases()?.[0]?.name ?? ''));
      if (table) {
        d.into.set('add');
        d.table.set(table);
      }
      this.now.set(d);
    }
    this.work.area.set('import');
  }

  private forget(d: ImportDraft): void {
    if (d.running()) return; // its job needs the file
    d.stop.abort();
    if (d.take && d.epoch === this.link.epoch() && d.file.no()) this.link.leave(d.file.no(), d.take);
    d.take = 0;
  }

  cancel(): void {
    const d = this.now();
    if (d) this.forget(d);
    this.now.set(null);
    this.work.home();
  }

  async choose(d: ImportDraft, source: File): Promise<void> {
    this.forget(d);
    d.source.set(source);
    d.format.set('');
    d.sheet.set('');
    d.names.set(true);
    const stem = source.name.replace(/\.[^.]*$/, '').replace(/[^\p{L}\p{N}_]+/gu, '_').replace(/^_+|_+$/g, '');
    d.name.set(stem || 'data');
    await this.look(d);
  }

  /** After every change of the format or the sheet. */
  async look(d: ImportDraft): Promise<void> {
    d.stop.abort();
    const stop = (d.stop = new AbortController());
    d.problem.set(null);
    d.faults.set([]);
    d.found.set(null);
    try {
      await this.send(d, stop.signal, (n, all) => d.busy.set(`Sending the file, ${Math.floor((100 * n) / (all || 1))} %`));
      d.busy.set('Looking at the file');
      const found = await this.link.work<Found>(d.file.no(), 'look', { take: d.take, settings: this.how(d), stop: stop.signal });
      if (stop.signal.aborted) return;
      d.found.set(found);
      if (found && found.format !== 'dump') d.format.set(found.format);
      if (found?.format === 'dump') {
        if (!d.format()) d.format.set('dump');
        const name = found.databases?.[0]?.name;
        d.name.set(name && name !== 'main' ? name : d.name());
      }
      this.match(d);
    } catch (e) {
      if (!stop.signal.aborted && !(e instanceof VcolError && e.quiet)) d.problem.set(`This file cannot be read: ${messageOf(e)}`);
    } finally {
      if (d.stop === stop) d.busy.set(null);
    }
  }

  private how(d: ImportDraft): Record<string, unknown> {
    return { ...(d.format() ? { format: d.format() } : {}), ...(d.sheet() ? { sheet: d.sheet() } : {}), ...(d.names() ? {} : { no_names: true }) };
  }

  /** The service has it only for one connection. */
  private async send(d: ImportDraft, stop: AbortSignal, on: (done: number, all: number) => void): Promise<void> {
    const source = d.source();
    if (!source || !d.file.no()) throw new VcolError(CODE.LOST, 'No connection to the service.');
    if (d.take && d.epoch === this.link.epoch()) return;
    const epoch = this.link.epoch();
    on(0, source.size);
    const take = await this.link.take(d.file.no(), source, stop, (n) => on(n, source.size));
    d.take = take;
    d.epoch = epoch;
  }

  /** The columns of the file to those of the same name. */
  match(d: ImportDraft): void {
    const found = d.found()?.columns ?? [];
    if (d.into() === 'new') {
      d.ways.set(found.map((c) => ({ from: c.name, to: c.name })));
      return;
    }
    const names = d.target()?.columns.map((c) => c.name) ?? [];
    const used = new Set<string>();
    d.ways.set(
      found.map((c) => {
        const to = names.find((n) => n === c.name) ?? names.find((n) => low(n) === low(c.name)) ?? '';
        if (used.has(to)) return { from: c.name, to: '' };
        used.add(to);
        return { from: c.name, to };
      }),
    );
  }

  async start(d: ImportDraft): Promise<void> {
    const found = d.found();
    const source = d.source();
    if (!found || !source || d.running()) return;
    const dump = d.dump();
    const table = d.into() === 'new' ? d.name().trim() : d.table();
    const rows = found.rows ?? 0;
    const key = d.replace() && d.into() === 'add' ? d.key() : null;
    d.problem.set(null);
    d.faults.set([]);
    const settings = dump
      ? { ...this.how(d), database: d.name().trim(), strict: d.strict() }
      : { ...this.how(d), database: d.database(), table, new: d.into() === 'new', columns: d.ways().filter((w) => w.to), ...(key ? { key } : {}) };
    const { job, end } = this.jobs.start(d.file, {
      name: `Import ${source.name}`,
      where: dump ? `into ${d.name().trim()}` : `into ${table}`,
      nothing: 'Nothing was added.',
      work: async (j) => {
        await this.send(d, j.stop.signal, (n, all) => j.step('send', n, all));
        j.phase.set(null);
        j.state.set('waiting');
        await j.ask('import', { take: d.take, settings });
        return dump ? `${plural(found.databases?.reduce((n, x) => n + x.tables.length, 0) ?? 0, 'table')} in the database ${d.name().trim()}` : `${plural(rows, 'row')} into ${table}`;
      },
      after: (j) => {
        if (j.state() === 'done') return dump ? { word: 'Show databases', run: () => this.showList() } : { word: 'Show table', run: () => this.show(d, table) };
        const run = (): void => {
          if (this.now() !== d) {
            const other = this.now();
            if (other) this.forget(other);
          }
          this.now.set(d);
          this.work.area.set('import');
        };
        return { word: j.faults().length ? 'Show row' : 'Start again', run };
      },
    });
    d.job.set(job);
    void end.then(async () => {
      if (job.state() === 'done') {
        this.forget(d);
        if (this.now() === d) this.now.set(null);
        await this.work.files.refresh(d.file, null);
        if (dump) await this.work.files.loadDatabase(d.file, d.name().trim()).catch(() => undefined);
      } else if (job.state() === 'failed') {
        const f = job.faults();
        d.problem.set(f[0]?.given === undefined ? job.said() : `${f.length === 1 ? 'A row does' : 'Some rows do'} not fit. Nothing was added.`);
        d.faults.set(f);
        if (this.now() === d && this.work.area() === 'import') job.seen.set(true);
      }
    });
    if (!(await soon(end))) {
      if (this.work.area() === 'import') this.work.area.set('jobs');
      return;
    }
    if (job.state() !== 'done' || this.work.area() !== 'import') return;
    await this.work.files.refresh(d.file, null);
    if (dump) this.showList();
    else this.show(d, table);
  }

  private show(d: ImportDraft, table: string): void {
    if (this.work.files.open().includes(d.file)) this.work.openTable(d.file, d.database(), table, false);
  }

  private showList(): void {
    this.work.showSide();
    this.work.side.set('databases');
    this.work.home();
  }
}
