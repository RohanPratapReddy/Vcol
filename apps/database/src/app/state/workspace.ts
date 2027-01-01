import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { count, plural } from '../data/format';
import { RowSource } from '../data/rows';
import { gridColumns } from '../data/schema';
import type { Filter, SortKey } from '../data/sql';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { CodeTab } from './code-tab';
import { Edits } from './edits';
import { Files, OpenFile } from './files';
import { Jobs } from './jobs';
import { Rights } from './rights';
import { FAR, Servers } from './servers';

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
  readonly edits: Edits;
  /** A place that the grid shall show. */
  readonly jump = signal<Chosen | null>(null);
  /** The chosen line in "Columns" or "Rules". */
  readonly line = signal(-1);

  constructor(
    readonly file: OpenFile,
    readonly database: string,
    readonly name: string,
    readonly isView: boolean,
    readonly rows: RowSource,
    link: Connection,
    files: Files,
  ) {
    this.id = idOf(file, database, name);
    this.edits = new Edits(link, files, this);
  }
}

const idOf = (f: OpenFile, database: string, name: string): string => JSON.stringify([f.key, database, name]);

export type Tab = TableTab | CodeTab;
export type Area = 'work' | 'files' | 'new-file' | 'new-table' | 'approval' | 'overview' | 'history' | 'import' | 'export' | 'jobs' | 'server' | 'users' | 'cluster' | 'settings' | 'shortcuts' | 'people' | 'looking';

/** What the page with the viewers should show next (views/looking.ts). */
export type ToLook = { readonly folder: number; readonly path: string } | { readonly given: readonly File[] };

/** Two tables at the same time. A place without one waits for the table that is opened next. */
export interface Beside {
  readonly first: TableTab | null;
  readonly second: TableTab | null;
  /** Beside each other, else one below the other. */
  readonly row: boolean;
  /** Of the first one, in hundredths. */
  readonly share: number;
}
export const SHARE = { least: 15, most: 85, first: 50 } as const;
export type Edge = 'left' | 'right' | 'top' | 'bottom';

export interface Question {
  readonly title: string;
  readonly text: string;
  /** The command that will run. */
  readonly sql?: string;
  readonly yes: string;
  /** false: it did not work, the question stays. */
  readonly run: () => Promise<string | null>;
  readonly other?: { readonly word: string; readonly run: () => void };
}

/** What is open and what is shown. */
@Injectable({ providedIn: 'root' })
export class Workspace {
  private readonly link = inject(Connection);
  readonly files = inject(Files);
  private readonly jobs = inject(Jobs);
  private readonly servers = inject(Servers);
  private readonly rights = inject(Rights);
  readonly tabs = signal<readonly Tab[]>([]);
  readonly now = signal<Tab | null>(null);
  readonly beside = signal<Beside | null>(null);
  /** The same, as long as one of the two is the open tab: text and other pages have the whole place. */
  readonly pair = computed(() => {
    const b = this.beside();
    const t = this.now();
    return b && t && (b.first === t || b.second === t) ? b : null;
  });
  /** The place that a table goes to when both are taken: the one that was used last. */
  private near: 'first' | 'second' = 'first';
  readonly tables = computed(() => this.tabs().filter((t) => t instanceof TableTab));
  /** The open tab when it is a table. */
  readonly tab = computed(() => {
    const t = this.now();
    return t instanceof TableTab ? t : null;
  });
  /** The open tab when it is text. */
  readonly code = computed(() => {
    const t = this.now();
    return t instanceof CodeTab ? t : null;
  });
  /** What the left pane lists. */
  readonly side = signal<'databases' | 'programs'>('databases');
  readonly resultsOpen = signal(false);
  readonly detailsOpen = signal(false);
  readonly area = signal<Area>('work');
  /** What a new file begins with. */
  readonly startWith = signal<'nothing' | 'data'>('nothing');
  readonly panel = signal<'filter' | 'sort' | null>(null);
  readonly valueOpen = signal(false);
  readonly note = signal<string | null>(null);
  /** What "Files" shows when it is opened for one file: its folder, and the file marked. */
  readonly marked = signal<{ readonly folder: number; readonly path: string } | null>(null);
  /** The question that stands over everything else. */
  readonly asking = signal<Question | null>(null);
  /** The desktop program has a window of the system for it. */
  askForFiles: (() => void) | null = null;

