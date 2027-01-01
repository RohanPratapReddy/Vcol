import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import type { Type } from '@angular/core';
import { ask, askText } from '../../packages/common/ui/ask';
import { chooseFiles } from '../../packages/common/ui/files';
import type { IconName } from '../../packages/common/ui/icons';
import type { MenuItem } from '../../packages/common/ui/menu';
import { copyText, kindOf } from '../../packages/common/data';
import { Shell } from '../../packages/common/frame/shell';
import type { Joined, Page, Use } from '../../packages/common/frame/use';
import { Place, aboveOf, nameOf } from '../../packages/common/wire/link';
import { FAR } from '../database/src/app/state/servers';
import type { ArchiveUse } from '../archive/archive';
import type { ExplorerUse } from '../files/explorer';
import type { DatasetUse } from '../dataset/spreadsheet';
import type { VersionUse } from '../versions/version';
import type { DatabaseUse } from './database/use';
import type { HomeUse } from './home';
import { Hub, Known, UseId } from './state';
import { Sessions } from './terminal/sessions';
import type { TerminalUse } from './terminal/use';

export const USES: readonly (readonly [UseId, string, IconName, string, string])[] = [
  ['database', 'Database', 'db', 'tables, queries, programs', 'tables, queries, programs'],
  ['dataset', 'Dataset', 'chart', 'sheets, pages, charts from a table', 'sheets, pages, charts'],
  ['versions', 'Versions', 'clock', 'keep any file as it is now', 'of every kind of file'],
  ['archive', 'Archive', 'box', 'pack a folder into one small file', 'folders in one small file'],
  ['explorer', 'Files', 'drive', 'folders with people and rights', 'people, rights, folders'],
  ['terminal', 'Terminal', 'term', 'every command of vcol', 'every command of vcol'],
];
export const signOf = (id: string): IconName => USES.find((u) => u[0] === id)?.[2] ?? ({ home: 'home', jobs: 'jobs', settings: 'gear' } as const)[id as 'home'] ?? 'doc';

/** What holds the uses together. */
@Injectable({ providedIn: 'root' })
export class Joint implements Joined {
  readonly shell = inject(Shell);
  readonly hub = inject(Hub);
  readonly sessions = inject(Sessions);
  /** Set once, when the window begins. */
  home!: HomeUse;
  database!: DatabaseUse;
  dataset!: DatasetUse;
  versions!: VersionUse;
  archive!: ArchiveUse;
  explorer!: ExplorerUse;
  term!: TerminalUse;
  work!: Use;
  settings!: Use;
  below!: Type<unknown>;
  ways!: Type<unknown>;

  readonly commands = computed(() => this.hub.settings().command);
  readonly where = computed(() => {
    const at = this.shell.use()?.place();
    return at && at.folder >= 1000 ? this.home.server(at.folder) : this.home.browser ? 'On a server' : 'This computer';
  });
  readonly beside = signal<{ readonly view: Type<unknown>; readonly inputs: Readonly<Record<string, unknown>> } | null>(null);
  /** What stands below the page. */
  readonly panel = signal<'terminal' | 'command'>('terminal');
  readonly finding = signal(false);

  constructor() {
    // where one has been is written down as one goes
    effect(() => {
      const u = this.shell.use();
      const p = this.shell.now();
      const at = u?.place();
      if (!u || !p || !at || p.use !== u || !USES.some((x) => x[0] === u.id)) return;
      const title = p.title();
      untracked(() => {
        const f = this.hub.of(at);
        this.hub.was({ use: u.id as UseId, at, what: f?.what ?? '', where: title === nameOf(at.path) ? '' : title });
      });
    });
    effect(() => {
      if (!this.shell.below()) untracked(() => this.panel.set('terminal'));
    });
    // what stands beside a page goes with it
    effect(() => {
      this.shell.now();
      untracked(() => this.beside.set(null));
    });
  }

  use(id: UseId): Use {
    return { database: this.database, dataset: this.dataset, versions: this.versions, archive: this.archive, explorer: this.explorer, terminal: this.term }[id];
  }
  sign(p: Page): IconName {
    return p.use === this.home && p.key.startsWith('folder:') ? 'folder' : p.use === this.home && (p.key.startsWith('about:') || p.key.startsWith('view:')) ? 'doc' : p.use === this.home && p.key === 'people' ? 'people' : p.use === this.home && p.key === 'check' ? 'check' : p.use === this.home && p.key.startsWith('server:') ? 'server' : signOf(p.use.id);
  }
  /** The use that a file of this kind opens in. */
  own(f: Pick<Known, 'what'> | undefined): UseId | null {
    const o = this.hub.settings().opens;
    return !f ? null : f.what === 'database' || f.what === 'dataset' || f.what === 'archive' || f.what === 'fs' ? o[f.what] : f.what === 'import' ? 'dataset' : null;
  }
  async openIn(id: UseId, at: Place): Promise<boolean> {
    if (id === 'terminal') {
      this.term.show(this.sessions.for(at));
      return true;
    }
    const u = this.use(id);
    // versions are for files of every kind, also for those that no use opens as its own
    const ok = (await this.shell.try(() => (u === this.versions ? this.versions.take(at).then(() => true) : u.openFile(at)))) ?? (u === this.versions);
    if (!ok) this.shell.say(`${nameOf(at.path)} cannot be opened as ${USES.find((x) => x[0] === id)![1]}`);
    return ok;
  }
  async open(at: Place): Promise<boolean> {
    let f = this.hub.of(at);
    if (!f) f = (await this.shell.try(() => this.hub.ask<Known>({ do: 'what' }, at))) ?? undefined;
    const id = this.own(f);
    if (f?.what === 'import' && at.folder < FAR) {
      await this.shell.other?.(at);
      return true;
    }
    if (id) return this.openIn(id, at);
    if (f?.what === 'other' && at.folder < FAR) await (kindOf(at.path) === 'packed' || kindOf(at.path) === 'database' ? this.shell.other?.(at) : this.home.view(at));
    else this.home.about(at);
    return true;
  }
  async choose(title = 'Open'): Promise<void> {
    for (const at of await chooseFiles(this.shell, { title, many: true, button: 'Open' })) await this.open(at);
  }

