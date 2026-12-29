import { Injectable, effect, inject, signal, untracked } from '@angular/core';
import { Answer, CODE, Connection, VcolError, messageOf } from '../wire/connection';
import { Changed, DO, DoNumber, Param, SERVER, T } from '../wire/messages';
import { FAR, Servers } from './servers';
import type { ProgramInfo } from '../data/code';
import type { DatabaseInfo, TableInfo } from '../data/schema';

export interface FileState {
  readonly bytes: number;
  readonly dead: number;
}

/** What lies in the .qvcol beside the file. */
export interface Programs {
  readonly revision: number;
  /** Approved on this computer. Nothing of it runs before. */
  readonly approved: boolean;
  /** Of the state that was read; an approval names it. */
  readonly hash: string;
  readonly objects: readonly ProgramInfo[];
}

/** One database as far as it was opened in the list. */
export interface Contents {
  readonly tables: readonly TableInfo[];
  readonly views: readonly string[];
}

/** What the rights in a file go by, and who one is there as the engine says it. */
export interface Whose {
  readonly mode: string;
  readonly user: string;
}

/** An open file. Its number changes with every connection, its key never. */
export class OpenFile {
  readonly key: string;
  readonly name: string;
  readonly no = signal(0);
  readonly databases = signal<readonly DatabaseInfo[] | null>(null);
  readonly contents = signal<ReadonlyMap<string, Contents>>(new Map());
  readonly state = signal<FileState | null>(null);
  readonly programs = signal<Programs | null>(null);
  readonly problem = signal<string | null>(null);
  readonly whose = signal<Whose | null>(null);
  /** The name one has logged in with. The service forgets it with every connection, and no password is kept here. */
  readonly login = signal<string | null>(null);
  /** Nothing of it is shown before a login. */
  readonly locked = signal(false);

  constructor(
    readonly folder: number,
    readonly path: string,
    private readonly naming: () => string,
  ) {
    this.key = `${folder}:${path}`;
    this.name = path.slice(path.lastIndexOf('/') + 1);
  }

  /** It lies on a server. */
  get far(): boolean {
    return this.folder >= FAR;
  }

  get folderName(): string {
    return this.naming();
  }

  /** The folder as the person knows it; the service never gives whole paths. */
  get place(): string {
    const at = this.path.lastIndexOf('/');
    return at < 0 ? this.folderName : `${this.folderName}/${this.path.slice(0, at)}`;
  }

  table(database: string, name: string): TableInfo | undefined {
    return this.contents().get(database)?.tables.find((t) => t.name === name);
  }
}

/** Asks on the thread that changes. */
export type Run = (sql: string, params?: readonly Param[]) => Promise<Answer>;

/** What has changed in a file; null: everything may have. */
export type Listener = (file: OpenFile, changed: Changed | null) => void;

@Injectable({ providedIn: 'root' })
export class Files {
  private readonly link = inject(Connection);
  private readonly servers = inject(Servers);
  readonly open = signal<readonly OpenFile[]>([]);
  readonly active = signal<OpenFile | null>(null);
  readonly busy = signal(false);

  private readonly listeners = new Set<Listener>();
  private readonly turns = new Map<string, Promise<void>>();
  private readonly changing = new Map<string, Promise<unknown>>();

  constructor() {
    this.link.onChanged((c) => {
      const f = this.open().find((x) => x.no() === c.file);
      if (f) void this.refresh(f, c);
    });
    // a server that is gone takes the numbers of its files with it; when it is back they are opened again
    effect(() => {
      for (const s of this.servers.all()) {
        const mine = this.open().filter((f) => f.folder === FAR + s.no);
        untracked(() => {
          if (s.state === SERVER.READY) void this.reopen(mine.filter((f) => !f.no()));
          else for (const f of mine) if (f.no() && !this.opening.has(f)) this.lose(f);
        });
      }
    });
    const again = (): void => void this.lookAtPrograms().finally(() => setTimeout(again, 2000));
    setTimeout(again, 2000);
    // a page that nobody sees asks for nothing; when it is seen again, everything may be different
    document.addEventListener('visibilitychange', () => {
      const on = document.visibilityState === 'visible';
      for (const f of this.open()) {
        if (!f.no()) continue;
        this.link.look(f.no(), on);
        if (on) void this.refresh(f, null);
      }
    });
  }

