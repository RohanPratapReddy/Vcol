import { Injector, Signal, computed, signal } from '@angular/core';
import { copyText, count, kindOf, plural, size } from '../../packages/common/data';
import type { PatternHit } from '../../packages/common/find/patterns';
import { Shell } from '../../packages/common/frame/shell';
import { isTable } from '../../packages/common/pc/computer';
import { Found, Handle, LeftGroup, LeftRow, Mode, Page, Picked, Side, Tool, Use } from '../../packages/common/frame/use';
import { ask, askText } from '../../packages/common/ui/ask';
import { chooseFile } from '../../packages/common/ui/files';
import type { MenuItem } from '../../packages/common/ui/menu';
import { VersionsPlace } from '../../packages/common/ver/place';
import { Viewed } from '../../packages/common/view/viewed';
import { commandOf, sidesOf } from '../../packages/common/view/view-page';
import { Link, Place, nameOf } from '../../packages/common/wire/link';
import { Dataset, KindOf, Obj, SheetOf, Step, isConflict, measureLook } from './model';
import { Edits } from './rows';
import { Val, shown } from './values';
import { Home, StartData } from './pages/start';
import { TableDraft, TablePage, TableSide } from './pages/table';
import { SheetDraft, SheetPage, StepsSide } from './pages/sheet';
import { PageDraft, PageView } from './pages/page';
import { BlockSide, ChoicesSide } from './pages/page-sides';
import { Summaries, SummarySide } from './pages/summaries';
import { LinkSide, Links } from './pages/links';
import { ImportData, PasteTable } from './pages/bring';
import { WhatIf } from './pages/what-if';
import { Share } from './pages/share';
import { ConfigPage } from './pages/config';
import { CheckTable, FindingSide } from './pages/check';
import { FormulaPage } from './pages/formula';
import { OtherFile } from './pages/other-file';

const ICONS = { table: 'table', page: 'page', sheet: 'rowsv', summary: 'sigma', input: 'input', link: 'link', dataset: 'tab' } as const;

/** Vcol as a dataset: tables, sheets with steps, pages with blocks. */
export class DatasetUse extends Use {
  readonly id = 'dataset';
  readonly word = 'Dataset';
  readonly icon = 'tab' as const;
  readonly link: Link;
  readonly shell: Shell;
  readonly d = signal<Dataset | null>(null);
  readonly known = signal<readonly { readonly place: Place; readonly size: number; readonly mtime: number }[]>([]);
  readonly versions = signal<VersionsPlace | null>(null);
  /** What the summaries give now, over all rows. */
  readonly now = signal<ReadonlyMap<number, Val>>(new Map());
  readonly summary = signal(0);
  readonly linked = signal(0);
  private readonly drafts = new Map<string, TableDraft | SheetDraft | PageDraft>();
  private readonly change = signal(false);
  readonly makes = this.change.asReadonly();