  /** Somebody wants to open a file. */
  pick(): void {
    if (this.askForFiles) this.askForFiles();
    else this.area.set('files');
  }

  /** The table that gets another name. */
  readonly renaming = signal<TableTab | null>(null);
  /** The form that stands above the lines of "Columns" or "Rules". */
  readonly form = signal<'add' | 'change' | null>(null);

  /** The right end of the status bar. */
  readonly status = computed(() => {
    if (this.link.state() === 'connecting') return 'connecting';
    if (this.link.state() !== 'ready') return 'no connection';
    if (this.files.busy()) return 'opening';
    const lost = this.now()?.file ?? this.files.active();
    if (lost?.far && !lost.no()) return `no connection to ${lost.folderName}`;
    const t = this.tab();
    if (this.area() === 'approval') return this.files.active()?.programs()?.approved ? 'Approved' : 'Not approved. Nothing runs.';
    if (this.area() === 'overview') return this.files.active()?.name ?? 'no file';
    if (this.area() === 'history') return `history of ${this.files.active()?.name ?? 'no file'}`;
    if (this.area() === 'users') {
      const f = this.files.active();
      const n = this.rights.changes(f).size;
      return `rights of ${f?.name ?? 'no file'}${n ? `: ${plural(n, 'change')} not saved` : ''}`;
    }
    if (this.area() === 'cluster') return `cluster of ${this.files.active()?.name ?? 'no file'}`;
    if (this.area() === 'people') return 'users of this app';
    if (this.area() === 'looking') return this.looked().said || 'ready';
    if (this.area() === 'settings' || this.area() === 'shortcuts') return this.area();
    if (this.files.active()?.locked()) return `${this.files.active()!.name}: not logged in`;
    if (this.area() === 'import') return 'import';
    if (this.area() === 'export') return 'export';
    if (this.area() === 'server') return this.servers.editing() ? 'change a server' : 'add a server: not added yet';
    if (this.area() === 'new-table') return 'new table: not created yet';
    if (this.area() !== 'work' || !t) return this.files.open().length ? `${plural(this.files.open().length, 'file')} open` : 'ready';
    if (t.gone()) return `${t.name}: not there any more`;
    if (t.rows.problem()) return `${t.name}: error`;
    if (t.edits.saving()) return `${t.name}: saving`;
    if (t.edits.refused().length) return `${t.name}: ${plural(t.edits.refused().length, 'value')} refused`;
    if (t.edits.count()) return `${t.name}: ${plural(t.edits.count(), 'change')} not saved`;
    if (t.edits.justSaved()) return `${t.name}: saved`;
    if (t.page() === 'columns') return `${t.name}: ${plural(t.info()?.columns.length ?? 0, 'column')}`;
    const n = t.rows.total();
    return n === null ? `${t.name}: loading` : n ? `${t.name}: ${plural(n, 'row')}` : `${t.name}: empty`;
  });

  constructor() {
    this.files.listen((f, changed) => {
      for (const t of this.tables()) {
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
        for (const t of this.tables()) t.rows.pause();
        void this.files.reopen(this.files.open());
      });
    });
    this.files.lost = (f) => {
      for (const t of this.tables()) if (t.file === f) t.rows.pause();
    };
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
    void t.edits.settle();
    const at = t.chosen();
    if (at && (at.column >= columns.length || (!t.rows.keeps && at.row >= info.rows + t.edits.added().length))) t.chosen.set(null);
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

  readonly unsaved = computed(() => this.tabs().filter((t) => (t instanceof TableTab ? !t.gone() && (t.edits.count() > 0 || t.edits.saving()) : t.dirty() || t.keeping())));

  /** Goes on only when nothing of these tabs would be lost. */
  private leave(tabs: readonly Tab[], then: () => void): void {
    const open = tabs.filter((t) => this.unsaved().includes(t));
    if (!open.length) {
      then();
      return;
    }
    const names = open.map((t) => (t instanceof TableTab ? `${t.name}: ${t.edits.words() || 'being saved'}` : `${t.name()}: the text`)).join('; ');
    this.asking.set({
      title: 'There are changes that are not saved',
      text: `${names}. Closing without saving drops them.`,
      yes: 'Save and close',
      run: async () => {
        for (const t of open) await (t instanceof TableTab ? t.edits.save() : t.keep());
        const left = open.find((t) => (t instanceof TableTab ? t.edits.count() : t.dirty()));
        if (!left) then();
        else this.show(left); // the reason stands there
        return null;
      },
      other: { word: 'Close without saving', run: then },
    });
  }

