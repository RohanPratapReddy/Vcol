import { Injector, computed, signal } from '@angular/core';
import { count, plural, size } from '../../packages/common/data';
import { Shell } from '../../packages/common/frame/shell';
import { Computer } from '../../packages/common/pc/computer';
import { Found, LeftGroup, Page, Side, Tool, Use } from '../../packages/common/frame/use';
import { chooseFile } from '../../packages/common/ui/files';
import type { IconName } from '../../packages/common/ui/icons';
import type { MenuItem } from '../../packages/common/ui/menu';
import { briefOf } from '../../packages/common/ver/any';
import type { Brief, Sort } from '../../packages/common/ver/family';
import { VersionsPlace, sheetOf } from '../../packages/common/ver/place';
import { Viewed } from '../../packages/common/view/viewed';
import { commandOf, sidesOf } from '../../packages/common/view/view-page';
import { Link, Place, nameOf } from '../../packages/common/wire/link';
import { openGit } from './git/open';
import { Inside, InsideSide } from './pages/inside';
import { Overview } from './pages/overview';

export interface Known extends Brief {
  readonly place: Place;
  readonly name: string;
}
export const SORTS: readonly (readonly [Sort, string, string, IconName])[] = [['dataset', 'Datasets', 'dataset', 'tab'], ['database', 'Databases', 'database', 'db'], ['archive', 'Archives', 'archive', 'box'], ['fs', 'File systems', 'file system', 'drive'], ['file', 'Other files', 'file', 'doc']];
const keyOf = (p: Place): string => `${p.folder}:${p.path}`;

/** The versions of everything: datasets, databases, archives, file systems. */
export class VersionUse extends Use {
  readonly id = 'versions';
  readonly word = 'Versions';
  readonly icon = 'clock' as const;
  readonly link: Link;
  readonly shell: Shell;
  readonly known = signal<readonly Known[]>([]);
  readonly looking = signal(false);
  private readonly open = signal<ReadonlyMap<string, VersionsPlace>>(new Map());
  /** The file whose versions are looked at. */
  readonly one = computed<VersionsPlace | null>(() => {
    const f = this.shell.now()?.inputs['f'];
    if (f instanceof VersionsPlace) return f;
    const p = this.place();
    return p ? (this.open().get(keyOf(p)) ?? null) : null;
  });

  constructor(injector: Injector) {
    super(injector);
    this.link = injector.get(Link);
    this.shell = injector.get(Shell);
  }
  override readonly panes = signal(['What has versions']);
  override readonly title = computed(() => this.one()?.name ?? 'Versions');
  override readonly foot = computed(() => {
    const f = this.one();
    return f ? `${plural(f.count(), 'version')} of ${f.name}` : `${plural(this.known().length, 'thing')} with versions`;
  });
  override readonly count = computed(() => plural(this.one()?.count() ?? this.known().reduce((a, k) => a + k.versions, 0), 'version'));
  override readonly chosen = computed(() => {
    const p = this.shell.now();
    if (p?.key === 'all') return 'all';
    const sheet: string = p?.key.startsWith('ver:') ? sheetOf(p) : '';
    if (['trials', 'good', 'room'].includes(sheet)) return `ver:${sheet}`;
    const f = this.one();
    return f ? `f:${keyOf(f.place)}` : '';
  });
  override readonly left = computed<readonly LeftGroup[]>(() => [
    ...SORTS.map(([sort, title, , icon]) => ({ title, rows: this.known().filter((k) => k.sort === sort).map((k) => ({ key: `f:${keyOf(k.place)}`, icon, name: k.name, right: count(k.versions), run: () => this.show(k.place, k.sort) })) })).filter((g) => g.rows.length),
    { title: 'For all of them', rows: [{ key: 'all', icon: 'home', name: 'Overview', right: String(this.known().length || ''), run: () => this.home() }, ...(this.one()?.rowsLeft() ?? [])] },
  ]);
  override readonly tools = computed<readonly (Tool | '|')[]>(() => {
    const f = this.one();
    const h = !!f?.has();
    const p = f?.page();
    const c = f?.chosen();
    return [
      { icon: 'open', word: 'Open', run: () => this.choose() }, '|',
      { icon: 'keepit', word: 'Keep now', on: p === 'keep', run: f ? () => f.keepNow() : null },
      { icon: 'undo', word: 'Bring all of it back', run: f && c ? () => f.bring(c) : null }, '|',
      { icon: 'comp', word: 'Compare', on: p === 'compare', run: f && h && f.newest() ? () => f.compareWith(c?.version ?? f.newest()!.version) : null },
      { icon: 'search', word: 'All versions', on: p === 'list', run: f ? () => f.all() : null },
      { icon: 'trial', word: 'Trial copies', on: p === 'trials', run: f && h && !f.files ? () => f.show('trials', 'Trial copies') : null }, '|',
      { icon: 'label', word: 'Kept for good', on: p === 'good', run: f && h ? () => f.show('good', 'Kept for good') : null },
      { icon: 'check', word: 'Room and checks', on: p === 'room', run: f && h ? () => f.show('room', 'Room and checks') : null },
      { icon: 'care', word: 'Clean', on: p === 'clean', run: f && h ? () => f.show('clean', 'Clean') : null },
    ];
  });
  override readonly side = computed<readonly Side[]>(() => {
    const p = this.shell.now();
    const v = p?.inputs['v'];
    if (v instanceof Viewed) return sidesOf(v);
    if (p?.view === Inside) return [{ title: 'What would come back', view: InsideSide, inputs: { u: this, page: p } }];
    return this.one()?.sides(p) ?? [];
  });
  override readonly command = computed(() => {
    const p = this.shell.now();
    const v = p?.inputs['v'];
    if (v instanceof Viewed) return commandOf(v);
    if (p?.view === Inside) return `vcol log ${nameOf((p.inputs['at'] as Place).path)}`;
    return this.one()?.command(p) ?? '';
  });

