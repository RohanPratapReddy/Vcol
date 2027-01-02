import { Injector, computed, signal } from '@angular/core';
import { count, kindOf, plural, size } from '../../packages/common/data';
import { TxtModel } from '../../packages/common/view/txt';
import { Drops } from '../../packages/common/drop/drops';
import type { PatternHit } from '../../packages/common/find/patterns';
import { Note, NoteText, Notes, textOf, titlesOf } from '../../packages/common/notes/notes';
import { NoteWindow } from '../../packages/common/notes/part';
import { Computer } from '../../packages/common/pc/computer';
import { Shell } from '../../packages/common/frame/shell';
import { Found, Handle, LeftGroup, LeftRow, Mode, Page, Picked, Side, Tool, Use } from '../../packages/common/frame/use';
import { ask, askText } from '../../packages/common/ui/ask';
import { chooseFile, chooseFiles } from '../../packages/common/ui/files';
import type { MenuItem } from '../../packages/common/ui/menu';
import { VcolError } from '../../packages/common/wire/connection';
import { besideOf } from '../../packages/common/pc/drives';
import { Copying, onList } from '../../packages/common/pc/copy';
import { Link, Place, aboveOf, nameOf, under } from '../../packages/common/wire/link';
import { openVersions, VersionsPlace } from '../../packages/common/ver/place';
import { Keeper, Viewed, Way } from '../../packages/common/view/viewed';
import { commandOf, openViewed, sidesOf } from '../../packages/common/view/view-page';
import { Archive, Item, Report } from './model';
import { Care } from './pages/care';
import { ArchiveSide, CareSide, FileSide, FolderSide, SearchSide } from './pages/sides';
import { Contents } from './pages/contents';
import { NewArchive } from './pages/new-archive';
import { PutIn } from './pages/put-in';
import { Search } from './pages/search';
import { Start } from './pages/start';
import { Unpack } from './pages/unpack';

/** Vcol as an archive: look into it, unpack, pack, change. */
export class ArchiveUse extends Use {
  readonly id = 'archive';
  readonly word = 'Archive';
  readonly icon = 'pack' as const;
  readonly link: Link;
  readonly shell: Shell;
  readonly archive = signal<Archive | null>(null);
  readonly folder = signal('');
  readonly picked = signal<readonly Item[]>([]);
  readonly tiles = signal(false);
  /** As the person looks at folders that have no way of their own. */
  private pictured = false;
  /** What people say about it; null for an archive from outside or one that was only dropped here. */
  readonly notes = signal<Notes | null>(null);
  /** A search that was kept, or a keyword that was clicked. */
  readonly titles = signal<ReadonlyMap<Place, string>>(new Map());
  readonly wantedSearch = signal<NoteText | null>(null);
  readonly unfolded = signal<ReadonlySet<string>>(new Set());
  readonly looked = signal<readonly string[]>([]);
  /** Archives in the folders of the service, newest first. */
  readonly known = signal<readonly { readonly place: Place; readonly size: number; readonly mtime: number }[]>([]);
  readonly older = signal<VersionsPlace | null>(null);
  readonly change = signal(false);

  constructor(injector: Injector) {
    super(injector);
    this.link = injector.get(Link);
    this.shell = injector.get(Shell);
    this.copying = injector.get(Copying);
  }
  private readonly copying: Copying;