  closeFile(f: OpenFile): void {
    const mine = this.tabs().filter((t) => t.file === f);
    const close = (): void => {
      for (const t of mine) this.drop(t);
      this.files.close(f);
      if (this.area() === 'import' || this.area() === 'export' || this.area() === 'history' || this.area() === 'users' || this.area() === 'cluster') this.home();
      this.rights.forget(f);
    };
    const open = this.rights.changes(f).size;
    if (open) {
      this.asking.set({
        title: `${plural(open, 'change')} of the rights in ${f.name} ${open === 1 ? 'is' : 'are'} not saved`,
        text: 'Closing the file drops them.',
        yes: 'Close without saving',
        run: () => {
          this.rights.forget(f);
          setTimeout(() => this.closeFile(f)); // there may be another question
          return Promise.resolve(null);
        },
      });
      return;
    }
    const going = this.jobs.of(f);
    if (!going.length) {
      this.leave(mine, close);
      return;
    }
    this.asking.set({
      title: `${plural(going.length, 'job')} of ${f.name} ${going.length === 1 ? 'is' : 'are'} not finished`,
      text: `${going.map((j) => j.note.name).join('; ')}. Closing the file stops ${going.length === 1 ? 'it' : 'them'}, and nothing half done stays.`,
      yes: 'Stop and close',
      run: async () => {
        for (const j of going) j.halt();
        // the question goes first: there may be another one, about changes that are not saved
        setTimeout(() => this.leave(mine, close));
        return null;
      },
    });
  }

  /** The table is built differently from now on, so changes of its rows must not be waiting. */
  build(t: TableTab, commands: readonly string[]): Promise<void> {
    if (t.edits.count() || t.edits.saving()) return Promise.reject(new Error('Some rows of this table are changed and not saved. Save or discard them first.'));
    return this.files.build(t.file, t.database, commands);
  }

  addRow(t: TableTab): void {
    if (t.edits.table() || t.rows.total() === null) return;
    const row = t.edits.add();
    const columns = t.rows.columns();
    const column = Math.max(0, columns.findIndex((c) => !c.input?.locked && c.input?.start === null));
    t.page.set('rows');
    t.chosen.set({ row, column });
    t.jump.set({ row, column });
  }

  renamed(t: TableTab, name: string): void {
    this.drop(t);
    this.openTable(t.file, t.database, name, false);
  }

  openTable(file: OpenFile, database: string, name: string, isView: boolean): void {
    const id = idOf(file, database, name);
    let t = this.tables().find((x) => x.id === id);
    if (!t) {
      t = new TableTab(file, database, name, isView, new RowSource(this.link, { database, table: name }, isView), this.link, this.files);
      this.fill(t);
      const made = t;
      this.tabs.update((all) => [...all, made]);
    }
    this.show(t);
  }

  add(t: CodeTab): void {
    this.tabs.update((all) => [...all, t]);
    this.show(t);
  }

  show(t: Tab): void {
    this.panel.set(null);
    if (this.now() !== t) this.form.set(null);
    const b = this.beside();
    if (b && t instanceof TableTab) {
      if (b.first !== t && b.second !== t) {
        this.near = !b.first ? 'first' : !b.second ? 'second' : this.near;
        this.beside.set({ ...b, [this.near]: t });
      } else this.near = b.first === t ? 'first' : 'second';
    }
    this.now.set(t);
    this.files.active.set(t.file);
    this.area.set('work');
  }

  /** The table that was looked at before this one, or any other. */
  private otherThan(t: TableTab): TableTab | null {
    const b = this.beside();
    const there = b && (b.first === t ? b.second : b.first);
    return there ?? this.tables().filter((x) => x !== t && !x.gone()).at(-1) ?? null;
  }

