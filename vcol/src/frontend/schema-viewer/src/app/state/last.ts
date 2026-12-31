import { Injectable, computed, effect, inject, signal, untracked } from '@angular/core';
import { Connection, messageOf } from '../wire/connection';
import { Code } from './code';
import type { OpenFile } from './files';
import { FAR, Servers } from './servers';
import { TableTab, Workspace } from './workspace';

/** A tab as it was; text that was not stored anywhere is not kept. */
interface LastTab {
  readonly kind: 'table' | 'view' | 'program' | 'commands';
  readonly database: string;
  readonly name: string;
  /** Of a program: trigger, function, procedure, script. */
  readonly what?: string;
  readonly shown?: boolean;
}
export interface LastFile {
  readonly folder: number;
  readonly path: string;
  readonly tabs: readonly LastTab[];
}

const PAUSE = 700;

/** What was open the last time. The service keeps the names, for the same folders and the same user. */
@Injectable({ providedIn: 'root' })
export class Last {
  private readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  private readonly code = inject(Code);
  private readonly servers = inject(Servers);
  /** Waits for an answer: open it, a part of it, or nothing. */
  readonly found = signal<readonly LastFile[]>([]);
  readonly busy = signal(false);
  /** Until it was read, nothing may be written over it. */
  private readonly read = signal(false);
  private written = '';
  private timer = 0;
  private asked = false;

  private readonly present = computed(() => {
    const now = this.work.now();
    return JSON.stringify({ files: this.work.files.open().map((f) => ({ folder: f.folder, path: f.path, tabs: this.tabsOf(f, now) })) });
  });

  constructor() {
    effect(() => {
      if (!this.link.ready()) return;
      untracked(() => void this.begin());
    });
    effect(() => {
      const now = this.present();
      if (!this.read() || !this.link.ready() || this.busy()) return;
      // nothing is open yet: what was there stays until somebody has opened something or said no
      if (!untracked(this.work.files.open).length && untracked(this.found).length) return;
      clearTimeout(this.timer);
      this.timer = window.setTimeout(() => this.keep(now), PAUSE);
    });
  }

  private tabsOf(f: OpenFile, now: unknown): LastTab[] {
    return this.work.tabs().flatMap((t): LastTab[] => {
      if (t.file !== f) return [];
      const shown = t === now ? { shown: true } : {};
      if (t instanceof TableTab) return t.gone() ? [] : [{ kind: t.isView ? 'view' : 'table', database: t.database, name: t.name, ...shown }];
      if (t.kind === 'commands') return [{ kind: 'commands', database: '', name: 'commands', ...shown }];
      const stored = t.stored();
      return t.kind === 'program' && stored ? [{ kind: 'program', database: t.database(), name: stored, what: t.programKind ?? '', ...shown }] : [];
    });
  }

  private async begin(): Promise<void> {
    if (this.asked) return;
    this.asked = true;
    const files = this.link.arrival.files;
    if (!files.length) {
      try {
        this.written = await this.link.lastTime();
        if (!this.work.files.open().length) this.found.set(parse(this.written));
      } catch {
        // without it one starts as always
      }
    }
    this.read.set(true);
    for (const f of files) {
      if (!(await this.work.openFile(f.folder, f.path))) continue;
      this.work.home();
      if (f.programs) this.work.side.set('programs');
    }
  }

  private keep(now: string): void {
    if (now === this.written || !this.link.ready()) return;
    this.found.set([]);
    this.link.lastTime(now).then(() => (this.written = now), () => undefined);
  }

  /** Nothing of it: the next start does not ask again. */
  none(): void {
    this.found.set([]);
    this.keep(JSON.stringify({ files: [] }));
  }

  placeOf(f: LastFile): string {
    const at = f.path.lastIndexOf('/');
    const folder = this.servers.nameOf(f.folder);
    return at < 0 ? folder : `${folder}/${f.path.slice(0, at)}`;
  }

  async open(files: readonly LastFile[]): Promise<void> {
    if (this.busy()) return;
    this.busy.set(true);
    const wrong: string[] = [];
    let shown: (() => void) | null = null;
    try {
      for (const f of files) {
        try {
          const file = await this.work.files.openFile(f.folder, f.path);
          for (const t of f.tabs) {
            const show = await this.tab(file, t);
            if (!show) wrong.push(`${t.name} is not in ${file.name} any more.`);
            else if (t.shown) shown = show;
          }
        } catch (e) {
          wrong.push(`${f.path.slice(f.path.lastIndexOf('/') + 1)}: ${messageOf(e)}`);
        }
      }
      shown?.();
      this.found.set([]);
      this.work.home();
      this.work.note.set(wrong.length ? wrong.join(' ') : null);
    } finally {
      this.busy.set(false);
    }
  }

  /** Opens it; gives how to show it once more, or null: it is gone. */
  private async tab(file: OpenFile, t: LastTab): Promise<(() => void) | null> {
    let open: (() => void) | null = null;
    if (t.kind === 'commands') open = () => void this.code.openCommands(file);
    else if (t.kind === 'program') {
      const p = file.programs()?.objects.find((o) => o.name === t.name && o.database === t.database && o.kind === t.what);
      if (p) open = () => void this.code.openProgram(file, p);
    } else {
      if (!file.contents().has(t.database)) await this.work.files.loadDatabase(file, t.database).catch(() => undefined);
      const c = file.contents().get(t.database);
      const view = t.kind === 'view';
      if (view ? c?.views.includes(t.name) : c?.tables.some((x) => x.name === t.name)) open = () => this.work.openTable(file, t.database, t.name, view);
    }
    open?.();
    return open;
  }
}

const KINDS = ['table', 'view', 'program', 'commands'];

function parse(json: string): readonly LastFile[] {
  try {
    const { files: all, now } = JSON.parse(json || '{}') as { files?: unknown; now?: unknown };
    const at = (folder: number): number => (Array.isArray(now) && folder < FAR ? Number(now[folder] ?? -1) : folder); // the desktop program numbers its folders anew
    if (!Array.isArray(all)) return [];
    return (all as Partial<LastFile>[]).flatMap((f) =>
      typeof f?.folder === 'number' && typeof f.path === 'string' && Array.isArray(f.tabs) && at(f.folder) >= 0
        ? [{ folder: at(f.folder), path: f.path, tabs: f.tabs.filter((t) => t && KINDS.includes(t.kind) && typeof t.name === 'string' && typeof t.database === 'string') }]
        : [],
    );
  } catch {
    return []; // of another version
  }
}
