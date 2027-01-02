import { computed, signal } from '@angular/core';
import { byName, ending, sum } from '../data';
import { CODE, VcolError } from '../wire/connection';
import { Link, Place, UseOptions, aboveOf, nameOf } from '../wire/link';

/** What the file is used as. It decides the words and which sheets there are. 'file': any that Vcol did not make. */
export type Sort = 'dataset' | 'database' | 'archive' | 'fs' | 'file';
/** What the service says about a file without looking through all of its versions. */
export interface Brief {
  readonly sort: Sort;
  readonly versions: number;
  readonly note: string;
  readonly time: number;
  /** Changes since the newest version; 0: none. */
  readonly changes: number;
  readonly bytes: number;
  /** The file is not there any more, or cannot be read: only its versions. */
  readonly gone?: boolean;
  readonly damaged?: boolean;
  /** The folder or file that holds the versions. */
  readonly where?: string;
}

export interface TableChange {
  readonly table: string;
  readonly database?: string;
  readonly was?: string;
  readonly new?: boolean;
  readonly gone?: boolean;
  readonly renamed?: boolean;
  readonly rules?: boolean;
  readonly rows_in: number;
  readonly rows_out: number;
  readonly cells: number;
  readonly columns_in: number;
  readonly columns_out: number;
}
export interface Version {
  readonly version: number;
  readonly parent: number | null;
  readonly time: number;
  readonly branch: string;
  readonly note: string;
  readonly author: string;
  readonly keep: boolean;
  readonly complete: boolean;
  readonly rows: number;
  readonly tables: number;
  readonly columns: number;
  readonly bytes: number;
  readonly file_bytes: number;
  /** Of any file: what its content is. */
  readonly sha256?: string;
  readonly labels: readonly string[];
  readonly changes: readonly TableChange[];
}
export interface Trial {
  readonly index: number;
  readonly name: string;
  readonly newest: number;
  readonly prime: string | null;
  readonly stands: number | null;
  readonly forward: number;
  readonly backward: number;
  readonly versions: number;
  readonly open: boolean;
  readonly protected: boolean;
  readonly closed: boolean;
  readonly time: number;
  readonly made: number;
}
export interface Status {
  readonly branch: string;
  readonly version: number;
  readonly changed: boolean;
  /** Something is being taken over and waits for decisions. */
  readonly merge: boolean;
  readonly tables: readonly TableChange[];
}
export interface TableOf {
  readonly database: string;
  readonly table: string;
  readonly rows: number;
  readonly columns: readonly (string | { readonly name: string; readonly type?: string })[];
  readonly rules: unknown;
}
export type Cell = string | number | boolean | null;
export type Spot =
  | { readonly sign: '+' | '-'; readonly row: number; readonly values: Readonly<Record<string, Cell>> }
  | { readonly sign: '~'; readonly row: number; readonly row_before: number; readonly column: string; readonly before: Cell; readonly after: Cell };
export interface Compared {
  readonly same: boolean;
  readonly details: { readonly tables: readonly TableChange[]; readonly rows?: readonly { readonly database: string; readonly table: string; readonly places: readonly Spot[] }[] } | null;
}
/** What the values of one column are, in one version. */
export interface ColumnFacts {
  readonly name: string;
  readonly type: string;
  readonly rows: number;
  readonly empty: number;
  readonly different: number | null;
  readonly least: Cell;
  readonly most: Cell;
  readonly sum: number | null;
  readonly mean: number | null;
}
export interface FileOf {
  readonly path: string;
  readonly kind: string;
  readonly size: number;
  readonly mtime_ms?: number;
  readonly content?: number | string;
  readonly id?: number;
  readonly mode?: number;
  readonly perm?: number;
  readonly owner?: string | number;
  readonly group?: string | number;
  readonly by?: string;
}
export interface FileChange {
  readonly path: string;
  readonly what: 'new' | 'changed' | 'gone' | 'rights';
  readonly was: FileOf | null;
  readonly now: FileOf | null;
}
export interface Clash {
  readonly n: number;
  readonly kind: string;
  readonly database: string;
  readonly table: string;
  readonly row: number | null;
  readonly column: string | null;
  readonly before: Cell;
  readonly ours: Cell;
  readonly theirs: Cell;
  readonly take: 'ours' | 'theirs' | { readonly value: string } | null;
}
export interface Taken {
  readonly version: number | null;
  readonly versions: number;
  readonly conflicts: number;
  readonly waits: boolean;
  readonly forward: boolean;
  readonly details?: { readonly count?: number; readonly versions?: readonly number[]; readonly bytes?: number; readonly rows?: number };
}
/** Changes that were put aside to go on without them. */
export interface Aside {
  readonly name: string;
  readonly branch: string;
  readonly version: number;
  readonly time: number;
  readonly note: string;
}
/** The file as it is now, in place of a version. */
export const NOW = 0;
type Ask = { readonly do: string } & Readonly<Record<string, unknown>>;

