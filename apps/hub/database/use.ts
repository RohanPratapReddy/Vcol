import { Injector, Type, computed, effect, inject, runInInjectionContext, signal, untracked } from '@angular/core';
import { count, kindOf, plural } from '../../../packages/common/data';
import type { PatternHit } from '../../../packages/common/find/patterns';
import { Shell } from '../../../packages/common/frame/shell';
import { Drops } from '../../../packages/common/drop/drops';
import { isDump } from '../../../packages/common/pc/computer';
import { Found, Handle, LeftGroup, Mode, Page, Picked, Side, Tool, Use } from '../../../packages/common/frame/use';
import { chooseFiles } from '../../../packages/common/ui/files';
import type { MenuItem } from '../../../packages/common/ui/menu';
import { VcolError } from '../../../packages/common/wire/connection';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import { ActionId, actionOf } from '../../database/src/app/state/keys';
import { Code } from '../../database/src/app/state/code';
import { CodeTab } from '../../database/src/app/state/code-tab';
import { Exports } from '../../database/src/app/state/exports';
import type { OpenFile } from '../../database/src/app/state/files';
import { Imports } from '../../database/src/app/state/imports';
import { sameLooks } from '../../../packages/common/frame/look';
import { Prefs } from '../../database/src/app/state/prefs';
import { Queries } from '../../database/src/app/state/queries';
import { Rights } from '../../database/src/app/state/rights';
import { Area, Tab, TableTab, Workspace } from '../../database/src/app/state/workspace';
import { Joint } from '../joint';
import { Bar, DatabasePage, RowSide } from './view';
import { AsDataset } from './as-dataset';

export const AREAS: Readonly<Record<Area, string>> = { work: 'Database', files: 'Files and servers', 'new-file': 'New database', 'new-table': 'New table', approval: 'Approval', overview: 'Overview', history: 'History', import: 'Import', export: 'Export', jobs: 'Jobs', server: 'Server', users: 'Users', cluster: 'Cluster', settings: 'Settings of Database', shortcuts: 'Shortcuts', people: 'Users of this app', looking: 'File' };
const LOOK = 'The database is open in "Look". Switch to "Change" at the top right first.';

/** The finished app for databases (apps/database) as one of the uses: its state stays where it is, and its tabs become pages of this window. */
export class DatabaseUse extends Use {
  readonly id = 'database';
  readonly word = 'Database';
  readonly icon = 'db' as const;
  override readonly bar: Type<unknown> = Bar;
  readonly shell: Shell;
  readonly joint: Joint;
  readonly work: Workspace;
  readonly code: Code;
  readonly queries: Queries;
  private readonly prefs: Prefs;
  private readonly imports: Imports;
  private readonly exports: Exports;
  private readonly rights: Rights;
  private readonly link: Link;
  private readonly change = signal(false);
  private readonly kept = new WeakSet<TableTab>();
  override readonly mode: Mode = { words: ['Look', 'Change'], change: this.change, turn: (on) => this.change.set(on) };

