import { DESK, Data, deskPipe } from './desk';
import { Pipe, webPipe } from './pipe';
import { Injectable, computed, signal } from '@angular/core';
import {
  ASK, AskKind, Batch, Body, Changed, DoNumber, Entry, Fault, Head, Param, Progress, Tail, decodeSay, encodeAsk, encodeValue,
  FarServer, Left, Me, OwnKey,
} from './messages';
import { PbWriter } from './pb';

/** Codes below 0 are those of the service (`VU_E_..` in backend/utils/utils.h); above 0 they are this page's own. */
export const CODE = { NOTFOUND: -2, EXISTS: -3, PERM: -4, ARG: -1, BUSY: -6, LIMIT: -11, CONFLICT: -12, UNSUPPORTED: -14, LOST: 1, STOPPED: 2 } as const;

/** How the service begins when a drive is only looked at (backend/utils/app/drop.c). */
const LOOKS = 'This window only looks at the files of this computer';
export class VcolError extends Error {
  constructor(
    readonly code: number,
    text: string,
    /** The rows that were refused, when it was about rows. */
    readonly faults: readonly Fault[] = [],
    /** The connection broke, and it is certain that nothing was done. */
    readonly sure = false,
  ) {
    super(text);
    this.name = 'VcolError';
  }
  /** It says nothing new to the person: they stopped it, or the notice about the connection is there already. */
  get quiet(): boolean {
    return this.code === CODE.LOST || this.code === CODE.STOPPED;
  }
}

/** Like JSON.parse, but a whole number that JavaScript would round stays as it was written, as a text. */
export function parse(json: string): unknown {
  if (!/\d{16}/.test(json)) return JSON.parse(json);
  const keep = (_: string, v: unknown, at?: { readonly source?: string }): unknown => (typeof v === 'number' && !Number.isSafeInteger(v) && at?.source && /^-?\d+$/.test(at.source) ? at.source : v);
  return JSON.parse(json, keep as (this: unknown, key: string, value: unknown) => unknown);
}

function faultsOf(json: string): readonly Fault[] {
  if (!json) return [];
  try {
    return (JSON.parse(json) as { faults?: readonly Fault[] }).faults ?? [];
  } catch {
    return []; // the message itself says what is wrong
  }
}

export const messageOf = (e: unknown): string => (e instanceof Error ? e.message : String(e));

/** `signing`: the service has users of its own and waits for one of them. */
export type LinkState = 'connecting' | 'signing' | 'ready' | 'lost' | 'refused';

export interface Answer {
  /** The number of the question: with `keep`, the name of the result that stays in the service. */
  readonly id: number;
  readonly head: Head | null;
  readonly batches: readonly Batch[];
  readonly tail: Tail | null;
}

export interface QueryOptions {
  readonly params?: readonly Param[];
  readonly database?: string;
  /** On the thread that changes: BEGIN .. COMMIT belong together there. Only through `Files.change`, which lets one after the other in. */
  readonly change?: boolean;
  readonly first?: number;
  readonly keep?: boolean;
  readonly stop?: AbortSignal;
}

export type WorkName = 'look' | 'import' | 'leave' | 'export' | 'backup' | 'verify' | 'vacuum';

export interface WorkOptions {
  /** The number of a file that was sent. */
  readonly take?: number;
  readonly settings?: Readonly<Record<string, unknown>>;
  readonly to?: { readonly folder: number; readonly path: string };
  /** What a page that comes back has to know of it. */
  readonly note?: string;
  readonly stop?: AbortSignal;
  readonly on?: (p: Progress) => void;
}

/** What is not given stays as it is. */
export interface UserFields {
  readonly name?: string;
  /** '': none. */
  readonly email?: string;
  readonly password?: string;
  readonly permissions?: string;
  readonly active?: boolean;
  readonly mustChange?: boolean;
}

/** What is sent: one file, or a folder with several. */
export interface Source {
  readonly name: string;
  readonly size: number;
  /** Their names have / between them. */
  readonly files: readonly { readonly path: string; readonly data: Data }[];
  readonly folder: boolean;
}

