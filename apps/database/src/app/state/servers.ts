import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { Connection } from '../wire/connection';
import { FarServer, OwnKey, SERVER } from '../wire/messages';

/** The service counts its own folders from 0; a server is the folder 1000 and its number. */
export const FAR = 1000;

export interface Server extends FarServer {
  /** When it is tried again, and how often that was in vain. */
  readonly retryAt: number;
  readonly attempt: number;
}

export const stateWords = (s: Server): string => ['off', 'connecting', 'connected', 'trying', 'refused', 'needs a password'][s.state] ?? '';
export const rightWords = (s: Server): string => [s.rights.includes('r') ? 'read' : '', s.rights.includes('w') ? 'write' : '', s.rights.includes('p') ? 'programs' : ''].filter(Boolean).join(', ');
/** Exports and copies can be made in its folders. */
export const savesThere = (s: Server | null): boolean => !!s && s.state === SERVER.READY && s.version >= 2 && s.rights.includes('w');

/** The servers of this person. Their keys and passwords stay in the service. */
@Injectable({ providedIn: 'root' })
export class Servers {
  private readonly link = inject(Connection);
  readonly all = signal<readonly Server[]>([]);
  readonly keys = signal<readonly OwnKey[]>([]);
  readonly loaded = signal(false);
  /** The one whose password is asked for. */
  readonly asking = signal<Server | null>(null);
  /** The one that the form changes; null: a new one. */
  readonly editing = signal<Server | null>(null);
  readonly byNumber = computed(() => new Map(this.all().map((s) => [s.no, s])));

  /** Why this person cannot use servers; null: they can. */
  readonly closed = computed(() => (this.link.me()?.manage === false ? 'Servers are only for who may manage the users of this app: the keys to them belong to its account.' : null));

  constructor() {
    this.link.serverMoved = (s) => {
      const was = this.byNumber().get(s.no);
      const now = this.with(s, was);
      this.all.update((all) => (was ? all.map((x) => (x.no === s.no ? now : x)) : [...all, now]));
    };
    effect(() => {
      if (this.link.epoch()) untracked(() => void this.load().catch(() => undefined));
    });
  }

  private with(s: FarServer, was?: Server): Server {
    const attempt = s.state === SERVER.LOST ? (was?.state === SERVER.LOST ? was.attempt + 1 : 1) : 0;
    return { ...s, attempt, retryAt: s.retry ? Date.now() + s.retry : 0 };
  }

  async load(): Promise<void> {
    const found = await this.link.servers();
    const before = untracked(this.byNumber);
    this.all.set(found.servers.map((s) => ({ ...this.with(s), attempt: s.state === SERVER.LOST ? (before.get(s.no)?.attempt ?? 1) : 0 })));
    this.keys.set(found.keys);
    this.loaded.set(true);
  }

  of(folder: number): Server | null {
    return folder >= FAR ? (this.byNumber().get(folder - FAR) ?? null) : null;
  }

  nameOf(folder: number): string {
    return folder >= FAR ? (this.of(folder)?.name ?? 'a server') : (this.link.folders()[folder] ?? this.link.spots().get(folder) ?? '');
  }

  connect(s: Server): void {
    if (s.state === SERVER.LOCKED) this.asking.set(s);
    else void this.link.server('connect', s.no).catch(() => undefined); // the state tells how that went
  }

  leave(s: Server): void {
    void this.link.server('leave', s.no).catch(() => undefined);
  }
}
