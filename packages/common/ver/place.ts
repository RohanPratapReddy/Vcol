import { computed, effect, signal, untracked } from '@angular/core';
import { copyText, ending, moment, plural } from '../data';
import { Drops } from '../drop/drops';
import { Shell } from '../frame/shell';
import { LeftRow, Page, Side, Tool, Use } from '../frame/use';
import { Note, Notes } from '../notes/notes';
import { ask, askText } from '../ui/ask';
import { chooseFile } from '../ui/files';
import type { MenuItem } from '../ui/menu';
import { CODE, VcolError, messageOf } from '../wire/connection';
import { Link, Place, UseOptions, nameOf } from '../wire/link';
import { Keeper, Viewed, Way } from '../view/viewed';
import { openViewed } from '../view/view-page';
import { Aside, Family, FileOf, NOW, Sort, Status, Taken, Version } from './family';
import { Clean, Good, Join, Purge, Room } from './care';
import { Compare, Unkept } from './compare';
import { Back, FileBefore } from './back';
import { BringWhole, KeepNow } from './keep';
import { OlderOpen } from './open';
import { OneValue } from './value';
import { TwoFiles } from './two-files';
import { CompareSide, GoodSide, JoinSide, ListSide, RoomSide, TrialSide } from './sides';
import { List } from './list';
import { NewTrial, SetBack, TakeOver, TrialNumbers, Trials } from './trials';

const PAGES = () => ({ list: List, compare: Compare, unkept: Unkept, open: OlderOpen, value: OneValue, keep: KeepNow, back: Back, file: FileBefore, trials: Trials, numbers: TrialNumbers, over: TakeOver, good: Good, join: Join, clean: Clean, room: Room, purge: Purge, two: TwoFiles }) as const;
export type VerPage = keyof ReturnType<typeof PAGES>;
export const sheetOf = (p: Page): VerPage => p.key.split(':')[1] as VerPage;

/** These write beside the file, or the file itself. */
const WRITES: ReadonlySet<string> = new Set(['init', 'commit', 'keep', 'label', 'unlabel', 'bring', 'discard', 'drop', 'follow', 'clean', 'rebuild', 'limits']);

/** The versions of one file, with the pages that show them, for whichever app they stand in. */
export class VersionsPlace extends Family {
  readonly shell: Shell;
  /** What people say about versions and trial copies. */
  readonly notes: Notes | null;
  /** Only versions with this keyword are listed. */
  readonly word1 = signal('');
  readonly chosen = signal<Version | null>(null);
  readonly trial = signal('');
  readonly aside = signal<readonly Aside[]>([]);
  /** What a comparison shows: numbers about it, or the rows. */
  readonly look = signal<'numbers' | 'rows'>('numbers');
  readonly page = computed(() => (this.shell.now()?.inputs['f'] === this ? sheetOf(this.shell.now()!) : null));