  /** Called when the connection to the server of a file is gone. */
  lost: (f: OpenFile) => void = () => undefined;
  private readonly opening = new Set<OpenFile>();

  private lose(f: OpenFile): void {
    f.no.set(0);
    this.lost(f);
  }

  /** Whether something can be asked there now: there is a connection, and to its server as well. */
  up(f: OpenFile | null | undefined): boolean {
    return this.link.ready() && !!f?.no();
  }

  /** Why its rows cannot be changed by this person; null: they can. */
  reading(f: OpenFile): string | null {
    const s = this.servers.of(f.folder);
    return s?.rights && !s.rights.includes('w') ? `Your key may only read on ${s.name}.` : null;
  }

  /** Why programs and commands of it cannot be changed, approved or run by this person; null: they can. */
  fixed(f: OpenFile): string | null {
    if (!f.far || this.servers.of(f.folder)?.rights.includes('p')) return null;
    return `Your key may only read programs and commands on ${f.folderName}. Whoever runs the server can allow more, with the letter p in its list of clients.`;
  }

  listen(f: Listener): void {
    this.listeners.add(f);
  }

  /**
   * One change of a file after the other: they share one thread of the service, so a second BEGIN would fall into the transaction of the first.
   */
  change<R>(f: OpenFile, database: string, work: (run: Run) => Promise<R>): Promise<R> {
    const turn = (this.changing.get(f.key) ?? Promise.resolve()).then(() => {
      const no = f.no();
      if (!no) throw new VcolError(CODE.LOST, 'No connection to the service.', [], true);
      return work((sql, params = []) => this.link.query(no, sql, { params, change: true, ...(database ? { database } : {}) }));
    });
    this.changing.set(f.key, turn.catch(() => undefined));
    return turn;
  }

  /** Something for the whole file, in the same line as the other changes. */
  async tidy(f: OpenFile): Promise<void> {
    await this.change(f, '', () => this.link.work(f.no(), 'vacuum'));
    await this.refresh(f, null);
  }

  /** Reads every byte, beside all other questions; gives what is wrong. */
  verify(f: OpenFile): Promise<unknown> {
    return this.link.work(f.no(), 'verify');
  }

  /** A new file with one empty database. A file that is there already is refused by the service. */
  async create(folder: number, path: string, database: string, protect = false): Promise<OpenFile> {
    const f = await this.openFile(folder, path, true, protect);
    if (database !== 'main') {
      await this.change(f, '', () => this.link.do(f.no(), DO.RENAME_DB, 'main', { b: database, change: true }));
      await this.refresh(f, null);
    }
    return f;
  }

  /** Commands that belong together: all of them, or none. */
  async build(f: OpenFile, database: string, commands: readonly string[]): Promise<void> {
    await this.change(f, database, async (run) => {
      await run('BEGIN IMMEDIATE');
      try {
        for (const c of commands) await run(c);
        await run('COMMIT');
      } catch (e) {
        await run('ROLLBACK').catch(() => undefined); // after a refused COMMIT nothing is open any more
        throw e;
      }
    });
    await this.refresh(f, null);
  }

  async openFile(folder: number, path: string, create = false, protect = false): Promise<OpenFile> {
    const there = this.open().find((f) => f.folder === folder && f.path === path);
    if (there && !create) {
      this.active.set(there);
      return there;
    }
    const f = new OpenFile(folder, path, () => this.servers.nameOf(folder));
    this.busy.set(true);
    try {
      await this.connect(f, create, protect);
      const twice = this.open().find((x) => x.key === f.key); // two quick clicks
      if (twice) {
        this.link.close(f.no());
        this.active.set(twice);
        return twice;
      }
      this.open.update((all) => [...all, f]);
      this.active.set(f);
      return f;
    } finally {
      this.busy.set(false);
    }
  }

  close(f: OpenFile): void {
    this.open.update((all) => all.filter((x) => x !== f));
    if (this.active() === f) this.active.set(this.open()[0] ?? null);
    if (f.no()) this.link.close(f.no());
    f.no.set(0);
  }