const same = (a: FileOf, b: FileOf): boolean => a.kind === b.kind && a.size === b.size && (a.content !== undefined && a.content === b.content || a.mtime_ms === b.mtime_ms);
const rights = (f: FileOf): string => [f.mode ?? '', f.perm ?? '', f.owner ?? '', f.group ?? ''].join(':');
/** Which files are different, by their names. */
export function filesBetween(was: readonly FileOf[], now: readonly FileOf[]): readonly FileChange[] {
  const old = new Map(was.map((f) => [f.path, f]));
  const out: FileChange[] = [];
  for (const f of now) {
    const o = old.get(f.path);
    old.delete(f.path);
    if (f.kind === 'folder' && (!o || rights(o) === rights(f))) continue;
    if (!o) out.push({ path: f.path, what: 'new', was: null, now: f });
    else if (f.kind !== 'folder' && !same(o, f)) out.push({ path: f.path, what: 'changed', was: o, now: f });
    else if (rights(o) !== rights(f)) out.push({ path: f.path, what: 'rights', was: o, now: f });
  }
  for (const o of old.values()) if (o.kind !== 'folder') out.push({ path: o.path, what: 'gone', was: o, now: null });
  return out.sort((a, b) => a.path.localeCompare(b.path, 'en', { numeric: true }));
}

/** One file with all versions of it. */
export class Family {
  /** null: not looked yet. */
  readonly has = signal<boolean | null>(null);
  readonly list = signal<readonly Version[]>([]);
  readonly trials = signal<readonly Trial[]>([]);
  readonly status = signal<Status | null>(null);
  /** Versions are there, but the list of them is not. */
  readonly lost = signal(false);
  /** The file itself is not there any more. Its versions are. */
  readonly gone = signal(false);
  /** The file is there but cannot be read any more; its versions can. '': it is whole. */
  readonly broken = signal('');
  /** It seems to have had this name before: its versions still lie there. */
  readonly was = signal('');
  /** Files of the same folder that are gone, but whose versions lie there. Asked for only when this one has none. */
  readonly strays = signal<readonly string[]>([]);
  readonly count = computed(() => this.list().length);
  readonly newest = computed(() => this.list()[0] ?? null);
  readonly main = computed(() => this.trials().find((t) => t.prime === null)?.name ?? 'main');
  readonly copies = computed(() => this.trials().filter((t) => t.prime !== null));
  readonly room = computed(() => sum(this.list().map((v) => v.file_bytes)));
  private readonly lists = new Map<string, Promise<readonly FileOf[]>>();