  constructor(injector: Injector) {
    super(injector);
    const get = runInInjectionContext(injector, () => ({ shell: inject(Shell), joint: inject(Joint), work: inject(Workspace), code: inject(Code), queries: inject(Queries), prefs: inject(Prefs), imports: inject(Imports), exports: inject(Exports), rights: inject(Rights), link: inject(Link) }));
    this.shell = get.shell;
    this.joint = get.joint;
    this.work = get.work;
    this.code = get.code;
    this.queries = get.queries;
    this.prefs = get.prefs;
    this.imports = get.imports;
    this.exports = get.exports;
    this.rights = get.rights;
    this.link = get.link;
    this.work.askForFiles = () => void this.choose();
    this.work.showSide = () => this.shell.left.set(true);
    runInInjectionContext(injector, () => {
      // one look for all parts of the window; the window keeps it
      this.prefs.led = true;
      if (this.shell.fresh) this.shell.dress({ size: this.prefs.size(), code: this.prefs.code(), colours: this.prefs.colours(), own: this.prefs.own() });
      this.prefs.wear(this.shell.looks());
      effect(() => {
        const l = this.shell.looks();
        untracked(() => sameLooks(l, this.prefs.looks()) || this.prefs.wear(l));
      });
      effect(() => {
        const l = this.prefs.looks();
        untracked(() => this.shell.dress(l));
      });
      effect(() => {
        const f = this.work.files.active();
        this.place.set(f ? { folder: f.folder, path: f.path } : null);
      });
      effect(() => this.status.set(this.work.status()));
      // a table only looked at says so wherever something would change it
      effect(() => {
        for (const t of this.work.tables()) {
          if (this.kept.has(t)) continue;
          this.kept.add(t);
          const own = t.edits.table.bind(t.edits);
          t.edits.table = () => own() ?? (this.change() ? null : LOOK);
        }
      });
      // a page was chosen: the app shows the same
      effect(() => {
        const p = this.shell.now();
        if (p?.use === this) untracked(() => this.follow(p));
      });
      // the app went somewhere by itself: its page comes to the front
      effect(() => {
        const tabs = this.work.tabs();
        const now = this.work.now();
        const area = this.work.area();
        const open = this.work.files.open().length;
        untracked(() => this.match(tabs, now, area, open > 0));
      });
      effect(() => {
        for (const p of this.shell.pages()) {
          const t = p.use === this ? tabOf(p) : null;
          if (!t) continue;
          p.title.set(nameOfTab(t));
          p.mark.set(t instanceof TableTab ? t.edits.count() > 0 : t.dirty());
        }
      });
    });
  }

  private follow(p: Page): void {
    const t = tabOf(p);
    if (t) {
      if (this.work.now() !== t || this.work.area() !== 'work') this.work.show(t);
    } else {
      const area = p.inputs['area'] as Area | undefined;
      if (area && this.work.area() !== area) this.work.area.set(area);
    }
  }
  private match(tabs: readonly Tab[], now: Tab | null, area: Area, open: boolean): void {
    const mine = this.shell.pages().filter((p) => p.use === this);
    for (const p of mine) {
      const t = tabOf(p);
      if (t && !tabs.includes(t)) void this.shell.close(p, true);
    }
    for (const t of tabs) if (!mine.some((p) => tabOf(p) === t)) this.shell.pages.update((all) => [...all, this.pageOf(t)]);
    if (this.shell.use() !== this) return;
    if (area === 'jobs') {
      // jobs of all uses stand together
      this.work.area.set('work');
      this.shell.choose(this.joint.work);
    } else if (area === 'work' && now) {
      const p = this.shell.pages().find((x) => tabOf(x) === now);
      if (p && this.shell.now() !== p) this.shell.go(p);
    } else if (area !== 'work' || !open || !tabs.length) {
      const key = `area:${area}`;
      if (this.shell.now()?.use === this && this.shell.now()?.key === key) return;
      if (area !== 'work' || this.shell.now()?.use === this) this.area(area);
    }
  }
  private pageOf(t: Tab): Page {
    const p = new Page(this, `tab:${t.id}`, nameOfTab(t), DatabasePage, { u: this, tab: t });
    // the app asks by itself when something is not saved, and lets the tab go afterwards
    p.leaving = () => {
      this.work.closeTab(t);
      return !this.work.tabs().includes(t);
    };
    return p;
  }
  area(area: Area): void {
    const p = this.shell.open(new Page(this, `area:${area}`, AREAS[area], DatabasePage, { u: this, area }));
    p.leaving ??= () => {
      if (this.work.area() === area) this.work.home();
      return true;
    };
  }