  constructor(injector: Injector) {
    super(injector);
    this.link = injector.get(Link);
    this.shell = injector.get(Shell);
  }
  override readonly panes = computed(() => ['Dataset']);
  override readonly title = computed(() => this.d()?.name ?? 'Datasets');
  override readonly foot: Signal<string> = computed(() => (this.d() ? `${this.d()!.name}, pages in Config.vcol` : 'nothing is open yet'));
  override readonly count = computed(() => {
    const d = this.d();
    return d ? `${plural(d.tables().length, 'table')}, ${plural(d.rows(), 'row')}` : 'no file open';
  });
  override readonly chosen: Signal<string> = computed(() => this.shell.now()?.key ?? '');
  override readonly left: Signal<readonly LeftGroup[]> = computed<readonly LeftGroup[]>(() => {
    const d = this.d();
    if (!d) return [{ title: 'Last changed', rows: this.known().slice(0, 40).map((k) => ({ key: `s:${k.place.folder}:${k.place.path}`, icon: 'tab', name: nameOf(k.place.path), run: () => void this.openFile(k.place) })) }];
    const bad = new Set(d.problems().map((p) => p.number));
    const row = (o: Obj, right = ''): LeftRow => ({ key: `${o.kind}:${o.number}`, icon: bad.has(o.number) ? 'warn' : ICONS[o.kind], name: d.title(o), right, run: () => this.show(o), menu: () => this.menuOf(o) });
    return [
      { title: 'Tables', add: { word: 'New table', run: () => this.paste('') }, rows: d.tables().map((t) => ({ key: `table:${t.name}`, icon: 'table' as const, name: t.name, right: count(t.rows), look: 'teal', run: () => this.table(t.name), menu: () => this.tableMenu(t.name) })) },
      { title: 'Pages', add: { word: 'New page', run: () => this.newPage() }, rows: d.pages().map((o) => row(o)) },
      { title: 'Sheets', rows: d.sheets().map((o) => row(o, this.sheetRows(o))) },
      { title: 'Summaries', add: { word: 'New summary', run: () => this.editSummary(0) }, rows: d.summaries().map((o) => row(o, shown(this.now().get(o.number), 'number', { ...this.lookOf(o.number), unit: '' }))) },
      { title: 'Inputs', add: { word: 'New input', run: () => void this.newInput() }, rows: d.inputs().map((o) => row(o, shown(d.parameters()[o.name], undefined, o.text.look))) },
      { title: 'Links', add: { word: 'New link', run: () => this.newLink() }, rows: d.links().map((o) => ({ ...row(o), name: `${o.text.from[0]} to ${o.text.to[0]}` })) },
    ].filter((g) => g.rows.length || g.add);
  });
  private readonly sheetCounts = signal<ReadonlyMap<number, number>>(new Map());
  private sheetRows(o: Obj): string {
    const n = this.sheetCounts().get(o.number);
    return n === undefined ? '' : count(n);
  }
  readonly draft: Signal<TableDraft | SheetDraft | PageDraft | null> = computed(() => {
    const p = this.shell.now();
    return p?.use === this ? ((p.inputs['v'] as TableDraft | SheetDraft | PageDraft | undefined) ?? null) : null;
  });
  override readonly tools: Signal<readonly (Tool | '|')[]> = computed<readonly (Tool | '|')[]>(() => {
    const open: Tool = { icon: 'open', word: 'Open', run: () => this.choose() };
    const d = this.d();
    if (!d) return [open, '|', { icon: 'import', word: 'Import', run: () => this.import() }];
    const v = this.draft();
    const p = this.shell.now();
    const std: (Tool | '|')[] = [
      open,
      { icon: 'save', word: 'Save', run: v && 'dirty' in v && v.dirty() ? () => v.save() : null },
      { icon: 'save-as', word: 'Save as', run: v instanceof SheetDraft ? () => v.saveAs() : null },
      { icon: 'export', word: 'Export', run: () => this.share('programs') },
      { icon: 'share', word: 'Share', on: p?.key === 'share', run: () => this.share() }, '|',
    ];
    const again: Tool = { icon: 'refresh', word: 'Read again', run: () => this.again() };
    if (v instanceof TableDraft) {
      const w = v.writes();
      return [...std, again, { icon: 'add-row', word: 'Add row', run: w ? () => v.addRow() : null }, { icon: 'delete-row', word: 'Delete row', run: w ? () => v.deleteRows() : null }, '|',
        { icon: 'addcol', word: 'New column by a formula', run: () => this.formula(v.table) }, { icon: 'filter', word: 'Filter', run: () => this.sheetFrom(v.table, 'filter') }, { icon: 'sort', word: 'Sort', run: () => this.sheetFrom(v.table, 'sort') }, { icon: 'group', word: 'Group', run: () => this.sheetFrom(v.table, 'group') }, { icon: 'colours', word: 'Colours', run: () => this.sheetFrom(v.table, 'mark') }, '|',
        { icon: 'chart', word: 'Chart', run: () => v.chart() }, { icon: 'query', word: 'Show as SQL', run: () => this.sql(v.table, []) }];
    }
    if (v instanceof SheetDraft) return [...std, again, '|', { icon: 'addcol', word: 'New column by a formula', run: () => v.add('formula') }, { icon: 'filter', word: 'Filter', run: () => v.add('filter') }, { icon: 'sort', word: 'Sort', run: () => v.add('sort') }, { icon: 'group', word: 'Group', run: () => v.add('group') }, { icon: 'colours', word: 'Colours', run: () => v.add('mark') }, '|', { icon: 'chart', word: 'Chart', run: () => v.chart() }, { icon: 'query', word: 'Show as SQL', run: () => this.sql(v.text().table, v.text().steps ?? []) }];
    if (v instanceof PageDraft) return [...std, again, '|', ...(this.change() ? [{ icon: 'newblock' as const, word: 'New block', on: v.adding(), run: () => v.adding.set(true) }] : []), { icon: 'newpage', word: 'New page', run: () => this.newPage() }, { icon: 'query', word: 'Show as SQL', run: v.block() ? () => v.sql() : null }];
    return [...std, { icon: 'newpage', word: 'New page', run: () => this.newPage() }, { icon: 'grid', word: 'New table', run: () => this.paste('') }, { icon: 'sum', word: 'Summaries', on: p?.key === 'summaries', run: () => this.summaries() }, '|', { icon: 'import', word: 'Import', run: () => this.import() }, { icon: 'clock', word: 'Versions', run: () => this.versions()?.all() }];
  });
  /** Only pages are looked at in one way and made in another. */
  override readonly mode: Mode = { words: ['Look', 'Make'], change: this.change, turn: (on) => this.turnMode(on) };
  make(): void {
    this.change.set(true);
  }
  private turnMode(on: boolean): void {
    if (!(this.draft() instanceof PageDraft)) return this.shell.say('Open a page first: "Make" is for pages');
    if (on && !this.d()?.writable()) return this.shell.say('The pages of this file cannot be written');
    this.change.set(on);
  }
  override readonly side: Signal<readonly Side[]> = computed<readonly Side[]>(() => {
    const p = this.shell.now();
    const w = p?.inputs['v'];
    if (w instanceof Viewed) return sidesOf(w);
    const older = this.versions()?.sides(p ?? null);
    if (older?.length) return older;
    const v = this.draft();
    const u = { u: this };
    if (v instanceof PageDraft) return [{ title: 'Choices', view: ChoicesSide, inputs: { v } }, ...(v.block() && this.change() ? [{ title: `Block: ${v.titleOf(v.block()!)}`, view: BlockSide, inputs: { v } }] : [])];
    if (v instanceof SheetDraft) return [{ title: v.sideTitle(), view: StepsSide, inputs: { v } }];
    if (v instanceof TableDraft && v.looks()) return [{ title: `How ${v.looks()} looks`, view: TableSide, inputs: { v } }];
    if (p?.key === 'summaries' && this.summary()) return [{ title: this.titleOf('summary', this.summary()), view: SummarySide, inputs: u }];
    if (p?.key === 'links' && this.linked()) return [{ title: this.titleOf('link', this.linked()), view: LinkSide, inputs: u }];
    if (p?.key.startsWith('check:')) return [{ title: 'Finding', view: FindingSide, inputs: { ...u, page: p } }];
    return [];
  });
  private titleOf(kind: KindOf, number: number): string {
    const o = this.d()?.object(kind, number);
    return o ? this.d()!.title(o) : '';
  }
  override readonly command: Signal<string> = computed(() => {
    const p = this.shell.now();
    const w = p?.inputs['v'];
    if (w instanceof Viewed) return commandOf(w);
    const d = this.d();
    if (!d) return '';
    const older = this.versions()?.command(p ?? null);
    if (older) return older;
    const v = this.draft();
    if (v instanceof TableDraft) return `vcol query ${d.name} "SELECT * FROM ${v.table}"`;
    if (v instanceof SheetDraft) return `vcol dataset run ${d.name} "${v.title()}"`;
    if (v instanceof PageDraft) return `vcol dataset run ${d.name} "${v.title()}"`;
    if (p?.key === 'config') return `vcol config list ${d.name}`;
    if (p?.key === 'share') return `vcol pkg ${d.name}`;
    return `vcol dataset list ${d.name}`;
  });