const SERVER_STEPS = { test: 1, add: 2, change: 3, remove: 4, connect: 5, leave: 6, key: 7 } as const;
export type ServerStep = keyof typeof SERVER_STEPS;
export interface ServerFields {
  readonly name?: string;
  readonly address?: string;
  /** What the service calls an own key. */
  readonly key?: string;
  readonly password?: string;
  /** The key of the server: the text of its .pub file, or its fingerprint. */
  readonly peer?: string;
}

/** A file goes to the service in pieces of this size, and so many are on their way at once. */
const PIECE = 1 << 20;
const AHEAD = 4;

interface Waiting {
  readonly on: (body: Body) => void;
  readonly ok: () => void;
  readonly bad: (e: VcolError) => void;
}

/**
 * The secret is kept for this tab, so that a reload connects again. It ends with the tab, belongs to this port only, and is worth nothing once
 * the service has ended. Never localStorage, and never a cookie: every program on 127.0.0.1 would get that.
 */
const KEY = 'vcol-secret';

function stored(): string {
  try {
    return sessionStorage.getItem(KEY) ?? '';
  } catch {
    return ''; // storage is switched off: then only a reload does not work
  }
}

function store(secret: string): void {
  try {
    if (secret) sessionStorage.setItem(KEY, secret);
    else sessionStorage.removeItem(KEY);
  } catch {
    // as above
  }
}

/** What `vcol app` says to the page that it opens, behind the code in the address. */
export interface Arrival {
  /** There was no browser on this computer that can open a window of its own. */
  readonly tab: boolean;
  /** Files that were named at the start; programs: a .qvcol was. */
  readonly files: readonly { readonly folder: number; readonly path: string; readonly programs: boolean }[];
}

function arrival(words: string): Arrival {
  const files = [...words.matchAll(/-([oq])(\d{1,2})\.((?:[0-9a-f]{2})+)/g)].flatMap(([, kind, folder, hex]) => {
    try {
      const path = new TextDecoder('utf-8', { fatal: true }).decode(Uint8Array.from(hex!.match(/../g)!, (x) => parseInt(x, 16)));
      return [{ folder: Number(folder), path, programs: kind === 'q' }];
    } catch {
      return []; // a name that is no text cannot be shown either
    }
  });
  return { tab: /-t$/.test(words), files };
}

/** What a person does with the page. */
const DOINGS = ['pointerdown', 'keydown', 'wheel', 'touchstart'] as const;

const PAUSES = [500, 1000, 2000, 5000];

/** ms after the last change, and ms at the latest; 0: this one is off. */
export interface AutosaveTimes {
  readonly on: boolean;
  readonly after_ms: number;
  readonly every_ms: number;
  /** Somebody has chosen this for the file; else it is the default. */
  readonly own: boolean;
  readonly kept: 'file' | 'account' | 'default';
}

/** The one WebSocket to `vcol app`. Questions have numbers, answers come in any order. */
@Injectable({ providedIn: 'root' })
export class Connection {
  readonly state = signal<LinkState>('connecting');
  /** Names of drives and folders of this computer, by their numbers (packages/common/pc/drives.ts). */
  readonly spots = signal<ReadonlyMap<number, string>>(new Map());
  readonly folders = signal<readonly string[]>([]);
  readonly version = signal('');
  /** One more with every connection: numbers of files and results of an older one mean nothing any more. */
  readonly epoch = signal(0);
  readonly attempt = signal(0);
  readonly retryAt = signal(0);
  readonly ready = computed(() => this.state() === 'ready');
  /** The service has users of its own: nothing goes before one of them has signed in, with every connection anew. */
  readonly signIn = signal(false);
  /** Who else can say who somebody is. */
  readonly providers = signal<readonly string[]>([]);
  readonly me = signal<Me | null>(null);
  /** The window about the own account is open. */
  readonly account = signal(false);
  /** Whose work is on this page. It stays when the service signs them out, and nobody else gets to see it. */
  readonly owner = signal<Me | null>(null);
  /** Nothing of the files may be seen now. A connection that only broke does not cover them. */
  readonly covered = signal(false);
  /** Why the service has signed somebody out. */
  readonly put = signal('');
  /** The page is about to load anew, and nobody has to be asked. */
  going = false;
  arrival: Arrival = { tab: false, files: [] };
  private touched = 0;
  private told = 0;

