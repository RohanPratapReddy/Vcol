import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { count, plural } from '../data/format';
import { RowSource } from '../data/rows';
import { gridColumns } from '../data/schema';
import type { Filter, SortKey } from '../data/sql';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { Files, OpenFile } from './files';

export type PageName = 'rows' | 'columns' | 'rules' | 'storage';

export interface Chosen {
  readonly row: number;
  readonly column: number;
}

export class TableTab {
  readonly id: string;
  readonly page = signal<PageName>('rows');
  readonly chosen = signal<Chosen | null>(null);
  /** The rows on the screen; it is set with every picture, so only a real difference counts. */
  readonly range = signal<readonly [first: number, last: number]>([0, 0], { equal: (a, b) => a[0] === b[0] && a[1] === b[1] });
  readonly gone = signal(false);
  readonly info = computed(() => this.file.table(this.database, this.name));

  constructor(
    readonly file: OpenFile,
    readonly database: string,
    readonly name: string,
    readonly isView: boolean,
    readonly rows: RowSource,
  ) {
    this.id = idOf(file, database, name);
  }
}

const idOf = (f: OpenFile, database: string, name: string): string => JSON.stringify([f.key, database, name]);

export type Area = 'work' | 'files';

/** What is open and what is shown. */
@Injectable({ providedIn: 'root' })
export class Workspace {
  private readonly link = inject(Connection);
  readonly files = inject(Files);
  readonly tabs = signal<readonly TableTab[]>([]);
  readonly tab = signal<TableTab | null>(null);
  readonly area = signal<Area>('work');
  readonly panel = signal<'filter' | 'sort' | null>(null);
  readonly valueOpen = signal(false);
  readonly note = signal<string | null>(null);

  /** The right end of the status bar. */
  readonly status = computed(() => {
    if (this.link.state() === 'connecting') return 'connecting';
    if (this.link.state() !== 'ready') return 'no connection';
    if (this.files.busy()) return 'opening';
    const t = this.tab();
    if (this.area() === 'files' || !t) return this.files.open().length ? `${plural(this.files.open().length, 'file')} open` : 'ready';
    if (t.gone()) return `${t.name}: not there any more`;
    if (t.rows.problem()) return `${t.name}: error`;
    const n = t.rows.total();
    return n === null ? `${t.name}: loading` : n ? `${t.name}: ${plural(n, 'row')}` : `${t.name}: empty`;
  });

  constructor() {
    this.files.listen((f, changed) => {
      for (const t of this.tabs()) {
        if (t.file !== f) continue;
        // a notice that names nothing means that anything may be different
        const mine = !changed || (!changed.tables.length && !changed.other) || changed.tables.some((x) => x.database === t.database && x.table === t.name);
        // a view stands on tables that nobody names here, so it is asked again with every change
        if (mine || t.isView || changed.other) this.fill(t);
      }
    });
    effect(() => {
      if (this.link.epoch() < 2) return;
      untracked(() => {
        for (const t of this.tabs()) t.rows.pause();
        void this.files.reopen();
      });
    });
  }

  private fill(t: TableTab): void {
    if (t.isView) {
      const there = t.file.contents().get(t.database)?.views.includes(t.name) ?? false;
      t.gone.set(!there);
      if (there) t.rows.set(t.file.no(), [], null);
      return;
    }
    const info = t.info();
    t.gone.set(!info);
    if (!info) return;
    const columns = gridColumns(info);
    const names = new Set(columns.map((c) => c.name));
    // a filter or a sort by a column that was dropped or renamed cannot stay
    const f = t.rows.filter();
    const s = t.rows.sort();
    if (f.conditions.some((c) => !names.has(c.column)) || s.some((k) => !names.has(k.column))) {
      t.rows.filter.set({ ...f, conditions: f.conditions.filter((c) => names.has(c.column)) });
      t.rows.sort.set(s.filter((k) => names.has(k.column)));
      this.note.set(`${t.name}: a column of the filter or the order is gone, so that part was taken out.`);
    }
    t.rows.set(t.file.no(), columns, info.rows);
    const at = t.chosen();
    if (at && (at.column >= columns.length || (!t.rows.keeps && at.row >= info.rows))) t.chosen.set(null);
  }

  async openFile(folder: number, path: string): Promise<boolean> {
    try {
      await this.files.openFile(folder, path);
      this.note.set(null);
      return true;
    } catch (e) {
      if (!(e instanceof VcolError && e.quiet)) this.note.set(messageOf(e));
      return false;
    }
  }

  closeFile(f: OpenFile): void {
    for (const t of this.tabs()) if (t.file === f) this.closeTab(t);
    this.files.close(f);
  }

  openTable(file: OpenFile, database: string, name: string, isView: boolean): void {
    const id = idOf(file, database, name);
    let t = this.tabs().find((x) => x.id === id);
    if (!t) {
      t = new TableTab(file, database, name, isView, new RowSource(this.link, { database, table: name }, isView));
      this.fill(t);
      const made = t;
      this.tabs.update((all) => [...all, made]);
    }
    this.show(t);
  }

  show(t: TableTab): void {
    this.panel.set(null);
    this.tab.set(t);
    this.files.active.set(t.file);
    this.area.set('work');
  }

  closeTab(t: TableTab): void {
    const all = this.tabs();
    const at = all.indexOf(t);
    if (at < 0) return;
    t.rows.end();
    const rest = all.filter((x) => x !== t);
    this.tabs.set(rest);
    if (this.tab() === t) {
      this.panel.set(null);
      this.tab.set(rest[Math.min(at, rest.length - 1)] ?? null);
    }
  }

  choose(t: TableTab, filter: Filter, sort: readonly SortKey[]): void {
    t.chosen.set(null);
    t.rows.choose(filter, sort, t.info()?.rows ?? null);
    this.panel.set(null);
  }

  refresh(): void {
    const f = this.tab()?.file ?? this.files.active();
    if (f) void this.files.refresh(f, null);
  }

  home(): void {
    this.panel.set(null);
    this.area.set('work');
  }

  rangeText(t: TableTab): string {
    const n = t.rows.total();
    if (n === null) return '';
    if (!n) return '0 rows';
    const [first, last] = t.range();
    const all = t.info()?.rows;
    const from = t.rows.keeps && all !== undefined && all !== n ? `, chosen from ${count(all)}` : '';
    return `Rows ${count(first + 1)} to ${count(Math.min(last, n))} of ${count(n)}${from}`;
  }
}
