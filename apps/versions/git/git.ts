import { Injector, computed, signal } from '@angular/core';
import { plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Found, LeftGroup, LeftRow, Page, Side, Tool, Use } from '../../../packages/common/frame/use';
import { askText } from '../../../packages/common/ui/ask';
import type { MenuItem } from '../../../packages/common/ui/menu';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import { Code, Commit, Solved, Answered, short } from './model';
import { FOR_GIT } from './open';
import { Begin, GitOff, NewHistory, NewHistorySide } from './pages/begin';
import { Branches, BranchSide, CompareTwo, CompareSide, DeleteBranch, NewBranch } from './pages/branches';
import { Changes, ChangesSide, Faster, FasterSide } from './pages/changes';
import { CommitSide, Commits, OneCommit, OneCommitSide, TakeBack, TakeBackSide } from './pages/commits';
import { Files, FileSide, OneFile, OneFileSide, WriteFile } from './pages/files';
import { Merge, MergeSide } from './pages/merge';
import { Desks, DeskSide, FindCode, GiveTake, Room, RoomSide, Rules, RulesSide, Tags, TagSide } from './pages/more';
import { NewTalk, NewTalkSide, OneTalk, OneTalkSide, TalkSide, Talks } from './pages/talks';

export interface Program {
  /** Where it is, is not told to a page: only that it is there. */
  readonly found: string | boolean | null;
  readonly name: string;
  readonly on: boolean;
  readonly version?: string;
}

/** Code that lies in a file system, with its history. Git's own words are right here, and only here. */
export class GitUse extends Use {
  override readonly computer = false;
  readonly id = 'git';
  readonly word = 'Git';
  readonly icon = 'code' as const;
  readonly link: Link;
  readonly shell: Shell;
  readonly program = signal<Program | null>(null);
  /** Folders with a history, and all folders of the file system. */
  readonly codes = signal<readonly { readonly path: string; readonly main: string; readonly last: Commit | null; readonly open: number }[]>([]);
  readonly folders = signal<readonly string[]>([]);
  readonly code = signal<Code | null>(null);
  readonly picked = signal<Commit | null>(null);
  readonly user = signal('');
  readonly compareView = CompareTwo;

