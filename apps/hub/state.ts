import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { later, plural, size, sum } from '../../packages/common/data';
import { Shell } from '../../packages/common/frame/shell';
import type { IconName } from '../../packages/common/ui/icons';
import { Link, Place, nameOf } from '../../packages/common/wire/link';
import { Servers } from '../database/src/app/state/servers';

/** What a file is, seen from its bytes. */
export type What = 'database' | 'dataset' | 'archive' | 'fs' | 'settings' | 'import' | 'other';
export type UseId = 'database' | 'dataset' | 'versions' | 'archive' | 'explorer' | 'terminal';

/** A file in one of the places, as the service has looked into it (backend/utils/app/use.c, `places`). */
export interface Known extends Place {
  readonly what: What;
  readonly size: number;
  readonly mtime: number;
  readonly versions: number;
  /** What its versions take. */
  readonly older?: number;
  /** Changed since the last version; null: nothing was. */
  readonly changed: { readonly rows?: number; readonly values?: number; readonly files?: number } | null;
  readonly tables?: number;
  readonly rows?: number;
  readonly pages?: number;
  readonly files?: number;
  readonly people?: number;
  /** Nobody can look into it without the password. */
  readonly closed?: boolean;
}
export interface Went {
  readonly use: UseId;
  readonly at?: Place;
  readonly what: string;
  readonly where: string;
  readonly time: number;
}
export interface Settings {
  readonly hidden: readonly UseId[];
  readonly begin: 'last' | 'start';
  readonly command: boolean;
  readonly terminal: 'tab' | 'below';
  readonly mode: 'look' | 'ask';
  readonly days: number;
  readonly lines: 'thin' | 'none';
  readonly opens: Readonly<Record<'database' | 'dataset' | 'archive' | 'fs', UseId>>;
  readonly text: { readonly md: 'md' | 'text' | 'hex'; readonly txt: 'text' | 'hex'; readonly picture: 'picture' | 'hex'; readonly signs: boolean; readonly wraps: boolean; readonly per: 8 | 16 | 32; readonly letters: string };
  /** Commands with a short name of their own. */
  readonly short: readonly { readonly name: string; readonly command: string }[];
}
export const FIRST: Settings = {
  hidden: [], begin: 'last', command: true, terminal: 'tab', mode: 'look', days: 30, lines: 'thin',
  opens: { database: 'database', dataset: 'dataset', archive: 'archive', fs: 'explorer' },
  text: { md: 'md', txt: 'text', picture: 'picture', signs: false, wraps: true, per: 16, letters: 'ascii' },
  short: [],
};
interface Kept {
  readonly settings?: Partial<Settings>;
  readonly went?: readonly Went[];
  readonly typed?: readonly { readonly command: string; readonly time: number }[];
}

export const SIGN: Readonly<Record<What, IconName>> = { database: 'db', dataset: 'chart', archive: 'box', fs: 'drive', settings: 'gear', import: 'doc', other: 'doc' };
export const WORD: Readonly<Record<What, string>> = { database: 'database', dataset: 'dataset', archive: 'archive', fs: 'file system', settings: 'settings', import: 'can be imported', other: '' };
export const inIt = (f: Known): string => {
  if (f.closed) return 'closed with a password';
  const parts = [f.tables ? plural(f.tables, 'table') : '', f.rows ? plural(f.rows, 'row') : '', f.pages ? plural(f.pages, 'page') : '', f.files === undefined ? '' : plural(f.files, 'file'), f.people ? plural(f.people, 'user') : ''].filter(Boolean);
  return parts.slice(0, 2).join(', ');
};
export const changedWords = (f: Known): string => {
  const c = f.changed;
  return c ? [c.values ? plural(c.values, 'value') : '', c.rows ? plural(c.rows, 'row') : '', c.files ? plural(c.files, 'file') : ''].filter(Boolean).join(', ') || 'changed' : 'nothing';
};
/** Questions about all places together name none. */
export const ALL: Place = { folder: 0, path: '' };
export const same = (a: Place | null | undefined, b: Place | null | undefined): boolean => !!a && !!b && a.folder === b.folder && a.path === b.path;

