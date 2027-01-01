import { Injectable } from '@angular/core';
import { CODE, Connection, VcolError, WorkOptions, parse } from './connection';
import { ASK } from './messages';
import { PbWriter } from './pb';

/** Where a file is: a folder of the service, and the way below it. */
export interface Place {
  readonly folder: number;
  readonly path: string;
}
export const nameOf = (path: string): string => path.slice(path.lastIndexOf('/') + 1);
export const aboveOf = (path: string): string => path.slice(0, Math.max(0, path.lastIndexOf('/')));
export const under = (above: string, name: string): string => (above ? `${above}/${name}` : name);

/** Which part of the engine a question is for (backend/utils/app/use.c). */
export type UseOf = 'pc' | 'places' | 'file' | 'archive' | 'fs' | 'versions' | 'pages' | 'git' | 'package' | 'config' | 'drop' | 'database' | 'perms' | 'blocks' | 'seal' | 'sign' | 'set' | 'folder' | 'many' | 'age' | 'about' | 'tree' | 'machine' | 'graphs' | 'copies' | 'addons' | 'identity' | 'filelog' | 'descriptions';
export interface UseOptions {
  /** Another file on the disk: what is packed, where it is unpacked. */
  readonly to?: Place;
  readonly data?: Uint8Array;
  readonly stop?: AbortSignal;
  readonly on?: WorkOptions['on'];
}
/** What a viewer works with (backend/utils/viewing). */
export type ViewKind = 'markdown' | 'text' | 'hex' | 'docx' | 'pdf' | 'data';
export interface ViewOpen {
  readonly at?: Place;
  /** A file inside the file at `at`: in an archive, a file system, or a cell. */
  readonly inside?: string;
  readonly kind?: ViewKind;
  readonly change?: boolean;
  readonly make?: boolean;
  readonly password?: string;
  /** How a table is read: separator, header, sheet. */
  readonly more?: object;
  /** What LibreOffice made to be looked at. */
  readonly copy?: string;
}
export const PROGRAM = { office: 1, ffmpeg: 2, git: 3 } as const;
export type Program = keyof typeof PROGRAM;
const OUTSIDE = { state: 1, on: 2, off: 3, can: 4, info: 5, wave: 6, frame: 7, look: 8, convert: 9, read: 10, close: 11, git: 12 } as const;
const LINKS = { apps: 1, open: 2, list: 3, state: 4, take: 5, close: 6 } as const;
const TERM = { open: 1, keys: 2, size: 3, end: 4 } as const;
export interface Terminal {
  readonly over: Promise<void>;
  keys(text: string): void;
  size(cols: number, rows: number): void;
  end(): void;
}
const PIECE = 1 << 20;

/** The connection, with the questions of all five uses. */
@Injectable({ providedIn: 'root' })
export class Link extends Connection {
  /** Asked before a file is opened to be changed (common/pc/computer.ts). */
  allowed: ((at: Place) => Promise<boolean>) | null = null;
  private views = 0;
  private terms = 0;

  folderName(n: number): string {
    return this.folders()[n] ?? this.spots().get(n) ?? '';
  }
  private useOf(of: UseOf, at: Place, ask: object, o: UseOptions): PbWriter {
    const w = new PbWriter().text(1, of).uint(2, at.folder).text(3, at.path).text(4, JSON.stringify(ask));
    if (o.to) w.uint(5, o.to.folder).text(6, o.to.path);
    if (o.data) w.bytes(7, o.data);
    return w;
  }

  /** `ask` as the engine wants it, without the name of the file: the service puts that in, and refuses it from here. */
  async use<R>(of: UseOf, at: Place, ask: { readonly do: string } & Readonly<Record<string, unknown>>, o: UseOptions = {}): Promise<R> {
    return (await this.long<R>(ASK.USE, this.useOf(of, at, ask, o), o)) as R;
  }

  /** The same for answers that are bytes. */
  async useBytes(of: UseOf, at: Place, ask: { readonly do: string } & Readonly<Record<string, unknown>>, o: UseOptions = {}): Promise<Uint8Array<ArrayBuffer>> {
    return this.gather(ASK.USE, this.useOf(of, at, ask, o), o.stop);
  }