  // ---- opening
  home(): void {
    if (this.d()) this.open('home', this.d()!.self()?.text.title ?? this.d()!.name.replace(/\.vcol$/, ''), Home);
    else {
      this.shell.open(new Page(this, 'start', 'Start', StartData, { u: this }));
      this.status.set('No dataset is open');
      void this.look();
    }
  }
  override async look(): Promise<void> {
    const found: { place: Place; size: number; mtime: number }[] = [];
    for (let f = 0; f < this.link.folders().length; f++) for (const e of (await this.shell.try(() => this.link.list(f, ''))) ?? []) if (!e.folder && e.path.endsWith('.vcol')) found.push({ place: { folder: f, path: e.path }, size: e.size, mtime: e.mtime });
    found.sort((a, b) => b.mtime - a.mtime);
    const are = await Promise.all(found.slice(0, 60).map((x) => this.link.use<boolean>('pages', x.place, { do: 'is' }).catch(() => false)));
    this.known.set(found.filter((_, k) => are[k]));
  }
  async choose(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Open a dataset', end: '.vcol' });
    if (p && !(await this.shell.try(() => this.openFile(p)))) this.shell.say(`${nameOf(p.path)} has no tables`);
  }
  override readonly own = (name: string): boolean => kindOf(name) === 'vcol' || isTable(name);
  override handles(of: readonly Picked[]): readonly Handle[] {
    return of.length === 1 && of[0]!.file && isTable(of[0]!.name) ? [{ word: this.d() ? `Bring into ${this.d()!.name} ..` : 'Make a dataset of it ..', icon: 'import', run: () => this.import(of[0]!.at) }] : [];
  }
  async openFile(at: Place): Promise<boolean> {
    if (!at.path.endsWith('.vcol') || !(await this.link.use<boolean>('pages', at, { do: 'is' }))) return false;
    if (this.d() && !(await this.shut())) return true;
    const d = new Dataset(this.link, at);
    await d.load();
    this.d.set(d);
    this.place.set(at);
    this.versions.set(new VersionsPlace(this, 'dataset', at));
    const start = this.shell.pages().find((p) => p.use === this && p.key === 'start');
    this.home();
    if (start) void this.shell.close(start, true);
    this.status.set('Everything is saved');
    if (d.foreign()) this.open('other', 'Another file', OtherFile);
    else {
      const first = d.self()?.text.first;
      const o = first ? d.object('page', first) : null;
      if (o) this.show(o);
    }
    void this.figures();
    return true;
  }
  async shut(): Promise<boolean> {
    if (!(await this.shell.closeAll(this))) return false;
    this.d.set(null);
    this.place.set(null);
    this.versions.set(null);
    this.drafts.clear();
    this.change.set(false);
    return true;
  }
  /** Numbers of the left pane. They may take a moment and nothing waits for them. */
  async figures(): Promise<void> {
    const d = this.d();
    if (!d) return;
    for (const s of d.summaries()) {
      const v = await d.value(s.text.table, d.formula(s.number)).catch(() => null);
      if (this.d() !== d) return;
      this.now.update((m) => new Map(m).set(s.number, v));
    }
    for (const s of d.sheets()) {
      const g = await d.rowsOf(s.text.table, s.text.steps ?? [], { start: 0, count: 1, total: true }).catch(() => null);
      if (this.d() !== d) return;
      if (g?.total !== undefined) this.sheetCounts.update((m) => new Map(m).set(s.number, g.total!));
    }
  }
  async again(): Promise<void> {
    if (!this.d() || (await this.shell.try(() => this.d()!.load().then(() => true))) === undefined) return;
    this.status.set('Data read just now');
    void this.figures();
  }