  private socket: Pipe | null = null;
  private secret = '';
  private last = 0;
  private timer = 0;
  private readonly waiting = new Map<number, Waiting>();
  private readonly listeners = new Set<(c: Changed) => void>();
  /** Told by the service whenever one of them is in another state. */
  serverMoved: (s: FarServer) => void = () => undefined;

  start(): void {
    const [, code = '', words = ''] = /^#([0-9a-f]{32})((?:-[a-z0-9.]+)*)$/.exec(location.hash) ?? [];
    // the code counts once; it does not stay in the address bar or the history
    if (location.hash) history.replaceState(null, '', location.pathname);
    if (!DESK) this.arrival = arrival(words);
    if (code || DESK) this.connect(code);
    else if ((this.secret = stored())) this.connect();
    else this.state.set('refused');
  }

  retry(): void {
    if (this.state() === 'lost') this.connect();
  }

  onChanged(f: (c: Changed) => void): () => void {
    this.listeners.add(f);
    return () => this.listeners.delete(f);
  }

  constructor() {
    for (const d of DOINGS) document.addEventListener(d, () => (this.touched = performance.now()), { capture: true, passive: true });
    // whoever types for a long time asks for nothing, and is there all the same
    setInterval(() => {
      if (this.me() && this.state() === 'ready' && this.touched > this.told) this.tell(ASK.JOBS, new PbWriter());
    }, 60_000);
  }

  private connect(code = ''): void {
    clearTimeout(this.timer);
    this.drop();
    const opened = (): void => {
      const hello = code ? new PbWriter().text(1, code) : new PbWriter().text(2, this.secret);
      this.send(ASK.HELLO, hello, (b) => {
        if (b.is !== 'welcome') return;
        this.secret = b.secret;
        store(b.secret);
        this.version.set(b.version);
        this.folders.set(b.folders);
        this.signIn.set(b.signIn);
        this.providers.set(b.providers);
      }).promise.then(
        () => {
          this.attempt.set(0);
          this.me.set(null);
          if (this.signIn()) this.cover();
          else this.begin();
        },
        (e: VcolError) => {
          if (e.code === CODE.LOST) return;
          this.secret = '';
          store('');
          this.state.set('refused');
          this.drop();
        },
      );
    };
    this.socket = (DESK ? deskPipe : webPipe)({ opened, said: (b) => this.hear(b), closed: () => this.lost() });
  }

  private cover(): void {
    this.covered.set(true);
    this.state.set('signing');
  }

  private begin(): void {
    this.covered.set(false);
    this.epoch.update((n) => n + 1);
    this.state.set('ready');
  }

  /** The page begins anew, so that nothing of this user is left in it. */
  anew(): void {
    this.going = true;
    location.reload();
  }

  private seat(me: Me): void {
    const was = this.owner();
    // somebody else than the one whose work is here, through a provider
    if (was && was.user !== me.user) return this.anew();
    this.me.set(me);
    if (me.mustChange) return;
    this.put.set('');
    this.owner.set(me);
    if (this.state() === 'signing') this.begin();
  }

  private async sign(kind: AskKind, w: PbWriter): Promise<Body | null> {
    let said: Body | null = null;
    await this.send(kind, w, (b) => (said = b)).promise;
    const b = said as Body | null;
    if (b?.is === 'signed-in') this.seat(b.me);
    return b;
  }

  /** Name, or e-mail address, and password of a user of the service. It is kept nowhere here. */
  async enter(name: string, password: string): Promise<void> {
    await this.sign(ASK.LOGIN, new PbWriter().text(1, name).text(2, password));
  }

  async password(was: string, now: string): Promise<void> {
    await this.sign(ASK.PASSWORD, new PbWriter().text(1, was).text(2, now));
  }

  /** Where the browser has to go. link: whoever has signed in wants to come this way from now on. */
  async provider(name: string, link: boolean): Promise<string> {
    const w = new PbWriter().text(1, name);
    const b = await this.sign(ASK.OAUTH_START, link ? w.bool(2, true) : w);
    return b?.is === 'provider' ? b.url : '';
  }

