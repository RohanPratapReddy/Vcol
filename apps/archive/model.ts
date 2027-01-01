import { computed, signal } from '@angular/core';
import { Kind, byName, kindOf, sum } from '../../packages/common/data';
import { CODE, VcolError } from '../../packages/common/wire/connection';
import { Link, Place, UseOptions, aboveOf, nameOf, under } from '../../packages/common/wire/link';

export interface Entry {
  readonly path: string;
  readonly kind: 'file' | 'folder' | 'symlink' | string;
  readonly size: number;
  readonly mode?: number;
  readonly mtime_ms?: number;
  /** The same number: the same bytes. */
  readonly content?: number | string;
  readonly target?: string;
}
export interface Info {
  readonly files: number;
  readonly folders: number;
  readonly contents: number;
  readonly bytes: number;
  readonly size: number;
  readonly dead: number;
  readonly encrypted: boolean;
  readonly sealed_by?: string;
}
export interface Note {
  readonly path: string;
  readonly code: number;
  readonly name: string;
  readonly error: string;
}
export interface Report {
  readonly files: number;
  readonly bytes: number;
  readonly packed: number;
  readonly notes: readonly Note[];
}
/** Why an archive is larger than what is in it. Its lists take a few kB: that counts only when there is little in it. */
export const larger = (bytes: number): string => (bytes < 1 << 20 ? 'too small to become smaller, the archive itself takes a few kB' : 'these files cannot be packed smaller');
export interface GrepHit {
  readonly path: string;
  readonly line: number;
  readonly at: number;
  readonly text: string;
}
/** One folder or file as a list shows it. */
export interface Item {
  readonly name: string;
  readonly path: string;
  readonly folder: boolean;
  readonly entry: Entry | null;
  readonly files: number;
  readonly size: number;
  readonly mtime: number;
}
export const MOST = 200_000;

/** One archive that is open. The list of its names is held here; a file is unpacked only when it is wanted. */
export class Archive {
  readonly info = signal<Info | null>(null);
  readonly entries = signal<readonly Entry[]>([]);
  readonly cut = signal(false);
  readonly tested = signal<{ readonly at: number; readonly took: number; readonly report: Report } | null>(null);
  /** It came from somebody else: read by a process that can reach nothing. */
  readonly boxed = signal(false);
  readonly mtime = signal(0);

  constructor(
    readonly link: Link,
    readonly place: Place,
  ) {}
  get name(): string {
    return nameOf(this.place.path);
  }
  ask<R>(q: { readonly do: string } & Readonly<Record<string, unknown>>, o: UseOptions = {}): Promise<R> {
    return this.link.use<R>('archive', this.place, this.boxed() ? { ...q, untrusted: true } : q, o);
  }
  async load(): Promise<void> {
    const [info, all] = await Promise.all([this.ask<Info>({ do: 'info' }), this.ask<readonly Entry[]>({ do: 'list', depth: 0, most: MOST })]);
    this.info.set(info);
    this.entries.set(all.filter((e) => e.path !== null));
    this.cut.set(all.length >= MOST);
    const here = (await this.link.list(this.place.folder, aboveOf(this.place.path)).catch(() => [])).find((e) => e.path === this.place.path);
    this.mtime.set(here?.mtime ?? 0);
  }

  /** What lies directly in each folder, with the files and bytes below it. */
  readonly folders = computed(() => {
    const all = new Map<string, { items: Map<string, { entry: Entry | null; folder: boolean; files: number; size: number; mtime: number }> }>();
    const at = (p: string) => {
      let f = all.get(p);
      if (!f) all.set(p, (f = { items: new Map() }));
      return f;
    };
    at('');
    for (const e of this.entries()) {
      const isFolder = e.kind === 'folder';
      let child = e.path;
      let first = true;
      while (child) {
        const above = aboveOf(child);
        const f = at(above);
        const name = nameOf(child);
        let i = f.items.get(name);
        if (!i) f.items.set(name, (i = { entry: null, folder: isFolder || !first, files: 0, size: 0, mtime: 0 }));
        if (first) {
          i.entry = e;
          i.folder = isFolder;
          if (isFolder) at(child);
        }
        if (!isFolder) {
          i.files += 1;
          i.size += e.size;
          i.mtime = Math.max(i.mtime, e.mtime_ms ?? 0);
        }
        child = above;
        first = false;
      }
    }
    const out = new Map<string, readonly Item[]>();
    for (const [p, f] of all)
      out.set(
        p,
        [...f.items].map(([name, i]) => ({ name, path: under(p, name), folder: i.folder, entry: i.entry, files: i.files, size: i.size, mtime: i.mtime || (i.entry?.mtime_ms ?? 0) })).sort((a, b) => Number(b.folder) - Number(a.folder) || byName(a, b)),
      );
    return out;
  });
  readonly twice = computed(() => {
    const by = new Map<string, Entry[]>();
    for (const e of this.entries()) if (e.kind === 'file' && e.content && e.size) by.set(String(e.content), [...(by.get(String(e.content)) ?? []), e]);
    return [...by.values()].filter((g) => g.length > 1);
  });
  same(e: Entry): readonly Entry[] {
    return e.content ? (this.twice().find((g) => g[0]!.content === e.content) ?? []).filter((x) => x !== e) : [];
  }
  /** Bytes for each kind of file. */
  readonly kinds = computed(() => {
    const words: Partial<Record<Kind, string>> = { picture: 'pictures', film: 'film and sound', sound: 'film and sound', table: 'tables and texts', text: 'tables and texts', markdown: 'tables and texts', document: 'documents', pdf: 'documents', slides: 'documents', sheet: 'documents' };
    const by = new Map<string, number>();
    for (const e of this.entries()) if (e.kind === 'file') by.set(words[kindOf(e.path)] ?? 'all else', (by.get(words[kindOf(e.path)] ?? 'all else') ?? 0) + e.size);
    return [...by].sort((a, b) => b[1] - a[1]);
  });
  readonly total = computed(() => ({ files: this.info()?.files ?? 0, bytes: this.info()?.bytes ?? sum(this.entries().map((e) => e.size)) }));

  /** Puts text or bytes in, only when what is there is still what was read. false: somebody was faster. */
  async put(name: string, data: Uint8Array, was: Entry | null, more: Readonly<Record<string, unknown>> = {}): Promise<boolean> {
    try {
      await this.ask({ do: 'put', name, only_if: was?.content ?? 0, mtime_ms: Date.now(), ...more }, { data });
      return true;
    } catch (e) {
      if (e instanceof VcolError && e.code === CODE.CONFLICT) return false;
      throw e;
    }
  }
}
