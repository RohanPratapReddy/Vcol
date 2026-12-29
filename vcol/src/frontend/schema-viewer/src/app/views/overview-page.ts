import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { Look, ProgramInfo, ProgramKind, bare } from '../data/code';
import { plural, count, size, when } from '../data/format';
import { Cluster } from '../state/cluster';
import { Code, qvcol } from '../state/code';
import type { OpenFile } from '../state/files';
import type { StoredText } from '../state/code-tab';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Connection, VcolError } from '../wire/connection';
import { DO } from '../wire/messages';

interface Line {
  readonly name: string;
  readonly note?: string;
  readonly value?: string;
  readonly program?: boolean;
  readonly go?: () => void;
}

interface Found {
  readonly file: OpenFile;
  readonly revision: number;
  /** Names in a program that are not there, by the program. */
  readonly missing: ReadonlyMap<ProgramInfo, string>;
  readonly commands: StoredText | null;
  readonly changed: number | null;
}

const GROUPS: readonly { readonly kind: string; readonly word: string }[] = [
  { kind: 'trigger', word: 'Triggers' },
  { kind: 'function', word: 'Functions' },
  { kind: 'procedure', word: 'Procedures' },
  { kind: 'script', word: 'Scripts' },
  { kind: 'user', word: 'Users' },
  { kind: 'role', word: 'Roles' },
];

/** Four short lists: what needs somebody, what is in the file, its settings, and the file itself. */
@Component({
  selector: 'v-overview',
  imports: [Icon],
  host: { class: 'overview' },
  template: `
    <div class="overview-head"><h1>Overview</h1><p role="status">{{ said() }}</p></div>
    <div class="overview-lists">
      @for (g of lists(); track g.title) {
        <section [attr.aria-label]="g.title">
          <h2>{{ g.title }}</h2>
          <ul>
            @for (l of g.lines; track l.name + l.note) {
              <li>
                @if (l.go) {
                  <button type="button" class="overview-line" (click)="l.go()"><span [class.sql-program]="l.program">{{ l.name }}</span><span class="overview-note">{{ l.note }}</span><b>{{ l.value }}</b><v-icon name="unfold" /></button>
                } @else {
                  <div class="overview-line"><span>{{ l.name }}</span><span class="overview-note">{{ l.note }}</span><b>{{ l.value }}</b></div>
                }
              </li>
            } @empty {
              <li><div class="overview-line mid">{{ looking() ? 'Looking' : 'Nothing to do' }}</div></li>
            }
          </ul>
        </section>
      }
    </div>
  `,
})
export class OverviewPage {
  private readonly work = inject(Workspace);
  private readonly code = inject(Code);
  private readonly cluster = inject(Cluster);
  private readonly link = inject(Connection);
  private readonly found = signal<Found | null>(null);
  protected readonly looking = signal(false);
  private round = 0;

  constructor() {
    effect(() => {
      const f = this.work.files.active();
      const p = f?.programs();
      f?.state();
      f?.contents();
      if (f && p !== undefined && this.link.ready()) untracked(() => void this.look(f));
    });
  }

  private readonly mine = computed(() => (this.found()?.file === this.work.files.active() ? this.found() : null));

  /** Asks what the engine makes of each program: which names in it are not there. */
  private async look(f: OpenFile): Promise<void> {
    const round = ++this.round;
    const p = f.programs();
    this.looking.set(true);
    const missing = new Map<ProgramInfo, string>();
    let commands: StoredText | null = null;
    let changed: number | null = null;
    try {
      const at = f.path.lastIndexOf('/');
      const [entries, text] = await Promise.all([
        this.link.list(f.folder, at < 0 ? '' : f.path.slice(0, at)),
        this.link.do<StoredText>(f.no(), DO.CODE_TEXT, JSON.stringify({ do: 'get' })).catch(() => null),
      ]);
      commands = text;
      changed = entries.find((e) => e.path === f.path)?.mtime ?? null;
      for (const o of p?.objects ?? []) {
        if (round !== this.round) return;
        if (!['trigger', 'function', 'procedure', 'script'].includes(o.kind) || o.text === undefined) continue;
        const said = await this.files.within<Look>(f, o.database ?? '', DO.CODE_LOOK, bare(o.kind, o.text));
        const views = new Set((f.contents().get(o.database)?.views ?? []).map((v) => v.toLowerCase()));
        const names = [...new Set((said?.missing ?? []).filter((m) => !views.has(m.name.toLowerCase())).map((m) => `the ${m.kind} ${m.name}`))];
        if (names.length) missing.set(o, `uses ${names.join(' and ')}, which ${names.length === 1 ? 'is' : 'are'} not here`);
      }
    } catch (e) {
      if (!(e instanceof VcolError)) throw e;
    }
    if (round !== this.round) return;
    this.found.set({ file: f, revision: p?.revision ?? 0, missing, commands, changed });
    this.looking.set(false);
  }

