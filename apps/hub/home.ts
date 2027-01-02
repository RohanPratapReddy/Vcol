import { Injector, Signal, computed, effect, inject, runInInjectionContext, signal, untracked } from '@angular/core';
import { plural } from '../../packages/common/data';
import { Shell } from '../../packages/common/frame/shell';
import { Found, Handle, LeftGroup, Mode, Page, Picked, Side, Tool, Use } from '../../packages/common/frame/use';
import { chooseFile } from '../../packages/common/ui/files';
import type { MenuItem } from '../../packages/common/ui/menu';
import { commandOf, openViewed, sidesOf } from '../../packages/common/view/view-page';
import { Viewed, Way } from '../../packages/common/view/viewed';
import { DESK } from '../../packages/common/wire/desk';
import { Link, Place, nameOf } from '../../packages/common/wire/link';
import type { OpenFile } from '../database/src/app/state/files';
import { FAR } from '../database/src/app/state/servers';
import { Joint, USES } from './joint';
import { Hub, Known, SIGN, UseId, same } from './state';
import { AboutPage } from './pages/about';
import { FolderPage, FolderSide } from './pages/folder';
import { NowSide, StartPage } from './pages/start';
import type { Thing } from './pages/pack';

/** The beginning of the hub, and what is about files of every kind. */
export class HomeUse extends Use {
  readonly id = 'home';
  readonly word = 'Start';
  readonly icon = 'home' as const;
  readonly shell: Shell;
  readonly hub: Hub;
  readonly link: Link;
  readonly joint: Joint;
  /** The files are on another computer, and this is a page of a browser. */
  readonly browser: boolean;
  readonly picked = signal<readonly Known[]>([]);