/** What the hub knows about all files, and what this person has set. The service keeps it; nothing of it lies in the browser. */
@Injectable({ providedIn: 'root' })
export class Hub {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly servers = inject(Servers);
  readonly files = signal<readonly Known[]>([]);
  readonly looked = signal(false);
  readonly settings = signal<Settings>(FIRST);
  readonly went = signal<readonly Went[]>([]);
  readonly typed = signal<readonly { readonly command: string; readonly time: number }[]>([]);
  readonly read = signal(false);
  private written = '';
  private readonly write = later(700, () => void this.keep());

  readonly vcol = computed(() => this.files().filter((f) => f.what !== 'import' && f.what !== 'other'));
  readonly open = computed(() => this.files().filter((f) => f.changed));
  readonly bytes = computed(() => (['database', 'dataset', 'archive', 'fs'] as const).map((w) => [w, sum(this.files().filter((f) => f.what === w).map((f) => f.size))] as const));

  constructor() {
    effect(() => {
      this.settings();
      this.went();
      this.typed();
      if (this.read()) untracked(this.write);
    });
  }

  ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, at: Place = ALL, stop?: AbortSignal): Promise<R> {
    return this.link.use<R>('places', at, q, { stop });
  }
  async begin(): Promise<void> {
    const k = await this.shell.try(() => this.ask<Kept | null>({ do: 'kept' }));
    if (k) {
      const s = k.settings ?? {};
      this.settings.set({ ...FIRST, ...s, opens: { ...FIRST.opens, ...s.opens }, text: { ...FIRST.text, ...s.text } });
      this.went.set(k.went ?? []);
      this.typed.set(k.typed ?? []);
    }
    // what could not be read is not written over
    if (k !== undefined) this.read.set(true);
    void this.look();
  }
  async look(): Promise<void> {
    const r = await this.shell.try(() => this.ask<{ files: readonly Known[] }>({ do: 'files' }));
    if (r) this.files.set(r.files);
    this.looked.set(true);
  }
  private async keep(): Promise<void> {
    const text = JSON.stringify({ settings: this.settings(), went: this.went(), typed: this.typed() });
    if (text === this.written) return;
    if ((await this.shell.try(() => this.ask({ do: 'keep', text }).then(() => true))) !== undefined) this.written = text;
  }
  set(o: Partial<Settings>): void {
    this.settings.update((s) => ({ ...s, ...o }));
  }
  /** Where this person was, newest first, each file once for each use. */
  was(w: Omit<Went, 'time'>): void {
    this.went.update((all) => [{ ...w, time: Date.now() }, ...all.filter((x) => !(x.use === w.use && (w.at ? same(x.at, w.at) : !x.at)))].slice(0, 20));
  }
  ran(command: string): void {
    this.typed.update((all) => [{ command, time: Date.now() }, ...all.filter((x) => x.command !== command)].slice(0, 200));
  }
  of(at: Place): Known | undefined {
    return this.files().find((f) => same(f, at));
  }
  /** The files of one folder, with those below it. */
  below(at: Place): readonly Known[] {
    return this.files().filter((f) => f.folder === at.folder && (!at.path || f.path.startsWith(`${at.path}/`)));
  }
  placeWords(f: Place): string {
    const folder = this.servers.nameOf(f.folder);
    const k = f.path.lastIndexOf('/');
    return k < 0 ? folder : `${folder}/${f.path.slice(0, k)}`;
  }
  /** How a command names the file. */
  arg(f: Place): string {
    const t = nameOf(f.path);
    return /[\s"'$\\*?()&|;<>]/.test(t) ? `"${t.replace(/(["\\$`])/g, '\\$1')}"` : t;
  }
  room(): string {
    return size(sum(this.files().map((f) => f.size)));
  }
}
