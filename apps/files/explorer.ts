import { Injector, computed, signal } from '@angular/core';
import { byName, count, kindOf, plural, size } from '../../packages/common/data';
import { TxtModel } from '../../packages/common/view/txt';
import { Drops } from '../../packages/common/drop/drops';
import type { PatternHit } from '../../packages/common/find/patterns';
import { Note, NoteText, Notes, textOf, titlesOf } from '../../packages/common/notes/notes';
import { NoteWindow } from '../../packages/common/notes/part';
import { Computer } from '../../packages/common/pc/computer';
import { besideOf } from '../../packages/common/pc/drives';
import { Copying, Held, onList } from '../../packages/common/pc/copy';
import { Archive } from '../archive/model';
import { Shell } from '../../packages/common/frame/shell';
import { Found, Handle, LeftGroup, LeftRow, Mode, Page, Picked, Side, Tool, Use } from '../../packages/common/frame/use';
import { ask, askText } from '../../packages/common/ui/ask';
import { chooseFile, chooseFiles } from '../../packages/common/ui/files';
import type { MenuItem } from '../../packages/common/ui/menu';
import { iconOf } from '../../packages/common/ui/icon-of';
import { VersionsPlace } from '../../packages/common/ver/place';
import { Keeper, Viewed, Way } from '../../packages/common/view/viewed';
import { commandOf, openViewed, sidesOf } from '../../packages/common/view/view-page';
import { Link, Place, aboveOf, nameOf } from '../../packages/common/wire/link';
import { FileSystem, Item, Mounted, Tenant, may, outside } from './model';
import { Audit, AuditSide } from './pages/audit';
import { Care, CareSide } from './pages/care';
import { Files, SelfSide, StatSide } from './pages/files';
import { Connect, ConnectSide, Mounts } from './pages/mounts';
import { MakeFs, MakeFsSide } from './pages/make';
import { OlderSide, OlderStates, TwoStates } from './pages/older';
import { NewPerson, People, PersonSide } from './pages/people';
import { PutInto } from './pages/put-into';
import { NewRule, Rights, RightsSide, RuleSide, Why } from './pages/rights';
import { SearchFs } from './pages/search';
import { Sides, Stand, TwoSides } from './pages/sides';
import { StartFs } from './pages/start';
import { Tenants, TenantSide } from './pages/tenants';
import { NewFolder } from './pages/windows';

/** Vcol as a file system: folders and files with owners and rights in one file. */
export class ExplorerUse extends Use {
  readonly id = 'explorer';
  readonly word = 'File System';
  readonly icon = 'drive' as const;
  readonly link: Link;
  readonly shell: Shell;
  readonly fs = signal<FileSystem | null>(null);
  readonly folder = signal('/');
  readonly picked = signal<readonly Item[]>([]);
  readonly tiles = signal(false);
  /** As the person looks at folders that have no way of their own. */
  private pictured = false;
  private readonly said = signal<Notes | null>(null);
  /** What people say about the files. With several people only when the service leaves out what this one may not know of. */
  readonly notes = computed(() => {
    const n = this.said();
    return n && (n.filtered() || (this.fs()?.people() ?? []).filter((p) => p.kind === 'user').length < 2) ? n : null;
  });
  readonly titles = signal<ReadonlyMap<Place, string>>(new Map());
  /** What is said about the whole, kept searches and ways to show folders: people of a tenant may only describe files. */
  readonly says = computed(() => {
    const me = this.fs()?.people().find((p) => p.id === this.fs()!.facts()?.user.id);
    return this.changes() && !me?.tenant;
  });
  /** The administrator of a file system is always the first user. */
  readonly boss = computed(() => this.fs()?.facts()?.user.id === 1);
  readonly wantedSearch = signal<NoteText | null>(null);
  readonly known = signal<readonly { readonly place: Place; readonly size: number; readonly mtime: number }[]>([]);
  readonly mounts = signal<readonly Mounted[]>([]);
  readonly tenants = signal<readonly Tenant[]>([]);
  readonly person = signal(0);
  readonly tenant = signal(0);
  readonly states = signal<VersionsPlace | null>(null);
  private readonly unfolded = signal<ReadonlySet<string>>(new Set());
  private readonly change = signal(false);
  readonly changes = this.change.asReadonly();
  readonly sides = new Sides();
  private readonly copying: Copying;

