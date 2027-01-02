import { computed, signal } from '@angular/core';

/** What stands in the list "This computer": a drive, a folder that everybody has, or one that the service was started with. */
export interface Spot {
  /** Its number as a folder of the service. */
  readonly no: number;
  readonly kind: 'place' | 'disk' | 'usb' | 'network' | 'cd' | 'linux' | 'folder';
  readonly as: string;
  /** With the name that somebody gave the drive: "C: System". */
  readonly name: string;
  readonly system: string;
  readonly size: number;
  readonly free: number;
  readonly read_only: boolean;
  readonly state: 'here' | 'asking' | 'silent';
}
export interface Thing {
  readonly name: string;
  /** Below its spot, as the service wants it back; `name` is what people see. */
  readonly path: string;
  readonly kind: 'file' | 'folder' | 'link' | 'other';
  readonly size: number;
  readonly mtime: number;
  readonly hidden: boolean;
  /** It lies far away and is fetched when it is opened. */
  readonly cloud: boolean;
  /** Where a link leads. */
  readonly link: string;
  /** What this account may do with it: "rw", "r" or "". */
  readonly may: string;
}
export interface At {
  readonly folder: number;
  readonly path: string;
}
/** What is needed of a connection. The database app has one of its own. */
export interface Line {
  ask<R>(at: At, ask: { readonly do: string } & Readonly<Record<string, unknown>>, stop?: AbortSignal): Promise<R>;
  folders(): readonly string[];
  /** All files of a folder, as programs answer that do not know drives yet. */
  list(folder: number, path: string): Promise<readonly { readonly path: string; readonly folder: boolean; readonly size: number; readonly mtime: number }[]>;
}
interface Told {
  readonly whole: boolean;
  readonly can?: readonly string[];
  readonly places: readonly (Partial<Spot> & { readonly no: number; readonly name: string; readonly label?: string })[];
}
interface Listed {
  /** The way led through a link: where it really is. */
  readonly at?: At;
  readonly entries: readonly { readonly name: string; readonly kind: Thing['kind']; readonly size?: number; readonly mtime_ms?: number; readonly hidden?: boolean; readonly cloud?: boolean; readonly link?: string; readonly may?: string; readonly shown?: string }[];
  readonly next?: string;
}
const UNSUPPORTED = -14;
const REFUSED = -4;
/** Said once for the whole window, whoever asks. */
const changing = signal(false);
const STEP = 1000;
const KINDS = { place: '', disk: 'drive', usb: 'USB', network: 'network', cd: 'CD', linux: 'Linux', folder: '' } as const;
export const kindWord = (s: Spot): string => KINDS[s.kind];
const nameOf = (path: string): string => path.slice(path.lastIndexOf('/') + 1);

/**
 * The drives and folders of this computer. The system reads them; the service passes it on (.dmp/design/this-computer.md). Whole drives are only
 * told in the window of Vcol; elsewhere the folders that the service was started with stand here.
 */
export class Drives {
  readonly spots = signal<readonly Spot[]>([]);
  readonly looked = signal(false);
  /** Whole drives are in the list. */
  readonly whole = signal(false);
  private readonly can = signal<ReadonlySet<string>>(new Set());
  readonly drives = computed(() => this.spots().filter((s) => s.kind !== 'place' && s.kind !== 'folder'));
  readonly places = computed(() => this.spots().filter((s) => s.kind === 'place' || s.kind === 'folder'));
  /** false: what lies on the drives is only looked at. The service keeps it and refuses everything else. */
  readonly change = changing;
  private timer = 0;
  private round = 0;

  constructor(private readonly line: Line) {}

