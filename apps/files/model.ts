import { computed, signal } from '@angular/core';
import { byName } from '../../packages/common/data';
import { CODE, VcolError } from '../../packages/common/wire/connection';
import { Link, Place, UseOptions, nameOf, under } from '../../packages/common/wire/link';

export const RIGHTS = ['read', 'write', 'append', 'delete', 'execute', 'export', 'write-acl', 'audit', 'read-meta', 'write-meta', 'lock', 'rename', 'discover', 'delegate', 'read-acl', 'own'] as const;
export type Right = (typeof RIGHTS)[number];
export type PermMode = 'linux' | 'mask8' | 'mask16';
export interface Entry {
  readonly id: number;
  readonly name: string;
  readonly kind: 'folder' | 'file' | 'link';
  readonly mode: PermMode;
  readonly size: number;
  readonly perm: number;
  readonly owner: number;
  readonly group: number;
  readonly policy: number;
  readonly mtime_ms: number;
  readonly names: number;
  readonly attributes: boolean;
  readonly versions: boolean;
  readonly rights: readonly (Right | 'all')[];
  readonly target?: string;
  /** Files below a folder, when the service counted them. */
  readonly files?: number;
}
export interface Item extends Entry {
  readonly path: string;
}
export interface Somebody {
  readonly id: number;
  readonly name: string;
  readonly kind: 'user' | 'group' | 'role' | 'everybody';
  readonly tenant: number;
  readonly signin: number;
  readonly suspended: boolean;
}
export interface Member {
  readonly member: number;
  readonly of: number;
  readonly from_ms?: number;
  readonly to_ms?: number;
}
export interface Tenant {
  readonly id: number;
  readonly name: string;
  readonly suspended: boolean;
  readonly bytes: number;
  readonly entries: number;
  readonly bytes_most: number;
  readonly entries_most: number;
}
export interface Rule {
  readonly id: number;
  readonly principal: number;
  readonly by: number;
  readonly effect: 'grant' | 'limit' | 'deny';
  readonly reach: 'this' | 'below' | 'both';
  readonly rights: readonly (Right | 'all')[];
}
export interface Older {
  readonly no: number;
  readonly size: number;
  readonly by: number;
  readonly mtime_ms: number;
  readonly saved_ms: number;
}
export interface Report {
  readonly folders: number;
  readonly files: number;
  readonly links: number;
  readonly bytes: number;
  readonly blobs_unused: number;
  readonly packed: number;
  readonly versions: number;
  readonly data_files: number;
  readonly joined: number;
  readonly alike: number;
}
export interface Facts {
  /** Who asks; the service decides it, and changes it when it may. */
  readonly user: { readonly id: number; readonly name: string };
  readonly users: readonly Somebody[];
  readonly members: readonly Member[];
  readonly mode: PermMode;
  readonly files: number;
  readonly folders: number;
  /** Bytes of all files, of their older states, and of what is deleted and not given back. */
  readonly bytes: number;
  readonly older: number;
  readonly unused: number;
  readonly size: number;
  /** Older states kept of each file, and the least time between two. */
  readonly most: number;
  readonly gap_ms: number;
  readonly data_files: number;
}
export interface Mounted {
  readonly folder: string;
  readonly file: string;
  readonly user: string;
  readonly read_only: boolean;
  readonly since: number;
  readonly mine: boolean;
}
export const may = (e: Pick<Entry, 'rights'>, r: Right): boolean => e.rights.includes('all') || e.rights.includes(r);
const NARROW: readonly Right[] = ['read', 'write', 'append', 'delete', 'execute', 'export', 'write-acl', 'audit'];
/** What owner, group and others have: a set of names for each. */
export function classes(e: Pick<Entry, 'mode' | 'perm' | 'kind'>): readonly [ReadonlySet<Right>, ReadonlySet<Right>, ReadonlySet<Right>] {
  const of = (k: number): ReadonlySet<Right> => {
    if (e.mode === 'linux') {
      const m = Math.floor(e.perm / 8 ** (2 - k)) & 7;
      return new Set<Right>([...(m & 4 ? (['read'] as const) : []), ...(m & 2 ? (['write'] as const) : []), ...(m & 1 ? (['execute'] as const) : [])]);
    }
    // masks do not fit into the 32 bits that & works with
    const w = e.mode === 'mask8' ? 256 : 65536;
    const m = Math.floor(e.perm / w ** (2 - k)) % w;
    return new Set((e.mode === 'mask8' ? NARROW : RIGHTS).filter((_, b) => Math.floor(m / 2 ** b) % 2));
  };
  return [of(0), of(1), of(2)];
}
export function permOf(mode: PermMode, was: number, k: number, r: Right, on: boolean): number {
  const bit = mode === 'linux' ? { read: 4, write: 2, execute: 1 }[r as 'read'] * 8 ** (2 - k) : 2 ** (mode === 'mask8' ? NARROW : RIGHTS).indexOf(r) * (mode === 'mask8' ? 256 : 65536) ** (2 - k);
  const has = Math.floor(was / bit) % 2 === 1;
  return has === on ? was : on ? was + bit : was - bit;
}
export const rightsOf = (mode: PermMode): readonly Right[] => (mode === 'linux' ? ['read', 'write', 'execute'] : mode === 'mask8' ? NARROW : RIGHTS);
export const letters = (perm: number): string => [6, 3, 0].map((s) => ((perm >> s) & 4 ? 'r' : '-') + ((perm >> s) & 2 ? 'w' : '-') + ((perm >> s) & 1 ? 'x' : '-')).join('');
/** Said in a list: the widest that somebody besides the owner has. */
export function whoMay(e: Entry): string {
  const [, g, o] = classes(e);
  return o.has('write') ? 'all write' : o.has('read') ? 'all read' : g.has('write') ? 'group writes' : g.has('read') ? 'group reads' : 'only the owner';
}
export const outside = (path: string): string => path.replace(/^\//, '');

/** One file system that is open, seen by one of its users. */
export class FileSystem {
  readonly facts = signal<Facts | null>(null);
  /** The folders that were read. */
  readonly folders = signal<ReadonlyMap<string, readonly Item[]>>(new Map());
  readonly closed = signal<ReadonlyMap<string, string>>(new Map());
  constructor(
    readonly link: Link,
    readonly place: Place,
  ) {}
  get name(): string {
    return nameOf(this.place.path);
  }
  ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, o: UseOptions = {}): Promise<R> {
    return this.link.use<R>('fs', this.place, q, o);
  }
  async load(): Promise<void> {
    this.facts.set(await this.ask<Facts>({ do: 'facts' }));
  }
  async read(path: string): Promise<void> {
    try {
      const all = await this.ask<readonly Entry[]>({ do: 'list', path, files: true });
      const items = all.map((e): Item => ({ ...e, path: under(path === '/' ? '' : path, e.name).replace(/^(?!\/)/, '/') }));
      items.sort((a, b) => Number(b.kind === 'folder') - Number(a.kind === 'folder') || byName(a, b));
      this.folders.update((m) => new Map(m).set(path, items));
      this.closed.update((m) => {
        const n = new Map(m);
        n.delete(path);
        return n;
      });
    } catch (e) {
      if (!(e instanceof VcolError) || e.code !== CODE.PERM) throw e;
      this.closed.update((m) => new Map(m).set(path, e.message));
    }
  }
  forget(): void {
    this.folders.set(new Map());
    this.closed.set(new Map());
  }
  item(path: string): Item | undefined {
    const at = path.lastIndexOf('/');
    return this.folders().get(at > 0 ? path.slice(0, at) : '/')?.find((e) => e.path === path);
  }
  called(id: number): string {
    return this.facts()?.users.find((u) => u.id === id)?.name ?? (id ? String(id) : '');
  }
  readonly people = computed(() => this.facts()?.users ?? []);
  groupsOf(id: number): readonly string[] {
    return (this.facts()?.members ?? []).filter((m) => m.member === id).map((m) => this.called(m.of));
  }
  readonly user = computed(() => this.facts()?.user.name ?? '');
}