  // ---- what the frame asks for
  find(): void {
    this.finding.set(true);
  }
  jobs(): void {
    this.shell.choose(this.work);
  }
  plus(at: { readonly clientX: number; readonly clientY: number }): void {
    this.shell.menu(at, [
      { label: 'Open a file ..', icon: 'open', run: () => void this.choose() },
      ...USES.filter((u) => !this.hub.settings().hidden.includes(u[0])).map(([id, word, icon], k) => ({ label: word, icon, line: !k, run: () => (id === 'terminal' ? this.term.another() : this.shell.choose(this.use(id))) })),
    ]);
  }
  menu(): readonly MenuItem[] {
    return [
      ...(this.shell.use() === this.home ? [{ label: 'Open ..', note: 'Ctrl O', icon: 'open' as const, run: () => void this.choose() }] : []),
      { label: 'Keep several files together ..', icon: 'keepit', run: () => this.home.together() },
      { label: 'People and rights', icon: 'people', run: () => this.home.people() },
      { label: 'Is everything whole?', icon: 'check', run: () => this.home.checks() },
      { label: 'Show the command', icon: 'term', run: this.shell.use()?.command() ? () => this.show() : null, why: 'This page has no command' },
      { label: 'Settings', icon: 'gear', run: () => this.shell.choose(this.settings) },
    ];
  }
  type(command: string): void {
    const at = this.shell.use()?.place() ?? { folder: 0, path: '' };
    void this.typeAt(command, at);
  }
  async typeAt(command: string, at: Place): Promise<void> {
    const below = this.hub.settings().terminal === 'below';
    if (below) {
      this.panel.set('terminal');
      this.shell.below.set(true);
    }
    const s = await this.sessions.type(command, at);
    if (!below) this.term.show(s);
  }
  /** The command that does the same as this page. */
  show(): void {
    this.panel.set('command');
    this.shell.below.set(true);
  }
  copy(command: string): void {
    void copyText(command).then(() => this.shell.say('Copied'));
  }
  async short(command: string): Promise<void> {
    const name = await askText(this.shell, { title: 'Keep as a short name', word: 'Name', note: `Stands for: ${command}`, button: 'Keep it' });
    if (!name) return;
    this.hub.settings.update((s) => ({ ...s, short: [...s.short.filter((x) => x.name !== name), { name, command }] }));
    this.shell.say(`"${name}" is in the list of the terminal`);
  }

  // ---- from one use to another
  /** Files that belong into an archive or a file system: which one is asked. */
  private async into(what: 'archive' | 'fs', title: string): Promise<Place | null> {
    const all = this.hub.files().filter((f) => f.what === what && !f.closed);
    const words = all.slice(0, 5).map((f) => [f.path] as const);
    const k = await ask(this.shell, title, all.length ? ['Which one?'] : [`There is no ${what === 'archive' ? 'archive' : 'file system'} in your places yet.`], [...words, ['Another one ..'], ['Cancel', true]]);
    if (k < 0 || k === words.length + 1) return null;
    if (k < words.length) return all[k]!;
    return (await chooseFiles(this.shell, { title, button: 'Choose' }))[0] ?? null;
  }
  async intoArchive(files: readonly Place[], title = 'Put into an archive'): Promise<void> {
    const at = await this.into('archive', title);
    if (at) this.home.pack(at, files.map((f) => ({ at: f, use: this.own(this.hub.of(f)) ?? 'archive', what: nameOf(f.path), from: this.hub.of(f)?.what ?? 'file' })));
  }
  async intoFiles(files: readonly Place[]): Promise<void> {
    const at = await this.into('fs', 'Give it to people, with rights');
    if (!at || !(await this.openIn('explorer', at))) return;
    this.explorer.mode?.turn(true);
    await this.explorer.putIn(files);
  }
  async intoDatabase(from: Place): Promise<void> {
    const all = this.hub.files().filter((f) => f.what === 'database' && !same2(f, from));
    const k = await ask(this.shell, `Bring ${nameOf(from.path)} into a database`, all.length ? ['Which one?'] : ['There is no database in your places yet.'], [...all.slice(0, 6).map((f) => [f.path] as const), ['Cancel', true]]);
    const at = all.slice(0, 6)[k];
    if (at) await this.database.bring(at, from);
  }
  /** The file beside the one that is open. */
  async withVersions(at: Place): Promise<void> {
    await this.openIn('versions', at);
  }
  folderOf(at: Place): Place {
    return { folder: at.folder, path: aboveOf(at.path) };
  }
}
const same2 = (a: Place, b: Place): boolean => a.folder === b.folder && a.path === b.path;
