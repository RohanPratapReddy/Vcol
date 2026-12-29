import { Injectable, computed, inject, signal } from '@angular/core';
import { plural, size } from '../data/format';
import { quote } from '../data/sql';
import { CODE, Connection, VcolError } from '../wire/connection';
import type { OpenFile } from './files';
import { Jobs, soon } from './jobs';
import { Places } from './places';
import { Workspace } from './workspace';

export type ExportFormat = 'csv' | 'jsonl' | 'xlsx' | 'vcol' | 'dump';
export const DUMPS = [['postgres', 'PostgreSQL', '.sql'], ['mysql', 'MySQL', '.sql'], ['sqlite', 'SQLite', '.sql'], ['mongo', 'MongoDB', ''], ['redis', 'Redis', '.redis']] as const;

export class ExportDraft {
  /** `all`: a whole database or file; `query`: what a command gives. */
  readonly what = signal<'table' | 'all' | 'query'>('table');
  readonly database = signal('');
  readonly table = signal('');
  readonly without = signal<ReadonlySet<string>>(new Set());
  readonly where = signal('');
  readonly format = signal<ExportFormat>('csv');
  readonly dump = signal<string>('postgres');
  readonly escape = signal(true);
  readonly place = signal('0:');
  /** Without its ending; null: called like what goes out. */
  readonly stem = signal<string | null>(null);
  readonly problem = signal<string | null>(null);

  constructor(
    readonly file: OpenFile,
    readonly sql = '',
  ) {}

  readonly ending = computed(() => (this.format() === 'dump' ? DUMPS.find((d) => d[0] === this.dump())![2] : `.${this.format()}`));
  readonly called = computed(() => {
    const own = this.stem();
    if (own !== null) return own;
    return this.what() === 'query' ? 'result' : this.what() === 'table' ? this.table() : this.format() === 'vcol' ? `${this.file.name.replace(/\.vcol$/i, '')}-copy` : this.database();
  });
  readonly path = computed(() => {
    const s = this.called().trim();
    const e = this.ending();
    return !s || !e || s.toLowerCase().endsWith(e) ? s : s + e;
  });
  /** null: all of them. */
  readonly columns = computed<readonly string[] | null>(() => {
    const all = this.what() === 'table' ? this.file.table(this.database(), this.table())?.columns.map((c) => c.name) : null;
    return all && this.without().size ? all.filter((c) => !this.without().has(c)) : null;
  });
}

@Injectable({ providedIn: 'root' })
export class Exports {
  private readonly link = inject(Connection);
  private readonly jobs = inject(Jobs);
  private readonly work = inject(Workspace);
  private readonly places = inject(Places);
  readonly now = signal<ExportDraft | null>(null);
  /** What was exported last, for each table: "Export" does the same again. */
  private readonly before = new Map<string, ExportDraft>();

  /** The page for it. */
  open(sql?: string, database?: string): void {
    const f = this.work.files.active();
    if (!f) return;
    const t = this.work.tab();
    const d = new ExportDraft(f, sql);
    d.place.set(this.places.beside(f));
    d.database.set(database || (t?.file === f ? t.database : (f.databases()?.[0]?.name ?? '')));
    if (sql !== undefined) d.what.set('query');
    else {
      const here = f.contents().get(d.database());
      const name = t?.file === f ? t.name : (here?.tables[0]?.name ?? '');
      d.table.set(name);
      if (!name) d.what.set('all');
    }
    this.now.set(d);
    this.work.area.set('export');
  }

  /** The same place and format as the last time; the first time it asks. */
  again(): void {
    const t = this.work.tab();
    const d = t && this.before.get(t.id);
    if (d && d.file === t.file) void this.start(d);
    else this.open();
  }

