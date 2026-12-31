import type { Data } from '../wire/desk';
import { Injectable, computed, inject, signal } from '@angular/core';
import { plural } from '../data/format';
import type { TableInfo } from '../data/schema';
import { CODE, Connection, Source, VcolError, messageOf } from '../wire/connection';
import type { Fault } from '../wire/messages';
import type { OpenFile } from './files';
import { Job, JobNote, Jobs, soon } from './jobs';
import { Workspace } from './workspace';

export const FORMATS = [
  ['csv', 'CSV'], ['jsonl', 'JSON lines'], ['xlsx', 'Excel'], ['postgres', 'PostgreSQL dump'], ['mysql', 'MySQL dump'], ['sqlite', 'SQLite dump'], ['mongo', 'MongoDB dump'], ['redis', 'Redis dump'],
] as const;

export interface FoundColumn {
  readonly name: string;
  readonly type: string;
  readonly first: unknown;
  /** How it stands in the file, when that may be different: 01234. */
  readonly text?: string;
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
  /** The type of a new column; empty: the one that was found. */
  readonly type?: string;
}

/** What has to be known of an import when it is over. */
interface ImportData {
  readonly dump: boolean;
  /** Of a dump: all of its databases. */
  readonly databases: readonly string[];
  readonly table: string;
  readonly tables: number;
  readonly rows: number;
  readonly add: boolean;
}

/** One file that was chosen. */
export const oneFile = (f: File): Source => loneFile(f.name, f);
export const loneFile = (name: string, data: Data): Source => ({ name, size: data.size, files: [{ path: name, data }], folder: false });

/** The folder that mongodump makes: a folder for each database, with a file for each collection. What else lies there is not sent. */
export function dumpFolder(name: string, files: readonly { readonly path: string; readonly data: Data }[]): Source {
  const mine = files.flatMap(({ path, data }) => {
    const parts = path.split('/').filter(Boolean);
    const file = parts.at(-1) ?? '';
    if (!/\.(bson|metadata\.json)(\.gz)?$/i.test(file) || file.startsWith('.')) return [];
    const above = parts.at(-2) ?? name;
    return /^oplog\.bson/i.test(file) ? [] : [{ path: `${above}/${file}`, data }];
  });
  if (!mine.some((f) => /\.bson(\.gz)?$/i.test(f.path))) throw new Error('There is no MongoDB dump in this folder: it has no .bson files.');
  const seen = new Set<string>();
  for (const f of mine) {
    if (seen.has(f.path)) throw new Error(`There is more than one dump in this folder: ${f.path} is there twice. Choose the folder of one of them.`);
    seen.add(f.path);
  }
  mine.sort((a, b) => (a.path < b.path ? -1 : 1));
  return { name, size: mine.reduce((n, f) => n + f.data.size, 0), files: mine, folder: true };
}