  // ---- pages
  open(key: string, title: string, view: Page['view'], more: Readonly<Record<string, unknown>> = {}): Page {
    return this.shell.open(new Page(this, key, title, view, { u: this, ...more }));
  }
  private held<T extends TableDraft | SheetDraft | PageDraft>(key: string, make: () => T): T {
    const have = this.shell.pages().some((p) => p.use === this && p.key === key) ? this.drafts.get(key) : undefined;
    if (have) return have as T;
    const v = make();
    this.drafts.set(key, v);
    return v;
  }
  /** Opens what is being worked on, asks before it is lost, and shows the dot. */
  private work(key: string, title: string, view: Page['view'], v: TableDraft | SheetDraft | PageDraft): Page {
    const p = this.open(key, title, view, { v });
    v.page = p;
    p.leaving = async () => {
      if (!v.dirty()) return true;
      const a = await ask(this.shell, `${p.title()} is not saved`, ['What was changed since the last time is lost otherwise.'], [['Go on working'], ['Throw it away'], ['Save', true]]);
      return a === 1 || (a === 2 && (await v.save()));
    };
    return p;
  }
  override searchedAs() {
    return this.d() ? (4 as const) : null;
  }
  override showHit(h: PatternHit): void {
    if (h.table !== undefined) this.table(h.table);
  }
  table(name: string, view = 'Rows'): void {
    const v = this.held(`table:${name}`, () => new TableDraft(this, this.d()!, name, new Edits()));
    v.view.set(view);
    this.work(`table:${name}`, name, TablePage, v);
  }
  show(o: Obj): void {
    const d = this.d()!;
    const key = `${o.kind}:${o.number}`;
    if (o.kind === 'sheet') this.work(key, d.title(o), SheetPage, this.held(key, () => new SheetDraft(this, d, o.number, o.name, o.text as SheetOf)));
    else if (o.kind === 'page') this.work(key, d.title(o), PageView, this.held(key, () => new PageDraft(this, d, o as Obj<'page'>)));
    else if (o.kind === 'summary') this.summaries(o.number);
    else if (o.kind === 'link') this.links(o.number);
    else if (o.kind === 'input') void this.setInput(o as Obj<'input'>);
  }
  /** A new sheet about a table, with a first step to fill in. */
  sheetFrom(table: string, first?: string, steps: readonly Step[] = [], title = ''): SheetDraft {
    const key = `sheet:new${Date.now()}`;
    const v = this.held(key, () => new SheetDraft(this, this.d()!, 0, title || `${table}, a view`, { table, steps }));
    this.work(key, v.title(), SheetPage, v);
    if (first) v.add(first);
    return v;
  }
  newPage(copy?: Obj<'page'>): void {
    const key = `page:new${Date.now()}`;
    const v = this.held(key, () => new PageDraft(this, this.d()!, { number: 0, kind: 'page', name: 'New page', text: copy ? { ...copy.text, title: `${this.d()!.title(copy)} 2` } : { rows: [] } }));
    this.work(key, v.title(), PageView, v);
    this.change.set(true);
  }
  /** Shows what a block needs on a page: the one chosen, or a new one. */
  async toPage(block: Parameters<PageDraft['put']>[0]): Promise<void> {
    const d = this.d()!;
    const pages = d.pages();
    const at = pages.length ? await ask(this.shell, 'On which page?', [], [...pages.slice(0, 4).map((p) => [d.title(p)] as const), ['A new page', true]]) : 0;
    if (at < 0) return;
    const o = pages[at];
    if (o && at < Math.min(4, pages.length)) this.show(o);
    else this.newPage();
    this.change.set(true);
    const v = this.draft();
    if (v instanceof PageDraft) v.put(block);
  }
  summaries(number = this.summary()): void {
    this.summary.set(number || (this.d()!.summaries()[0]?.number ?? 0));
    this.open('summaries', 'Summaries', Summaries);
  }
  editSummary(number: number, table = this.d()!.tables()[0]?.name ?? '', formula = ''): void {
    void import('./pages/summaries').then((m) => this.open(`summary:${number || 'new'}`, number ? this.titleOf('summary', number) : 'New summary', m.EditSummary, { number, table, formula }));
  }
  links(number = this.linked()): void {
    this.linked.set(number || (this.d()!.links()[0]?.number ?? 0));
    this.open('links', 'Links', Links);
  }
  newLink(from?: readonly [string, string], to?: readonly [string, string]): void {
    void import('./pages/links').then((m) => this.open('link:new', 'New link', m.NewLink, { from: from ?? null, to: to ?? null }));
  }
  formula(table: string, name = '', text = ''): void {
    this.open(`formula:${table}`, table, FormulaPage, { table, name, text });
  }
  check(table: string): void {
    this.open(`check:${table}`, table, CheckTable, { table });
  }
  import(from?: Place): void {
    this.open(from ? `import:${from.folder}:${from.path}` : 'import', 'Import', ImportData, { from: from ?? null });
  }
  paste(text: string): void {
    this.open('paste', this.d()?.tables().length ? 'New table' : 'new', PasteTable, { text });
  }
  whatIf(): void {
    this.open('whatif', 'What if', WhatIf);
  }
  share(want = ''): void {
    if (this.d()) this.open('share', 'Share', Share, { want });
  }
  /** Work that takes a while; undefined: it was stopped, or it failed and was said. */
  job<R>(name: string, f: (stop: AbortSignal, on: (done: number, total: number) => void) => Promise<R>): Promise<R | undefined> {
    return this.shell.try(() => this.shell.job(this.id, name, f));
  }
  cell(table: string, column: string, row: number): void {
    void import('./pages/nested').then((m) => this.open(`cell:${table}:${column}:${row}`, `${table}, row ${count(row + 1)}`, m.Nested, { table, column, row }));
  }
  charts(): void {
    void import('./pages/charts').then((m) => this.open('charts', 'Charts', m.Charts));
  }
  lookups(): void {
    void import('./pages/lookups').then((m) => this.open('lookups', 'Lookup tables', m.Lookups));
  }
  config(): void {
    this.open('config', 'Config.vcol', ConfigPage);
  }
  async sql(table: string, steps: readonly Step[]): Promise<void> {
    const s = await this.shell.try(() => this.d()!.sql(table, steps));
    if (s !== undefined && (await ask(this.shell, 'The same as SQL', [s], [['Copy'], ['Close', true]])) === 0) void copyText(s).then(() => this.shell.say('Copied'));
  }