  home(): void {
    this.shell.open(new Page(this, 'all', 'Versions', Overview, { u: this }));
    this.alone('all');
    this.place.set(null);
    void this.look();
  }
  override async look(): Promise<void> {
    if (this.looking()) return;
    this.looking.set(true);
    const found: Place[] = [];
    // the service has looked into all folders already: then files of every kind, and of folders below, are there, too
    const all = await this.link.use<{ files: readonly (Place & { readonly versions: number; readonly what: string })[] }>('places', { folder: 0, path: '' }, { do: 'files' }).then((r) => r.files, () => null);
    if (all) for (const f of all) if (f.versions || (f.what === 'other' && f.path.endsWith('.vcol'))) found.push({ folder: f.folder, path: f.path });
    if (!all) for (let f = 0; f < this.link.folders().length; f++) for (const e of (await this.shell.try(() => this.link.list(f, ''))) ?? []) if (!e.folder && e.path.endsWith('.vcol')) found.push({ folder: f, path: e.path });
    // and what the service remembers: files in other folders, and those that are gone
    const more = await this.link.use<{ files: readonly (Place & { readonly away?: boolean })[] }>('versions', { folder: 0, path: '' }, { do: 'known' }).then((r) => r.files, () => []);
    const there = new Set(found.map(keyOf));
    for (const f of more) if (!f.away && !there.has(keyOf(f))) found.push({ folder: f.folder, path: f.path });
    const out: Known[] = [];
    // a few at once: each is a file that has to be opened
    for (let k = 0; k < found.length; k += 8) for (const b of await Promise.all(found.slice(k, k + 8).map((place) => this.brief(place).then((x) => (x?.versions ? { ...x, place, name: nameOf(place.path) } : null))))) if (b) out.push(b);
    this.known.set(out);
    this.looking.set(false);
    const open = out.filter((k) => k.changes).length;
    if (this.shell.now()?.key === 'all') this.status.set(`${plural(out.length, 'thing')} ${out.length === 1 ? 'has' : 'have'} versions, ${open} ${open === 1 ? 'has' : 'have'} changes that are not kept`);
  }
  private brief(at: Place): Promise<Brief | null> {
    return this.link.use<Brief>('versions', at, { do: 'brief' }).catch(() => null);
  }
  show(at: Place, sort: Sort): VersionsPlace {
    if (!this.open().has(keyOf(at))) this.shell.hush();
    let f = this.open().get(keyOf(at));
    if (!f) {
      f = new VersionsPlace(this, sort, at);
      this.open.update((m) => new Map(m).set(keyOf(at), f!));
    } else void f.again();
    this.place.set(at);
    f.all();
    this.alone(this.shell.now()?.key ?? '');
    return f;
  }
  /** One list is open at a time: that of all files, or that of one. */
  private alone(key: string): void {
    for (const p of this.shell.pages()) if (p.use === this && p.key !== key && (p.key === 'all' || p.key.startsWith('ver:list:'))) void this.shell.close(p, true);
  }
  async choose(title = 'Open'): Promise<void> {
    const p = await chooseFile(this.shell, { title });
    if (p?.path.endsWith('.vcol')) await this.injector.get(Computer).open(this, p);
    else if (p) await this.shell.try(() => this.take(p));
  }
  override searchedAs() {
    const s = this.one()?.sort;
    return s === 'archive' ? 2 : s === 'fs' ? 3 : s ? 4 : null;
  }
  override readonly own = (name: string): boolean => name.endsWith('.vcol');
  async openFile(at: Place): Promise<boolean> {
    if (!at.path.endsWith('.vcol')) return false;
    try {
      await this.take(at);
    } catch (e) {
      // damaged or cut off: it is shown with what is wrong with it
      if ((await this.link.use<{ what: string }>('places', at, { do: 'what' }).catch(() => null))?.what === 'other') return false;
      throw e;
    }
    return true;
  }
  /** The versions of any file, also of one that Vcol did not make. */
  async take(at: Place): Promise<VersionsPlace> {
    return this.show({ folder: at.folder, path: at.path }, (await briefOf(this.link, at)).sort);
  }
  inside(at: Place): void {
    this.shell.open(new Page(this, `inside:${keyOf(at)}`, 'Older states', Inside, { u: this, at }));
  }
  override menu(): readonly MenuItem[] {
    const f = this.one();
    return [
      { label: 'Open ..', note: 'Ctrl+O', icon: 'folder', run: () => this.choose() },
      { label: 'Save as ..', icon: 'unpack', run: f?.newest() ? () => f.export(f.chosen() ?? f.newest()!) : null },
      { label: 'Overview of all versions', icon: 'home', line: true, run: () => this.home() },
      { label: 'Room and checks', icon: 'care', run: f?.has() ? () => f.show('room', 'Room and checks') : null },
      { label: 'Older states inside the file', icon: 'clock', run: f && !f.files ? () => this.inside(f.place) : null, why: 'Only files with tables have them' },
      { label: 'Git: code in this file ..', note: 'new window', icon: 'code', line: true, run: f?.sort === 'fs' && f.place.folder < this.link.folders().length ? () => openGit(this, f.place) : null, why: f?.sort === 'fs' ? 'A file from this computer is only open in this window. Save it to a folder of the service first' : 'For source code that lies in a file system' },
      { label: 'Close', note: 'Ctrl+W', icon: 'cross', line: true, run: f ? () => this.shut(f) : null },
    ];
  }
  private async shut(f: VersionsPlace): Promise<void> {
    for (const p of this.shell.pages().filter((x) => x.use === this && (x.inputs['f'] === f || x.inputs['at'] === f.place))) if (!(await this.shell.close(p))) return;
    this.open.update((m) => {
      const n = new Map(m);
      n.delete(keyOf(f.place));
      return n;
    });
    this.home();
  }
  override files(): readonly MenuItem[] {
    return this.known().map((k) => ({ label: k.name, note: plural(k.versions, 'version'), icon: SORTS.find((s) => s[0] === k.sort)![3], run: () => this.show(k.place, k.sort) }));
  }
  override find(text: string): readonly Found[] {
    const t = text.toLowerCase();
    const f = this.one();
    return [
      ...this.known().filter((k) => k.name.toLowerCase().includes(t)).map((k): Found => ({ icon: SORTS.find((s) => s[0] === k.sort)![3], name: k.name, where: plural(k.versions, 'version'), run: () => this.show(k.place, k.sort) })),
      ...(f?.list() ?? []).filter((v) => v.note.toLowerCase().includes(t)).slice(0, 20).map((v): Found => ({ icon: 'clock', name: f!.called(v.version), where: size(v.file_bytes), run: () => (f!.chosen.set(v), f!.all()) })),
    ];
  }
  override key(e: KeyboardEvent): boolean {
    const ctrl = e.ctrlKey || e.metaKey;
    if (ctrl && e.key === 'o') void this.choose();
    else if (e.key === 'F5') void (this.one()?.again() ?? this.look());
    else return false;
    return true;
  }
}