  constructor(injector: Injector) {
    super(injector);
    this.link = injector.get(Link);
    this.shell = injector.get(Shell);
    this.place.set(FOR_GIT);
  }
  get holds(): string {
    return nameOf(this.place()?.path ?? '');
  }
  override readonly panes = signal(['Code']);
  override readonly title = computed(() => `${this.code()?.name ?? nameOf(this.place()?.path ?? '')}, Git`);
  override readonly foot = computed(() => (this.place() ? `you are ${this.user()}, ${nameOf(this.place()!.path)}` : ''));
  override readonly count = computed(() => {
    const c = this.code();
    return c ? `${plural(c.files(), 'file')}, ${c.more() ? 'more than ' : ''}${plural(c.commits().length, 'commit')}` : plural(this.codes().length, 'folder with code', 'folders with code');
  });
  override readonly chosen = computed(() => {
    const p = this.shell.now();
    if (p?.key === 'desks') return `d:${this.code()?.desk() ?? ''}`;
    if (p?.key === 'branches') return `b:${this.code()?.branch() ?? ''}`;
    return p?.key.split(':')[0] ?? '';
  });
  override readonly left = computed<readonly LeftGroup[]>(() => {
    const c = this.code();
    if (!c) {
      const has = new Set(this.codes().map((x) => x.path));
      return [{ title: `Code in ${this.holds}`, rows: [...this.codes().map((x): LeftRow => ({ key: `c:${x.path}`, icon: 'code', name: x.path, run: () => this.openCode(x.path) })), ...this.folders().filter((f) => !has.has(f)).slice(0, 200).map((f): LeftRow => ({ key: `c:${f}`, icon: 'folder', name: f, run: () => this.newHistory(f) }))] }];
    }
    const i = c.info();
    return [
      {
        title: c.name,
        rows: [
          { key: 'files', icon: 'folder', name: 'Files', right: String(c.files()), run: () => this.files_() },
          { key: 'commits', icon: 'commit', name: 'Commits', right: String(c.commits().length), run: () => this.page('commits', 'Commits', Commits) },
          { key: 'changes', icon: 'edit', name: 'Changes', right: String(c.changed().length || ''), run: () => this.changes() },
          { key: 'talks', icon: 'talk', name: 'Proposals', right: String(c.open().length || ''), run: () => this.page('talks', 'Proposals', Talks) },
          { key: 'find', icon: 'search', name: 'Find in the code', run: () => this.page('find', 'Find', FindCode) },
        ],
      },
      { title: 'Branches', rows: (i?.branches ?? []).map((b) => ({ key: `b:${b.name}`, icon: 'branch', name: b.name, run: () => this.branches(b.name), menu: () => this.branchMenu(b.name) })) },
      { title: 'Tags', rows: (i?.tags ?? []).map((t) => ({ key: `t:${t.name}`, icon: 'label', name: t.name, run: () => this.page('tags', 'Tags', Tags) })) },
      { title: 'Work folders', rows: (i?.desks ?? []).map((d) => ({ key: `d:${d.path}`, icon: 'folderin', name: d.path, right: d.branch, run: () => (c.desk.set(d.path), this.page('desks', 'Work folders', Desks)) })) },
      { title: 'For all', rows: [{ key: 'rules', icon: 'check', name: 'Rules', run: () => this.page('rules', 'Rules', Rules) }, { key: 'room', icon: 'care', name: 'Room and care', run: () => this.page('room', 'Room and care', Room) }] },
    ];
  });
  override readonly tools = computed<readonly (Tool | '|')[]>(() => {
    const c = this.code();
    const k = this.shell.now()?.key.split(':')[0];
    const go = (f: () => unknown): (() => unknown) | null => (c ? f : null);
    return [
      { icon: 'open', word: 'Other code', run: () => this.other() }, '|',
      { icon: 'commit', word: 'Save as a commit', on: k === 'changes', run: go(() => this.changes()) },
      { icon: 'undo', word: 'Take a commit back', on: k === 'back', run: go(() => (this.picked() ? this.takeBack(this.picked()!.id) : this.page('commits', 'Commits', Commits))) }, '|',
      { icon: 'branch', word: 'Branches', on: k === 'branches', run: go(() => this.branches()) },
      { icon: 'merge', word: 'Merge', on: k === 'merge', run: go(() => this.merge(c!.branch(), c!.main())) },
      { icon: 'comp', word: 'Compare', on: k === 'compare', run: go(() => this.compare(c!.branch(), c!.main())) },
      { icon: 'label', word: 'Tags', on: k === 'tags', run: go(() => this.page('tags', 'Tags', Tags)) }, '|',
      { icon: 'search', word: 'Find in the code', on: k === 'find', run: go(() => this.page('find', 'Find', FindCode)) },
      { icon: 'folderin', word: 'Work folders', on: k === 'desks', run: go(() => this.page('desks', 'Work folders', Desks)) },
      { icon: 'unpack', word: 'Give out, take in', on: k === 'give', run: () => this.page('give', 'Give out, take in', GiveTake) },
    ];
  });
  override readonly side = computed<readonly Side[]>(() => {
    const p = this.shell.now();
    const c = this.code();
    if (!p) return [];
    const i = { u: this, c, page: p };
    const k = p.key.split(':')[0];
    if (k === 'new') return [{ title: 'Good to know', view: NewHistorySide }];
    if (!c) return [];
    switch (k) {
      case 'files': return [{ title: 'File', view: FileSide, inputs: i }];
      case 'file': return [{ title: 'Commit', view: OneFileSide, inputs: i }];
      case 'commits': return this.picked() ? [{ title: `Commit ${short(this.picked()!.id)}`, view: CommitSide, inputs: i }] : [];
      case 'commit': return [{ title: `Commit ${short(String(p.inputs['id']))}`, view: OneCommitSide, inputs: i }];
      case 'back': return [{ title: 'New commit', view: TakeBackSide, inputs: i }];
      case 'changes': return [{ title: 'New commit', view: ChangesSide, inputs: i }];
      case 'faster': return [{ title: 'What comes out', view: FasterSide, inputs: i }];
      case 'branches': return [{ title: c.branch(), view: BranchSide, inputs: i }];
      case 'compare': return [{ title: 'Different', view: CompareSide, inputs: i }];
      case 'merge': return [{ title: 'Merge', view: MergeSide, inputs: i }];
      case 'talks': return [{ title: 'Proposal', view: TalkSide, inputs: i }];
      case 'talk': return [{ title: 'Can it be merged?', view: OneTalkSide, inputs: i }];
      case 'propose': return [{ title: 'Who looks at it', view: NewTalkSide, inputs: i }];
      case 'tags': return [{ title: 'New tag', view: TagSide, inputs: i }];
      case 'rules': return [{ title: 'Who may do what', view: RulesSide, inputs: i }];
      case 'desks': return [{ title: c.desk(), view: DeskSide, inputs: i }];
      case 'room': return [{ title: 'Git', view: RoomSide, inputs: i }];
      default: return [];
    }
  });