  /** false: nobody has come back from there yet. */
  async back(): Promise<boolean> {
    return (await this.sign(ASK.OAUTH_WAIT, new PbWriter()))?.is === 'signed-in';
  }

  /** The page begins anew after it. */
  async signOut(): Promise<void> {
    await this.sign(ASK.LOGOUT, new PbWriter());
    this.anew();
  }

  /** The users of the service; `UserSet` of app.proto. */
  async users<R>(): Promise<R> {
    const b = await this.sign(ASK.USERS, new PbWriter());
    return parse(b?.is === 'done' ? b.json : '{}') as R;
  }

  async setUser(user: number, o: UserFields): Promise<void> {
    const w = new PbWriter();
    if (user) w.uint(1, user);
    if (o.name !== undefined) w.text(2, o.name);
    if (o.email !== undefined) w.text(3, o.email);
    if (o.password !== undefined) w.text(4, o.password);
    if (o.permissions !== undefined) w.text(5, o.permissions);
    if (o.active !== undefined) w.uint(7, o.active ? 1 : 2);
    if (o.mustChange !== undefined) w.bool(8, o.mustChange);
    await this.sign(ASK.USER_SET, w);
    const me = this.me();
    if (me?.user === user && o.name !== undefined) this.me.set({ ...me, name: o.name });
  }

  async removeUser(user: number): Promise<void> {
    await this.sign(ASK.USER_REMOVE, new PbWriter().uint(1, user));
  }

  private drop(): void {
    const s = this.socket;
    this.socket = null;
    s?.close();
  }

  private lost(): void {
    this.socket = null;
    if (this.state() === 'refused') return;
    this.failAll();
    this.me.set(null);
    if (!this.secret) {
      this.state.set('refused');
      return;
    }
    const n = this.attempt();
    const pause = PAUSES[Math.min(n, PAUSES.length - 1)]!;
    this.attempt.set(n + 1);
    this.retryAt.set(Date.now() + pause);
    this.state.set('lost');
    this.timer = window.setTimeout(() => this.connect(), pause);
  }

  private failAll(): void {
    const all = [...this.waiting.values()];
    this.waiting.clear();
    for (const w of all) w.bad(new VcolError(CODE.LOST, 'No connection to the service.'));
  }

  private hear(bytes: Uint8Array): void {
    let say;
    try {
      say = decodeSay(bytes);
    } catch {
      this.drop(); // nothing after a broken message can be trusted
      this.lost();
      return;
    }
    if (!say.id) {
      if (say.body?.is === 'changed') for (const f of this.listeners) f(say.body.changed);
      if (say.body?.is === 'signed-out') {
        this.me.set(null);
        this.put.set(say.body.text);
        this.cover();
        this.failAll();
      }
      if (say.body?.is === 'servers') for (const x of say.body.servers) this.serverMoved(x);
      return;
    }
    const w = this.waiting.get(say.id);
    if (!w) return; // stopped meanwhile
    if (say.body?.is === 'fail') {
      this.waiting.delete(say.id);
      w.bad(new VcolError(say.body.cut ? CODE.LOST : say.body.code, say.body.text, faultsOf(say.body.rows), say.body.cut === 2));
      return;
    }
    if (say.body) w.on(say.body);
    if (say.end) {
      this.waiting.delete(say.id);
      w.ok();
    }
  }

  /** The drives are only looked at so far, and something wants to write there: may it? The person is asked in the place where they are. */
  mayWrite: (() => Promise<boolean>) | null = null;