  constructor(injector: Injector) {
    super(injector);
    this.link = injector.get(Link);
    this.shell = injector.get(Shell);
    this.copying = injector.get(Copying);
  }
  override readonly panes = computed(() => [this.fs() ? 'Places' : 'File systems']);
  override readonly title = computed(() => this.fs()?.name ?? 'File systems');
  override readonly foot = computed(() => (this.fs() ? `you are ${this.fs()!.user()}` : 'nothing is open yet'));
  override readonly count = computed(() => {
    const f = this.fs()?.facts();
    return f ? `${plural(f.files, 'file')}, ${size(f.bytes)}` : '0 files';
  });
  override readonly chosen = computed(() => {
    const p = this.shell.now();
    return p?.key === 'files' ? `f:${this.folder()}` : (p?.key ?? '');
  });
  override readonly left = computed<readonly LeftGroup[]>(() => {
    const fs = this.fs();
    if (!fs) return [{ title: 'Last changed', rows: this.known().slice(0, 40).map((k) => ({ key: `s:${k.place.folder}:${k.place.path}`, icon: 'drive', name: nameOf(k.place.path), right: size(k.size), run: () => void this.openFile(k.place) })) }];
    const rows: LeftRow[] = [{ key: 'f:/', icon: 'drive', name: fs.name, run: () => this.go('/') }];
    const add = (above: string, deep: number): void => {
      const all = fs.folders().get(above) ?? [];
      const no = besideOf(all.map((i) => i.name));
      for (const i of all) {
        if (i.kind !== 'folder' || no.has(i.name)) continue;
        const open = this.unfolded().has(i.path);
        rows.push({ key: `f:${i.path}`, icon: 'folder', name: i.name, right: i.files === undefined ? '' : count(i.files), deep, open, run: () => this.go(i.path), turn: () => this.fold(i.path), menu: () => this.menuOf([i]) });
        if (open) add(i.path, deep + 1);
      }
    };
    add('/', 1);
    const mine = this.mounts().filter((m) => m.file === fs.name).length;
    const kept = this.notes()?.kind('search') ?? [];
    return [
      { title: 'Folders', rows },
      ...(kept.length ? [{ title: 'Searches', rows: kept.map((s): LeftRow => ({ key: `s:${s.number}`, icon: 'search', name: s.name, run: () => this.searchAgain(s.text), menu: () => this.keptMenu(s) })) }] : []),
      {
        title: 'File system',
        rows: [
          { key: 'states', icon: 'clock', name: 'Earlier states', right: String(this.states()?.count() || ''), run: () => this.states()?.all() },
          { key: 'people', icon: 'people', name: 'People and groups', right: String(fs.people().filter((p) => p.kind !== 'everybody').length || ''), run: () => this.showPeople() },
          { key: 'mounts', icon: 'drive', name: 'Connected folders', right: String(mine || ''), run: () => this.showMounts() },
          { key: 'tenants', icon: 'tenant', name: 'Tenants', right: String(this.tenants().length || ''), run: () => this.showTenants() },
          { key: 'audit', icon: 'clock', name: 'Audit trail', run: () => this.page('audit', 'Audit trail', Audit) },
          { key: 'care', icon: 'care', name: 'Care', run: () => this.page('care', 'Care', Care) },
        ],
      },
    ];
  });
  override readonly tools = computed<readonly (Tool | '|')[]>(() => {
    const open: Tool = { icon: 'open', word: 'Open a file system', run: () => this.choose() };
    const key = this.shell.now()?.key ?? '';
    const two: readonly (Tool | '|')[] = this.copying.can() ? [{ icon: 'comp', word: 'Two sides', on: key === 'sides', run: () => this.showSides() }, '|'] : [];
    if (!this.fs()) return [open, '|', ...two, { icon: 'drive', word: 'New file system', on: key === 'make', run: () => this.make() }];
    const w = this.change();
    return [
      open, '|', ...two,
      { icon: 'folderin', word: 'New folder', run: w ? () => this.newFolder() : null },
      { icon: 'pack', word: 'Put files in', on: key.startsWith('put'), run: w ? () => this.putIn() : null },
      { icon: 'unpack', word: 'Save outside', run: this.picked().length ? () => this.saveOut(this.picked()) : null },
      { icon: 'search', word: 'Search', on: key === 'search', run: () => this.page('search', 'Search', SearchFs) }, '|',
      { icon: 'people', word: 'People and groups', on: key === 'people', run: () => this.showPeople() },
      { icon: 'lock', word: 'Rights', on: key.startsWith('rights'), run: () => this.rights(this.picked()[0]?.path ?? this.folder()) }, '|',
      { icon: 'drive', word: 'Use as a folder', on: key === 'connect', run: () => this.connect() },
      { icon: 'care', word: 'Care', on: key === 'care', run: () => this.page('care', 'Care', Care) },
    ];
  });
  override readonly mode: Mode = { words: ['Look', 'Change'], change: this.change, turn: (on) => this.change.set(on && !!this.fs()) };
  override readonly side = computed<readonly Side[]>(() => {
    const p = this.shell.now();
    const v = p?.inputs['v'];
    if (v instanceof Viewed) return sidesOf(v);
    const older = this.states()?.sides(p);
    if (older?.length) return older;
    const u = { u: this };
    if (p?.key === 'make') return [{ title: 'Which one?', view: MakeFsSide }];
    const fs = this.fs();
    if (!fs || !p) return [];
    const one = this.picked().length === 1 ? this.picked()[0]! : null;
    if (p.key === 'files') {
      if (!one) return [{ title: fs.name, view: SelfSide, inputs: u }];
      return [{ title: one.kind === 'folder' ? 'Folder' : 'File', view: StatSide, inputs: { ...u, item: one } }, { title: 'Rights', view: RightsSide, inputs: { ...u, path: one.path, short: true } }, ...(one.kind === 'file' ? [{ title: 'Older', view: OlderSide, inputs: { ...u, path: one.path } }] : [])];
    }
    const path = p.inputs['path'];
    if (p.key.startsWith('rights')) return [{ title: 'How it is worked out', view: RightsSide, inputs: { ...u, path } }];
    if (p.key.startsWith('rule')) return [{ title: 'What they may do', view: RuleSide, inputs: { ...u, page: p } }];
    if (p.key === 'people') return this.person() ? [{ title: fs.called(this.person()), view: PersonSide, inputs: u }] : [];
    if (p.key === 'tenants') return this.tenant() ? [{ title: this.tenants().find((t) => t.id === this.tenant())?.name ?? '', view: TenantSide, inputs: u }] : [];
    if (p.key === 'care') return [{ title: 'Settings', view: CareSide, inputs: u }];
    if (p.key === 'audit') return [{ title: 'What is written down', view: AuditSide, inputs: u }];
    if (p.key === 'connect') return [{ title: 'What is needed', view: ConnectSide }];
    if (p.key.startsWith('older')) return [{ title: 'An older state', view: OlderSide, inputs: { ...u, path } }];
    return [];
  });
  override readonly command = computed(() => {
    const p = this.shell.now();
    const v = p?.inputs['v'];
    if (v instanceof Viewed) return commandOf(v);
    const fs = this.fs();
    if (!fs || !p) return '';
    const older = this.states()?.command(p);
    if (older) return older;
    const c = `vcol fs ${fs.name} --user ${fs.user()}`;
    const path = String(p.inputs['path'] ?? '');
    if (p.key === 'files') return `${c} ls ${this.folder()}`;
    if (p.key.startsWith('rights')) return `${c} rules ${path}`;
    if (p.key.startsWith('why')) return `${c} why ${path}`;
    if (p.key.startsWith('older')) return `${c} versions ${path}`;
    return { people: `${c} users`, tenants: `${c} tenants`, care: `${c} check`, mounts: 'vcol fs mounts', connect: `${c} mount FOLDER` }[p.key] ?? '';
  });