  private readonly files = this.work.files;

  private readonly todo = computed<readonly Line[]>(() => {
    const f = this.work.files.active();
    if (!f) return [];
    const p = f.programs();
    const out: Line[] = [];
    if (p && !p.approved) out.push({ name: 'Approval', note: 'the programs are not approved on this computer: nothing of them runs', go: () => this.work.area.set('approval') });
    const open = (o: ProgramInfo): (() => void) => () => this.code.openProgram(f, o);
    for (const [o, note] of this.mine()?.missing ?? []) out.push({ name: o.name, note, program: true, go: open(o) });
    for (const o of p?.objects ?? []) if (o.kind === 'trigger' && o.off) out.push({ name: o.name, note: 'is switched off', program: true, go: open(o) });
    const c = this.mine()?.commands;
    const failed = c?.commands.find((x) => x.failed);
    if (failed) out.push({ name: 'Commands', note: `line ${failed.line} failed: ${failed.failed}`, go: () => this.code.openCommands(f) });
    else if (c?.error) out.push({ name: 'Commands', note: c.error, go: () => this.code.openCommands(f) });
    return out;
  });

  protected readonly said = computed(() => {
    const n = this.todo().length;
    if (!this.work.files.active()) return 'No file is open.';
    return n ? `${plural(n, 'thing')} to look at.` : this.looking() ? 'Looking' : 'Nothing to do.';
  });

  protected readonly lists = computed<readonly { readonly title: string; readonly lines: readonly Line[] }[]>(() => {
    const f = this.work.files.active();
    if (!f) return [];
    const p = f.programs();
    const all = (p?.objects ?? []) as readonly { readonly kind: string; readonly name: string; readonly off: boolean; readonly text?: string }[];
    const c = this.mine()?.commands;
    const kinds = GROUPS.map(({ kind, word }): Line => {
      const some = all.filter((o) => o.kind === kind);
      const off = some.filter((o) => o.off).length;
      const show = kind === 'user' || kind === 'role' ? (): void => this.work.area.set('users') : (): void => this.show(kind as ProgramKind);
      return { name: word, value: count(some.length), ...(off ? { note: `${off} switched off` } : {}), go: show };
    });
    const commands: Line = { name: 'Commands', value: count((c?.done ?? 0) + (c?.waiting ?? 0)), ...(c?.waiting ? { note: `${plural(c.waiting, 'waits', 'wait')}` } : {}), go: () => this.code.openCommands(f) };
    const rights = all.find((o) => o.kind === 'setting' && o.name === 'rights')?.text;
    const databases = f.databases() ?? [];
    return [
      { title: 'To look at', lines: this.todo() },
      {
        title: 'Settings',
        lines: [
          { name: 'Approval', note: !p || !all.length ? 'there is nothing to approve' : p.approved ? 'everything is approved on this computer' : 'not approved on this computer', ...(all.length ? { go: () => this.work.area.set('approval') } : {}) },
          { name: 'Rights', value: f.whose()?.mode ?? rights ?? 'off', go: () => this.work.area.set('settings') },
          { name: 'Cluster', value: this.cluster.of(f)?.map.mode ?? (all.some((o) => o.kind === 'slots') ? 'on' : 'off'), go: () => this.work.area.set('cluster') },
        ],
      },
      { title: 'In this file', lines: [...kinds.slice(0, 4), commands, ...kinds.slice(4)] },
      {
        title: 'File',
        lines: [
          { name: 'Programs', ...(p?.revision ? { value: qvcol(f) } : { value: 'none yet' }) },
          { name: 'Data', value: f.name },
          { name: 'Databases', value: count(databases.length) },
          { name: 'Tables', value: count(databases.reduce((n, d) => n + d.tables, 0)) },
          { name: 'Revision of the programs', value: String(p?.revision ?? 0) },
          { name: 'Last change of the data', value: this.mine()?.changed ? when(this.mine()!.changed!) : '' },
          { name: 'Size of the data', value: f.state() ? size(f.state()!.bytes) : '' },
        ],
      },
    ];
  });

  private show(kind: ProgramKind): void {
    this.work.side.set('programs');
    this.work.showSide();
    const first = this.work.files.active()?.programs()?.objects.find((o) => o.kind === kind);
    const f = this.work.files.active();
    if (f && first) this.code.openProgram(f, first);
    else this.work.home();
  }
}