  protected send(kind: AskKind, body: PbWriter, on: (b: Body) => void, stop?: AbortSignal, waits = false): { id: number; promise: Promise<void> } {
    const id = ++this.last;
    const promise = new Promise<void>((ok, bad) => {
      const s = this.socket;
      if (stop?.aborted) return bad(new VcolError(CODE.STOPPED, 'Stopped.'));
      if (!s || !s.open) return bad(new VcolError(CODE.LOST, 'No connection to the service.'));
      const abort = (): void => {
        if (waits) {
          if (this.waiting.has(id)) this.tell(ASK.CANCEL, new PbWriter().uint(1, id));
          return; // what became of it, the service says: it may have been finished already
        }
        if (!this.waiting.delete(id)) return;
        this.tell(ASK.CANCEL, new PbWriter().uint(1, id));
        bad(new VcolError(CODE.STOPPED, 'Stopped.'));
      };
      const over = (): void => stop?.removeEventListener('abort', abort);
      const end = (e: Error): void => (over(), bad(e));
      const go = (again: boolean): void => {
        const s = this.socket;
        if (!s || !s.open) return end(new VcolError(CODE.LOST, 'No connection to the service.'));
        // refused before anything was done: after a yes the same is asked once more
        const no = (e: Error): void => {
          if (again || !this.mayWrite || !(e instanceof VcolError) || e.code !== CODE.PERM || !e.message.startsWith(LOOKS)) return end(e);
          this.mayWrite().then((yes) => (yes && !stop?.aborted ? go(true) : end(new VcolError(CODE.STOPPED, 'Nothing was written.'))), end);
        };
        this.waiting.set(id, { on, ok: () => (over(), ok()), bad: no });
        const loud = this.touched > this.told;
        if (loud) this.told = performance.now();
        s.send(encodeAsk(id, kind, body, this.signIn() && !loud));
      };
      stop?.addEventListener('abort', abort, { once: true });
      go(false);
    });
    return { id, promise };
  }

  /** Asks something whose answer interests nobody. */
  protected tell(kind: AskKind, body: PbWriter): void {
    this.send(kind, body, () => undefined).promise.catch(() => undefined);
  }

  /** `all`: also the files that exports make, not only .vcol. 'every': all files that can be looked at; on servers it is the same as `all`. */
  async list(folder: number, path: string, all: boolean | 'every' = false): Promise<readonly Entry[]> {
    let found: readonly Entry[] = [];
    const w = new PbWriter().uint(1, folder).text(2, path);
    if (all) w.bool(3, true);
    if (all === 'every') w.bool(4, true);
    await this.send(ASK.LIST, w, (b) => {
      if (b.is === 'entries') found = b.entries;
    }).promise;
    return found;
  }

  /** `protect`: a new file that only this service can read. */
  async open(folder: number, path: string, create = false, protect = false): Promise<number> {
    let file = 0;
    const w = new PbWriter().uint(1, folder).text(2, path);
    if (create) w.bool(3, true);
    if (create && protect) w.bool(5, true);
    await this.send(ASK.OPEN, w, (b) => {
      if (b.is === 'opened') file = b.file;
    }).promise;
    return file;
  }

  close(file: number): void {
    this.tell(ASK.CLOSE, new PbWriter().uint(1, file));
  }

  look(file: number, on: boolean): void {
    this.tell(ASK.LOOK, new PbWriter().uint(1, file).bool(2, on));
  }

  forget(file: number, result: number): void {
    this.tell(ASK.DROP, new PbWriter().uint(1, file).uint(2, result));
  }

  /** `vdb_do`; the JSON it gives, or null. */
  async do<R = unknown>(file: number, what: DoNumber, a?: string, o: { b?: string; change?: boolean } = {}): Promise<R | null> {
    const w = new PbWriter().uint(1, file).uint(2, what);
    if (a !== undefined) w.text(3, a);
    if (o.b !== undefined) w.text(4, o.b);
    if (o.change) w.bool(5, true);
    let json = '';
    await this.send(ASK.DO, w, (b) => {
      if (b.is === 'done') json = b.json;
    }).promise;
    return json ? (parse(json) as R) : null;
  }

  /** What was done to a file (utils/history). It is switched only on the computer where the file is. */
  async history<R>(file: number, what: 'state' | 'on' | 'off' | 'list', o: object = {}): Promise<R> {
    const w = new PbWriter().uint(1, file).uint(2, { state: 1, on: 2, off: 3, list: 4 }[what]).text(3, JSON.stringify(o));
    let json = '';
    await this.send(ASK.HISTORY, w, (b) => {
      if (b.is === 'done') json = b.json;
    }).promise;
    return parse(json) as R;
  }

