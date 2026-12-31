import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { ClusterMap, infoOf, mapOf } from '../data/cluster';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { NODE } from '../wire/messages';
import { Files, OpenFile } from './files';

/** Where a node or live copy of a cluster of files is; folder -1: in none of the folders of the app. */
export interface NodePlace {
  readonly name: string;
  readonly id: string;
  readonly copy: boolean;
  readonly folder: number;
  readonly path: string;
}

interface Known {
  readonly map: ClusterMap;
  readonly places: readonly NodePlace[];
  /** Which addresses are encrypted: 'ips', or 'all'. */
  readonly hide: string | null;
}

export type ClusterWindow = 'files' | 'net' | 'add' | 'move' | 'copy' | 'failover' | 'name' | 'place';

/** The engine says it in the words of its key commands. */
export const clusterMessage = (e: unknown): string => messageOf(e)
  .replace(/^KEY: (ERR |TRYAGAIN |CLUSTERDOWN )?/, '')
  .replace(/^this file is in the cluster already$/, 'This file, or the one it is a copy of, is in the cluster already. A new file can join.');

/** The keys of a file spread over several files or computers (backend/db/nosql/cluster.c). */
@Injectable({ providedIn: 'root' })
export class Cluster {
  private readonly link = inject(Connection);
  private readonly files = inject(Files);
  private readonly known = signal<ReadonlyMap<string, Known>>(new Map());
  readonly problem = signal<string | null>(null);
  /** What the last command said beside "done". */
  readonly said = signal<string | null>(null);
  /** The long command that is under way, by the file. */
  readonly going = signal<{ readonly file: OpenFile; readonly words: string; readonly nodes: readonly [from: string | null, to: string] } | null>(null);
  readonly window = signal<{ readonly file: OpenFile; readonly what: ClusterWindow; readonly node: string | null; readonly copy?: string } | null>(null);
  readonly busy = computed(() => !!this.going());
  private readonly rounds = new Map<string, number>();

  constructor() {
    effect(() => {
      const f = this.files.active();
      if (!f?.no() || f.locked()) return;
      f.programs(); // the map stands beside them
      untracked(() => void this.load(f));
    });
  }

  of(f: OpenFile | null): Known | null {
    return (f && this.known().get(f.key)) ?? null;
  }

  forget(f: OpenFile): void {
    this.known.update((m) => new Map([...m].filter(([k]) => k !== f.key)));
  }

  private async text(no: number, sql: string): Promise<string> {
    return String((await this.link.query(no, sql)).batches[0]?.columns[0]?.values[0] ?? '');
  }

  async load(f: OpenFile): Promise<void> {
    const no = f.no();
    if (!no || f.locked()) return;
    const round = (this.rounds.get(f.key) ?? 0) + 1;
    this.rounds.set(f.key, round);
    try {
      const info = infoOf(await this.text(no, 'CLUSTER INFO'));
      const mode = info.get('cluster_mode') ?? 'off';
      const [nodes, hide, places] =
        mode === 'off'
          ? ['', null, []]
          : await Promise.all([
              this.text(no, 'CLUSTER NODES'),
              mode === 'net' ? this.text(no, 'CLUSTER HIDE').catch(() => null) : null,
              mode === 'files' && !f.far ? this.link.node<readonly NodePlace[]>(no, NODE.PLACES).catch(() => null) : null,
            ]);
      if (f.no() !== no || this.rounds.get(f.key) !== round) return;
      this.known.update((m) => new Map(m).set(f.key, { map: mapOf(info, nodes), hide, places: places ?? [] }));
      this.problem.set(null);
    } catch (e) {
      if (this.rounds.get(f.key) === round && !(e instanceof VcolError && e.quiet)) this.problem.set(clusterMessage(e));
    }
  }

  async slotOf(f: OpenFile, key: string): Promise<number> {
    return Number(await this.text(f.no(), `CLUSTER KEYSLOT '${key.replaceAll("'", "''")}'`));
  }

  /** `sql`, or what another file is told about; meanwhile the map is asked again and again, so that one sees how far it is. */
  async run(f: OpenFile, sql: string, o: { words?: string; nodes?: readonly [string | null, string] } = {}): Promise<void> {
    await this.doing(f, o, () => this.files.change(f, '', async (run) => String((await run(sql)).batches[0]?.columns[0]?.values[0] ?? '')));
  }

  async node(f: OpenFile, what: number, o: { folder?: number; path?: string; node?: string; name?: string }): Promise<void> {
    await this.doing(f, {}, () => this.files.change(f, '', async () => (await this.link.node<{ said: string }>(f.no(), what, o))?.said ?? ''));
  }

  private async doing(f: OpenFile, o: { words?: string; nodes?: readonly [string | null, string] }, work: () => Promise<string>): Promise<void> {
    if (this.going()) throw new Error('Another command of a cluster is not finished yet.');
    this.going.set({ file: f, words: o.words ?? '', nodes: o.nodes ?? [null, ''] });
    this.said.set(null);
    let over = false;
    const watch = async (): Promise<void> => {
      while (!over) {
        await new Promise((y) => setTimeout(y, 700));
        if (!over) await this.load(f);
      }
    };
    const watching = o.words ? watch() : Promise.resolve();
    try {
      const said = await work();
      if (said && said !== 'OK') this.said.set(said.replace(/^OK, but /, 'It is done, but ').replace(/: CLUSTER SYNC later.*$/, '. Press Sync when they can be reached again.'));
    } finally {
      over = true;
      this.going.set(null);
      await watching;
      await this.files.refresh(f, null);
      await this.load(f);
    }
  }
}