  // ---- opening
  home(): void {
    if (this.fs()) this.go(this.folder());
    else {
      this.shell.open(new Page(this, 'start', 'Start', StartFs, { u: this }));
      this.status.set('No file system is open');
      void this.look();
    }
  }
  override async look(): Promise<void> {
    const found: { place: Place; size: number; mtime: number }[] = [];
    for (let f = 0; f < this.link.folders().length; f++) for (const e of (await this.shell.try(() => this.link.list(f, ''))) ?? []) if (!e.folder && e.path.endsWith('.vcol')) found.push({ place: { folder: f, path: e.path }, size: e.size, mtime: e.mtime });
    found.sort((a, b) => b.mtime - a.mtime);
    const are = await Promise.all(found.slice(0, 60).map((x) => this.link.use<boolean>('fs', x.place, { do: 'is' }).catch(() => false)));
    this.known.set(found.filter((_, k) => are[k]));
    this.titles.set(await titlesOf(this.link, this.known().slice(0, 6).map((k) => k.place), 'files'));
  }
  async choose(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Open a file system', end: '.vcol' });
    if (p) await this.injector.get(Computer).open(this, p); // what is something else, or damaged, is shown as what it is
  }
  async openFile(at: Place): Promise<boolean> {
    if (!at.path.endsWith('.vcol') || !(await this.link.use<boolean>('fs', at, { do: 'is' }))) return false;
    if (this.fs() && !(await this.shut())) return true;
    this.shell.hush();
    const fs = new FileSystem(this.link, at);
    const notes = this.injector.get(Drops).of(at) ? null : new Notes(this.shell, this.link, at, 'files');
    await Promise.all([fs.load(), notes?.load()]);
    this.said.set(notes);
    this.fs.set(fs);
    this.place.set(at);
    this.folder.set('/');
    this.change.set(false);
    const start = this.shell.pages().find((p) => p.use === this && p.key === 'start');
    this.go('/');
    if (start) void this.shell.close(start, true);
    this.status.set(`You see what ${fs.user()} may see`);
    this.states.set(new VersionsPlace(this, 'fs', at));
    void this.beside();
    const first = textOf(this.notes()?.find('files', 'files'), 'first');
    if (first) await this.reveal(`/${outside(first)}`, true);
    return true;
  }
  /** What stands in the left pane, and may be refused to this user. */
  private async beside(): Promise<void> {
    const fs = this.fs()!;
    const [t, m] = await Promise.all([fs.ask<readonly Tenant[]>({ do: 'tenants' }).catch(() => []), fs.ask<readonly Mounted[]>({ do: 'mounts' }).catch(() => [])]);
    this.tenants.set(t);
    this.mounts.set(m);
  }
  async shut(): Promise<boolean> {
    if (!(await this.shell.closeAll(this))) return false;
    await this.fs()?.ask({ do: 'close' }).catch(() => undefined);
    this.fs.set(null);
    this.place.set(null);
    this.states.set(null);
    this.said.set(null);
    this.change.set(false);
    this.picked.set([]);
    return true;
  }
  /** Everything is asked again: somebody changed something, or another user looks. */
  async again(): Promise<void> {
    const fs = this.fs();
    if (!fs) return;
    await Promise.all([this.shell.try(() => fs.load()), this.said()?.load()]);
    const open = ['/', ...this.unfolded(), this.folder()];
    fs.forget();
    await Promise.all([...new Set(open)].map((p) => fs.read(p).catch(() => undefined)));
    this.picked.set([]);
    void this.beside();
  }
  async somebodyElse(): Promise<void> {
    const fs = this.fs()!;
    const users = fs.people().filter((p) => p.kind === 'user' && !p.suspended);
    this.shell.menu({ clientX: 300, clientY: 200 }, users.map((p) => ({ label: p.name, icon: 'person', run: () => this.become(p.name) })));
  }
  async become(user: string): Promise<void> {
    const fs = this.fs()!;
    if ((await this.shell.try(() => fs.ask({ do: 'as', user }).then(() => true))) === undefined) return;
    this.change.set(false);
    await this.again();
    this.go('/');
    this.status.set(`You see what ${fs.user()} may see`);
  }