  constructor(
    readonly use: Use,
    sort: Sort,
    place: Place,
  ) {
    super(use.injector.get(Link), sort, place);
    this.shell = use.injector.get(Shell);
    this.notes = sort === 'file' || use.injector.get(Drops).of(place) ? null : new Notes(this.shell, this.link, place, 'versions');
    this.settled = this.again();
    // another page, app or program may have changed the file meanwhile
    effect(
      () => {
        if (this.page()) untracked(() => this.looking() || void this.again());
      },
      { injector: use.injector },
    );
    addEventListener('focus', () => this.page() && !this.looking() && void this.again());
  }
  /** When it was looked at for the first time. */
  readonly settled: Promise<void>;
  /** On a drive that is only looked at so far, the person is asked before something is written. */
  override async ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, o: UseOptions = {}): Promise<R> {
    if (WRITES.has(q.do) && !q['dry'] && this.link.drives && !(await this.link.drives.ask(this.place))) throw new VcolError(CODE.STOPPED, 'Nothing was written');
    return super.ask<R>(q, o);
  }
  readonly going = signal<{ readonly word: string; readonly done: number; readonly total: number; readonly stop: () => void } | null>(null);
  /** Why the last long work did not come to its end. */
  readonly wrong = signal('');
  /** Work that takes its time with a large file. undefined: it did not work, and `wrong` says why. */
  async long<R>(word: string, q: { readonly do: string } & Readonly<Record<string, unknown>>): Promise<R | undefined> {
    const c = new AbortController();
    const put = (done: number, total: number): void => this.going.set({ word, done, total, stop: () => c.abort() });
    this.wrong.set('');
    put(0, 0);
    try {
      return (await this.shell.job('versions', word, (stop, on) => {
        stop.addEventListener('abort', () => c.abort());
        return this.ask<R>(q, { stop: c.signal, on: (p) => p.total && (on(p.done, p.total), put(p.done, p.total)) });
      })) ?? (null as R); // some work answers nothing
    } catch (e) {
      if (c.signal.aborted) this.shell.say('Stopped');
      else if (!(e instanceof VcolError && e.quiet)) this.wrong.set(messageOf(e));
      return undefined;
    } finally {
      this.going.set(null);
    }
  }
  /** What is known may be old: it is being asked for. */
  readonly looking = signal(false);
  private turns = 0;
  async again(): Promise<void> {
    const turn = ++this.turns;
    this.looking.set(true);
    await this.shell.try(async () => {
      await this.load();
      if (this.has()) await this.notes?.load();
      this.aside.set(this.files || !this.list().length ? [] : ((await this.ask<{ readonly details?: readonly Aside[] }>({ do: 'stashes' })).details ?? []));
    });
    if (turn === this.turns) this.looking.set(false);
    const c = this.chosen();
    this.chosen.set((c && this.find(c.version)) ?? null);
  }
  show(sheet: VerPage, title: string, more: Readonly<Record<string, unknown>> = {}): void {
    const key = `ver:${sheet}:${this.place.folder}:${this.place.path}:${JSON.stringify(more)}`;
    this.shell.open(new Page(this.use, key, title, PAGES()[sheet], { f: this, ...more }));
  }
  private title(one: string): string {
    return { archive: 'Earlier packings', fs: 'Earlier states' }[one] ?? 'Versions';
  }
  all(): void {
    this.show('list', this.use.id === 'versions' ? 'Versions' : this.one ? `${this.name}, versions` : this.title(this.sort));
  }
  compareWith(from: number, to: number = NOW, table?: string): void {
    if (this.one) return this.two(this.name, from, to);
    this.look.set('numbers');
    this.show('compare', `${this.called(from)} and ${this.called(to)}`, { from, to, ...(table ? { table } : {}) });
  }
  keepComparison(from: number, to: number): void {
    void this.notes!.keep('compare', 'Keep this comparison', { from, to: to === NOW ? 'now' : to }, `${this.called(from)} and ${this.called(to)}`);
  }
  private compareAgain(n: Note): void {
    const from = Number(n.text['from']);
    const to = n.text['to'] === 'now' ? NOW : Number(n.text['to']);
    if (!this.find(from) || (to !== NOW && !this.find(to))) return this.shell.say(`One of the two ${this.word}s is not there any more`);
    this.compareWith(from, to);
  }
  withWord(w: string): void {
    this.word1.set(w);
    this.all();
  }
  /** What a version did: it and the one before it. */
  whatChanged(v: Version): void {
    if (v.parent === null) this.shell.say(`It is the first ${this.word}`);
    else this.compareWith(v.parent, v.version);
  }
  openOld(v: Version): void {
    if (this.one) return void this.names(v.version).then(([f]) => this.view(v.version, f!));
    this.show('open', `${this.name}, ${v.note.split('\n')[0] || v.version}`, { version: v.version });
  }
  back(version: number, what?: string): void {
    this.show('back', this.sort === 'fs' ? 'A folder from before' : 'A table from before', { version, ...(what ? { what } : {}) });
  }
  file(path: string): void {
    const v = this.one ? (this.chosen() ?? this.newest()) : null;
    if (v) return void this.bring(v);
    this.show('file', nameOf(path), { path });
  }
  /** One file as it was in two versions. */
  two(path: string, from: number, to: number = NOW): void {
    this.show('two', nameOf(path), { path, from, to });
  }
  /** The file of now, to be changed. */
  now(f: FileOf, want?: Way): void {
    if (this.one) return void this.shell.other?.(this.place);
    const keeper: Keeper = {
      app: this.sort === 'archive' ? 'archive' : 'fs',
      holds: this.name,
      saves: `Saving is a change of ${this.name} that is not kept as a ${this.word} yet`,
      keeps: ['What was there', this.sort === 'fs' ? 'It becomes an older state of this file.' : `It stays in the ${this.word}s that have it.`],
      why: () => null,
      takeOut: () => this.save(NOW, f.path),
      saved: () => void this.again(),
    };
    openViewed(this.shell, this.use, new Viewed(this.link, this.shell, this.place, f.path, [this.name, ...f.path.split('/').filter(Boolean)], keeper, f.size, f.mtime_ms ?? 0), want);
  }
  /** Writes one file of now. */
  async write(path: string, data: Uint8Array): Promise<boolean> {
    const fs = this.sort === 'fs';
    if (this.one) {
      const ok = await this.shell.try(async () => (!this.link.drives || (await this.link.drives.ask(this.place))) && (await this.link.use('file', this.place, { do: 'write' }, { data }), true));
      await this.again();
      return !!ok;
    }
    if ((await this.shell.try(() => this.link.use(fs ? 'fs' : 'archive', this.place, { do: fs ? 'write' : 'put', path, ...(fs ? { keep: true } : { mtime_ms: Date.now() }) }, { data }).then(() => true))) === undefined) return false;
    await this.again();
    return true;
  }
  /** A file of an older version is only looked at. */
  view(version: number, f: FileOf, want?: Way): void {
    const v = this.find(version);
    const keeper: Keeper = {
      app: 'versions',
      holds: this.name,
      saves: '',
      keeps: ['', ''],
      why: () => `It is the file as it was in "${this.called(version)}". An older ${this.word} never changes`,
      takeOut: () => this.save(version, f.path),
      ...(this.one && v ? { older: { said: `${this.name} as it was on ${moment(v.time)}, "${this.called(version)}". It can only be read.`, acts: [['Compare with now', () => this.compareWith(version)], ['Go back to this version ..', () => this.bring(v)]] as const } } : {}),
    };
    openViewed(this.shell, this.use, new Viewed(this.link, this.shell, this.place, this.inside(version, f.path), [this.name, this.called(version), ...(this.one ? [] : f.path.split('/').filter(Boolean))], keeper, f.size, f.mtime_ms ?? 0), want);
  }
  async save(version: number, path: string, as?: string): Promise<boolean> {
    const to = await chooseFile(this.shell, { title: `Save ${nameOf(path)}`, want: 'new', first: as ?? nameOf(path), button: 'Save it' });
    if (!to || (await this.shell.try(() => this.link.use<{ bytes: number }>('file', this.place, { do: 'out', inside: this.inside(version, path) }, { to }))) === undefined) return false;
    this.shell.say(`${nameOf(to.path)} is saved`);
    return true;
  }

  // ---- what is done with versions
  async begin(note: string): Promise<void> {
    if ((await this.long(`Begin with versions of ${this.name}`, { do: 'init', note, author: this.me() })) === undefined) return;
    await this.again();
    void this.use.look();
    this.use.status.set(`${this.name} has versions now`);
  }
  me(): string {
    return this.link.me()?.name || '';
  }
  keepNow(): Promise<void> {
    if (this.has()) this.show('keep', 'Keep now');
    else this.all();
    return Promise.resolve();
  }
  async rename(v: Version): Promise<void> {
    const to = await askText(this.shell, { title: `Name for other programs`, word: 'Name', value: v.labels[0] ?? '', note: `They ask for it as ${this.name}@NAME. What stands in the list stays as it was written.`, button: 'Take it' });
    if (!to || to === v.labels[0]) return;
    await this.shell.try(async () => {
      await this.ask({ do: 'label', name: to, version: v.version });
      if (v.labels[0]) await this.ask({ do: 'unlabel', name: v.labels[0] });
    });
    await this.again();
  }
  async forGood(v: Version, on: boolean): Promise<void> {
    await this.shell.try(() => this.ask({ do: 'keep', version: v.version, on }));
    await this.again();
  }
  /** One version of a file. The service refuses the newest one and those that are kept for good. */
  async drop(v: Version): Promise<void> {
    if ((await ask(this.shell, `Delete "${this.called(v.version)}"?`, [`It is ${this.name} as it was on ${moment(v.time)}.`, 'All other versions stay. This one cannot be brought back.'], [['Keep it'], ['Delete it', true]])) !== 1) return;
    if ((await this.shell.try(() => this.ask({ do: 'drop', version: v.version }).then(() => true))) === undefined) return;
    await this.again();
    this.shell.say('It is deleted');
  }
  /** The file was renamed by another program: its versions get the new name, too. */
  async follow(): Promise<void> {
    const was = this.was();
    if ((await this.shell.try(() => this.ask({ do: 'follow', was }).then(() => true))) === undefined) return;
    await this.again();
    void this.use.look();
    this.shell.say(`The versions of ${was} belong to ${this.name} now`);
  }
  copyName(v: Version): void {
    void copyText(this.label(v)).then(() => this.shell.say('Copied'));
  }
  async export(v: Version): Promise<void> {
    const end = ending(this.name);
    if (this.one) return void (await this.save(v.version, this.name, end ? `${this.name.slice(0, -end.length - 1)}-${v.version}.${end}` : `${this.name}-${v.version}`));
    const to = await chooseFile(this.shell, { title: 'Save as a file', want: 'new', first: this.name.replace(/\.vcol$/, `-${v.version}.vcol`), end: '.vcol', button: 'Save' });
    if (to && (await this.shell.try(() => this.shell.job(this.use.id, `Save ${this.called(v.version)}`, (stop) => this.ask({ do: 'export', version: v.version }, { to, stop })))) !== undefined) this.shell.say(`${nameOf(to.path)} is saved`);
  }
  async bring(v: Version): Promise<void> {
    const gone = this.gone();
    const r = await this.shell.window<{ readonly aside?: string }>(BringWhole, { f: this, v });
    if (!r) return;
    await this.again();
    this.use.status.set(`${this.name} is as in "${this.called(v.version)}"`);
    this.shell.say(`${this.name} is as it was. ${r.aside ? `The damaged file lies beside it as ${r.aside}` : gone ? 'All its versions are still there' : 'What it was before is kept, too'}`, 'Show', () => this.all());
  }
  async undo(v: Version): Promise<void> {
    if ((await ask(this.shell, `Take only the change of "${this.called(v.version)}" back?`, ['Its values get what they had before. All that came later stays.', 'It becomes a new version, so this can be taken back, too.'], [['Cancel'], ['Take it back', true]])) !== 1) return;
    const r = await this.shell.try(() => this.ask<Taken>({ do: 'revert', version: v.version, author: this.me() }));
    if (!r) return;
    await this.again();
    if (r.waits) this.show('over', 'To decide', { branch: this.status()?.branch ?? this.main() });
    else this.shell.say('The change is taken back');
  }
  async newTrial(from?: Version): Promise<void> {
    const name = await this.shell.window<{ name: string; from: number; open: boolean }>(NewTrial, { f: this, from: from?.version ?? NOW });
    if (!name) return;
    const made = await this.shell.try(async () => {
      // the data of now has to be a version before something can begin from it
      let at = name.from;
      if (at === NOW) at = this.status()?.changed ? (await this.ask<{ version: number }>({ do: 'commit', note: `Before the trial ${name.name}`, author: this.me() })).version : this.newest()!.version;
      return this.ask({ do: 'branch', name: name.name, from: String(at) }).then(() => true);
    });
    if (!made) return;
    await this.again();
    this.trial.set(name.name);
    if (name.open) await this.openTrial(name.name);
    else this.show('trials', 'Trial copies');
  }
  /** The file of a trial copy opens as any other. */
  async openTrial(name: string): Promise<void> {
    const at = await this.shell.try(() => this.ask<Place>({ do: 'work', branch: name }));
    if (!at) return;
    const j = this.shell.joined();
    if (j) return void (await this.shell.try(() => j.open(at)));
    // this app only looks after versions: another one works in the copy
    this.show('trials', 'Trial copies');
    this.shell.say(`It is the file ${at.path}. Open it as any other`);
  }
  async pull(name: string): Promise<void> {
    const r = await this.shell.try(() => this.ask<Taken>({ do: 'merge', version: this.main(), into: name, author: this.me(), note: 'Brought up to date' }));
    if (!r) return;
    await this.again();
    if (r.waits) this.show('over', 'To decide', { branch: name });
    else this.shell.say(r.versions || r.forward ? `${name} has everything of the original now` : 'It was up to date');
  }
  /** What the trial changed is put on top of the original of now, as if it had begun today. */
  async moveUp(name: string): Promise<void> {
    if ((await ask(this.shell, `Let ${name} begin from the original of now?`, [`Its ${this.word}s are written anew on top of what is newest in the original.`, 'If both changed the same value, you decide which one counts.'], [['Leave it'], ['Do it', true]])) !== 1) return;
    const r = await this.shell.try(() => this.ask<Taken>({ do: 'rebase', onto: this.main(), into: name, author: this.me() }));
    if (!r) return;
    await this.again();
    if (r.waits) this.show('over', 'To decide', { branch: name });
    else this.shell.say(`${name} begins from the original of now`);
  }
  /** A copy, or the original, stands at an earlier version again. */
  async setBack(name: string): Promise<void> {
    const v = await this.shell.window<number>(SetBack, { f: this, name });
    if (v === undefined) return;
    if ((await this.shell.try(() => this.ask({ do: 'reset', name, from: String(v), force: true }).then(() => true))) === undefined) return;
    await this.again();
    this.shell.say(`${name} stands at ${this.called(v)} again`);
  }
  async lock(name: string, on: boolean): Promise<void> {
    await this.shell.try(() => this.ask({ do: on ? 'protect' : 'unprotect', name }));
    await this.again();
  }
  async standard(name: string): Promise<void> {
    if ((await this.shell.try(() => this.ask({ do: 'switch', name }).then(() => true))) === undefined) return;
    await this.again();
    this.shell.say(`Programs that name no copy take ${name} now`);
  }
  async putAside(): Promise<void> {
    const note = await askText(this.shell, { title: 'Put the changes aside', word: 'What are they?', note: `${this.name} is as in its newest ${this.word} afterwards. The changes can be brought back at any time.`, button: 'Put them aside' });
    if (note === undefined) return;
    if ((await this.shell.try(() => this.ask({ do: 'stash', branch: this.main(), note }).then(() => true))) === undefined) return;
    await this.again();
    this.shell.say('They are put aside');
  }
  async bringAside(a: Aside): Promise<void> {
    const r = await this.shell.try(() => this.ask<Taken>({ do: 'unstash', branch: a.branch, name: a.name }));
    if (!r) return;
    await this.again();
    if (r.waits) this.show('over', 'To decide', { branch: a.branch });
    else this.shell.say('The changes are back');
  }
  async dropAside(a: Aside): Promise<void> {
    if ((await ask(this.shell, 'Throw these changes away?', [a.note || 'They have no note.', 'They cannot be brought back.'], [['Keep them'], ['Throw them away', true]])) !== 1) return;
    await this.shell.try(() => this.ask({ do: 'unstash_drop', name: a.name }));
    await this.again();
  }
  async dropTrial(name: string): Promise<void> {
    if ((await ask(this.shell, `Throw the trial copy ${name} away?`, ['The original stays as it is.', 'What was tried stays in the room of cleaning until the next cleaning.'], [['Keep it'], ['Throw it away', true]])) !== 1) return;
    await this.shell.try(() => this.ask({ do: 'delete', name, force: true }));
    this.trial.set('');
    await this.again();
  }
  async renameTrial(name: string): Promise<void> {
    const to = await askText(this.shell, { title: `Rename ${name}`, value: name, button: 'Rename' });
    if (!to || to === name) return;
    await this.shell.try(() => this.ask({ do: 'rename', name, to }));
    this.trial.set(to);
    await this.again();
  }

  menuOf(v: Version): readonly MenuItem[] {
    const rows = !this.files;
    const db = this.sort === 'database' || this.sort === 'dataset';
    return [
      { label: 'What changed', note: this.one ? undefined : 'Enter', icon: 'edit', run: v.parent === null ? null : () => this.whatChanged(v), why: 'It is the first one' },
      { label: this.files && !this.one ? 'Look into it' : 'Open it', note: 'Space', icon: 'shown', run: () => this.openOld(v) },
      { label: 'Compare with now', icon: 'comp', run: () => this.compareWith(v.version) },
      ...(this.sort === 'archive' || this.one ? [] : [{ label: db ? 'Get rows from it ..' : 'A folder from it ..', icon: 'undo' as const, line: true, run: () => this.back(v.version) }]),
      { label: `Go back to this ${this.word} ..`, icon: 'undo', line: this.sort === 'archive' || this.one, run: () => this.bring(v) },
      ...(rows ? [{ label: 'Take only its change back ..', icon: 'cross' as const, run: v.parent === null ? null : () => this.undo(v), why: 'It is the first one' }, { label: 'Trial copy from here ..', icon: 'trial' as const, line: true, run: () => this.newTrial(v) }] : []),
      { label: 'Save as a file ..', icon: 'unpack', line: !rows, run: () => this.export(v) },
      ...(this.one ? [] : [{ label: 'Copy its name', note: 'Ctrl C', icon: 'copy' as const, run: () => this.copyName(v) }, { label: 'Name for other programs ..', note: 'F2', icon: 'input' as const, line: true, run: () => this.rename(v) }]),
      v.keep ? { label: 'No longer for good', icon: 'lock', run: () => this.forGood(v, false) } : { label: 'Keep for good', icon: 'lock', run: () => this.forGood(v, true) },
      ...(this.one ? [{ label: 'Delete this version ..', icon: 'trash' as const, line: true, run: v === this.newest() || v.keep ? null : () => this.drop(v), why: v.keep ? 'It is kept for good' : 'It is the newest one' }] : []),
    ];
  }

  // ---- what the app around it shows
  readonly standing = computed(() => {
    const s = this.status();
    if (this.gone()) return `${this.name} is not there any more, its versions are`;
    if (this.broken()) return `${this.name} is damaged, its versions are still there`;
    if (this.lost()) return 'The list of versions is missing';
    if (this.has() === false) return `${this.name} has no versions yet`;
    return !s ? '' : s.merge ? 'Something waits for your decision' : s.changed ? 'There are changes that are not kept yet' : 'Everything is kept, nothing has changed since';
  });
  rowsLeft(): readonly LeftRow[] {
    if (!this.has()) return [];
    return [
      { key: 'ver:good', icon: 'lock', name: 'Kept for good', right: String(this.list().filter((v) => v.keep).length || ''), run: () => this.show('good', 'Kept for good') },
      ...(this.files ? [] : [{ key: 'ver:trials', icon: 'trial', name: 'Trial copies', right: String(this.copies().length || ''), run: () => this.show('trials', 'Trial copies') } as const]),
      ...(this.notes?.kind('compare') ?? []).map((n): LeftRow => ({
        key: `ver:kept:${n.number}`, icon: 'comp', name: n.name, run: () => this.compareAgain(n),
        menu: () => [{ label: 'Compare again', icon: 'comp', run: () => this.compareAgain(n) }, { label: 'Rename ..', icon: 'input', run: () => this.notes!.rename(n) }, { label: 'Delete', icon: 'trash', line: true, run: () => this.notes!.drop(n) }],
      })),
      { key: 'ver:room', icon: 'care', name: 'Room and checks', run: () => this.show('room', 'Room and checks') },
    ];
  }
  toolsOf(): readonly Tool[] {
    const h = !!this.has();
    const p = this.page();
    return [
      { icon: 'keepit', word: 'Keep now', on: p === 'keep', run: () => this.keepNow() },
      { icon: 'comp', word: 'Compare', on: p === 'compare', run: h && this.newest() ? () => this.compareWith(this.chosen()?.version ?? this.newest()!.version) : null },
      ...(this.files ? [] : [{ icon: 'trial', word: 'Trial copies', on: p === 'trials', run: h ? () => this.show('trials', 'Trial copies') : null } as const]),
    ];
  }
  sides(p: Page | null): readonly Side[] {
    if (p?.inputs['f'] !== this || !this.has()) return [];
    const c = this.chosen();
    switch (sheetOf(p)) {
      case 'list': return [{ title: c ? this.called(c.version) : 'Now', view: ListSide, inputs: { f: this } }];
      case 'compare': return !this.files && this.look() === 'numbers' ? [] : [{ title: this.files ? 'By folder' : 'What they have in common', view: CompareSide, inputs: { f: this, from: p.inputs['from'], to: p.inputs['to'] } }];
      case 'trials': return this.trial() ? [{ title: this.trial(), view: TrialSide, inputs: { f: this } }] : [];
      case 'good': return c?.keep ? [{ title: this.called(c.version), view: GoodSide, inputs: { f: this } }] : [];
      case 'join': return [{ title: 'What is lost', view: JoinSide, inputs: { f: this } }];
      case 'room': return [{ title: 'Small or quick', view: RoomSide, inputs: { f: this } }];
      default: return [];
    }
  }
  command(p: Page | null): string {
    if (p?.inputs['f'] !== this) return '';
    const n = this.name;
    const from = p.inputs['from'];
    const to = p.inputs['to'];
    switch (sheetOf(p)) {
      case 'compare': return `vcol ver compare ${n} ${from}${to ? ` ${to}` : ''}`;
      case 'keep': return `vcol ver commit ${n} -m NAME`;
      case 'trials': return `vcol ver branch ${n}`;
      case 'over': return `vcol ver conflicts ${n}`;
      case 'clean': return `vcol ver clean ${n} --dry-run`;
      case 'room': return `vcol ver verify ${n}`;
      case 'unkept': return `vcol ver status ${n}`;
      default: return `vcol ver log ${n}`;
    }
  }
  said(s: Status | null = this.status()): string {
    return s?.changed ? 'there are changes since' : `${plural(this.count(), this.word)}`;
  }
}
export function openVersions(_use: Use, f: VersionsPlace, _title?: string): void {
  f.all();
}