  /** After a new connection the other side knows none of these files any more. */
  async reopen(files: readonly OpenFile[]): Promise<void> {
    await Promise.all(
      files.map(async (f) => {
        if (this.opening.has(f)) return;
        this.opening.add(f);
        f.no.set(0);
        try {
          await this.connect(f);
          if (!f.locked()) this.tell(f, null);
        } catch (e) {
          if (!(e instanceof VcolError && e.quiet)) f.problem.set(messageOf(e));
        } finally {
          this.opening.delete(f);
        }
      }),
    );
  }

  private async connect(f: OpenFile, create = false, protect = false): Promise<void> {
    const no = await this.link.open(f.folder, f.path, create, protect);
    f.no.set(no);
    f.login.set(null);
    try {
      await this.load(f);
    } catch (e) {
      this.link.close(no);
      f.no.set(0);
      throw e;
    }
    this.link.look(no, document.visibilityState === 'visible');
  }

  private async load(f: OpenFile): Promise<void> {
    const no = f.no();
    const whose = this.askWhose(no);
    let found: [DatabaseInfo[] | null, FileState | null];
    try {
      found = await Promise.all([this.link.do<DatabaseInfo[]>(no, DO.DATABASES), this.link.do<FileState>(no, DO.STATE)]);
    } catch (e) {
      const w = await whose;
      if (f.no() !== no || f.login() || w?.mode !== 'passwords' || !(e instanceof VcolError) || e.code !== CODE.PERM) throw e;
      // what was on the screen before a break of the connection stays, with the changes that are not saved
      f.whose.set(w);
      f.databases.update((d) => d ?? []);
      f.locked.set(true);
      this.wantsLogin(f);
      return;
    }
    const [databases, state] = found;
    const w = await whose;
    if (f.no() !== no) return;
    f.whose.set(w);
    f.locked.set(false);
    // logins count only while rights go by passwords. When these are switched on again, everybody is asked again
    if (f.login() && w && w.mode !== 'passwords') void this.forgetLogin(f, no);
    f.databases.set(databases ?? []);
    f.state.set(state);
    f.problem.set(null);
    // programs are beside the data: a file without them, or one whose programs this person may not see, still opens
    const programs = this.loadPrograms(f, no);
    const names = new Set((databases ?? []).map((d) => d.name));
    const seen = [...f.contents().keys()].filter((name) => names.has(name));
    if (seen.length !== f.contents().size) f.contents.update((m) => new Map([...m].filter(([name]) => names.has(name))));
    const first = databases?.[0];
    if (!seen.length && first) seen.push(first.name);
    await Promise.all([programs, ...seen.map((name) => this.loadDatabase(f, name))]);
  }

  private async askWhose(no: number): Promise<Whose | null> {
    try {
      const [mode, user] = (await this.link.query(no, 'SHOW RIGHTS')).batches[0]?.columns.map((c) => String(c.values[0] ?? '')) ?? [];
      return mode ? { mode, user: user ?? '' } : null;
    } catch {
      return null;
    }
  }

  /** Called when a file shows nothing before somebody logs in. */
  wantsLogin: (f: OpenFile) => void = () => undefined;

  /** The password goes to the service and is kept nowhere. Both threads of a file have a user of their own. */
  async login(f: OpenFile, name: string, password: string): Promise<void> {
    const no = f.no();
    if (!no) throw new VcolError(CODE.LOST, 'No connection to the service.', [], true);
    await this.link.do(no, DO.LOGIN, name, { b: password });
    try {
      await this.change(f, '', () => this.link.do(no, DO.LOGIN, name, { b: password, change: true }));
    } catch (e) {
      await this.link.do(no, DO.LOGIN).catch(() => undefined);
      throw e;
    }
    if (f.no() === no) f.login.set(name);
    await this.refresh(f, null);
  }

  async logout(f: OpenFile): Promise<void> {
    const no = f.no();
    await this.change(f, '', () => this.link.do(no, DO.LOGIN, undefined, { change: true }));
    await this.link.do(no, DO.LOGIN);
    f.login.set(null);
    // nothing of what the user could see stays
    f.contents.set(new Map());
    f.programs.set(null);
    await this.refresh(f, null);
  }

  private async forgetLogin(f: OpenFile, no: number): Promise<void> {
    f.login.set(null);
    const out = [this.link.do(no, DO.LOGIN), this.change(f, '', () => this.link.do(no, DO.LOGIN, undefined, { change: true }))];
    await Promise.allSettled(out); // when the file is closed meanwhile there is nothing to forget
  }