  /** What the program behind the page knows besides showing folders. */
  knows(what: string): boolean {
    return this.can().has(what);
  }
  nameOf(no: number): string {
    return this.spots().find((s) => s.no === no)?.name ?? '';
  }
  async turn(change: boolean): Promise<void> {
    this.change.set((await this.line.ask<{ change: boolean }>({ folder: 0, path: '' }, { do: 'may', change })).change);
  }
  /** `again`: drives that gave no answer are asked once more. */
  async look(again = false, tries = 0): Promise<void> {
    clearTimeout(this.timer);
    const round = ++this.round;
    let wrong: unknown = null;
    const t = await this.line.ask<Told>({ folder: 0, path: '' }, { do: 'drives', ...(again ? { again } : {}) }).catch((e: unknown) => {
      // else it is an older program, or a browser: there only the folders that Vcol was started with are shown
      if (![UNSUPPORTED, REFUSED].includes((e as { code?: number }).code ?? 0)) wrong = e;
      return null;
    });
    if (round !== this.round) return;
    const folders = (): Told['places'] => this.line.folders().map((name, no) => ({ no, name, kind: 'folder' }));
    this.whole.set(!!t?.whole);
    this.can.set(new Set(t ? (t.can ?? ['drives', 'list']) : []));
    // the folders that the person added stand before the drives, in every app
    const there = new Set(t?.places.map((p) => p.no));
    this.spots.set([...folders().filter((p) => !there.has(p.no)), ...(t?.places ?? [])].map(({ label, ...p }): Spot => ({ kind: 'folder', as: '', system: '', size: 0, free: 0, read_only: false, state: 'here', ...p, name: label ? `${p.name} ${label}` : p.name })));
    this.looked.set(true);
    if (this.knows('may')) this.change.set((await this.line.ask<{ change: boolean }>({ folder: 0, path: '' }, { do: 'may' })).change);
    if (wrong) throw wrong; // the folders are there all the same
    // a drive in the network may take long to answer; the others do not wait for it
    if (tries < 60 && this.spots().some((s) => s.state === 'asking')) this.timer = window.setTimeout(() => void this.look(false, tries + 1).catch(() => undefined), 1000);
  }
  /** `some` gets what has come so far, so that a large folder is there at once. `moved`: it lies elsewhere, and has to be asked for there. */
  async list(at: At, hidden: boolean, stop: AbortSignal, some: (all: readonly Thing[], more: boolean) => void, moved?: (at: At) => void): Promise<void> {
    const put = (name: string): string => (at.path ? `${at.path}/${name}` : name);
    if (!this.knows('list')) {
      const all = await this.line.list(at.folder, at.path);
      if (!stop.aborted) some(all.map((e): Thing => ({ name: nameOf(e.path), path: e.path, kind: e.folder ? 'folder' : 'file', size: e.size, mtime: e.mtime, hidden: false, cloud: false, link: '', may: '' })), false);
      return;
    }
    let all: Thing[] = [];
    let next: string | undefined;
    do {
      const r: Listed = await this.line.ask<Listed>(at, { do: 'list', most: STEP, hidden, ...(next === undefined ? {} : { next }) }, stop);
      if (stop.aborted) return;
      if (r.at && (r.at.folder !== at.folder || r.at.path !== at.path)) {
        if (moved) return moved(r.at);
        return this.list(r.at, hidden, stop, some);
      }
      all = all.concat(r.entries.map((e): Thing => ({ name: e.shown ?? e.name, path: put(e.name), kind: e.kind, size: e.size ?? 0, mtime: e.mtime_ms ?? 0, hidden: !!e.hidden, cloud: !!e.cloud, link: e.link ?? '', may: e.may ?? 'r' })));
      next = r.next;
      some(all, next !== undefined);
    } while (next !== undefined);
  }
}

/** What lies beside a file only because of Vcol: its versions (NAME.kept, and of NAME.vcol NAME.versions and NAME.ver.lku), and what is there while NAME.vcol is open. */
export function besideOf(names: readonly string[]): ReadonlySet<string> {
  const all = new Set(names);
  return new Set(names.filter((n) => {
    const [, open] = /^(.+\.vcol)\.(?:readers|readers\.next|lock|lock\.next|rows|wal|wal\.new|commit|ckpt)$/.exec(n) ?? [];
    if (open) return all.has(open);
    const [, of, end] = /^(.+)\.(kept|versions|ver\.lku)$/.exec(n) ?? [];
    return !!of && all.has(end === 'kept' ? of : `${of}.vcol`);
  }));
}