  override readonly panes = computed(() => [this.archive() ? 'Folders' : 'Archives']);
  override readonly title = computed(() => this.archive()?.name ?? 'Archives');
  override readonly foot = computed(() => {
    const a = this.archive();
    return a ? (a.boxed() ? 'archive, only looking' : 'archive, stays packed') : `${plural(this.known().length, 'archive')} on this computer`;
  });
  override readonly count = computed(() => {
    const a = this.archive()?.total();
    return a ? `${plural(a.files, 'file')}, ${size(a.bytes)}` : 'no file open';
  });
  override readonly chosen = computed(() => {
    const p = this.shell.now();
    return p?.key === 'contents' ? `f:${this.folder()}` : (p?.key ?? '');
  });
  override readonly left = computed<readonly LeftGroup[]>(() => {
    const a = this.archive();
    if (!a) return [{ title: 'Last changed', rows: this.known().slice(0, 40).map((k) => ({ key: `a:${k.place.folder}:${k.place.path}`, icon: 'pack', name: nameOf(k.place.path), right: size(k.size), run: () => void this.openFile(k.place) })) }];
    const rows: LeftRow[] = [{ key: 'f:', icon: 'home', name: a.name, run: () => this.go('') }];
    const add = (above: string, deep: number): void => {
      const all = a.folders().get(above) ?? [];
      const no = besideOf(all.map((i) => i.name));
      for (const i of all) {
        if (!i.folder || no.has(i.name)) continue;
        const inner = (a.folders().get(i.path) ?? []).some((x) => x.folder);
        const open = this.unfolded().has(i.path);
        rows.push({ key: `f:${i.path}`, icon: 'folder', name: i.name, right: count(i.files), deep, open: inner ? open : undefined, run: () => this.go(i.path), turn: () => this.fold(i.path), menu: () => this.menuOf([i]) });
        if (open) add(i.path, deep + 1);
      }
    };
    add('', 1);
    const n = this.older()?.count() ?? 0;
    const kept = this.notes()?.kind('search') ?? [];
    return [
      { title: '', rows },
      ...(kept.length ? [{ title: 'Searches', rows: kept.map((s): LeftRow => ({ key: `s:${s.number}`, icon: 'search', name: s.name, run: () => this.searchAgain(s.text), menu: () => this.keptMenu(s) })) }] : []),
      {
        title: 'Also here',
        rows: [
          { key: 'versions', icon: 'clock', name: 'Earlier packings', right: n ? String(n) : '', run: () => this.earlier() },
          { key: 'looked', icon: 'clock', name: 'Last looked at', right: this.looked().length ? String(this.looked().length) : '', run: () => this.lookedMenu() },
          { key: 'twice', icon: 'copy', name: 'Files in it twice', right: String(a.twice().length || ''), run: () => this.search('twice') },
        ],
      },
    ];
  });
  override readonly tools = computed<readonly (Tool | '|')[]>(() => {
    const a = this.archive();
    const free = !!a && !a.boxed();
    const open: Tool = { icon: 'open', word: 'Open an archive', run: () => this.choose() };
    if (!a) return [open, '|', { icon: 'pack', word: 'Pack a folder', run: () => this.pack() }];
    const key = this.shell.now()?.key;
    return [
      open, '|',
      { icon: 'unpack', word: 'Unpack', on: key === 'unpack', run: () => this.unpack() },
      ...(free ? [{ icon: 'pack', word: 'Put files in', on: key === 'put', run: () => this.putIn() } as const] : []),
      { icon: 'search', word: 'Search', on: key === 'search', run: () => this.search() }, '|',
      ...(free ? ([{ icon: 'folderin', word: 'New folder', run: this.change() ? () => this.newFolder() : null }, { icon: 'trash', word: 'Take out for good', run: this.change() && this.picked().length ? () => this.takeOut(this.picked()) : null }, '|'] as const) : []),
      { icon: 'check', word: 'Test', run: () => this.test() },
      ...(free ? [{ icon: 'care', word: 'Room and care', on: key === 'care', run: () => this.care() } as const] : []),
    ];
  });
  override readonly mode: Mode = {
    words: ['Look', 'Change'],
    change: this.change,
    turn: (on) => {
      if (on && this.archive()?.boxed()) this.shell.say('Changing is not possible until you say that you trust it');
      else this.change.set(on && !!this.archive());
    },
  };
  readonly changes = this.change.asReadonly();
  override readonly side = computed<readonly Side[]>(() => {
    const p = this.shell.now();
    const a = this.archive();
    const v = p?.inputs['v'];
    if (v instanceof Viewed) return sidesOf(v);
    const older = this.older()?.sides(p);
    if (older?.length) return older;
    if (!a) return [];
    if (p?.key === 'contents') return this.picked().length === 1 ? [{ title: this.picked()[0]!.name, view: this.picked()[0]!.folder ? FolderSide : FileSide, inputs: { u: this, item: this.picked()[0] } }] : [{ title: a.name, view: ArchiveSide, inputs: { u: this } }];
    if (p?.key === 'search') return [{ title: 'How to search', view: SearchSide }];
    if (p?.key === 'care') return [{ title: 'Last test', view: CareSide, inputs: { u: this } }];
    return [];
  });
  override readonly command = computed(() => {
    const p = this.shell.now();
    const a = this.archive();
    const v = p?.inputs['v'];
    if (v instanceof Viewed) return commandOf(v);
    if (!a) return '';
    return this.older()?.command(p) || (p?.key === 'care' ? `vcol archive ${a.name} test` : p?.key === 'unpack' ? `vcol archive ${a.name} unpack` : `vcol archive ${a.name} list ${this.folder()}`.trim());
  });