  // ---- beginning
  home(): void {
    if (this.code()) return this.files_();
    if (!this.place()) return;
    this.shell.open(new Page(this, 'begin', 'Begin', Begin, { u: this }));
    if (!this.program()) void this.start();
  }
  private async start(): Promise<void> {
    this.user.set(this.link.me()?.name || (await this.link.use<{ user: { name: string } }>('fs', this.place()!, { do: 'facts' }).then((f) => f.user.name, () => '')));
    await this.lookProgram();
    if (this.program()?.on) await this.lookCodes();
    else await this.shell.window(GitOff, { u: this });
  }
  async lookProgram(): Promise<void> {
    const all = await this.shell.try(() => this.link.outside<readonly Program[]>('git', 'state'));
    this.program.set(all?.find((p) => /git/i.test(p.name)) ?? null);
    this.status.set(this.program()?.on ? '' : 'Git is off');
  }
  async lookCodes(): Promise<void> {
    const at = this.place()!;
    const all = (await this.shell.try(() => this.link.use<readonly { path: string; kind: string }[]>('fs', at, { do: 'walk', path: '/', most: 200_000, folders: true }))) ?? [];
    const has = all.filter((e) => e.kind === 'folder' && e.path.endsWith('/.vgit')).map((e) => e.path.slice(0, -6) || '/');
    this.folders.set(all.filter((e) => e.kind === 'folder' && !e.path.includes('/.vgit')).map((e) => e.path));
    const out = await Promise.all(has.map(async (path) => {
      const [i, l, t] = await Promise.all([this.link.git<{ main: string }>(at, { folder: path, do: 'info' }), this.link.git<readonly Commit[]>(at, { folder: path, do: 'log', most: 1 }), this.link.git<readonly unknown[]>(at, { folder: path, do: 'talks', most: 1000 })].map((p) => p.catch(() => null))) as [{ main: string } | null, readonly Commit[] | null, readonly unknown[] | null];
      return { path, main: i?.main ?? '', last: l?.[0] ?? null, open: t?.length ?? 0 };
    }));
    this.codes.set(out);
    if (!this.code()) this.status.set(`${plural(out.length, 'folder')} ${out.length === 1 ? 'has' : 'have'} a history`);
  }
  openFile(at: Place): Promise<boolean> {
    if (this.place()) return Promise.resolve(false);
    this.place.set(at);
    this.home();
    return Promise.resolve(true);
  }
  async openCode(folder: string): Promise<void> {
    if (!this.program()?.on) return void this.shell.window(GitOff, { u: this });
    const c = new Code(this.link, this.place()!, folder);
    if ((await this.shell.try(() => c.load().then(() => true))) === undefined || !(await this.shell.closeAll(this))) return;
    this.picked.set(null);
    this.code.set(c);
    this.files_();
  }
  async other(): Promise<void> {
    if (!(await this.shell.closeAll(this))) return;
    this.code.set(null);
    this.home();
    void this.lookCodes();
  }
  newHistory(folder: string): void {
    this.shell.open(new Page(this, `new:${folder}`, 'New history', NewHistory, { u: this, folder }));
  }
  async again(): Promise<void> {
    const c = this.code();
    if (c) await this.shell.try(() => c.load());
    else await this.lookCodes();
  }