  /** Puts a table at this edge; what was shown takes the other half. */
  put(t: TableTab, edge: Edge): void {
    const now = this.tab();
    const other = now && now !== t ? now : this.otherThan(t);
    const ahead = edge === 'left' || edge === 'top';
    this.beside.set({ first: ahead ? t : other, second: ahead ? other : t, row: edge === 'left' || edge === 'right', share: this.beside()?.share ?? SHARE.first });
    this.near = ahead ? 'second' : 'first';
    this.show(t);
  }

  /** Two tables, or only one again. */
  turnBeside(): void {
    const t = this.tab();
    if (this.beside() && this.pair()) this.beside.set(null);
    else if (t) this.put(t, 'left');
    else {
      const any = this.tables().at(-1);
      if (any) this.put(any, 'left');
      else this.note.set('Open a table first. Then a second one can stand beside it.');
    }
  }

  share(n: number): void {
    this.beside.update((b) => b && { ...b, share: Math.round(Math.max(SHARE.least, Math.min(SHARE.most, n)) * 10) / 10 });
  }

  closeTab(t: Tab): void {
    this.leave([t], () => this.drop(t));
  }

  drop(t: Tab): void {
    const all = this.tabs();
    const at = all.indexOf(t);
    if (at < 0) return;
    if (t instanceof TableTab) {
      t.rows.end();
      t.edits.end();
    } else t.end();
    const rest = all.filter((x) => x !== t);
    this.tabs.set(rest);
    const b = this.beside();
    const pair = b && (b.first === t || b.second === t) ? (b.first === t ? b.second : b.first) : null;
    if (b && (b.first === t || b.second === t)) this.beside.set(null);
    if (this.now() === t) {
      this.panel.set(null);
      this.now.set(pair ?? rest[Math.min(at, rest.length - 1)] ?? null);
    }
  }

  choose(t: TableTab, filter: Filter, sort: readonly SortKey[]): void {
    t.chosen.set(null);
    t.rows.choose(filter, sort, t.info()?.rows ?? null);
    this.panel.set(null);
  }

  refresh(): void {
    const f = this.now()?.file ?? this.files.active();
    if (f) void this.files.refresh(f, null);
  }

  /** Opens the list at the left when it is hidden; the app sets this. */
  showSide: () => void = () => undefined;

  /** Runs it, and says above the page what went wrong. */
  trying(f: () => Promise<unknown>): void {
    f().catch((e: unknown) => (e instanceof VcolError && e.quiet ? undefined : this.note.set(messageOf(e))));
  }

  /** Any file that is no database: it opens in a viewer. */
  readonly toLook = signal<readonly ToLook[]>([]);
  /** What the viewers say about themselves. They are loaded when they are needed, and stay then. */
  readonly looked = signal<{ readonly said: string; readonly many: number; readonly unsaved: number }>({ said: '', many: 0, unsaved: 0 });
  look(at: ToLook): void {
    this.toLook.update((all) => [...all, at]);
    this.area.set('looking');
  }

  showFile(folder: number, path: string): void {
    if (folder >= FAR) this.far.set(folder - FAR);
    this.marked.set({ folder, path });
    this.area.set('files');
  }

  /** The files of a server, on the page "Files and servers". */
  readonly far = signal(0);
  showServer(no: number): void {
    this.far.set(no);
    this.area.set('files');
  }

  addServer(): void {
    const no = this.servers.closed();
    if (no) {
      this.note.set(no);
      return;
    }
    this.servers.editing.set(null);
    this.area.set('server');
  }

  /** Out of the service. The page begins anew, so that nothing of this user stays in it. */
  signOut(): void {
    const n = this.unsaved().length + this.rights.open() + Number(this.jobs.bound());
    const out = async (): Promise<string | null> => {
      try {
        await this.link.signOut();
        return null;
      } catch (e) {
        return messageOf(e);
      }
    };
    if (!n) {
      void out().then((e) => e && this.note.set(e));
      return;
    }
    this.asking.set({ title: 'Sign out?', text: 'There are changes that are not saved, or jobs that need this page. Signing out drops them.', yes: 'Sign out', run: out });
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
    return `Rows ${count(Math.min(first + 1, n))} to ${count(Math.min(last, n))} of ${count(n)}${from}`;
  }
}