  constructor(
    readonly link: Link,
    readonly sort: Sort,
    readonly place: Place,
  ) {}
  get name(): string {
    return nameOf(this.place.path);
  }
  get files(): boolean {
    return this.sort === 'archive' || this.sort === 'fs' || this.sort === 'file';
  }
  /** A file that Vcol did not make: a version of it is the file itself, as it was. */
  get one(): boolean {
    return this.sort === 'file';
  }
  /** What one version is called for this use. */
  get word(): string {
    return this.sort === 'archive' ? 'packing' : this.sort === 'fs' ? 'state' : 'version';
  }
  get kind(): string {
    return this.sort === 'fs' ? 'file system' : this.sort;
  }
  ask<R>(q: Ask, o: UseOptions = {}): Promise<R> {
    return this.link.use<R>('versions', this.place, q, o);
  }
  async load(): Promise<void> {
    let gone = false;
    let broken = '';
    // a file that is not there, or damaged, needs its versions most
    const now = async (): Promise<Status | null> => {
      try {
        return await this.ask<Status>({ do: 'status' });
      } catch (e) {
        if (!(e instanceof VcolError) || e.quiet || e.code === CODE.PERM || e.code === CODE.BUSY) throw e;
        if (e.code === CODE.NOTFOUND) gone = true;
        else broken = e.message;
        return null;
      }
    };
    try {
      const has = await this.ask<boolean>({ do: 'is' });
      if (has) {
        const [list, trials, status] = await Promise.all([this.ask<readonly Version[]>({ do: 'list' }), this.ask<readonly Trial[]>({ do: 'branches' }), now()]);
        this.list.set(list);
        this.trials.set(trials);
        this.status.set(status);
      } else {
        this.list.set([]);
        this.trials.set([]);
        this.status.set(null);
      }
      const lost = has ? null : await this.ask<{ lost: number; was?: string }>({ do: 'lost' });
      this.was.set(lost?.was ?? '');
      this.lost.set(!!lost && lost.lost > 0 && !lost.was);
      this.strays.set(has || !this.one || lost?.was ? [] : await this.astray());
      this.has.set(has);
    } catch (e) {
      if (e instanceof VcolError && e.code === CODE.NOTFOUND) this.has() && this.one ? (gone = true) : this.has.set(false);
      else throw e;
    } finally {
      this.gone.set(gone);
      this.broken.set(broken);
      this.lists.delete(String(NOW));
    }
  }
  private async astray(): Promise<readonly string[]> {
    const at = { folder: this.place.folder, path: aboveOf(this.place.path) };
    const names = await this.link.use<{ readonly entries: readonly { readonly name: string }[] }>('pc', at, { do: 'list', most: 5000, hidden: true }).then((r) => r.entries.map((e) => e.name), () => this.link.list(at.folder, at.path, 'every').then((l) => l.map((e) => nameOf(e.path)), () => []));
    const all = new Set(names);
    const end = ending(this.name);
    // one with the same ending is the likely one
    return names.filter((n) => n.endsWith('.kept') && !all.has(n.slice(0, -5))).map((n) => n.slice(0, -5)).sort((a, b) => Number(ending(b) === end) - Number(ending(a) === end) || a.localeCompare(b));
  }
  find(version: number): Version | undefined {
    return this.list().find((v) => v.version === version);
  }
  /** What a person calls it. */
  called(version: number): string {
    return version === NOW ? 'now' : this.find(version)?.note.split('\n')[0] || `${this.word} ${version}`;
  }
  /** The name other programs can ask for. */
  label(v: Version): string {
    return v.labels[0] ? `${this.name}@${v.labels[0]}` : `${this.name}@${v.version}`;
  }
  compare(from: number, to: number, o: { table?: string; database?: string; rows?: boolean; most?: number } = {}): Promise<Compared> {
    return this.ask<Compared>({ do: 'diff', from, ...(to === NOW ? { work: '' } : { to }), ...o });
  }
  tables(version: number): Promise<readonly TableOf[]> {
    return this.ask({ do: 'tables', ...(version === NOW ? { now: true } : { version }) });
  }
  facts(version: number, table: string, database = ''): Promise<readonly ColumnFacts[]> {
    return this.ask({ do: 'columns', ...(version === NOW ? { now: true } : { version }), table, database });
  }
  rows(version: number, table: string, o: { database?: string; start?: number; count?: number; rows?: readonly number[] }): Promise<{ readonly columns: readonly string[]; readonly rows: readonly (readonly Cell[])[] }> {
    return this.ask({ do: 'rows', ...(version === NOW ? { now: true } : { version }), table, ...o });
  }
  /** All files of a version of an archive or a file system. */
  names(version: number): Promise<readonly FileOf[]> {
    if (this.one) return this.alone(version).then((f) => [f]);
    const key = String(version);
    let l = this.lists.get(key);
    if (!l) {
      l = this.sort === 'archive' ? this.link.use('archive', this.place, { do: 'list', depth: 0, most: 200_000, ...(version ? { at: version } : {}) }) : this.link.use('fs', this.place, { do: 'walk', path: '/', most: 200_000, ...(version ? { at: version } : {}) });
      this.lists.set(key, l);
      l.catch(() => this.lists.delete(key));
    }
    return l;
  }
  /** The file as the only one in the list of a version. */
  private async alone(version: number): Promise<FileOf> {
    const v = this.find(version);
    if (v) return { path: this.name, kind: 'file', size: v.bytes, mtime_ms: v.time, content: v.sha256 ?? `version ${v.version}` };
    const [now, s] = await Promise.all([this.link.use<{ size: number; mtime: number }>('file', this.place, { do: 'facts' }), this.ask<Status>({ do: 'status' })]);
    const last = this.find(s.version);
    return { path: this.name, kind: 'file', size: now.size, mtime_ms: now.mtime, content: !s.changed && last ? (last.sha256 ?? `version ${last.version}`) : 'now' };
  }
  async between(from: number, to: number): Promise<readonly FileChange[]> {
    const [a, b] = await Promise.all([this.names(from), this.names(to)]);
    return filesBetween(a, b);
  }
  bytesOf(version: number, path: string, stop?: AbortSignal): Promise<Uint8Array<ArrayBuffer>> {
    return this.link.useBytes('file', this.place, { do: 'read', ...(this.inside(version, path) ? { inside: this.inside(version, path) } : {}) }, { stop });
  }
  /** How a file of an older version is named to the service. */
  inside(version: number, path: string): string {
    return this.one ? (version ? `@${version}:` : '') : version ? `@${version}:${path}` : path;
  }
}
export const tableName = (t: { readonly database?: string; readonly table: string }): string => (t.database ? `${t.database}.${t.table}` : t.table);
export const columnName = (c: TableOf['columns'][number]): string => (typeof c === 'string' ? c : c.name);
export const shown = (c: Cell | undefined): string => (c === null || c === undefined ? '' : typeof c === 'number' && !Number.isInteger(c) ? String(Math.round(c * 1e6) / 1e6) : String(c));
export const sortTables = <T extends { readonly table: string }>(all: readonly T[]): readonly T[] => [...all].sort((a, b) => byName({ name: a.table }, { name: b.table }));
/** "42 new, 3 changed": what a version did to the rows. */
export function did(changes: readonly TableChange[]): { readonly in: number; readonly out: number; readonly cells: number; readonly shape: string } {
  const news = changes.filter((c) => c.new).length;
  const cols = sum(changes.filter((c) => !c.new && !c.gone).map((c) => c.columns_in));
  const gone = changes.filter((c) => c.gone).length;
  const lost = sum(changes.filter((c) => !c.gone).map((c) => c.columns_out));
  const rules = changes.filter((c) => c.rules && !c.new).length;
  const p = (n: number, w: string, end: string): string[] => (n ? [`${n} ${w}${n > 1 ? 's' : ''} ${end}`] : []);
  return { in: sum(changes.map((c) => c.rows_in)), out: sum(changes.map((c) => c.rows_out)), cells: sum(changes.map((c) => c.cells)), shape: [...p(news, 'table', 'new'), ...p(gone, 'table', 'gone'), ...p(cols, 'column', 'new'), ...p(lost, 'column', 'gone'), ...p(rules, 'rule', 'changed')].join(', ') || 'the same' };
}