  constructor(injector: Injector) {
    super(injector);
    const get = runInInjectionContext(injector, () => ({ shell: inject(Shell), hub: inject(Hub), link: inject(Link), joint: inject(Joint) }));
    this.shell = get.shell;
    this.hub = get.hub;
    this.link = get.link;
    this.joint = get.joint;
    // other programs and the other uses may have changed something meanwhile
    effect(() => {
      const p = this.shell.now();
      if (p?.use === this && (p.key === 'start' || p.key.startsWith('folder:'))) untracked(() => this.fresh());
    });
    addEventListener('focus', () => this.shell.now()?.use === this && this.fresh());
    this.browser = !DESK && !['127.0.0.1', 'localhost', '[::1]'].includes(location.hostname);
  }
  private last = 0;
  private fresh(): void {
    if (!this.hub.looked() || Date.now() - this.last < 2000) return;
    this.last = Date.now();
    void this.hub.look();
  }
  override readonly title = computed(() => {
    const k = this.shell.now()?.key ?? '';
    return k.startsWith('view:') || k.startsWith('folder:') || k.startsWith('about:') || k.startsWith('server:') ? this.shell.now()!.title() : 'Vcol';
  });
  override readonly panes = computed(() => ['Places']);
  private readonly places = computed(() => [...this.link.folders().map((name, folder) => ({ name, folder })), ...this.hub.servers.all().map((s) => ({ name: s.name, folder: FAR + s.no }))]);
  override readonly foot: Signal<string> = computed(() => {
    const at = this.at();
    if (at) return this.hub.placeWords({ ...at, path: at.path ? `${at.path}/` : '' }).replaceAll('/', ' / ');
    return this.places().length ? plural(this.places().length, 'place') : 'no places yet';
  });
  /** The folder that is looked at. */
  readonly at: Signal<Place | null> = computed(() => {
    const p = this.shell.now();
    return p?.use === this && p.key.startsWith('folder:') ? (p.inputs['at'] as Place) : null;
  });
  override readonly count = computed(() => {
    const at = this.at();
    const n = (at ? this.hub.below(at) : this.hub.vcol()).length;
    return n ? plural(n, 'file') : 'no files yet';
  });
  override readonly chosen: Signal<string> = computed(() => {
    const p = this.shell.now();
    const at = this.at();
    return at ? `place:${at.folder}` : p?.key.startsWith('server:') ? `place:${p.key.slice(7)}` : '';
  });
  override readonly left: Signal<readonly LeftGroup[]> = computed<readonly LeftGroup[]>(() => {
    const add = { word: 'Add a server ..', run: () => this.addServer() };
    const files = this.hub.files();
    if (!this.places().length) return [{ title: 'Places', rows: [{ key: 'folder', icon: 'folder', name: 'Add a folder ..', run: () => void this.addFolder() }, { key: 'server', icon: 'server', name: 'Add a server ..', run: () => this.addServer() }] }];
    const last = this.hub.went().filter((w) => w.at);
    return [
      { title: 'Places', rows: this.places().map((p) => ({ key: `place:${p.folder}`, icon: p.folder >= FAR ? ('server' as const) : ('folder' as const), name: p.name, right: String(files.filter((f) => f.folder === p.folder).length || ''), run: () => (p.folder >= FAR ? this.serverPage(p.folder) : this.folder({ folder: p.folder, path: '' })) })), add },
      ...(last.length ? [{ title: 'Last opened', rows: last.filter((w, k) => last.findIndex((x) => same(x.at, w.at)) === k).slice(0, 8).map((w) => ({ key: `last:${w.at!.folder}:${w.at!.path}`, icon: USES.find((u) => u[0] === w.use)?.[2] ?? ('doc' as const), name: nameOf(w.at!.path), run: () => void this.joint.openIn(w.use, w.at!) })) }] : []),
    ];
  });
  /** Files that are no .vcol open to be looked at; changing them is asked for. */
  private readonly change = signal(false);
  override readonly mode: Mode = { words: ['Look', 'Change'], change: this.change, turn: (on) => this.change.set(on), shown: () => this.shell.now()?.inputs['v'] instanceof Viewed };
  override readonly tools: Signal<readonly (Tool | '|')[]> = computed<readonly (Tool | '|')[]>(() => {
    const k = this.shell.now()?.key;
    return [
      { icon: 'open', word: 'Open ..', run: () => void this.joint.choose() }, '|',
      { icon: 'check', word: 'Is everything whole?', on: k === 'check', run: () => this.checks() },
      { icon: 'keepit', word: 'Keep several files together ..', on: k === 'together', run: () => this.together() },
      { icon: 'people', word: 'People and rights', on: k === 'people', run: () => this.people() },
      { icon: 'refresh', word: 'Look again', run: () => void this.hub.look() },
    ];
  });
  override readonly side: Signal<readonly Side[]> = computed<readonly Side[]>(() => {
    const p = this.shell.now();
    if (p?.use !== this) return [];
    if (p.key === 'start') return this.hub.looked() && this.hub.vcol().length ? [{ title: 'Now', view: NowSide, inputs: { u: this } }] : [];
    if (p.key.startsWith('folder:')) return this.picked()[0] ? [{ title: this.picked().length > 1 ? plural(this.picked().length, 'file') : nameOf(this.picked()[0]!.path), view: FolderSide, inputs: { u: this } }] : [];
    if (p.inputs['v'] instanceof Viewed) return sidesOf(p.inputs['v']);
    const s = p.inputs['side'] as (() => Side | null) | undefined;
    const x = s?.();
    return x ? [x] : [];
  });
  override readonly command: Signal<string> = computed(() => {
    const p = this.shell.now();
    if (p?.use !== this) return '';
    if (p.inputs['v'] instanceof Viewed) return commandOf(p.inputs['v']);
    const at = this.at();
    if (at) return `vcol file ${this.path(at) ? `${this.path(at)}/` : ''}*`;
    if (p.key.startsWith('about:')) return `vcol stat ${this.hub.arg(p.inputs['at'] as Place)}`;
    if (p.key.startsWith('server:')) return `vcol net ls ${p.title()}`;
    if (p.key === 'check') return 'vcol verify *';
    return p.key === 'start' ? 'vcol ls' : '';
  });
  private path(at: Place): string {
    return at.path;
  }