  // ---- opening
  home(): void {
    if (this.archive()) this.go(this.folder());
    else {
      this.shell.open(new Page(this, 'start', 'Start', Start, { u: this }));
      this.status.set('Drop a folder or an archive anywhere');
      void this.look();
    }
  }
  override async look(): Promise<void> {
    const found: { place: Place; size: number; mtime: number }[] = [];
    for (let f = 0; f < this.link.folders().length; f++) for (const e of (await this.shell.try(() => this.link.list(f, ''))) ?? []) if (!e.folder && e.path.endsWith('.vcol')) found.push({ place: { folder: f, path: e.path }, size: e.size, mtime: e.mtime });
    found.sort((a, b) => b.mtime - a.mtime);
    const are = await Promise.all(found.slice(0, 60).map((x) => this.link.use<boolean>('archive', x.place, { do: 'is' }).catch(() => false)));
    this.known.set(found.filter((_, k) => are[k]));
    this.titles.set(await titlesOf(this.link, this.known().slice(0, 6).map((k) => k.place), 'archive'));
  }
  async choose(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'Open an archive', end: '.vcol' });
    if (p) await this.injector.get(Computer).open(this, p); // what is something else, or damaged, is shown as what it is
  }
  async openFile(at: Place, strange = false): Promise<boolean> {
    if (!at.path.endsWith('.vcol') || !(await this.link.use<boolean>('archive', at, { do: 'is' }))) return false;
    if (this.archive() && !(await this.shut())) return true;
    this.shell.hush();
    const a = new Archive(this.link, at);
    a.boxed.set(strange || (await this.foreign(at)));
    try {
      await a.load();
    } catch (e) {
      // without the program for closed rooms nothing of a stranger is read
      if (a.boxed() && e instanceof VcolError) throw new VcolError(e.code, `${nameOf(at.path)} came from outside and can only be opened in a closed room: ${e.message}`);
      throw e;
    }
    const notes = await this.described(a);
    this.change.set(false);
    this.folder.set('');
    this.picked.set([]);
    this.notes.set(notes);
    this.archive.set(a);
    this.place.set(at);
    const start = this.shell.pages().find((p) => p.use === this && p.key === 'start');
    this.go('');
    if (start) void this.shell.close(start, true);
    this.status.set(this.packed(a));
    if (!a.boxed()) this.older.set(new VersionsPlace(this, 'archive', at));
    const first = this.item(textOf(notes?.find('archive', 'archive'), 'first'));
    if (first) await this.show(first);
    return true;
  }
  private async described(a: Archive): Promise<Notes | null> {
    if (a.boxed() || this.injector.get(Drops).of(a.place)) return null;
    const n = new Notes(this.shell, this.link, a.place, 'archive');
    await n.load();
    return n;
  }
  /** Sent by a browser or over the network: the service remembers that beside the file. */
  private async foreign(at: Place): Promise<boolean> {
    return (await this.link.use<{ foreign?: boolean }>('file', at, { do: 'from' }).catch(() => null))?.foreign === true;
  }
  async trust(): Promise<void> {
    const a = this.archive();
    if (!a || (await ask(this.shell, `Do you trust who sent ${a.name}?`, ['Then it is opened as your own files are: it can be changed, and unpacked with the programs that are in it.'], [['No', true], ['Yes, I trust the sender']])) !== 1) return;
    a.boxed.set(false);
    this.notes.set(await this.described(a));
    await this.again();
    this.older.set(new VersionsPlace(this, 'archive', a.place));
  }
  async shut(): Promise<boolean> {
    if (!(await this.shell.closeAll(this))) return false;
    this.archive.set(null);
    this.place.set(null);
    this.older.set(null);
    this.notes.set(null);
    this.change.set(false);
    return true;
  }
  private readonly packed = (a: Archive): string => `${plural(a.total().files, 'file')} packed in ${size(a.info()!.size)}`;
  async again(): Promise<void> {
    const a = this.archive();
    if (!a) return;
    await Promise.all([this.shell.try(() => a.load()), this.notes()?.load()]);
    if (!a.folders().has(this.folder())) this.folder.set('');
    this.picked.set([]);
    if (/ packed in /.test(this.status())) this.status.set(this.packed(a));
  }

  // ---- pages
  private page(key: string, title: string, view: Page['view'], more: Readonly<Record<string, unknown>> = {}): void {
    this.shell.open(new Page(this, key, title, view, { u: this, ...more }));
  }
  viewOf(folder: string): Note | undefined {
    return this.notes()?.find('view', folder || '/');
  }
  look1(tiles: boolean): void {
    this.tiles.set(tiles);
    if (!this.viewOf(this.folder())) this.pictured = tiles;
  }
  go(folder: string): void {
    const as = textOf(this.viewOf(folder), 'as');
    this.tiles.set(as ? as === 'pictures' : this.pictured);
    this.folder.set(folder);
    this.picked.set([]);
    this.unfolded.update((s) => {
      const n = new Set(s);
      for (let p = aboveOf(folder); p; p = aboveOf(p)) n.add(p);
      return n;
    });
    this.page('contents', 'Contents', Contents);
  }
  private fold(path: string): void {
    this.unfolded.update((s) => {
      const n = new Set(s);
      if (!n.delete(path)) n.add(path);
      return n;
    });
  }
  override searchedAs() {
    return this.archive() ? (2 as const) : null;
  }
  override async showHit(h: PatternHit): Promise<void> {
    const i = this.item(h.path ?? '');
    if (!i) return;
    await this.show(i, h.line ? 'text' : undefined);
    const v = this.shell.now()?.inputs['v'];
    if (v instanceof Viewed && h.line) TxtModel.of(v).goto.set(h.line);
  }
  search(what: 'names' | 'inside' | 'twice' = 'names'): void {
    if (!this.archive()) return;
    this.wanted.set(what);
    this.page('search', 'Search', Search);
  }
  searchAgain(q: NoteText): void {
    this.wantedSearch.set({ ...q });
    this.search(q['in'] === 'inside' ? 'inside' : 'names');
  }
  private keptMenu(s: Note): readonly MenuItem[] {
    const w = this.change();
    const why = 'Switch to "Change" at the top right first';
    return [
      { label: 'Search again', icon: 'search', run: () => this.searchAgain(s.text) },
      { label: 'Rename ..', icon: 'input', run: w ? () => this.notes()!.rename(s) : null, why },
      { label: 'Delete', icon: 'trash', line: true, run: w ? () => this.notes()!.drop(s) : null, why },
    ];
  }
  describe(i: Item): void {
    void this.shell.window(NoteWindow, { notes: this.notes(), kind: 'entry', key: i.path, called: i.name, seen: this.notes()!.find('entry', i.path) });
  }
  readonly wanted = signal<'names' | 'inside' | 'twice'>('names');
  care(): void {
    this.page('care', 'Room and care', Care);
  }
  earlier(): void {
    const o = this.older();
    if (o) openVersions(this, o, 'Earlier packings');
  }
  pack(from?: Place): void {
    this.shell.open(new Page(this, `new:${Date.now()}`, 'New archive', NewArchive, { u: this, from: from ?? null }));
  }
  unpack(items: readonly Item[] = this.shell.now()?.key === 'contents' ? this.picked() : []): void {
    this.shell.open(new Page(this, `unpack:${Date.now()}`, 'Unpack', Unpack, { u: this, items }));
  }
  override readonly own = (name: string): boolean => ['packed', 'vcol'].includes(kindOf(name));
  override handles(of: readonly Picked[]): readonly Handle[] {
    const a = this.archive();
    const t = this.takes();
    const from = of[0]?.at;
    return [
      ...(of.length === 1 && of[0]!.folder ? [{ word: 'Pack into an archive ..', icon: 'pack' as const, run: () => this.pack(from!) }] : []),
      // folders, too, once the service can look at them before
      ...(a && from && this.change() && this.copying.can()
        ? [{ word: `Copy into ${a.name} ..`, icon: 'pack' as const, run: () => this.copyIn({ folder: from.folder, path: aboveOf(from.path) }, of.map((x) => nameOf(x.at.path))) }]
        : t && of.length && of.every((x) => x.file) ? [{ word: t.word, icon: 'pack' as const, run: () => t.run(of.map((x) => x.at)) }] : []),
    ];
  }
  /** Ctrl+V in the archive. */
  async put(): Promise<void> {
    const h = this.copying.held();
    const a = this.archive();
    if (!h || !a) return;
    if (h.out) return this.shell.say('Both are files of Vcol: copying needs a folder of this computer on one side');
    if (a.boxed()) return this.shell.say('It came from outside. Nothing can be put into it until you say that you trust the sender');
    if (!this.change()) {
      if (this.link.drives?.looks(a.place)) {
        if ((await this.shell.try(() => this.link.drives!.ask(a.place))) !== true) return;
      } else if ((await ask(this.shell, `Change ${a.name}?`, ['So far it is open in "Look". After this, what you copy into it is in the archive at once.'], [['Cancel'], ['Change', true]])) !== 1) return;
      this.change.set(true);
    }
    if (await this.copying.start(this.id, { ...h, to: a.place, inside: this.folder(), called: this.folder() || a.name })) await this.again();
  }
  private async copyIn(from: Place, names: readonly string[]): Promise<void> {
    const a = this.archive()!;
    if (await this.copying.start(this.id, { from, names, to: a.place, inside: this.folder(), called: this.folder() || a.name })) await this.again();
  }
  override takes() {
    const a = this.archive();
    return a && this.change() ? { word: `Put into ${a.name} ..`, run: (files: readonly Place[]) => this.putIn(files) } : null;
  }
  async putIn(files?: readonly Place[], as?: string): Promise<void> {
    if (!this.change()) return this.shell.say('The archive is open in "Look". Switch to "Change" at the top right first');
    const all = files ?? (await chooseFiles(this.shell, { title: `Put files into ${this.folder() || this.archive()!.name}`, many: true, button: 'Choose' }));
    if (all.length) this.shell.open(new Page(this, `put:${Date.now()}`, 'Put files in', PutIn, { u: this, files: all, folder: this.folder(), as: as ?? '' }));
  }
  private keeper(): Keeper {
    const a = this.archive()!;
    return {
      app: 'archive',
      holds: a.name,
      saves: `Saving puts it back into ${a.name}`,
      keeps: ['The packing of before stays only if you kept it', 'In the archive the whole file is put in anew, not single bytes.'],
      why: () => (a.boxed() ? 'It came from outside: only looking' : this.change() ? null : 'The archive is open in "Look". Switch to "Change" at the top right to write'),
      up: (k) => this.go(this.shell.now() ? (this.shell.now()!.inputs['v'] as Viewed).inside.split('/').slice(0, k).join('/') : ''),
      takeOut: (v) => this.unpack([this.item(v.inside)!]),
      beside: (v, way) => {
        const all = this.pictures(aboveOf(v.inside));
        const next = all[(all.findIndex((i) => i.path === v.inside) + way + all.length) % all.length];
        const old = this.shell.now();
        if (next) void this.show(next).then(() => old && this.shell.close(old));
      },
      which: (v) => {
        const all = this.pictures(aboveOf(v.inside));
        return `${all.findIndex((i) => i.path === v.inside) + 1} of ${all.length}`;
      },
      saved: () => void this.again(),
    };
  }
  private pictures(folder: string): readonly Item[] {
    return (this.archive()?.folders().get(folder) ?? []).filter((i) => !i.folder && kindOf(i.name) === 'picture');
  }
  item(path: string): Item | undefined {
    return this.archive()?.folders().get(aboveOf(path))?.find((i) => i.path === path);
  }
  async show(i: Item, want?: Way): Promise<void> {
    const a = this.archive()!;
    if (i.folder) return this.go(i.path);
    if (a.boxed() && kindOf(i.name) !== 'text') this.shell.say('It came from outside. It is shown as bytes and text only');
    this.looked.update((l) => [i.path, ...l.filter((x) => x !== i.path)].slice(0, 30));
    openViewed(this.shell, this, new Viewed(this.link, this.shell, a.place, i.path, [a.name, ...i.path.split('/')], this.keeper(), i.size, i.mtime), want ?? (a.boxed() ? 'hex' : undefined));
  }
  private lookedMenu(): void {
    const all = this.looked().map((p) => this.item(p)).filter((i) => i !== undefined);
    if (!all.length) return this.shell.say('Nothing was looked at since the archive is open');
    this.shell.menu({ clientX: 232, clientY: 300 }, all.map((i) => ({ label: i.name, note: aboveOf(i.path), icon: 'text' as const, run: () => this.show(i) })));
  }

  // ---- changing
  menuOf(items: readonly Item[]): readonly MenuItem[] {
    const one = items.length === 1 ? items[0]! : null;
    const file = one && !one.folder ? one : null;
    const w = this.change();
    const why = 'Switch to "Change" at the top right first';
    return [
      { label: 'Open', note: 'Enter', icon: one?.folder ? 'folder' : 'doc', run: one ? () => this.show(one) : null },
      ...(file ? [{ label: 'Open as text', icon: 'text' as const, run: () => this.show(file, 'text') }, { label: 'Open as bytes', icon: 'hex' as const, run: () => this.show(file, 'hex') }, { label: 'In earlier packings ..', icon: 'clock' as const, run: this.older()?.count() ? () => this.earlier() : null, why: 'No earlier packing is kept' }] : []),
      { label: 'Unpack ..', icon: 'unpack', run: () => this.unpack(items) },
      { label: 'Edit and put back', icon: 'edit', line: true, run: w && file ? async () => { await this.show(file); (this.shell.now()?.inputs['v'] as Viewed | undefined)?.change.set(true); } : null, why },
      { label: 'Replace with ..', icon: 'pack', run: w && file ? () => this.replace(file) : null, why },
      { label: 'Rename', note: 'F2', icon: 'input', run: w && one ? () => this.rename(one) : null, why },
      { label: 'Move to ..', icon: 'folderin', run: w ? () => this.move(items) : null, why },
      ...(one && this.notes()?.ready() ? [{ label: 'Description ..', icon: 'label' as const, run: w ? () => this.describe(one) : null, why }] : []),
      { label: 'Search in it', icon: 'search', line: true, run: () => this.search('inside') },
      { label: 'Take out for good ..', note: 'Del', icon: 'trash', care: true, line: true, run: w ? () => this.takeOut(items) : null, why },
    ];
  }
  private async does(q: { readonly do: string } & Readonly<Record<string, unknown>>, said: string, word = `Writing into ${this.archive()!.name}`): Promise<void> {
    if ((await this.shell.try(() => this.copying.during(word, () => this.archive()!.ask(q)))) === undefined) return;
    this.status.set(said);
    await this.again();
  }
  async rename(i: Item): Promise<void> {
    const name = await askText(this.shell, { title: `Rename ${i.name}`, word: 'New name', value: i.name, button: 'Rename' });
    if (!name || name === i.name) return;
    if (name.includes('/')) return this.shell.say('A name has no "/"');
    await this.does({ do: 'move', from: i.path, to: under(aboveOf(i.path), name) }, `${i.name} is ${name} now`);
  }
  async move(items: readonly Item[]): Promise<void> {
    const to = await askText(this.shell, { title: `Move ${items.length === 1 ? items[0]!.name : plural(items.length, 'file')}`, word: 'Into the folder', value: this.folder(), note: 'A folder of this archive, such as notes/old. Empty: the first one.', button: 'Move' });
    if (to === undefined) return;
    const folder = to.replace(/^\/+|\/+$/g, '');
    for (const i of items) if ((await this.shell.try(() => this.archive()!.ask({ do: 'move', from: i.path, to: under(folder, i.name) }))) === undefined) break;
    await this.again();
  }
  async newFolder(): Promise<void> {
    const name = await askText(this.shell, { title: 'New folder', word: 'Name', note: `In ${this.folder() || this.archive()!.name}`, button: 'Make it' });
    if (name) await this.does({ do: 'put', name: under(this.folder(), name), kind: 'folder', text: '', only_if: 0 }, `${name} is there`);
  }
  private async replace(i: Item): Promise<void> {
    const p = await chooseFile(this.shell, { title: `Replace ${i.name} with`, button: 'Choose' });
    if (p) await this.putIn([p], i.name);
  }
  async takeOut(items: readonly Item[]): Promise<void> {
    if (!items.length) return;
    this.status.set('This cannot be undone');
    const a = this.archive()!;
    const again = items.flatMap((i) => (i.entry && !i.folder ? a.same(i.entry).slice(0, 1).map((x) => `The bytes of ${i.name} stay in ${x.path}.`) : []));
    const k = await ask(this.shell, `Take ${items.length === 1 ? items[0]!.name : plural(items.length, 'file')} out of the archive?`, [items.slice(0, 8).map((i) => `${i.name}  ${i.folder ? plural(i.files, 'file') + ', ' : ''}${size(i.size)}`).join('\n') + (items.length > 8 ? `\nand ${items.length - 8} more` : ''), 'Their bytes leave the file. There is no undo and no waste bin in an archive.\nEarlier packings, copies and backups still have them.', ...again.slice(0, 3)], [['Keep them'], ['Take out for good', true]]);
    if (k === 1) await this.does({ do: 'remove', names: items.map((i) => i.path) }, `${items.length === 1 ? items[0]!.name : plural(items.length, 'file')} left the archive`, `Taking ${items.length === 1 ? items[0]!.name : plural(items.length, 'file')} out`);
  }
  async test(): Promise<void> {
    const a = this.archive()!;
    const began = Date.now();
    this.status.set('Testing ..');
    const r = await this.shell.try(() => this.shell.job(this.id, `Test ${a.name}`, (stop, on) => a.ask<Report>({ do: 'test' }, { stop, on: (p) => on(p.done, p.total) })));
    if (!r) return;
    a.tested.set({ at: Date.now(), took: Date.now() - began, report: r });
    this.status.set(r.notes.length ? `Test: ${plural(r.notes.length, 'file')} ${r.notes.length === 1 ? 'is' : 'are'} damaged` : 'Tested today: complete');
    if (r.notes.length) this.care();
  }

  override menu(): readonly MenuItem[] {
    const a = this.archive();
    return [
      { label: 'Open an archive ..', note: 'Ctrl O', icon: 'open', run: () => this.choose() },
      { label: 'Open one from somebody else ..', icon: 'lock', run: async () => { const p = await chooseFile(this.shell, { title: 'Open in a closed room', end: '.vcol' }); if (p) await this.openFile(p, true); } },
      { label: 'Pack a folder ..', icon: 'pack', run: () => this.pack() },
      { label: 'Unpack ..', icon: 'unpack', run: a ? () => this.unpack([]) : null },
      { label: 'Read it again', note: 'F5', icon: 'refresh', line: true, run: a ? () => this.again() : null },
      { label: 'Test', icon: 'check', run: a ? () => this.test() : null },
      { label: 'Close the archive', line: true, run: a ? async () => { if (await this.shut()) this.home(); } : null },
    ];
  }
  override files(): readonly MenuItem[] {
    return this.known().slice(0, 12).map((k) => ({ label: nameOf(k.place.path), note: size(k.size), icon: 'pack' as const, run: () => this.openFile(k.place) }));
  }
  override find(text: string): readonly Found[] {
    const t = text.toLowerCase();
    const out: Found[] = [];
    for (const e of this.archive()?.entries() ?? []) {
      const title = textOf(this.notes()?.find('entry', e.path), 'title');
      if (!nameOf(e.path).toLowerCase().includes(t) && !title.toLowerCase().includes(t)) continue;
      out.push({ icon: e.kind === 'folder' ? 'folder' : 'doc', name: title ? `${nameOf(e.path)}: ${title}` : nameOf(e.path), where: aboveOf(e.path), run: () => (e.kind === 'folder' ? this.go(e.path) : void this.show(this.item(e.path)!)) });
      if (out.length === 40) break;
    }
    return out;
  }
  override key(e: KeyboardEvent): boolean {
    const ctrl = e.ctrlKey || e.metaKey;
    if (ctrl && e.key === 'o') void this.choose();
    else if (e.key === 'F5' && this.archive()) void this.again();
    else if (ctrl && !e.shiftKey && !e.altKey && e.key.toLowerCase() === 'c' && this.copying.can() && this.shell.now()?.key === 'contents' && !this.archive()?.boxed() && this.picked().length && onList(e)) this.copying.hold({ from: this.archive()!.place, out: true, names: this.picked().map((i) => i.path), ...(this.picked().every((i) => !i.folder) ? { files: this.picked().length } : {}) });
    else if (ctrl && !e.shiftKey && !e.altKey && e.key.toLowerCase() === 'v' && this.shell.now()?.key === 'contents' && this.copying.held() && onList(e)) void this.put();
    else if (ctrl && e.shiftKey && e.key.toLowerCase() === 'f' && this.archive()) this.search('inside');
    else return false;
    return true;
  }
}
