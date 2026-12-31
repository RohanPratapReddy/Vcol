import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { Connection } from '../wire/connection';
import type { OpenFile } from './files';
import { Servers } from './servers';

/** Somebody chooses a folder. */
export interface Choosing {
  readonly place: string;
  readonly done: (place: string) => void;
  /** Also folders of servers; a number: only those of this one. */
  readonly far: boolean | number;
}

export interface Place {
  /** `0:` or `0:folder/below`. */
  readonly key: string;
  readonly name: string;
}

/** The folders a new file can go to. The service never gives whole paths, and it takes none. */
@Injectable({ providedIn: 'root' })
export class Places {
  private readonly link = inject(Connection);
  private readonly servers = inject(Servers);
  readonly choosing = signal<Choosing | null>(null);
  private readonly inside = signal<readonly Place[]>([]);
  private readonly more = signal<readonly Place[]>([]);
  readonly all = computed(() => {
    const seen = new Map([...this.link.folders().map((name, k) => ({ key: `${k}:`, name })), ...this.inside(), ...this.more()].map((p) => [p.key, p]));
    return [...seen.values()].sort((a, b) => a.name.localeCompare(b.name));
  });

  /** The desktop program has a window of the system for it. */
  askForFolder: ((done: (place: string) => void) => void) | null = null;

  constructor() {
    effect(() => {
      if (this.link.ready()) untracked(() => void this.look());
    });
  }

  /** The folders one step below the named ones; deeper ones are reached by opening a file there first. */
  async look(): Promise<void> {
    const found = await Promise.all(
      this.link.folders().map(async (name, k) => {
        const below = await this.link.list(k, '').catch(() => []);
        return below.filter((e) => e.folder).map((e) => ({ key: `${k}:${e.path}`, name: `${name}/${e.path}` }));
      }),
    );
    this.inside.set(found.flat());
  }

  /** The folder of an open file; from then on it is in the list. What comes from a server goes to this computer, unless `there`. */
  beside(f: OpenFile, there = false): string {
    if (f.far && !there) return '0:';
    const at = f.path.lastIndexOf('/');
    const key = `${f.folder}:${at < 0 ? '' : f.path.slice(0, at)}`;
    if (!f.far && !untracked(this.all).some((p) => p.key === key)) this.more.update((all) => [...all, { key, name: f.place }]);
    return key;
  }

  /** Asks for a folder, also for one far below. */
  choose(place: string, done: (place: string) => void, far: boolean | number = false): void {
    if (this.askForFolder && !far) return this.askForFolder(done);
    this.choosing.set({ place, done, far });
  }

  nameOf(key: string): string {
    const at = key.indexOf(':');
    const name = this.servers.nameOf(Number(key.slice(0, at)));
    return at + 1 < key.length ? `${name}/${key.slice(at + 1)}` : name;
  }

  static target(place: string, name: string): { folder: number; path: string } {
    const at = place.indexOf(':');
    const below = place.slice(at + 1);
    return { folder: Number(place.slice(0, at)), path: `${below ? `${below}/` : ''}${name}` };
  }
}

/** Why a file cannot be called that; null: it can. */
export function nameProblem(s: string): string | null {
  return /[/\\:*?"<>|]/.test(s) || [...s].some((c) => c < ' ') ? 'A name has none of / \\ : * ? " < > |' : s.startsWith('.') ? 'A name does not begin with a dot.' : null;
}