  /** What was open the last time; the page's own text. Without a text: what was kept. */
  async lastTime(json?: string): Promise<string> {
    let kept = '';
    await this.send(ASK.LAST, json === undefined ? new PbWriter() : new PbWriter().text(1, json), (b) => {
      if (b.is === 'done') kept = b.json;
    }).promise;
    return kept;
  }

  /** When what waits is saved by itself (utils/autosave). It is refused for files of other computers. */
  async autosave(file: number, o: object = {}): Promise<AutosaveTimes> {
    let json = '';
    await this.send(ASK.AUTOSAVE, new PbWriter().uint(1, file).text(2, JSON.stringify({ do: 'show', ...o })), (b) => {
      if (b.is === 'done') json = b.json;
    }).promise;
    return parse(json) as AutosaveTimes;
  }

  /** A cluster of files: another file is named by its folder and path, as everywhere. */
  async node<R>(file: number, what: number, o: { folder?: number; path?: string; node?: string; name?: string } = {}): Promise<R | null> {
    const w = new PbWriter().uint(1, file).uint(2, what);
    if (o.folder) w.uint(3, o.folder);
    if (o.path !== undefined) w.text(4, o.path);
    if (o.node !== undefined) w.text(5, o.node);
    if (o.name) w.text(6, o.name);
    let json = '';
    await this.send(ASK.NODE, w, (b) => {
      if (b.is === 'done') json = b.json;
    }).promise;
    return json ? (parse(json) as R) : null;
  }

  /** Without `change` it goes to the thread of the service that cannot change anything. */
  async query(file: number, sql: string, o: QueryOptions = {}): Promise<Answer> {
    const w = new PbWriter().uint(1, file).text(2, sql);
    for (const p of o.params ?? []) w.message(3, encodeValue(p));
    if (o.change) w.bool(4, true);
    if (o.first) w.uint(5, o.first);
    if (o.keep) w.bool(6, true);
    if (o.database !== undefined) w.text(7, o.database);
    let head: Head | null = null;
    let tail: Tail | null = null;
    const batches: Batch[] = [];
    const q = this.send(
      ASK.QUERY,
      w,
      (b) => {
        if (b.is === 'head') head = b.head;
        else if (b.is === 'batch') batches.push(b.batch);
        else if (b.is === 'tail') tail = b.tail;
      },
      o.stop,
    );
    await q.promise;
    return { id: q.id, head, batches, tail };
  }

  async page(file: number, result: number, from: number, count: number, stop?: AbortSignal): Promise<readonly Batch[]> {
    const batches: Batch[] = [];
    await this.send(
      ASK.PAGE,
      new PbWriter().uint(1, file).uint(2, result).uint(3, from).uint(4, count),
      (b) => {
        if (b.is === 'batch') batches.push(b.batch);
      },
      stop,
    ).promise;
    return batches;
  }

  /** Sends a file or a folder to the service, for one work with it; its number there. */
  async take(file: number, source: Source, stop: AbortSignal, on: (done: number) => void): Promise<number> {
    let take = 0;
    const w = new PbWriter().uint(1, file).text(2, source.name).uint(3, source.size);
    if (source.folder) for (const f of source.files) w.message(4, new PbWriter().text(1, f.path).uint(2, f.data.size));
    await this.send(ASK.TAKE, w, (b) => {
      if (b.is === 'done') take = b.value;
    }).promise;
    let done = 0;
    const way: Promise<void>[] = [];
    try {
      for (const f of source.files) {
        for (let at = 0; at < f.data.size; at += PIECE) {
          const piece = new Uint8Array(await f.data.slice(at, at + PIECE).arrayBuffer());
          if (way.length >= AHEAD) await way.shift();
          const p = this.send(ASK.PART, new PbWriter().uint(1, file).uint(2, take).bytes(3, piece), () => undefined, stop).promise.then(() => on((done += piece.length)));
          p.catch(() => undefined); // it is heard below, in its turn
          way.push(p);
        }
      }
      await Promise.all(way);
    } catch (e) {
      this.leave(file, take);
      throw e;
    }
    return take;
  }

  /** The service forgets a file that was sent. */
  leave(file: number, take: number): void {
    this.tell(ASK.WORK, new PbWriter().uint(1, file).text(2, 'leave').uint(3, take));
  }