  // ---- what all may do
  /** Saves and says what stands in the way. The page of somebody else is never written over. */
  async keep(objects: readonly { readonly number: number; readonly kind: KindOf; readonly name?: string; readonly text: object }[], said: string): Promise<readonly number[] | null> {
    const d = this.d()!;
    try {
      const n = await d.save(objects, false);
      this.status.set(said);
      void this.figures();
      return n;
    } catch (e) {
      if (!isConflict(e)) {
        this.shell.fail(e);
        return null;
      }
      const before = new Map(d.objects().map((o) => [o.number, JSON.stringify(o.text)]));
      if ((await this.shell.try(() => d.loadPages().then(() => true))) === undefined) return null;
      const same = objects.every((o) => !o.number || before.get(o.number) === JSON.stringify(d.objects().find((x) => x.number === o.number)?.text));
      // somebody changed other things: ours can still be written
      if (same) return this.keep(objects, said);
      return null;
    }
  }
  async remove(o: Obj): Promise<void> {
    const d = this.d()!;
    const used = (await this.shell.try(() => d.uses(o.number))) ?? [];
    const lines = used.length ? [`${plural(used.length, 'thing')} ${used.length === 1 ? 'uses' : 'use'} it and will say that it is missing:`, ...used.slice(0, 8).map((x) => `${x.kind} ${x.name}`)] : ['Nothing else uses it.'];
    if ((await ask(this.shell, `Delete ${d.title(o)}?`, lines, [['Delete'], ['Keep it', true]])) !== 0) return;
    if ((await this.shell.try(() => d.drop([o.number], used.length > 0).then(() => true))) === undefined) return;
    const p = this.shell.pages().find((x) => x.use === this && x.key === `${o.kind}:${o.number}`);
    if (p) void this.shell.close(p, true);
    this.status.set(`${d.title(o)} is deleted`);
  }
  async rename(o: Obj): Promise<void> {
    const d = this.d()!;
    const formula = o.kind === 'summary' || o.kind === 'input';
    const to = await askText(this.shell, { title: `Rename ${d.title(o)}`, word: 'Title', value: d.title(o), note: formula ? `In formulas it stays ${o.name}.` : undefined, button: 'Rename' });
    if (to && to !== d.title(o)) await this.keep([{ number: o.number, kind: o.kind, name: o.name, text: { ...o.text, title: to } }], `It is called ${to} now`);
  }
  menuOf(o: Obj): readonly MenuItem[] {
    const d = this.d()!;
    return [
      { label: 'Open', note: 'Enter', icon: ICONS[o.kind], run: () => this.show(o) },
      { label: 'Rename', note: 'F2', icon: 'input', run: () => this.rename(o) },
      ...(o.kind === 'page' ? [{ label: 'Make a copy', icon: 'copy' as const, run: () => this.newPage(o as Obj<'page'>) }, { label: 'Open this one first', icon: 'home' as const, run: () => void this.keep([{ number: d.self()?.number ?? 0, kind: 'dataset', name: 'dataset', text: { ...(d.self()?.text ?? {}), first: o.number } }], `${d.title(o)} opens first`) }] : []),
      ...(o.kind === 'sheet' ? [{ label: 'Put it on a page', icon: 'newblock' as const, run: () => void this.toPage({ kind: 'sheet', sheet: o.number, width: 12, title: d.title(o), count: 10 }) }] : []),
      ...(o.kind === 'summary' ? [{ label: 'Edit', icon: 'edit' as const, run: () => this.editSummary(o.number) }] : []),
      { label: 'Delete ..', icon: 'trash', care: true, line: true, run: () => this.remove(o) },
    ];
  }
  tableMenu(name: string): readonly MenuItem[] {
    return [
      { label: 'Open', note: 'Enter', icon: 'table', run: () => this.table(name) },
      { label: 'Columns', icon: 'lines', run: () => this.table(name, 'Columns') },
      { label: 'Check it', icon: 'check', run: () => this.check(name) },
      { label: 'New sheet from it', icon: 'rowsv', line: true, run: () => this.sheetFrom(name) },
      { label: 'New summary of it', icon: 'sigma', run: () => this.editSummary(0, name) },
      { label: 'Versions', icon: 'clock', line: true, run: () => this.versions()?.all() },
    ];
  }
  private async newInput(): Promise<void> {
    const name = await askText(this.shell, { title: 'New input', word: 'Name in formulas', note: 'Letters, digits and _, such as raise. An input is a value that readers may try out.', button: 'Next' });
    if (!name) return;
    if (!/^[\p{L}_][\p{L}\p{N}_.]*$/u.test(name)) return this.shell.say('A name has letters, digits and _, and begins with a letter');
    const v = await askText(this.shell, { title: name, word: 'Value', value: '0', button: 'Make it' });
    if (v !== undefined) await this.keep([{ number: 0, kind: 'input', name, text: { value: v.trim() !== '' && Number.isFinite(Number(v)) ? Number(v) : v } }], `${name} is there`);
  }
  private async setInput(o: Obj<'input'>): Promise<void> {
    const d = this.d()!;
    const v = await askText(this.shell, { title: d.title(o), word: o.text.look?.percent ? 'Value, 0.05 is 5 %' : 'Value', value: String(d.parameters()[o.name] ?? ''), note: 'Only for you, until you keep it with "What if".', button: 'Take it' });
    if (v === undefined) return;
    const n = Number(v);
    if (typeof o.text.value === 'number' && (v.trim() === '' || !Number.isFinite(n) || n < (o.text.min ?? -Infinity) || n > (o.text.max ?? Infinity))) return this.shell.say(`It is a number${o.text.min === undefined ? '' : ` from ${o.text.min}`}${o.text.max === undefined ? '' : ` to ${o.text.max}`}`);
    d.tried.update((t) => ({ ...t, [o.name]: typeof o.text.value === 'number' ? n : v }));
    void this.figures();
  }
  override usual(): string | null {
    const v = this.draft();
    return !this.d() ? null : v && 'dirty' in v && v.dirty() ? 'Not saved yet' : 'Everything is saved';
  }
  lookOf(number: number): ReturnType<typeof measureLook> {
    return measureLook(this.d()!, '', { summary: number });
  }

