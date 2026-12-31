import { Injectable, effect, inject, signal, untracked } from '@angular/core';
import { name, restoreTable } from '../data/ddl';
import { when } from '../data/format';
import { Happening, HistoryFilter, HistoryState, options, timeOf, versionOf } from '../data/history';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';
import { Files, OpenFile } from './files';
import { Workspace } from './workspace';

/** So many entries come at once. */
export const STEP = 100;

export interface Known {
  readonly state: HistoryState | null;
  /** Why it cannot be seen. */
  readonly problem: string | null;
}

/** What was done to a file: whether that is written down, and the list. */
@Injectable({ providedIn: 'root' })
export class History {
  private readonly link = inject(Connection);
  private readonly files = inject(Files);
  private readonly work = inject(Workspace);
  readonly known = signal<ReadonlyMap<string, Known>>(new Map());
  /** Goes up when something new may stand in the history of the active file. */
  readonly moved = signal(0);
  private timer: ReturnType<typeof setTimeout> | undefined;

  constructor() {
    this.files.listen((f) => {
      if (f === this.files.active()) this.soon(f);
    });
    effect(() => {
      const f = this.files.active();
      const no = f?.no();
      if (f && no) untracked(() => void this.look(f));
    });
  }

  /** The entry is written right after the change that the notice tells of. */
  private soon(f: OpenFile): void {
    clearTimeout(this.timer);
    this.timer = setTimeout(() => void this.look(f), 400);
  }

  of(f: OpenFile | null): Known | null {
    return (f && this.known().get(f.key)) ?? null;
  }

  private keep(f: OpenFile, k: Known): void {
    this.known.update((m) => new Map(m).set(f.key, k));
  }

  async look(f: OpenFile): Promise<void> {
    const no = f.no();
    if (!no) return;
    try {
      const state = await this.link.history<HistoryState>(no, 'state');
      if (f.no() !== no) return;
      this.keep(f, { state, problem: null });
    } catch (e) {
      if ((e instanceof VcolError && e.quiet) || f.no() !== no) return;
      this.keep(f, { state: null, problem: messageOf(e) });
    }
    this.moved.update((n) => n + 1);
  }

  async turn(f: OpenFile, on: boolean, most?: number): Promise<void> {
    await this.files.change(f, '', async () => {
      const state = await this.link.history<HistoryState>(f.no(), on ? 'on' : 'off', most === undefined ? {} : { most });
      this.keep(f, { state, problem: null });
    });
    this.moved.update((n) => n + 1);
  }

  /** The newest ones. more: there are older ones. */
  async list(f: OpenFile, by: HistoryFilter, most: number): Promise<{ readonly entries: readonly Happening[]; readonly more: boolean }> {
    const out: Happening[] = [];
    let more = true;
    while (more && out.length < most) {
      const a = await this.link.history<{ entries: Happening[]; more: boolean }>(f.no(), 'list', { ...options(by), limit: Math.min(500, most - out.length), skip: out.length });
      out.push(...a.entries);
      more = a.more;
    }
    return { entries: out, more };
  }

  /** The numbers of the versions that a table still has. */
  async versions(f: OpenFile, database: string, table: string): Promise<ReadonlySet<number>> {
    const a = await this.link.query(f.no(), `SHOW VERSIONS FROM ${name(table)}`, { database, first: 100_000 });
    return new Set(a.batches.flatMap((b) => b.columns[0]?.values ?? []).map(Number));
  }

  /** Asks first. What the table is now is kept as a version too, so this can be taken back in the same way. */
  back(f: OpenFile, h: Happening, of = versionOf(h)): void {
    if (!of) return;
    const { database, table, version } = of;
    const sql = restoreTable(table, version);
    const at = when(timeOf(h));
    const open = this.work.tables().find((t) => t.file === f && t.database === database && t.name === table);
    const hasTriggers = (f.programs()?.objects ?? []).some((o) => o.kind === 'trigger' && o.table === table && (o.database ?? database) === database);
    this.work.asking.set({
      title: `Take ${table} back to before this change?`,
      text: `${table} becomes what it was before the change of ${at}: what was done to it since then is undone too. What it is now is kept as a version, so you can come back.${hasTriggers ? ` Its triggers do not run for this: what they have written into other tables stays.` : ''}`,
      sql,
      yes: 'Go back',
      run: async () => {
        if (open?.edits.count() || open?.edits.saving()) return `Some rows of ${table} are changed and not saved. Save or discard them first.`;
        try {
          await this.files.change(f, database, (run) => run(sql));
          await this.files.refresh(f, null);
          return null;
        } catch (e) {
          if (e instanceof VcolError && e.code === CODE.LOST) return messageOf(e);
          return `Nothing was changed: ${messageOf(e)}`;
        }
      },
    });
  }
}