  /** How many rows fit; the condition is what the person has typed, and it only reads. */
  async count(d: ExportDraft, stop: AbortSignal): Promise<number> {
    const where = d.where().trim();
    const sql = d.what() === 'query' ? `SELECT count(*) FROM (\n${d.sql.replace(/;\s*$/, '')}\n) AS q` : `SELECT count(*) FROM ${quote(d.table())}${where ? ` WHERE (\n${where}\n)` : ''}`;
    const a = await this.link.query(d.file.no(), sql, { database: d.database(), stop });
    return Number(a.batches[0]?.columns[0]?.values[0] ?? 0);
  }

  async start(d: ExportDraft, replace = false): Promise<void> {
    const to = Places.target(d.place(), d.path());
    const what = d.what();
    const columns = d.columns();
    d.problem.set(null);
    const { job, end } = this.jobs.start(d.file, {
      name: `Export ${what === 'query' ? 'a result' : what === 'table' ? d.table() : d.format() === 'vcol' ? d.file.name : d.database()}`,
      where: `to ${d.path()}`,
      nothing: replace ? 'The file is as it was.' : 'No file was made.',
      work: async (j) => {
        const said = await j.ask<{ rows?: number; bytes?: number }>('export', {
          to,
          settings: {
            format: d.format() === 'dump' ? d.dump() : d.format(), database: d.database(), replace,
            ...(what === 'all' ? { all: true } : what === 'query' ? { sql: d.sql.replace(/;\s*$/, ''), name: 'result' } : { table: d.table(), ...(columns ? { columns } : {}), ...(d.where().trim() ? { where: d.where().trim() } : {}) }),
            ...(d.format() === 'csv' && d.escape() ? { escape: true } : {}),
          },
        });
        return `${[said?.rows === undefined ? '' : plural(said.rows, 'row'), said?.bytes === undefined ? '' : size(said.bytes)].filter(Boolean).join(', ') || 'done'}, to ${d.path()}`;
      },
      after: (j) => (j.state() === 'done' ? null : { word: 'Start again', run: () => (this.now.set(d), this.work.area.set('export')) }),
    });
    const quick = await soon(end);
    void end.then(() => {
      if (job.state() === 'done') {
        if (what === 'table') this.before.set(JSON.stringify([d.file.key, d.database(), d.table()]), d);
        if (d.format() === 'vcol') void this.places.look();
        return;
      }
      if (job.state() !== 'failed') return;
      if (job.error()?.code === CODE.EXISTS && !replace) {
        this.jobs.all.update((all) => all.filter((j) => j !== job)); // it did not begin: first the question
        this.work.asking.set({
          title: `Replace ${d.path()}?`,
          text: 'A file of this name is there already. The new one takes its place when it is whole.',
          yes: 'Replace',
          run: async () => {
            void this.start(d, true);
            return null;
          },
        });
      } else {
        d.problem.set(job.said());
        if (this.work.area() !== 'export') return;
        job.seen.set(true);
        this.now.set(d);
      }
    });
    if (this.work.area() !== 'export') return;
    if (!quick || job.state() === 'done') this.work.area.set('jobs');
  }

  /** The whole file as another .vcol beside it. */
  backUp(f: OpenFile): void {
    const day = new Date();
    const date = [day.getFullYear(), day.getMonth() + 1, day.getDate()].map((n) => String(n).padStart(2, '0')).join('-');
    const stem = `${f.name.replace(/\.vcol$/i, '')}-${date}`;
    const place = this.places.beside(f);
    this.jobs.start(f, {
      name: `Back up ${f.name}`,
      nothing: 'No copy was made.',
      work: async (j) => {
        for (let k = 1; ; k++) {
          const name = `${stem}${k > 1 ? `-${k}` : ''}.vcol`;
          try {
            const said = await j.ask<{ bytes?: number }>('backup', { to: Places.target(place, name) });
            return `${size(said?.bytes ?? 0)}, to ${name}`;
          } catch (e) {
            if (!(e instanceof VcolError && e.code === CODE.EXISTS) || k > 98) throw e;
          }
        }
      },
      after: (j) => (j.state() === 'done' ? null : { word: 'Start again', run: () => this.backUp(f) }),
    });
    this.work.area.set('jobs');
  }
}