  // ---- pages
  page(key: string, title: string, view: Page['view'], more: Readonly<Record<string, unknown>> = {}): void {
    if (this.fs()) this.shell.open(new Page(this, key, title, view, { u: this, ...more }));
  }
  viewOf(folder: string): Note | undefined {
    return this.notes()?.find('view', folder);
  }
  look1(tiles: boolean): void {
    this.tiles.set(tiles);
    if (!this.viewOf(this.folder())) this.pictured = tiles;
  }
  searchAgain(q: NoteText): void {
    this.wantedSearch.set({ ...q });
    this.page('search', 'Search', SearchFs);
  }
  private keptMenu(s: Note): readonly MenuItem[] {
    const w = this.says();
    const why = this.change() ? 'People of a tenant describe only files' : 'Switch to "Change" at the top right first';
    return [
      { label: 'Search again', icon: 'search', run: () => this.searchAgain(s.text) },
      { label: 'Rename ..', icon: 'input', run: w ? () => this.notes()!.rename(s) : null, why },
      { label: 'Delete', icon: 'trash', line: true, run: w ? () => this.notes()!.drop(s) : null, why },
    ];
  }
  describe(i: Item): void {
    void this.shell.window(NoteWindow, { notes: this.notes(), kind: 'path', key: String(i.id), called: i.name, more: { path: i.path }, seen: this.notes()!.find('path', String(i.id)) });
  }
  go(folder: string): void {
    const fs = this.fs()!;
    const as = textOf(this.viewOf(folder), 'as');
    this.tiles.set(as ? as === 'pictures' : this.pictured);
    this.folder.set(folder);
    this.picked.set([]);
    this.unfolded.update((s) => {
      const n = new Set(s);
      for (let p = aboveOf(folder); p; p = aboveOf(p)) n.add(p);
      return n;
    });
    if (!fs.folders().has(folder)) void this.shell.try(() => fs.read(folder));
    this.page('files', 'Files', Files);
  }
  private fold(path: string): void {
    this.unfolded.update((s) => {
      const n = new Set(s);
      if (!n.delete(path)) n.add(path);
      return n;
    });
    if (!this.fs()!.folders().has(path)) void this.shell.try(() => this.fs()!.read(path));
  }
  showPeople(): void {
    this.page('people', 'People and groups', People);
  }
  newPerson(): void {
    this.page('person', 'New user', NewPerson);
  }
  showTenants(): void {
    this.page('tenants', 'Tenants', Tenants);
  }
  showMounts(): void {
    this.page('mounts', 'Connected folders', Mounts);
  }
  connect(): void {
    this.page('connect', 'Use as a folder', Connect);
  }
  /** `from`: a folder of this computer that goes into it at once. */
  make(from: Place | null = null): void {
    this.shell.open(new Page(this, from ? `make:${from.folder}:${from.path}` : 'make', 'New file system', MakeFs, { u: this, from }));
  }
  rights(path: string): void {
    this.page(`rights:${path}`, 'Rights', Rights, { path });
  }
  newRule(path: string): void {
    this.page(`rule:${path}`, 'New rule', NewRule, { path });
  }
  why(path: string, who = this.fs()!.user()): void {
    this.page(`why:${path}`, 'Why?', Why, { path, who });
  }
  olderOf(path: string): void {
    this.page(`older:${path}`, 'Older states', OlderStates, { path });
  }
  two(path: string, no: number): void {
    this.page(`two:${path}:${no}`, nameOf(path), TwoStates, { path, no });
  }