  private async gather(kind: (typeof ASK)['USE' | 'EXTERN'], w: PbWriter, stop?: AbortSignal): Promise<Uint8Array<ArrayBuffer>> {
    const parts: Uint8Array[] = [];
    let n = 0;
    await this.send(kind, w, (b) => {
      if (b.is !== 'bytes') return;
      parts.push(b.data.slice()); // the message it came in is let go
      n += b.data.length;
    }, stop).promise;
    const all = new Uint8Array(n);
    let at = 0;
    for (const p of parts) {
      all.set(p, at);
      at += p.length;
    }
    return all;
  }

  private async json<R>(kind: (typeof ASK)['VIEW' | 'LINK' | 'EXTERN'], w: PbWriter, stop?: AbortSignal): Promise<R> {
    let json = '';
    await this.send(kind, w, (b) => {
      if (b.is === 'done') json = b.json;
    }, stop).promise;
    return (json ? parse(json) : null) as R;
  }

  async viewOpen<S>(o: ViewOpen): Promise<{ readonly view: number; readonly kind: ViewKind; readonly state: S }> {
    if (o.change && o.at && this.allowed && !(await this.allowed(o.at))) throw new VcolError(CODE.STOPPED, 'Stopped.');
    const no = ++this.views;
    const w = new PbWriter().uint(1, no).uint(2, 1);
    if (o.at) w.uint(3, o.at.folder).text(4, o.at.path);
    if (o.inside) w.text(5, o.inside);
    if (o.kind) w.text(6, o.kind);
    if (o.change) w.bool(7, true);
    if (o.make) w.bool(8, true);
    if (o.password) w.text(10, o.password);
    if (o.more) w.text(11, JSON.stringify(o.more));
    if (o.copy) w.text(12, o.copy);
    const b = await this.json<{ kind: ViewKind; state: S }>(ASK.VIEW, w);
    return { view: no, kind: b.kind, state: b.state };
  }

  view<R>(view: number, ask: object, to?: Place, stop?: AbortSignal): Promise<R> {
    const w = new PbWriter().uint(1, view).uint(2, 2).text(11, JSON.stringify(ask));
    if (to) w.uint(3, to.folder).text(4, to.path);
    return this.json<R>(ASK.VIEW, w, stop);
  }

  /** `drop`: what is not saved is thrown away. Else it is refused when there is something. */
  async viewClose(view: number, drop = false): Promise<void> {
    const w = new PbWriter().uint(1, view).uint(2, 3);
    if (drop) w.bool(7, true);
    await this.json(ASK.VIEW, w);
  }

  viewKind(at: Place, inside = ''): Promise<{ readonly kind: string; readonly as: string; readonly sure: boolean }> {
    const w = new PbWriter().uint(2, 4).uint(3, at.folder).text(4, at.path);
    if (inside) w.text(5, inside);
    return this.json(ASK.VIEW, w);
  }

  /** Something about a text that is no file, such as Markdown that is being written. */
  viewText<R>(kind: 'markdown' | 'text' | 'hex', ask: object): Promise<R> {
    return this.json(ASK.VIEW, new PbWriter().uint(2, 5).text(6, kind).text(11, JSON.stringify(ask)));
  }

  /** Searching with patterns. `of`: 0 for a question about no file; the others are in common/find/patterns.ts. */
  async search<R>(of: number, at: Place | null, ask: { readonly do: string } & Readonly<Record<string, unknown>>, stop?: AbortSignal): Promise<R> {
    const w = new PbWriter().uint(1, of).text(4, JSON.stringify(ask));
    if (at) w.uint(2, at.folder).text(3, at.path);
    return (await this.long<R>(ASK.SEARCH, w, { stop })) as R;
  }