/** One import from the choice of the file to its end. It stays while other pages are shown. */
export class ImportDraft {
  readonly source = signal<Source | null>(null);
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
  /** The file had this number then; it gets another one when the connection to its server was broken. */
  no = 0;
  stop = new AbortController();
  readonly dump = computed(() => this.found()?.format === 'dump');
  readonly target = computed(() => this.file.table(this.database(), this.table()) ?? null);
  /** The databases of a dump. Only when it is one alone it can get another name. */
  readonly databases = computed(() => this.found()?.databases?.map((x) => x.name) ?? []);
  /** The columns that tell the rows of the table apart, when the file has all of them. */
  readonly key = computed<readonly string[] | null>(() => {
    const key = this.target()?.rules?.key;
    return key?.length && key.every((k) => this.ways().some((w) => w.to === k)) ? key : null;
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
  /** Those of this page, by the id of their job. */
  private readonly drafts = new Map<string, ImportDraft>();

  constructor() {
    this.jobs.kinds.set('import', {
      said: (n, answer) => {
        const d = n.data as ImportData;
        const rows = (answer as { rows?: number } | null)?.rows ?? d.rows;
        if (!d.dump) return `${plural(rows, 'row')} into ${d.table}`;
        return `${plural(d.tables, 'table')} in ${d.databases.length === 1 ? `the database ${d.databases[0]}` : plural(d.databases.length, 'database')}`;
      },
      after: (j) => {
        const d = j.note.data as ImportData;
        if (j.state() === 'done') return { word: d.dump ? 'Show databases' : 'Show table', run: () => void this.show(j.note) };
        return { word: j.faults().length ? 'Show row' : 'Start again', run: () => void this.back(j) };
      },
    });
  }

  /** The page of an import that did not work. Of one that began in another page the file has to be chosen again. */
  private async back(j: Job): Promise<void> {
    let d = this.drafts.get(j.note.id);
    if (!d) {
      const f = await this.fileOf(j.note);
      if (!f) return;
      const { dump, databases, table, add } = j.note.data as ImportData;
      d = new ImportDraft(f);
      d.database.set(dump ? (f.databases()?.[0]?.name ?? '') : (databases[0] ?? ''));
      if (add) {
        d.into.set('add');
        d.table.set(table);
        await this.work.files.loadDatabase(f, d.database()).catch(() => undefined);
      }
      this.blame(d, j);
    }
    const other = this.now();
    if (other && other !== d) this.forget(other);
    this.now.set(d);
    this.work.area.set('import');
  }

  private blame(d: ImportDraft, j: Job): void {
    const f = j.faults();
    d.problem.set(j.state() === 'stopped' ? null : f[0]?.given === undefined ? j.said() : `${f.length === 1 ? 'A row does' : 'Some rows do'} not fit. Nothing was added.`);
    d.faults.set(f);
  }

  /** The file of a job; after a reload of the page it may not be open. */
  private async fileOf(n: JobNote): Promise<OpenFile | null> {
    if (!(await this.work.openFile(n.folder, n.path))) return null;
    return this.work.files.open().find((f) => f.folder === n.folder && f.path === n.path) ?? null;
  }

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
    if (d.take && d.epoch === this.link.epoch() && d.no === d.file.no()) this.link.leave(d.file.no(), d.take);
    d.take = 0;
  }

  cancel(): void {
    const d = this.now();
    if (d) this.forget(d);
    this.now.set(null);
    this.work.home();
  }

  /** A folder that was chosen or dropped. */
  async folder(d: ImportDraft, name: string, files: readonly { readonly path: string; readonly data: Data }[]): Promise<void> {
    try {
      await this.choose(d, dumpFolder(name, files));
    } catch (e) {
      this.forget(d);
      d.source.set(null);
      d.found.set(null);
      d.busy.set(null);
      d.format.set('');
      d.faults.set([]);
      d.problem.set(messageOf(e));
    }
  }

  async choose(d: ImportDraft, source: Source): Promise<void> {
    this.forget(d);
    d.source.set(source);
    d.format.set('');
    d.sheet.set('');
    d.names.set(true);
    const stem = (source.folder ? source.name : source.name.replace(/\.[^.]*$/, '')).replace(/[^\p{L}\p{N}_]+/gu, '_').replace(/^_+|_+$/g, '');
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
      const found = await this.link.work<Found>(d.file.no(), 'look', {
        take: d.take,
        settings: this.how(d),
        stop: stop.signal,
        on: (p) => {
          if (d.stop === stop && p.total) d.busy.set(`Looking at the file, ${Math.floor((100 * p.done) / p.total)} %`);
        },
      });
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
    if (!source || !d.file.no()) throw new VcolError(CODE.LOST, 'No connection.', [], true);
    const no = d.file.no();
    if (d.take && d.epoch === this.link.epoch() && d.no === no) return;
    const epoch = this.link.epoch();
    on(0, source.size);
    const take = await this.link.take(d.file.no(), source, stop, (n) => on(n, source.size));
    d.take = take;
    d.epoch = epoch;
    d.no = no;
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
    const fresh = d.into() === 'new';
    const table = fresh ? d.name().trim() : d.table();
    // several databases keep their names
    const databases = !dump ? [d.database()] : d.databases().length > 1 ? d.databases() : [d.name().trim()];
    const where = !dump ? `into ${table}` : databases.length > 1 ? `into ${plural(databases.length, 'database')}` : `into ${databases[0]}`;
    const columns = d.ways().filter((w) => w.to).map((w) => ({ from: w.from, to: w.to, ...(fresh && w.type ? { type: w.type } : {}) }));
    const key = d.replace() && !fresh ? d.key() : null;
    d.problem.set(null);
    d.faults.set([]);
    const settings = dump
      ? { ...this.how(d), ...(databases.length > 1 ? {} : { database: databases[0] }), strict: d.strict() }
      : { ...this.how(d), database: d.database(), table, new: fresh, columns, ...(key ? { key } : {}) };
    const { job, end } = this.jobs.start(d.file, {
      kind: 'import',
      name: `Import ${source.name}`,
      where,
      nothing: 'Nothing was added.',
      work: async (j) => {
        await this.send(d, j.stop.signal, (n, all) => j.step('send', n, all));
        j.phase.set(null);
        j.state.set('waiting');
        return j.ask(d.file, 'import', { take: d.take, settings });
      },
      data: { dump, databases, table: dump ? '' : table, tables: found.databases?.reduce((n, x) => n + x.tables.length, 0) ?? 0, rows: found.rows ?? 0, add: !fresh } satisfies ImportData,
    });
    this.drafts.set(job.note.id, d);
    d.job.set(job);
    void end.then(async () => {
      if (job.state() === 'done') {
        this.drafts.delete(job.note.id);
        this.forget(d);
        if (this.now() === d) this.now.set(null);
        await this.work.files.refresh(d.file, null);
        if (dump && databases[0]) await this.work.files.loadDatabase(d.file, databases[0]).catch(() => undefined);
      } else if (job.state() === 'failed') {
        this.blame(d, job);
        if (this.now() === d && this.work.area() === 'import') job.seen.set(true);
      }
    });
    if (!(await soon(end))) {
      if (this.work.area() === 'import') this.work.area.set('jobs');
      return;
    }
    if (job.state() !== 'done' || this.work.area() !== 'import') return;
    await this.work.files.refresh(d.file, null);
    if (this.work.files.open().includes(d.file)) await this.show(job.note);
  }

  private async show(n: JobNote): Promise<void> {
    const { dump, databases, table } = n.data as ImportData;
    const f = await this.fileOf(n);
    if (!f) return;
    if (dump) {
      this.showList();
      return;
    }
    const database = databases[0] ?? '';
    if (!f.contents().has(database)) await this.work.files.loadDatabase(f, database).catch(() => undefined);
    this.work.openTable(f, database, table, false);
  }

  private showList(): void {
    this.work.showSide();
    this.work.side.set('databases');
    this.work.home();
  }
}