  override files(): readonly MenuItem[] {
    return this.known().slice(0, 12).map((k) => ({ label: nameOf(k.place.path), note: size(k.size), icon: 'tab' as const, run: () => this.openFile(k.place) }));
  }
  override menu(): readonly MenuItem[] {
    const d = this.d();
    return [
      { label: 'Open a dataset ..', note: 'Ctrl O', icon: 'open', run: () => this.choose() },
      { label: 'Import ..', icon: 'import', run: () => this.import() },
      { label: 'New table ..', icon: 'grid', run: d ? () => this.paste('') : null },
      { label: 'Read it again', note: 'F5', icon: 'refresh', run: d ? () => this.again() : null },
      { label: 'What if', icon: 'input', line: true, run: d ? () => this.whatIf() : null },
      { label: 'All charts', icon: 'chart', run: d ? () => this.charts() : null },
      { label: 'Lookup tables', icon: 'search', run: d ? () => this.lookups() : null },
      { label: 'Pages and rules: Config.vcol', icon: 'gear', run: d ? () => this.config() : null },
      { label: 'Pass it on ..', icon: 'share', run: d ? () => this.share() : null },
      { label: 'Close this dataset', icon: 'close', line: true, run: d ? () => void this.shut().then((ok) => ok && this.home()) : null },
    ];
  }
  override find(text: string): readonly Found[] {
    const d = this.d();
    if (!d) return [];
    const q = text.toLowerCase();
    return [
      ...d.tables().filter((t) => t.name.toLowerCase().includes(q)).map((t) => ({ icon: 'table' as const, name: t.name, where: plural(t.rows, 'row'), run: () => this.table(t.name) })),
      ...d.tables().flatMap((t) => t.columns.filter((c) => c.name.toLowerCase().includes(q)).map((c) => ({ icon: 'lines' as const, name: c.name, where: `column of ${t.name}`, run: () => this.table(t.name, 'Columns') }))),
      ...d.objects().filter((o) => o.kind !== 'dataset' && o.kind !== 'table' && `${o.name} ${d.title(o)}`.toLowerCase().includes(q)).map((o) => ({ icon: ICONS[o.kind], name: d.title(o), where: o.kind, run: () => this.show(o) })),
    ].slice(0, 60);
  }
  override key(e: KeyboardEvent): boolean {
    const v = this.draft();
    const ctrl = e.ctrlKey || e.metaKey;
    if (ctrl && e.key === 's' && v) {
      if (v.dirty()) void v.save();
      return true;
    }
    if (ctrl && e.key.toLowerCase() === 'z' && v) {
      if (e.shiftKey) v.redo();
      else v.undo();
      return true;
    }
    if (ctrl && e.key === 'y' && v) {
      v.redo();
      return true;
    }
    return false;
  }
}
