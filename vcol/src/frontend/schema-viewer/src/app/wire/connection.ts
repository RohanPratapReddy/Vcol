import { Injectable, computed, signal } from '@angular/core';
import {
  ASK, AskKind, Batch, Body, Changed, DoNumber, Entry, Fault, Head, Param, Progress, Tail, decodeSay, encodeAsk, encodeValue,
  FarServer, Left, OwnKey,
} from './messages';
import { PbWriter } from './pb';

/** Codes below 0 are those of the service (`VU_E_..` in backend/utils/utils.h); above 0 they are this page's own. */
export const CODE = { NOTFOUND: -2, EXISTS: -3, PERM: -4, BUSY: -6, LIMIT: -11, CONFLICT: -12, LOST: 1, STOPPED: 2 } as const;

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
function parse(json: string): unknown {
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

export type LinkState = 'connecting' | 'ready' | 'lost' | 'refused';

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

/** What is sent: one file, or a folder with several. */
export interface Source {
  readonly name: string;
  readonly size: number;
  /** Their names have / between them. */
  readonly files: readonly { readonly path: string; readonly data: Blob }[];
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

const PAUSES = [500, 1000, 2000, 5000];

/** The one WebSocket to `vcol app`. Questions have numbers, answers come in any order. */
@Injectable({ providedIn: 'root' })
export class Connection {
  readonly state = signal<LinkState>('connecting');
  readonly folders = signal<readonly string[]>([]);
  readonly version = signal('');
  /** One more with every connection: numbers of files and results of an older one mean nothing any more. */
  readonly epoch = signal(0);
  readonly attempt = signal(0);
  readonly retryAt = signal(0);
  readonly ready = computed(() => this.state() === 'ready');

  private socket: WebSocket | null = null;
  private secret = '';
  private last = 0;
  private timer = 0;
  private readonly waiting = new Map<number, Waiting>();
  private readonly listeners = new Set<(c: Changed) => void>();
  /** Told by the service whenever one of them is in another state. */
  serverMoved: (s: FarServer) => void = () => undefined;

  start(): void {
    const code = location.hash.slice(1);
    // the code counts once; it does not stay in the address bar or the history
    if (code) history.replaceState(null, '', location.pathname);
    if (/^[0-9a-f]{32}$/.test(code)) this.connect(code);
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

  private connect(code = ''): void {
    clearTimeout(this.timer);
    this.drop();
    const s = new WebSocket(`ws://${location.host}/ws`, 'vcol-app-1');
    s.binaryType = 'arraybuffer';
    this.socket = s;
    s.onopen = () => {
      const hello = code ? new PbWriter().text(1, code) : new PbWriter().text(2, this.secret);
      this.send(ASK.HELLO, hello, (b) => {
        if (b.is !== 'welcome') return;
        this.secret = b.secret;
        store(b.secret);
        this.version.set(b.version);
        this.folders.set(b.folders);
      }).promise.then(
        () => {
          this.attempt.set(0);
          this.epoch.update((n) => n + 1);
          this.state.set('ready');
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
    s.onmessage = (e: MessageEvent<ArrayBuffer>) => {
      if (s === this.socket) this.hear(new Uint8Array(e.data));
    };
    s.onclose = () => {
      if (s === this.socket) this.lost();
    };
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
      this.socket?.close(); // nothing after a broken message can be trusted
      return;
    }
    if (!say.id) {
      if (say.body?.is === 'changed') for (const f of this.listeners) f(say.body.changed);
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

  private send(kind: AskKind, body: PbWriter, on: (b: Body) => void, stop?: AbortSignal, waits = false): { id: number; promise: Promise<void> } {
    const id = ++this.last;
    const promise = new Promise<void>((ok, bad) => {
      const s = this.socket;
      if (stop?.aborted) return bad(new VcolError(CODE.STOPPED, 'Stopped.'));
      if (!s || s.readyState !== WebSocket.OPEN) return bad(new VcolError(CODE.LOST, 'No connection to the service.'));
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
      this.waiting.set(id, { on, ok: () => (over(), ok()), bad: (e) => (over(), bad(e)) });
      stop?.addEventListener('abort', abort, { once: true });
      s.send(encodeAsk(id, kind, body));
    });
    return { id, promise };
  }

  /** Asks something whose answer interests nobody. */
  private tell(kind: AskKind, body: PbWriter): void {
    this.send(kind, body, () => undefined).promise.catch(() => undefined);
  }

  /** `all`: also the files that exports make, not only .vcol. */
  async list(folder: number, path: string, all = false): Promise<readonly Entry[]> {
    let found: readonly Entry[] = [];
    const w = new PbWriter().uint(1, folder).text(2, path);
    if (all) w.bool(3, true);
    await this.send(ASK.LIST, w, (b) => {
      if (b.is === 'entries') found = b.entries;
    }).promise;
    return found;
  }

  async open(folder: number, path: string, create = false): Promise<number> {
    let file = 0;
    await this.send(ASK.OPEN, (create ? new PbWriter().uint(1, folder).text(2, path).bool(3, true) : new PbWriter().uint(1, folder).text(2, path)), (b) => {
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

  private async long<R>(kind: AskKind, w: PbWriter, o: Pick<WorkOptions, 'stop' | 'on'>): Promise<R | null> {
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