  // ---- files
  private keeper(): Keeper {
    const fs = this.fs()!;
    return {
      app: 'fs',
      holds: fs.name,
      saves: 'Saving keeps the state of before as an older one',
      keeps: ['The state of before is kept', 'It becomes an older state of this file.'],
      why: () => {
        const i = fs.item((this.shell.now()?.inputs['v'] as Viewed | undefined)?.inside ?? '');
        return i && !may(i, 'write') ? `${fs.user()} may read this file, not write it` : this.change() ? null : 'The file system is open in "Look". Switch to "Change" at the top right to write';
      },
      up: (k) => {
        const v = this.shell.now()?.inputs['v'] as Viewed | undefined;
        if (v) this.go(`/${v.inside.split('/').filter(Boolean).slice(0, k).join('/')}`);
      },
      takeOut: (v) => {
        const i = fs.item(v.inside);
        return i && this.saveOut([i]);
      },
      beside: (v, way) => {
        const all = this.pictures(v.inside);
        const next = all[(all.findIndex((i) => i.path === v.inside) + way + all.length) % all.length];
        const old = this.shell.now();
        if (next) void this.show(next).then(() => old && this.shell.close(old));
      },
      which: (v) => {
        const all = this.pictures(v.inside);
        return `${all.findIndex((i) => i.path === v.inside) + 1} of ${all.length}`;
      },
      saved: () => void this.again(),
    };
  }
  private pictures(path: string): readonly Item[] {
    return (this.fs()!.folders().get(aboveOf(path) || '/') ?? []).filter((i) => i.kind === 'file' && kindOf(i.name) === 'picture');
  }
  async show(i: Item, want?: Way): Promise<void> {
    const fs = this.fs()!;
    if (i.kind === 'folder') return this.go(i.path);
    if (i.kind === 'link' && i.target) return this.follow(i);
    openViewed(this.shell, this, new Viewed(this.link, this.shell, this.place()!, i.path, [fs.name, ...i.path.split('/').filter(Boolean)], this.keeper(), i.size, i.mtime_ms), want);
  }
  private async follow(i: Item): Promise<void> {
    const fs = this.fs()!;
    const parts = i.target!.startsWith('/') ? [] : aboveOf(i.path).split('/').filter(Boolean);
    for (const p of i.target!.split('/')) if (p === '..') parts.pop();
      else if (p && p !== '.') parts.push(p);
    const to = `/${parts.join('/')}`;
    if (aboveOf(to) || to !== '/') await this.shell.try(() => fs.read(aboveOf(to) || '/'));
    const at = to === '/' ? null : fs.item(to);
    if (to === '/') this.go('/');
    else if (!at) this.shell.say(`${i.name} leads to ${to}, which is not there`);
    else if (at.kind === 'link') this.shell.say(`${i.name} leads to another link: ${to}`);
    else await this.show(at);
  }
  menuOf(items: readonly Item[]): readonly MenuItem[] {
    const one = items.length === 1 ? items[0]! : null;
    const file = one?.kind === 'file' ? one : null;
    const w = this.change();
    const why = 'Switch to "Change" at the top right first';
    return [
      { label: 'Open', note: 'Enter', icon: one?.kind === 'folder' ? 'folder' : 'doc', run: one ? () => this.show(one) : null },
      ...(file ? [{ label: 'Open as text', icon: 'text' as const, run: () => this.show(file, 'text') }, { label: 'Open as bytes', icon: 'hex' as const, run: () => this.show(file, 'hex') }] : []),
      { label: 'Save outside ..', icon: 'unpack', run: () => this.saveOut(items) },
      { label: 'Rename', note: 'F2', icon: 'input', line: true, run: w && one ? () => this.rename(one) : null, why },
      { label: 'Move to ..', icon: 'folderin', run: w ? () => this.move(items) : null, why },
      { label: 'Second name for it ..', icon: 'copy', run: w && file ? () => this.secondName(file) : null, why },
      { label: 'Link to it ..', icon: 'link', run: w && one ? () => this.linkTo(one) : null, why },
      ...(one && this.notes()?.ready() ? [{ label: 'Description ..', icon: 'label' as const, run: w && may(one, 'write-meta') ? () => this.describe(one) : null, why: w ? `${this.fs()!.user()} may not change what is noted about it` : why }] : []),
      { label: 'Rights ..', icon: 'lock', line: true, run: one ? () => this.rights(one.path) : null },
      { label: 'Why may somebody ..?', icon: 'people', run: one ? () => this.why(one.path) : null },
      { label: 'Older states', icon: 'clock', run: file ? () => this.olderOf(file.path) : null, why: 'Only files have them' },
      { label: 'Keep this state now', icon: 'label', run: w && file ? () => this.does({ do: 'version_save', path: file.path }, `The state of ${file.name} is kept`) : null, why },
      { label: 'Delete ..', note: 'Del', icon: 'trash', care: true, line: true, run: w ? () => this.remove(items) : null, why },
    ];
  }
  async does(q: { readonly do: string } & Readonly<Record<string, unknown>>, said: string): Promise<boolean> {
    if ((await this.shell.try(() => this.fs()!.ask(q).then(() => true))) === undefined) return false;
    this.status.set(said);
    await this.again();
    return true;
  }
  private join(folder: string, name: string): string {
    return `${folder === '/' ? '' : folder}/${name}`;
  }
  async rename(i: Item): Promise<void> {
    const name = await askText(this.shell, { title: `Rename ${i.name}`, word: 'New name', value: i.name, button: 'Rename' });
    if (!name || name === i.name) return;
    if (name.includes('/')) return this.shell.say('A name has no "/"');
    await this.does({ do: 'move', path: i.path, to: this.join(aboveOf(i.path) || '/', name) }, `${i.name} is ${name} now`);
  }
  private async askFolder(title: string, button: string): Promise<string | null> {
    const t = await askText(this.shell, { title, word: 'Into the folder', value: outside(this.folder()), note: `A folder of ${this.fs()!.name}, such as notes/talks. Empty: the first one.`, button });
    return t === undefined ? null : `/${t.replace(/^\/+|\/+$/g, '')}`;
  }
  async move(items: readonly Item[]): Promise<void> {
    const to = await this.askFolder(`Move ${items.length === 1 ? items[0]!.name : plural(items.length, 'thing')}`, 'Move');
    if (to === null) return;
    for (const i of items) if ((await this.shell.try(() => this.fs()!.ask({ do: 'move', path: i.path, to: this.join(to, i.name) }).then(() => true))) === undefined) break;
    await this.again();
  }
  private async secondName(i: Item): Promise<void> {
    const to = await askText(this.shell, { title: `A second name for ${i.name}`, word: 'Folder and name', value: outside(i.path), note: 'Both names then stand for the same file. It is gone when the last name is deleted.', button: 'Make it' });
    if (to) await this.does({ do: 'name', path: i.path, to: `/${outside(to)}` }, `${i.name} has another name`);
  }
  private async linkTo(i: Item): Promise<void> {
    const to = await askText(this.shell, { title: `A link to ${i.name}`, word: 'Folder and name of the link', value: `${outside(i.path)} link`, button: 'Make it' });
    if (to) await this.does({ do: 'link', path: `/${outside(to)}`, target: i.path }, 'The link is there');
  }
  async newFolder(): Promise<void> {
    if (await this.shell.window<boolean>(NewFolder, { u: this })) await this.again();
  }
  override readonly own = (name: string): boolean => kindOf(name) === 'vcol';
  override handles(of: readonly Picked[]): readonly Handle[] {
    const fs = this.fs();
    const from = of[0]?.at;
    const t = this.takes();
    if (!from || !this.copying.can()) return t && of.length && of.every((x) => x.file) ? [{ word: t.word, icon: 'folderin', run: () => t.run(of.map((x) => x.at)) }] : [];
    return [
      ...(fs ? [{ word: `Copy into ${fs.name} ..`, icon: 'folderin' as const, run: () => this.copyBetween({ pc: { folder: from.folder, path: aboveOf(from.path) } }, of.map((x) => x.at.path), { fs: this.folder() }, outside(this.folder()) || fs.name) }] : []),
      ...(of.length === 1 && of[0]!.folder ? [{ word: 'Make a file system from it ..', icon: 'drive' as const, run: () => this.make(from) }] : []),
    ];
  }
  // ---- two sides
  showSides(): void {
    const at = this.sides.at;
    if (this.fs() && !at[1]() && !at[0]()) at[1].set({ fs: this.folder() });
    if (!at[0]()) {
      const s = this.injector.get(Computer).spots().find((x) => x.state === 'here');
      if (s) at[0].set({ pc: { folder: s.no, path: '' } });
    }
    this.shell.open(new Page(this, 'sides', 'Two sides', TwoSides, { u: this }));
  }
  /** A file that was opened on one side: a file system stays there, everything else gets a page. */
  async openSide(no: 0 | 1, at: Place): Promise<void> {
    const is = (use: 'archive' | 'fs'): Promise<boolean> => this.link.use<boolean>(use, at, { do: 'is' }).catch(() => false);
    const open = (): Promise<unknown> => this.injector.get(Computer).open(this, at);
    if (!at.path.endsWith('.vcol')) return void (await open());
    if (await is('archive')) {
      // one of a stranger is only opened in a closed room, and that is on the pages of the archive
      const from = await this.link.use<{ foreign?: boolean }>('file', at, { do: 'from' }).catch(() => null);
      const arc = new Archive(this.link, at);
      if (from?.foreign || !(await arc.load().then(() => true, () => false))) return void (await open());
      return this.sides.at[no].set({ arc, path: '' });
    }
    if (!(await is('fs'))) return void (await open());
    if ((await this.shell.try(() => this.openFile(at))) === undefined) return;
    if (this.place() !== at) return; // the one that was open stays
    this.sides.at[no].set({ fs: '/' });
    if (this.sides.at[1 - no]!()) this.showSides();
  }
  async mayChange(): Promise<boolean> {
    if (this.change()) return true;
    const at = this.fs()!.place;
    if (this.link.drives?.looks(at)) {
      // one question is enough: that of the drive
      const yes = (await this.shell.try(() => this.link.drives!.ask(at))) === true;
      if (yes) this.change.set(true);
      return yes;
    }
    const k = await ask(this.shell, `Change ${this.fs()!.name}?`, ['So far it is open in "Look". After this, what you copy into it is in the file at once.'], [['Cancel'], ['Change', true]]);
    if (k === 1) this.change.set(true);
    return k === 1;
  }
  source(a: Stand, paths: readonly string[], files?: number): Held {
    const more = files === undefined ? {} : { files };
    return 'pc' in a ? { from: a.pc, names: paths.map(nameOf), ...more } : { from: 'fs' in a ? this.fs()!.place : a.arc.place, out: true, names: paths, ...more };
  }
  async copyBetween(from: Stand, paths: readonly string[], to: Stand, called: string, files?: number): Promise<void> {
    await this.copyTo(this.source(from, paths, files), to, called);
  }
  async copyTo(h: Held, to: Stand, called: string): Promise<void> {
    if (!('pc' in to) && h.out) return this.shell.say('Both are files of Vcol: copying needs a folder of this computer on one side');
    if ('fs' in to && !(await this.mayChange())) return;
    if ('arc' in to && !this.sides.free.has(to.arc) && !this.link.drives?.looks(to.arc.place)) {
      if ((await ask(this.shell, `Change ${to.arc.name}?`, ['After this, what you copy into it is in the archive at once.'], [['Cancel'], ['Change', true]])) !== 1) return;
      this.sides.free.add(to.arc);
    }
    const into = 'pc' in to ? { to: to.pc } : 'fs' in to ? { to: this.fs()!.place, inside: to.fs } : { to: to.arc.place, inside: to.path };
    if ((await this.copying.start(this.id, { ...h, ...into, called })) && 'fs' in to) await this.again();
  }
  /** Ctrl+V in the file system. */
  async put(): Promise<void> {
    const h = this.copying.held();
    if (h) await this.copyTo(h, { fs: this.folder() }, outside(this.folder()) || this.fs()!.name);
  }
  override takes() {
    const fs = this.fs();
    return fs && this.change() ? { word: `Put into ${fs.name} ..`, run: (files: readonly Place[]) => this.putIn(files) } : null;
  }
  async putIn(files?: readonly Place[]): Promise<void> {
    if (!this.change()) return this.shell.say('The file system is open in "Look". Switch to "Change" at the top right first');
    const all = files ?? (await chooseFiles(this.shell, { title: `Put into ${outside(this.folder()) || this.fs()!.name}`, many: true, button: 'Choose' }));
    if (all.length) this.page(`put:${Date.now()}`, 'Put files in', PutInto, { files: all, folder: this.folder() });
  }
  async saveOut(items: readonly Item[]): Promise<void> {
    const to = await chooseFile(this.shell, { title: 'Save outside, into the folder', want: 'folder', button: 'Into this folder' });
    if (!to) return;
    const r = await this.shell.try(() => this.shell.job(this.id, `Save ${items.length === 1 ? items[0]!.name : plural(items.length, 'thing')} outside`, (stop, on) => this.fs()!.ask<{ files: number; notes: readonly { path: string; error: string }[] }>({ do: 'out', paths: items.map((i) => i.path) }, { to, stop, on: (p) => on(p.done, p.total) })));
    if (r) this.shell.say(`${plural(r.files, 'file')} ${r.files === 1 ? 'is' : 'are'} saved${r.notes.length ? `. ${r.notes.length} could not: ${r.notes[0]!.path}, ${r.notes[0]!.error}` : ''}`);
  }
  async remove(items: readonly Item[]): Promise<void> {
    if (!items.length) return;
    this.status.set(`${plural(items.length, 'thing')} ${items.length === 1 ? 'is' : 'are'} to be deleted`);
    const more = items.filter((i) => i.kind === 'file' && i.names > 1).map((i) => `${i.name} has a second name. That one stays.`);
    const k = await ask(this.shell, `Delete ${items.length === 1 ? items[0]!.name : plural(items.length, 'thing')}?`, [items.slice(0, 8).map((i) => `${i.name}  ${i.kind === 'folder' ? (i.files === undefined ? 'folder' : plural(i.files, 'file')) : size(i.size)}`).join('\n') + (items.length > 8 ? `\nand ${items.length - 8} more` : ''), 'Their older states go, too. A deleted file cannot be brought back from here.\nThe room is given back by the next cleaning.', ...more.slice(0, 3)], [['Keep them'], ['Delete', true]]);
    if (k !== 1) return;
    await this.copying.during(`Deleting ${items.length === 1 ? items[0]!.name : plural(items.length, 'thing')}`, async () => {
      for (const i of items) if ((await this.shell.try(() => this.fs()!.ask({ do: 'remove', path: i.path, all: i.kind === 'folder' }).then(() => true))) === undefined) break;
    });
    await this.again();
  }