  home(): void {
    this.shell.open(new Page(this, 'start', 'Start', StartPage, { u: this }));
    const n = this.hub.open().length;
    this.status.set(!this.hub.vcol().length ? 'Welcome' : n ? `${plural(n, 'file')} with changes that are not kept` : 'Everything is saved');
  }
  /** All that the uses can make of it; each goes on in its own pages. */
  override handles(of: readonly Picked[]): readonly Handle[] {
    const j = this.joint;
    const go = (u: Use): readonly Handle[] => (this.hub.settings().hidden.includes(u.id as UseId) ? [] : u.handles(of).map((h) => ({ ...h, run: () => (this.shell.use.set(u), h.run()) })));
    return [j.archive, j.dataset, j.database, j.versions, j.explorer].flatMap(go);
  }
  /** What a file is, its bytes say; the use for its kind opens it. */
  async openFile(at: Place): Promise<boolean> {
    return this.joint.open(at);
  }
  /** A page of this use that is loaded when it is asked for. */
  private lazy(load: () => Promise<{ readonly key: string; readonly title: string; readonly view: Page['view']; readonly inputs?: Readonly<Record<string, unknown>> }>): void {
    void this.shell.try(async () => {
      const p = await load();
      this.shell.open(new Page(this, p.key, p.title, p.view, { u: this, ...p.inputs }));
    });
  }
  folder(at: Place): void {
    this.picked.set([]);
    this.shell.open(new Page(this, `folder:${at.folder}:${at.path}`, at.path ? nameOf(at.path) : this.hub.servers.nameOf(at.folder), FolderPage, { u: this, at }));
  }
  /** Shows what is in a file that belongs to no use, or the bytes of any file. */
  view(at: Place, want?: Way): void {
    const f = this.hub.of(at);
    const names = at.path.split('/');
    openViewed(this.shell, this, new Viewed(this.link, this.shell, { folder: at.folder, path: at.path }, '', [this.hub.servers.nameOf(at.folder), ...names], {
      app: 'hub',
      holds: this.hub.servers.nameOf(at.folder),
      saves: 'Saving writes the file itself',
      keeps: ['The file of before stays only if you kept it as a version', 'The file is written anew as a whole.'],
      why: () => (at.path.endsWith('.vcol') ? 'A file of Vcol is only looked at this way. Its own page changes it' : this.change() || (at.folder > 900 && at.folder < 1000) ? null : 'The file is open in "Look". Switch to "Change" at the top right to write'),
      up: (k) => this.folder({ folder: at.folder, path: names.slice(0, k).join('/') }),
      saved: () => void this.hub.look(),
    }, f?.size ?? 0, f?.mtime ?? 0), want);
  }
  about(at: Place): void {
    this.shell.open(new Page(this, `about:${at.folder}:${at.path}`, nameOf(at.path), AboutPage, { u: this, at }));
    this.status.set(`All about ${nameOf(at.path)}`);
  }
  together(chosen: readonly Place[] = []): void {
    this.lazy(async () => ({ key: 'together', title: 'Keep together', view: (await import('./pages/together')).TogetherPage, inputs: { chosen, side: signal(null) } }));
  }
  people(): void {
    this.lazy(async () => ({ key: 'people', title: 'People and rights', view: (await import('./pages/people')).PeoplePage, inputs: { side: signal(null) } }));
  }
  checks(): void {
    this.lazy(async () => ({ key: 'check', title: 'Checks', view: (await import('./pages/checks')).ChecksPage, inputs: { side: signal(null) } }));
  }
  serverPage(folder: number): void {
    this.lazy(async () => ({ key: `server:${folder}`, title: this.server(folder), view: (await import('./pages/server')).ServerPage, inputs: { folder, side: signal(null) } }));
  }
  inBrowser(at: Place): void {
    this.lazy(async () => ({ key: `browser:${at.folder}:${at.path}`, title: nameOf(at.path), view: (await import('./pages/server')).BrowserPage, inputs: { at } }));
  }
  pack(into: Place, things: readonly Thing[]): void {
    this.lazy(async () => ({ key: `pack:${Date.now()}`, title: 'Put in', view: (await import('./pages/pack')).PackPage, inputs: { into, things, side: signal(null) } }));
  }
  inside(at: Place, inside: string): void {
    this.lazy(async () => ({ key: `inside:${at.folder}:${at.path}:${inside}`, title: nameOf(inside), view: (await import('./pages/inside')).InsidePage, inputs: { at, inside } }));
  }
  origin(at: Place, table: string, number: string, what: string): void {
    this.lazy(async () => ({ key: `origin:${at.folder}:${at.path}:${table}:${what}`, title: 'Where it comes from', view: (await import('./pages/origin')).OriginPage, inputs: { at, table, number, what } }));
  }

  server(folder: number): string {
    return this.hub.servers.nameOf(folder);
  }
  addServer(): void {
    this.shell.use.set(this.joint.database);
    this.joint.database.work.addServer();
  }
  private async addFolder(): Promise<void> {
    const at = await chooseFile(this.shell, { title: 'Which folder?', want: 'folder', button: 'Take this folder' });
    if (at) this.folder(at);
    void this.hub.look();
  }
  /** One file as it is now becomes a version. */
  async keep(at: Place): Promise<void> {
    await this.shell.older?.(at, true);
  }
  async compare(at: Place): Promise<void> {
    if (!(await this.joint.openIn('versions', at))) return;
    const v = this.joint.versions.one();
    await v?.settled;
    if (v?.newest()) v.compareWith(v.newest()!.version);
  }
  /** What a query says becomes a file of its own. */
  async answer(f: OpenFile, database: string, sql: string): Promise<void> {
    const to = await chooseFile(this.shell, { title: 'Keep the answer as a dataset', want: 'new', first: 'answer.vcol', end: '.vcol', button: 'Keep it' });
    if (!to) return;
    const r = await this.shell.try(() => this.shell.job('database', `Keep the answer as ${nameOf(to.path)}`, (stop, on) => this.link.use<{ rows: number }>('pages', f, { do: 'copy', sql, database }, { to, stop, on: (p) => on(p.done, p.total) })));
    if (!r) return;
    void this.hub.look();
    await this.joint.openIn('dataset', to);
  }