  /** Files that are open in another program of this computer. */
  link<R>(what: keyof typeof LINKS, o: { at?: Place; inside?: string; app?: string; name?: string; edit?: boolean; copy?: string; force?: boolean } = {}): Promise<R> {
    const w = new PbWriter().uint(2, LINKS[what]);
    if (o.at) w.uint(1, o.at.folder).text(3, o.at.path);
    if (o.inside) w.text(4, o.inside);
    if (o.app) w.text(5, o.app);
    if (o.name) w.text(6, o.name);
    if (o.edit) w.bool(7, true);
    if (o.copy) w.text(8, o.copy);
    if (o.force) w.bool(9, true);
    return this.json(ASK.LINK, w);
  }

  /** The LibreOffice and the ffmpeg of this computer, when the person has switched them on. */
  outside<R>(program: Program, what: Exclude<keyof typeof OUTSIDE, 'read' | 'convert' | 'git'>, o: { at?: Place; ask?: object; copy?: string; stop?: AbortSignal } = {}): Promise<R> {
    const w = new PbWriter().uint(1, PROGRAM[program]).uint(2, OUTSIDE[what]);
    if (o.at) w.uint(3, o.at.folder).text(4, o.at.path);
    if (o.ask) w.text(7, JSON.stringify(o.ask));
    if (o.copy) w.text(8, o.copy);
    return this.json(ASK.EXTERN, w, o.stop);
  }

  convert<R>(program: Program, at: Place, to: Place, ask: object, o: Pick<WorkOptions, 'stop' | 'on'> = {}): Promise<R | null> {
    const w = new PbWriter().uint(1, PROGRAM[program]).uint(2, OUTSIDE.convert).uint(3, at.folder).text(4, at.path).uint(5, to.folder).text(6, to.path).text(7, JSON.stringify(ask));
    return this.long<R>(ASK.EXTERN, w, o);
  }

  /** Code in a file system, kept with the git of this computer (backend/utils/versioning/external/git/git.h). `to`: a file or folder of this computer. */
  git<R>(at: Place, ask: { readonly do: string } & Readonly<Record<string, unknown>>, o: { readonly to?: Place; readonly stop?: AbortSignal } = {}): Promise<R> {
    const w = new PbWriter().uint(1, PROGRAM.git).uint(2, OUTSIDE.git).uint(3, at.folder).text(4, at.path);
    if (o.to) w.uint(5, o.to.folder).text(6, o.to.path);
    return this.json<R>(ASK.EXTERN, w.text(7, JSON.stringify(ask)), o.stop);
  }

  /**
   * `vcol tui` in a terminal of its own, on the computer of the service. It takes no other program: there is no shell here.
   * `over` settles when it has ended.
   */
  terminal(o: { readonly at?: Place; readonly ask?: boolean; readonly cols: number; readonly rows: number; readonly said: (b: Uint8Array) => void }): Terminal {
    const no = ++this.terms;
    const w = new PbWriter().uint(1, no).uint(2, TERM.open).uint(3, o.cols).uint(4, o.rows);
    if (o.at) w.uint(5, o.at.folder).text(6, o.at.path);
    if (o.ask) w.uint(8, 1);
    const over = this.send(ASK.TERM, w, (b) => b.is === 'bytes' && o.said(b.data)).promise;
    return {
      over,
      keys: (t) => this.tell(ASK.TERM, new PbWriter().uint(1, no).uint(2, TERM.keys).bytes(7, new TextEncoder().encode(t))),
      size: (cols, rows) => this.tell(ASK.TERM, new PbWriter().uint(1, no).uint(2, TERM.size).uint(3, cols).uint(4, rows)),
      end: () => this.tell(ASK.TERM, new PbWriter().uint(1, no).uint(2, TERM.end)),
    };
  }

  /** The bytes of a copy that `frame` or `look` made. */
  async copyBytes(program: Program, copy: string, bytes: number, stop?: AbortSignal): Promise<Uint8Array<ArrayBuffer>> {
    const all = new Uint8Array(bytes);
    let at = 0;
    while (at < bytes) {
      const p = await this.gather(ASK.EXTERN, new PbWriter().uint(1, PROGRAM[program]).uint(2, OUTSIDE.read).text(8, copy).uint(9, at).uint(10, PIECE), stop);
      if (!p.length) throw new VcolError(CODE.NOTFOUND, 'The copy ends too early.');
      all.set(p, at);
      at += p.length;
    }
    return all;
  }
}