  /** The texts come along only when something is different: this is asked after every change of the file. */
  private async loadPrograms(f: OpenFile, no: number): Promise<boolean> {
    try {
      const was = f.programs();
      let now = await this.link.do<Programs>(no, DO.CODE_LIST);
      const same = was && now && was.hash === now.hash && was.revision === now.revision && was.approved === now.approved;
      if (!same && now?.objects.length) now = await this.link.do<Programs>(no, DO.CODE_LIST, 'texts');
      if (f.no() !== no || same) return false;
      f.programs.set(now);
      return true;
    } catch (e) {
      if (!(e instanceof VcolError && e.quiet) && f.no() === no) f.programs.set(null);
      return false;
    }
  }

  /** Called when the programs of a file are at another state, without a change of its data. */
  programsMoved: (f: OpenFile) => void = () => undefined;

  /** The service tells of changes of the data only. Who changes nothing but a program is found by asking, now and then and for no texts. */
  private async lookAtPrograms(): Promise<void> {
    if (!this.link.ready() || document.visibilityState !== 'visible') return;
    for (const f of this.open()) {
      const no = f.no();
      if (!no) continue;
      const had = !!f.programs();
      if (!f.locked() && (await this.loadPrograms(f, no))) this.programsMoved(f);
      // who may do what stands beside the programs. When these are not to be seen, somebody may have switched the rights on, or off again
      if (f.programs() || this.opening.has(f)) continue;
      const w = await this.askWhose(no);
      if (f.no() === no && w && (had || w.mode !== f.whose()?.mode)) await this.refresh(f, null);
    }
  }

  /** A question about commands or programs, asked in one of the databases. The two are sent together, so nothing comes between them. */
  async within<R>(f: OpenFile, database: string, what: DoNumber, a?: string, b?: string): Promise<R | null> {
    const no = f.no();
    if (!no) throw new VcolError(CODE.LOST, 'No connection to the service.', [], true);
    const [, said] = await Promise.all([database ? this.link.do(no, DO.USE, database) : null, this.link.do<R>(no, what, a, b === undefined ? {} : { b })]);
    return said;
  }

  /** The same on the thread that changes, in the line of the other changes. */
  async alter<R>(f: OpenFile, database: string, what: DoNumber, a: string, b?: string): Promise<R | null> {
    return this.change(f, database, async () => {
      const no = f.no();
      if (database) await this.link.do(no, DO.USE, database, { change: true });
      return this.link.do<R>(no, what, a, b === undefined ? { change: true } : { b, change: true });
    });
  }

  async loadDatabase(f: OpenFile, name: string): Promise<void> {
    const no = f.no();
    if (!no) return;
    // the questions of a file are answered in their order: nothing comes between USE and TABLES when they are sent together
    const [, tables, views] = await Promise.all([
      this.link.do(no, DO.USE, name),
      this.link.do<TableInfo[]>(no, DO.TABLES),
      this.link.query(no, 'SELECT table_name FROM information_schema.views WHERE table_schema = $1', {
        params: [{ type: T.TEXT, value: name }],
        first: 10_000,
      }),
    ]);
    if (f.no() !== no) return;
    const names = views.batches.flatMap((b) => b.columns[0]?.values ?? []).map(String);
    f.contents.update((m) => new Map(m).set(name, { tables: tables ?? [], views: names }));
  }

  async refresh(f: OpenFile, changed: Changed | null): Promise<void> {
    // one after the other: an older answer must not come last
    const turn = (this.turns.get(f.key) ?? Promise.resolve()).then(async () => {
      if (!this.open().includes(f)) return; // closed meanwhile
      try {
        if (f.no()) await this.load(f);
        else if (this.opening.has(f) || (f.far && this.servers.of(f.folder)?.state !== SERVER.READY)) return;
        else await this.connect(f); // it could not be opened again before
        if (!f.locked()) this.tell(f, changed);
      } catch (e) {
        if (!(e instanceof VcolError && e.quiet)) f.problem.set(messageOf(e));
      }
    });
    this.turns.set(f.key, turn);
    await turn;
  }

  private tell(f: OpenFile, c: Changed | null): void {
    for (const l of this.listeners) l(f, c);
  }
}