  override menu(): readonly MenuItem[] {
    const fs = this.fs();
    return [
      { label: 'Open a file system ..', note: 'Ctrl O', icon: 'open', run: () => this.choose() },
      { label: 'New file system ..', icon: 'drive', run: () => this.make() },
      { label: 'Another user ..', icon: 'person', line: true, run: fs ? () => this.somebodyElse() : null },
      { label: 'Use as a folder ..', icon: 'drive', run: fs ? () => this.connect() : null },
      { label: 'Read it again', note: 'F5', icon: 'refresh', run: fs ? () => this.again() : null },
      { label: 'Close the file system', line: true, run: fs ? async () => { if (await this.shut()) this.home(); } : null },
    ];
  }
  override files(): readonly MenuItem[] {
    return this.known().slice(0, 12).map((k) => ({ label: nameOf(k.place.path), note: size(k.size), icon: 'drive' as const, run: () => this.openFile(k.place) }));
  }
  override async find(text: string): Promise<readonly Found[]> {
    const fs = this.fs();
    if (!fs) return [];
    const all = await fs.ask<{ hits: readonly { path: string; kind: Item['kind'] }[] }>({ do: 'find', text, most: 40 });
    return [...all.hits].sort((a, b) => byName({ name: a.path }, { name: b.path })).map((h) => ({ icon: h.kind === 'folder' ? 'folder' : iconOf(h.path), name: nameOf(h.path), where: outside(aboveOf(h.path)), run: () => void this.reveal(h.path, true) }));
  }
  /** Goes where a file lies, and opens it when that is wanted. */
  async reveal(path: string, open = false): Promise<void> {
    const fs = this.fs()!;
    const above = aboveOf(path) || '/';
    await this.shell.try(() => fs.read(above));
    this.go(above);
    const i = fs.item(path);
    if (i && open) await this.show(i);
  }
  override searchedAs() {
    return this.fs() ? (3 as const) : null;
  }
  override async showHit(h: PatternHit): Promise<void> {
    if (!h.path) return;
    await this.reveal(h.path, true);
    const v = this.shell.now()?.inputs['v'];
    if (v instanceof Viewed && h.line) TxtModel.of(v).goto.set(h.line);
  }
  override key(e: KeyboardEvent): boolean {
    const ctrl = e.ctrlKey || e.metaKey;
    if (ctrl && e.key === 'o') void this.choose();
    else if (e.key === 'F5' && this.fs()) void this.again();
    else if (ctrl && !e.shiftKey && !e.altKey && e.key.toLowerCase() === 'c' && this.copying.can() && this.shell.now()?.key === 'files' && this.picked().length && onList(e)) this.copying.hold(this.source({ fs: this.folder() }, this.picked().map((i) => i.path), this.picked().every((i) => i.kind === 'file') ? this.picked().length : undefined));
    else if (ctrl && !e.shiftKey && !e.altKey && e.key.toLowerCase() === 'v' && this.shell.now()?.key === 'files' && this.copying.held() && onList(e)) void this.put();
    else if (ctrl && e.shiftKey && e.key.toLowerCase() === 'f' && this.fs()) this.page('search', 'Search', SearchFs);
    else return false;
    return true;
  }
}