  // ---- pages
  page(key: string, title: string, view: Page['view'], more: Readonly<Record<string, unknown>> = {}): Page {
    return this.shell.open(new Page(this, key, title, view, { u: this, c: this.code(), ...more }));
  }
  files_(at = ''): void {
    this.page(at ? `files:${at}` : 'files', at ? `Files of ${short(at)}` : 'Files', Files, { at });
  }
  file(path: string, at: string, blame = false): void {
    this.page(`file:${at}:${path}`, nameOf(path), OneFile, { path, at, blame });
  }
  write(path: string, branch: string): void {
    this.page(`write:${branch}:${path}`, nameOf(path), WriteFile, { path, branch });
  }
  commit(id: string): void {
    this.page(`commit:${id}`, short(id), OneCommit, { id });
  }
  takeBack(id: string): void {
    this.page(`back:${id}`, 'Take back', TakeBack, { id });
  }
  changes(): void {
    this.page('changes', 'Changes', Changes);
  }
  faster(): void {
    this.page('faster', 'Changes', Faster);
  }
  branches(name = this.code()!.branch()): void {
    this.code()!.branch.set(name);
    this.page('branches', 'Branches', Branches);
  }
  compare(from: string, into: string): void {
    this.page(`compare:${from}:${into}`, 'Compare', CompareTwo, { from, into });
  }
  merge(from: string, into: string, talk = 0): void {
    if (from === into) return this.shell.say(`Choose the branch that shall come into ${into} first`), this.branches();
    this.page(`merge:${from}:${into}`, 'Merge', Merge, { from, into, talk });
  }
  talk(number: number, look: 'said' | 'changes' = 'said'): void {
    this.page(`talk:${number}`, String(number), OneTalk, { number, look });
  }
  propose(from: string): void {
    this.page('propose', 'New', NewTalk, { from });
  }
  /** Conflicts go to the page that asks about them; everything else is done. */
  async done(r: Answered | undefined, what: string, then: { readonly from: string; readonly into: string; readonly again: (s: readonly Solved[]) => Promise<Answered> }): Promise<boolean> {
    if (!r) return false;
    if (r.conflicts?.length) {
      this.page(`merge:${then.from}:${then.into}`, 'Merge', Merge, { from: then.from, into: then.into, talk: 0, first: r.conflicts, again: then.again });
      return false;
    }
    await this.again();
    this.status.set(r.nothing ? 'Nothing was different' : what);
    return true;
  }
  branchMenu(name: string): readonly MenuItem[] {
    const c = this.code()!;
    const main = name === c.main();
    return [
      { label: 'Files', icon: 'folder', run: () => this.files_(name) },
      { label: 'New branch from here ..', icon: 'branch', run: () => this.newBranch(name) },
      { label: `Compare with ${c.main()}`, icon: 'comp', run: main ? null : () => this.compare(name, c.main()) },
      { label: 'Propose ..', icon: 'talk', run: main ? null : () => this.propose(name) },
      { label: `Bring ${c.main()} into it ..`, icon: 'merge', line: true, run: main ? null : () => this.merge(c.main(), name) },
      { label: 'Make it the main branch ..', icon: 'home', run: main ? null : () => this.does({ do: 'main', name }, `${name} is the main branch`) },
      { label: 'Rename ..', icon: 'input', run: () => this.renameBranch(name) },
      { label: 'Delete the branch ..', icon: 'trash', care: true, line: true, run: main ? null : () => this.deleteBranch(name) },
    ];
  }
  async newBranch(at: string): Promise<void> {
    const name = await this.shell.window<string>(NewBranch, { u: this, c: this.code(), at });
    if (!name) return;
    await this.again();
    this.branches(name);
  }
  async deleteBranch(name: string): Promise<void> {
    if (!(await this.shell.window<boolean>(DeleteBranch, { u: this, c: this.code(), name }))) return;
    await this.again();
    this.status.set(`${name} is gone`);
  }
  async renameBranch(name: string): Promise<void> {
    const to = await askText(this.shell, { title: `Rename ${name}`, value: name, button: 'Rename' });
    if (to && to !== name && (await this.does({ do: 'branch', name, to }, `${name} is ${to} now`))) this.code()!.branch.set(to);
  }
  async does(q: { readonly do: string } & Readonly<Record<string, unknown>>, said: string): Promise<boolean> {
    if ((await this.shell.try(() => this.code()!.ask(q).then(() => true))) === undefined) return false;
    await this.again();
    this.status.set(said);
    return true;
  }