  /** Long work, one after the other in a thread of its own. Also when it is stopped this waits for the service: only that one knows whether it was finished before. */
  async work<R = unknown>(file: number, what: WorkName, o: WorkOptions = {}): Promise<R | null> {
    const w = new PbWriter().uint(1, file).text(2, what);
    if (o.take) w.uint(3, o.take);
    if (o.settings) w.text(4, JSON.stringify(o.settings));
    if (o.to) w.uint(5, o.to.folder).text(6, o.to.path);
    if (o.note) w.text(7, o.note);
    return this.long<R>(ASK.WORK, w, o);
  }

  /** The servers and the own keys. From then on the service tells of every change. */
  async servers(): Promise<{ readonly servers: readonly FarServer[]; readonly keys: readonly OwnKey[] }> {
    let found: { servers: readonly FarServer[]; keys: readonly OwnKey[] } = { servers: [], keys: [] };
    await this.send(ASK.SERVERS, new PbWriter(), (b) => {
      if (b.is === 'servers') found = b;
    }).promise;
    return found;
  }

  /** One step with a server. A password goes to the service and is kept nowhere here. */
  async server<R = unknown>(what: ServerStep, no: number, o: ServerFields = {}): Promise<R | null> {
    const w = new PbWriter().uint(1, SERVER_STEPS[what]);
    if (no) w.uint(2, no);
    if (o.name !== undefined) w.text(3, o.name);
    if (o.address) w.text(4, o.address);
    if (o.key) w.text(5, o.key);
    if (o.password) w.text(6, o.password);
    if (o.peer) w.text(7, o.peer);
    let json = '';
    await this.send(ASK.SERVER, w, (b) => {
      if (b.is === 'done') json = b.json;
    }).promise;
    return json ? (parse(json) as R) : null;
  }

  /** Drives and folders of this computer (common/pc/drives.ts). */
  computer<R>(at: { readonly folder: number; readonly path: string }, ask: object, stop?: AbortSignal): Promise<R> {
    return this.long(ASK.USE, new PbWriter().text(1, 'pc').uint(2, at.folder).text(3, at.path).text(4, JSON.stringify(ask)), { stop }) as Promise<R>;
  }

  /** Settings of the program that a page may see or change: {do: 'show'} or {do: 'set'} (backend/utils/app/use/tool.c). */
  settings(ask: object): Promise<unknown> {
    return this.long(ASK.USE, new PbWriter().text(1, 'settings').uint(2, 0).text(3, '').text(4, JSON.stringify(ask)), {});
  }

  /** Long work that began in a page, or a connection, that is gone. */
  async jobs(): Promise<readonly Left[]> {
    let left: readonly Left[] = [];
    await this.send(ASK.JOBS, new PbWriter(), (b) => {
      if (b.is === 'works') left = b.works;
    }).promise;
    return left;
  }

  /** From now on this page hears what becomes of it, as if it had begun it. */
  follow<R = unknown>(job: number, o: Pick<WorkOptions, 'stop' | 'on'> = {}): Promise<R | null> {
    return this.long<R>(ASK.FOLLOW, new PbWriter().uint(1, job), o);
  }

  /** Settles when there is a connection again: true, or when there will be none: false. */
  again(): Promise<boolean> {
    return new Promise((ok) => {
      const look = (): void => {
        const s = this.state();
        if (s === 'ready') ok(true);
        else if (s === 'refused') ok(false);
        else setTimeout(look, 100);
      };
      look();
    });
  }

  protected async long<R>(kind: AskKind, w: PbWriter, o: Pick<WorkOptions, 'stop' | 'on'>): Promise<R | null> {
    let json = '';
    try {
      await this.send(
        kind,
        w,
        (b) => {
          if (b.is === 'progress') o.on?.(b.progress);
          else if (b.is === 'done') json = b.json;
        },
        o.stop,
        true,
      ).promise;
    } catch (e) {
      throw o.stop?.aborted && e instanceof VcolError && e.message === 'stopped' ? new VcolError(CODE.STOPPED, 'Stopped.') : e;
    }
    return json ? (parse(json) as R) : null;
  }
}