  /** "Go on with it in ..", for what is shown now. */
  goOn(e: MouseEvent): void {
    this.shell.menu(e, this.ways(this.shell.use()?.place() ?? null));
  }
  waysOf(at: Place): readonly MenuItem[] {
    return this.ways(at, false);
  }
  private ways(at: Place | null, shown = true): readonly MenuItem[] {
    if (!at) return [];
    const j = this.joint;
    const f = this.hub.of(at);
    const db = j.database;
    const tab = shown && this.shell.use() === db ? db.work.tab() : null;
    const row = tab?.chosen();
    const d = j.dataset.d();
    const hidden = this.hub.settings().hidden;
    const list: (MenuItem & { readonly use?: UseId })[] = [
      ...(tab && row ? [
        { label: 'The chosen row', head: true },
        { label: 'Terminal: as a command', icon: 'term' as const, run: () => void j.typeAt(`vcol cat ${this.hub.arg(at)} -t ${tab.name} --start ${row.row} --count 1`, at), use: 'terminal' as const },
        { label: 'The whole table', head: true },
      ] : []),
      { label: 'Dataset: sheets and charts ..', icon: 'chart', run: tab ? () => db.asDataset() : f && (f.what === 'archive' || f.what === 'fs') ? null : () => void j.openIn('dataset', at), why: 'There are no rows in it', use: 'dataset' },
      { label: f?.versions ? `Versions: its ${plural(f.versions, 'version')}` : 'Versions: keep it as it is now ..', icon: 'clock', run: () => void (f?.versions ? j.withVersions(at) : this.keep(at)), use: 'versions' },
      { label: 'Archive: pack it ..', icon: 'box', run: () => void j.intoArchive([at]), use: 'archive' },
      { label: 'Files: give it to people, with rights ..', icon: 'drive', run: () => void j.intoFiles([at]), use: 'explorer' },
      ...(!tab && f?.what !== 'database' ? [{ label: 'Database: bring its rows in ..', icon: 'db' as const, run: f && (f.what === 'archive' || f.what === 'fs') ? null : () => void j.intoDatabase(at), use: 'database' as const }] : []),
      ...(tab ? [
        { label: 'Side by side', head: true },
        { label: d ? `Show it beside ${d.name}` : 'Show it beside a dataset ..', icon: 'comp' as const, run: () => void this.besideDataset() },
      ] : [{ label: 'Terminal: as a command', icon: 'term' as const, line: true, run: () => void j.typeAt(`vcol stat ${this.hub.arg(at)}`, at), use: 'terminal' as const }]),
    ];
    return list.filter((x) => !x.use || !hidden.includes(x.use));
  }
  async besideDataset(): Promise<void> {
    const page = this.shell.now();
    const j = this.joint;
    if (!j.dataset.d()) {
      const at = await chooseFile(this.shell, { title: 'Which dataset beside it?', end: '.vcol', button: 'Show it' });
      if (!at || !(await j.openIn('dataset', at))) return;
    }
    if (page) this.shell.go(page);
    const m = await import('./pages/beside');
    // the frame has shown the page again by then, so that this stays
    setTimeout(() => j.beside.set({ view: m.Beside, inputs: { u: this } }));
  }

  override files(): readonly MenuItem[] {
    return [
      { label: 'Open ..', icon: 'open', run: () => void this.joint.choose() },
      ...this.hub.vcol().slice(0, 12).map((f, k) => ({ label: nameOf(f.path), icon: SIGN[f.what], line: !k, note: this.hub.placeWords(f), run: () => void this.joint.open(f) })),
    ];
  }
  override find(text: string): readonly Found[] {
    const q = text.toLowerCase();
    return this.hub.files().filter((f) => f.path.toLowerCase().includes(q)).slice(0, 40).map((f) => ({ icon: SIGN[f.what], name: nameOf(f.path), where: this.hub.placeWords(f), run: () => void this.joint.open(f) }));
  }
}