  override menu(): readonly MenuItem[] {
    const c = this.code();
    return [
      { label: 'Other code ..', icon: 'open', run: () => this.other() },
      { label: 'Give out, take in ..', icon: 'unpack', run: () => this.page('give', 'Give out, take in', GiveTake) },
      { label: 'New branch ..', icon: 'branch', line: true, run: c ? () => this.newBranch(c.main()) : null },
      { label: 'New proposal ..', icon: 'talk', run: c ? () => this.propose(c.branch()) : null },
      { label: 'Read it again', note: 'F5', icon: 'refresh', line: true, run: () => this.again() },
      { label: this.program()?.on ? 'No longer use Git' : 'Use the Git of this computer ..', icon: 'gear', run: () => this.turn() },
    ];
  }
  private async turn(): Promise<void> {
    if (!this.program()?.on) return void (await this.shell.window(GitOff, { u: this }));
    if ((await this.shell.try(() => this.link.outside('git', 'off').then(() => true))) === undefined) return;
    await this.lookProgram();
    await this.other();
  }
  override files(): readonly MenuItem[] {
    return this.codes().map((x) => ({ label: x.path, note: x.last ? short(x.last.id) : '', icon: 'code', run: () => this.openCode(x.path) }));
  }
  override async find(text: string): Promise<readonly Found[]> {
    const c = this.code();
    if (!c) return this.codes().filter((x) => x.path.includes(text)).map((x) => ({ icon: 'code', name: x.path, run: () => void this.openCode(x.path) }));
    const t = text.toLowerCase();
    const files = await this.link.use<{ hits: readonly { path: string; kind: string }[] }>('fs', this.place()!, { do: 'find', text, path: c.folder, most: 30 });
    const inner = (p: string): string => p.slice(c.folder === '/' ? 1 : c.folder.length + 1);
    return [
      ...files.hits.filter((h) => h.kind === 'file' && !h.path.includes('/.vgit/')).map((h): Found => ({ icon: 'code', name: nameOf(h.path), where: inner(h.path), run: () => this.file(inner(h.path), c.main()) })),
      ...c.commits().filter((x) => x.title.toLowerCase().includes(t) || x.id.startsWith(t)).slice(0, 20).map((x): Found => ({ icon: 'commit', name: x.title, where: short(x.id), run: () => this.commit(x.id) })),
    ];
  }
  override key(e: KeyboardEvent): boolean {
    if (e.key === 'F5') void this.again();
    else if ((e.ctrlKey || e.metaKey) && e.shiftKey && e.key.toLowerCase() === 'f' && this.code()) this.page('find', 'Find', FindCode);
    else return false;
    return true;
  }
}
/** In the same window, as a use beside the other: only where no second window can be had. */
export function besideOf(from: Use, at: Place): void {
  const shell = from.injector.get(Shell);
  let g = shell.uses().find((u): u is GitUse => u instanceof GitUse);
  if (!g) {
    g = new GitUse(from.injector);
    shell.uses.update((all) => [...all, g!]);
  }
  g.place.set(at);
  g.code.set(null);
  shell.use.set(g);
  g.home();
}