  override readonly title = computed(() => this.work.files.active()?.name ?? 'Databases');
  override readonly panes = computed(() => ['Database']);
  override readonly foot = computed(() => {
    const f = this.work.files.active();
    if (!f) return 'nothing is open yet';
    return `${plural([...f.contents().values()].reduce((a, c) => a + c.tables.length, 0), 'table')}, ${plural(f.programs()?.objects.length ?? 0, 'program')}`;
  });
  override readonly count = computed(() => {
    const f = this.work.files.active();
    return f ? plural([...f.contents().values()].reduce((a, c) => a + c.tables.reduce((n, t) => n + t.rows, 0), 0), 'row') : 'no file open';
  });
  override readonly chosen = computed(() => {
    const t = this.work.area() === 'work' ? this.work.now() : null;
    return t instanceof TableTab ? `t ${t.database} ${t.name}` : t?.kind === 'program' ? `p ${t.programKind} ${t.stored()}` : t ? `q ${t.id}` : '';
  });
  override readonly left = computed<readonly LeftGroup[]>(() => {
    const f = this.work.files.active();
    if (!f) return [{ title: 'Databases', rows: this.joint.hub.files().filter((x) => x.what === 'database').map((x) => ({ key: `f ${x.folder}:${x.path}`, icon: 'db' as const, name: nameOf(x.path), run: () => void this.joint.open(x) })), add: { word: 'New database', run: () => this.work.area.set('new-file') } }];
    const all = f.databases() ?? [];
    const kinds = { trigger: 'trigger', function: 'func', procedure: 'proc', script: 'script' } as const;
    return [
      ...all.map((d): LeftGroup => {
        const c = f.contents().get(d.name);
        return {
          title: all.length > 1 ? `Tables of ${d.name}` : 'Tables',
          rows: c
            ? [
                ...c.tables.map((t) => ({ key: `t ${d.name} ${t.name}`, icon: 'tab' as const, name: t.name, right: count(t.rows), run: () => this.work.openTable(f, d.name, t.name, false), menu: () => this.tableMenu(f, d.name, t.name) })),
                ...c.views.map((name) => ({ key: `t ${d.name} ${name}`, icon: 'tab' as const, name, right: 'view', run: () => this.work.openTable(f, d.name, name, true) })),
              ]
            : [{ key: `d ${d.name}`, icon: 'db' as const, name: plural(d.tables, 'table'), run: () => void this.shell.try(() => this.work.files.loadDatabase(f, d.name)) }],
          add: { word: 'New table', run: () => this.work.area.set('new-table') },
        };
      }),
      { title: 'Programs', rows: this.code.groups(f).flatMap((g) => g.programs.map((p) => ({ key: `p ${p.kind} ${p.name}`, icon: 'code' as const, name: p.name, right: kinds[p.kind as keyof typeof kinds] ?? p.kind, run: () => void this.code.openProgram(f, p) }))), add: { word: 'New script', run: () => void this.code.newProgram(f, 'script') } },
      { title: 'Queries', rows: this.work.tabs().filter((t): t is CodeTab => t instanceof CodeTab && t.kind === 'query' && t.file === f).map((t) => ({ key: `q ${t.id}`, icon: 'query' as const, name: t.name(), run: () => this.work.show(t) })), add: { word: 'New query', run: () => void this.queries.open(f) } },
    ];
  });
  private tableMenu(f: OpenFile, database: string, name: string): readonly MenuItem[] {
    return [
      { label: 'Open', note: 'Enter', icon: 'tab', run: () => this.work.openTable(f, database, name, false) },
      { label: 'Look at it as a dataset ..', icon: 'chart', line: true, run: () => this.asDataset(name, database) },
      { label: 'Its versions', icon: 'clock', run: () => void this.joint.withVersions(this.place()!) },
      { label: 'New query', icon: 'query', line: true, run: () => void this.queries.open(f, `select * from ${quoted(name)} limit 100`) },
    ];
  }
  override readonly tools = computed<readonly (Tool | '|')[]>(() => {
    const at = this.place();
    return ['|', { icon: 'keepit', word: 'Keep the database as it is now ..', run: at ? () => void this.joint.home.keep(at) : null }];
  });
  override readonly side = computed<readonly Side[]>(() => {
    const t = this.work.area() === 'work' ? this.work.tab() : null;
    return t && t.page() === 'rows' ? [{ title: this.rowTitle(t), view: RowSide, inputs: { u: this, t } }] : [];
  });
  private rowTitle(t: TableTab): string {
    const at = t.chosen();
    if (!at) return t.name;
    t.rows.drawn();
    const key = t.info()?.rules?.key?.[0];
    const c = key ? t.rows.columns().findIndex((x) => x.name === key) : -1;
    const v = c < 0 ? undefined : t.rows.cell(at.row, c);
    return v === undefined || v === null || typeof v === 'object' ? `Row ${count(at.row + 1)}` : `${t.name} ${String(v)}`;
  }
  override readonly command = computed(() => {
    const f = this.work.files.active();
    if (!f) return '';
    const name = this.joint.hub.arg(f);
    if (this.work.area() !== 'work') return this.work.area() === 'history' ? `vcol history ${name} list` : `vcol db ${name}`;
    const t = this.work.now();
    if (t instanceof TableTab) return t.page() === 'columns' || t.page() === 'rules' ? `vcol info ${name} -t ${quoted(t.name)}` : `vcol cat ${name} -t ${quoted(t.name)}`;
    return t?.kind === 'query' ? `vcol sql ${name} "${t.text().replace(/\s+/g, ' ').trim().replace(/(["\\$`])/g, '\\$1')}"` : `vcol db ${name}`;
  });

  home(): void {
    const t = this.work.now();
    if (t && this.work.area() === 'work') {
      const p = this.shell.pages().find((x) => tabOf(x) === t);
      if (p) return this.shell.go(p);
    }
    this.area('work');
  }
  override readonly own = (name: string): boolean => kindOf(name) === 'vcol' || isDump(name);
  override handles(of: readonly Picked[]): readonly Handle[] {
    const x = of[0];
    if (of.length !== 1 || !x!.file || !isDump(x!.name)) return [];
    return [{ word: 'Make a database of it ..', icon: 'db', run: () => this.injector.get(Drops).open({ ...x!.at, name: x!.name, size: 0, group: 0, sort: kindOf(x!.name) === 'database' ? 'sqlite' : 'dump', from: null }) }];
  }
  async choose(): Promise<void> {
    for (const at of await chooseFiles(this.shell, { title: 'Open a database', many: true, every: false, button: 'Open' })) await this.openFile(at);
  }
  override searchedAs() {
    return this.place() ? (4 as const) : null;
  }
  override showHit(h: PatternHit): void {
    const f = this.work.files.active();
    if (!f || !h.table) return;
    this.work.openTable(f, h.database || (f.databases()?.find((d) => f.table(d.name, h.table!))?.name ?? 'main'), h.table, false);
    // when it was open already, nothing changes in the app and its page has to come to the front from here
    const t = this.work.now();
    const p = this.shell.pages().find((x) => !!t && tabOf(x) === t);
    if (p) this.shell.go(p);
  }
  async openFile(at: Place): Promise<boolean> {
    if (!(await this.work.openFile(at.folder, at.path))) return false;
    this.shell.use.set(this);
    this.work.home();
    const f = this.work.files.active()!;
    const d = f.databases()?.[0]?.name;
    if (d && !f.contents().has(d)) await this.shell.try(() => this.work.files.loadDatabase(f, d));
    const last = this.work.tabs().find((t) => t.file === f);
    const first = d ? f.contents().get(d)?.tables[0] : undefined;
    if (last) this.work.show(last);
    else if (first) this.work.openTable(f, d!, first.name, false);
    else this.home();
    return true;
  }
  /** A file that is no database yet is read into one. */
  async bring(at: Place, from: Place): Promise<void> {
    if (!(await this.openFile(at))) return;
    this.imports.open();
    this.shell.say(`Choose ${nameOf(from.path)} on this page: its rows are shown before anything is written`);
  }
  asDataset(name = this.work.tab()?.name, database = this.work.tab()?.database): void {
    const f = this.work.files.active();
    const t = name && database !== undefined ? f?.table(database, name) : undefined;
    if (!f || !t) return;
    this.shell.open(new Page(this, `dataset:${name}`, `${name} as a dataset`, AsDataset, { u: this, file: f, table: t, database }));
  }

  override files(): readonly MenuItem[] {
    const now = this.work.files.active();
    return [
      ...this.work.files.open().map((f): MenuItem => ({ label: f.name, icon: f === now ? 'check' : 'db', run: () => void this.openFile(f) })),
      { label: 'Open ..', icon: 'open', line: true, run: () => void this.choose() },
      { label: 'New database', icon: 'plus', run: () => this.work.area.set('new-file') },
      { label: 'Close this database', icon: 'close', run: now ? () => this.work.closeFile(now) : null },
    ];
  }
  override menu(): readonly MenuItem[] {
    const f = this.work.files.active();
    const go = (a: Area): (() => void) | null => (f ? () => this.work.area.set(a) : null);
    return [
      { label: 'Overview', icon: 'grid', run: go('overview') },
      { label: 'Import ..', icon: 'import', run: f ? () => this.imports.open() : null },
      { label: 'Export ..', icon: 'export', run: f ? () => this.exports.open() : null },
      { label: 'Commands', icon: 'code', run: f ? () => void this.code.openCommands(f) : null },
      { label: 'What is approved', icon: 'approved', line: true, run: go('approval') },
      { label: 'Users and rights', icon: 'people', run: go('users') },
      { label: 'Cluster', icon: 'server', run: go('cluster') },
      { label: 'History', icon: 'clock', run: go('history') },
      { label: 'Two tables side by side', icon: 'comp', line: true, run: this.work.tables().length ? () => this.work.turnBeside() : null },
      { label: 'Shortcuts', icon: 'input', run: () => this.work.area.set('shortcuts') },
      { label: 'Settings of Database', icon: 'gear', run: () => this.work.area.set('settings') },
    ];
  }
  override find(text: string): readonly Found[] {
    const q = text.toLowerCase();
    return this.work.files.open().flatMap((f) => [
      ...[...f.contents()].flatMap(([d, c]) => c.tables.filter((t) => t.name.toLowerCase().includes(q)).map((t) => ({ icon: 'tab' as const, name: t.name, where: `${plural(t.rows, 'row')}, ${f.name}`, run: () => this.work.openTable(f, d, t.name, false) }))),
      ...(f.programs()?.objects ?? []).filter((p) => p.name.toLowerCase().includes(q)).map((p) => ({ icon: 'code' as const, name: p.name, where: `${p.kind}, ${f.name}`, run: () => void this.code.openProgram(f, p) })),
    ]);
  }

  private doing(id: ActionId): (() => void) | null {
    const c = this.code;
    const w = this.work;
    const f = w.files.active();
    const go = (a: Area): (() => void) | null => (f ? () => w.area.set(a) : null);
    switch (id) {
      case 'all': return () => void c.run('all');
      case 'marked': return () => void c.run('selected');
      case 'next': return () => void c.run('next');
      case 'debug': return () => void c.run('debug');
      case 'break': return () => c.toggleBreak();
      case 'into': return () => c.step('into');
      case 'over': return () => c.step('over');
      case 'out': return () => c.step('out');
      case 'here': return () => c.toHere();
      case 'go': return () => c.step('go');
      case 'stop': return () => void c.runner.stop();
      case 'overview': return go('overview');
      case 'approval': return go('approval');
      case 'users': return go('users');
      case 'cluster': return go('cluster');
      case 'settings': return () => w.area.set('settings');
      case 'open': return () => w.pick();
      case 'beside': return () => (w.area.set('work'), w.turnBeside());
      case 'export': return w.files.up(f) ? () => this.exports.again() : null;
      case 'export-as': return w.files.up(f) ? () => this.exports.open() : null;
      case 'save': return () => this.save();
      default: return null;
    }
  }
  private save(): void {
    const f = this.work.files.active();
    if (this.work.area() === 'users' && f) void this.rights.save(f);
    if (this.work.area() !== 'work') return;
    const t = this.code.tab();
    if (t) void this.code.save(t);
    else void this.work.tab()?.edits.save();
  }
  override key(e: KeyboardEvent): boolean {
    if (this.link.covered()) return false;
    const keys = this.prefs.keys();
    const id = (this.code.tab() ? actionOf(keys, e, 'code') : null) ?? actionOf(keys, e, 'app');
    const run = id ? this.doing(id) : null;
    run?.();
    return !!run;
  }
}

export const tabOf = (p: Page): Tab | null => (p.inputs['tab'] as Tab | undefined) ?? null;
const nameOfTab = (t: Tab): string => (t instanceof TableTab ? t.name : t.name());
export const quoted = (name: string): string => (/^[a-z_][a-z0-9_]*$/.test(name) ? name : `"${name.replace(/"/g, '""')}"`);
