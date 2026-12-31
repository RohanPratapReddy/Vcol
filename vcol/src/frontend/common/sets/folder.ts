import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { count, plural, size, sum } from '../data';
import { Shell } from '../frame/shell';
import { Page, Use } from '../frame/use';
import { ask } from '../ui/ask';
import { chooseFile, chooseFiles } from '../ui/files';
import { Col, List } from '../ui/list';
import { Seg } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { Link, Place, aboveOf, nameOf } from '../wire/link';

interface Part {
  readonly path: string;
  readonly rows: number;
  readonly bytes: number;
}
interface State {
  readonly state: number;
  readonly files: readonly Part[];
}
interface Rows {
  readonly rows: number;
  readonly numbers: readonly number[];
  readonly data: readonly Readonly<Record<string, unknown>>[];
}
interface Old {
  readonly snapshots: number;
  readonly files: number;
  readonly temporary: number;
  readonly bytes: number;
}
/** One file of a check; what else is in it depends on the check. */
type Looked = Readonly<Record<string, unknown>> & { readonly path: string };
interface Many {
  readonly files: readonly Looked[];
  readonly good?: number;
  readonly bad?: number;
}
type Check = 'check' | 'verify' | 'count' | 'digest';
const STEP = 200;
const shown = (v: unknown): string => (v === null || v === undefined ? '' : typeof v === 'object' ? JSON.stringify(v) : String(v));

/** The files of a folder as one table, and checks of all files in it. */
@Component({
  selector: 'v-folder-table',
  imports: [List, Seg],
  template: `
    <div class="body">
      <div class="head"><h1>A folder of files</h1><span class="mut cut">{{ dir().path || 'the whole place' }}</span></div>
      <div class="line"><v-seg name="What to do" [of]="ways" [width]="130" [(value)]="what" /><button type="button" class="btn" (click)="other()">Another folder ..</button></div>
      @if (what() === 'table') {
        @if (now(); as s) {
          <section class="block gap"><h2>{{ plural(s.files.length, 'file') }}, {{ plural(total(), 'row') }}</h2>
            <v-list whole many name="Files of the table" [cols]="cols" [rows]="s.files" [(chosen)]="chosen" none="No file is in the table yet." />
            <div class="line gap">
              <button type="button" class="btn main" [disabled]="!!busy()" (click)="add()">Add files ..</button>
              <button type="button" class="btn" [disabled]="!chosen().size || !!busy()" (click)="remove()">Take out ..</button>
              <button type="button" class="btn" [disabled]="s.files.length < 2 || !!busy()" (click)="join()">Join small files</button>
              <button type="button" class="btn" [disabled]="!!busy()" (click)="clear()">Clear old files ..</button>
              <button type="button" class="btn" [disabled]="!s.files.length || !!busy()" (click)="read(0)">Look at the rows</button>
            </div>
          </section>
          @if (rows(); as r) {
            <section class="block gap"><h2>Rows</h2><p class="small">{{ r.rows ? count(first() + 1) + ' to ' + count(first() + r.data.length) + ' of ' + plural(r.rows, 'row') : 'It has no rows.' }}</p>
              <div [style]="'height: 320px; display: flex; flex-direction: column'"><v-list [style]="'flex: 1; min-height: 0'" name="Rows" [cols]="cells()" [rows]="lines()" [picks]="false" [height]="30" /></div>
              <div class="line gap"><button type="button" class="btn" [disabled]="!first()" (click)="read(first() - STEP)">Rows before</button><button type="button" class="btn" [disabled]="first() + r.data.length >= r.rows" (click)="read(first() + STEP)">Rows after</button></div>
            </section>
          }
        } @else if (info.isLoading()) {
          <p class="mut gap">Looking ..</p>
        } @else {
          <p class="mut gap lines">{{ why() }}</p>
          <p class="gap">The files of this folder are no table yet. All files that you add need the same columns.</p>
          <button type="button" class="btn main gap" [disabled]="!!busy()" (click)="add()">Make a table of files ..</button>
        }
      } @else {
        <p class="gap mut">All .vcol files in this folder.</p>
        <div class="line gap">
          @for (c of checks; track c[0]) {
            <button type="button" class="btn" [disabled]="!!busy()" (click)="check(c[0])">{{ c[1] }}</button>
          }
        </div>
        @if (looked(); as l) {
          <section class="block gap"><h2>{{ said() }}</h2><v-list whole name="Files" [cols]="found()" [rows]="l.files" [picks]="false" none="There is no .vcol file here." /></section>
        }
      }
      @if (busy(); as b) {
        <div class="line gap" role="status"><span class="mut">Working ..</span><button type="button" class="btn" (click)="b.abort()">Stop</button></div>
      }
    </div>
  `,
})
export class FolderTable {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<Use>();
  readonly at = input.required<Place>();
  protected readonly plural = plural;
  protected readonly count = count;
  protected readonly STEP = STEP;
  protected readonly ways = [['table', 'As one table'], ['many', 'Check all']] as const;
  protected readonly checks: readonly (readonly [Check, string])[] = [['check', 'Are they in order?'], ['verify', 'Compare every byte'], ['count', 'Count the rows'], ['digest', 'Checksums']];
  protected readonly what = signal<'table' | 'many'>('table');
  private readonly own = signal<Place | null>(null);
  protected readonly dir = computed<Place>(() => this.own() ?? { folder: this.at().folder, path: aboveOf(this.at().path) });
  protected readonly busy = signal<AbortController | null>(null);
  protected readonly chosen = signal<ReadonlySet<Part>>(new Set());
  protected readonly rows = signal<Rows | null>(null);
  protected readonly first = signal(0);
  private readonly done = signal<Check>('check');
  protected readonly looked = signal<Many | null>(null);
  protected readonly info = resource({ params: () => this.dir(), loader: ({ params, abortSignal }) => this.link.use<State>('folder', params, { do: 'list' }, { stop: abortSignal }) });
  protected readonly now = computed(() => (this.info.hasValue() && this.info.value().state ? this.info.value() : null));
  protected readonly why = computed(() => (this.info.error() ? messageOf(this.info.error()) : ''));
  protected readonly total = computed(() => sum((this.now()?.files ?? []).map((f) => f.rows)));
  protected readonly cols: readonly Col<Part>[] = [
    { title: 'File', text: (f) => f.path, grow: 1 },
    { title: 'Rows', text: (f) => count(f.rows), width: 130, right: true, look: 'num mono' },
    { title: 'Size', text: (f) => size(f.bytes), width: 110, right: true, look: 'num mono' },
  ];
  protected readonly lines = computed(() => (this.rows()?.data ?? []).map((_, k) => k));
  protected readonly cells = computed<readonly Col<number>[]>(() => {
    const r = this.rows();
    return [{ title: 'Row', text: (k) => String((r?.numbers[k] ?? 0) + 1), width: 90, right: true, look: 'num mono' }, ...Object.keys(r?.data[0] ?? {}).map((c) => ({ title: c, text: (k: number) => shown(r?.data[k]?.[c]), grow: 1 }))];
  });
  protected readonly found = computed<readonly Col<Looked>[]>(() => {
    const names = [...new Set((this.looked()?.files ?? []).flatMap((f) => Object.keys(f)))].filter((n) => n !== 'path' && this.looked()!.files.some((f) => shown(f[n]) !== ''));
    return [{ title: 'File', text: (f) => f.path, grow: 1 }, ...names.map((n) => ({ title: n[0]!.toUpperCase() + n.slice(1), text: (f: Looked) => (typeof f[n] === 'number' ? count(f[n] as number) : f[n] === true ? 'yes' : f[n] === false ? 'no' : shown(f[n])), grow: 1 }))];
  });
  protected readonly said = computed(() => {
    const l = this.looked();
    if (l?.files.length && !l.bad && (this.done() === 'check' || this.done() === 'verify')) return `${plural(l.files.length, 'file')}, all in order`;
    return l?.bad ? `${plural(l.bad, 'file')} not in order` : plural(l?.files.length ?? 0, 'file');
  });

  constructor() {
    effect(() => {
      this.dir();
      this.rows.set(null);
      this.looked.set(null);
      this.chosen.set(new Set());
    });
  }
  private async does<R>(of: 'folder' | 'many', o: { readonly do: string } & Readonly<Record<string, unknown>>): Promise<R | undefined> {
    const stop = new AbortController();
    this.busy.set(stop);
    try {
      return await this.shell.try(() => this.link.use<R>(of, this.dir(), o, { stop: stop.signal }));
    } finally {
      this.busy.set(null);
    }
  }
  private again(): void {
    this.rows.set(null);
    this.chosen.set(new Set());
    this.info.reload();
  }
  protected async other(): Promise<void> {
    const f = await chooseFile(this.shell, { title: 'Which folder?', want: 'folder', button: 'Take this folder', start: this.dir() });
    if (f) this.own.set(f);
  }
  protected async add(): Promise<void> {
    const d = this.dir();
    const l = await chooseFiles(this.shell, { title: 'Which files belong to the table?', many: true, end: '.vcol', button: 'Add them', start: d });
    if (!l.length) return;
    const top = d.path ? `${d.path}/` : '';
    if (l.some((f) => f.folder !== d.folder || !f.path.startsWith(top))) return this.shell.say('Only files in this folder can belong to its table');
    if (!(await this.does<object>('folder', { do: 'add', files: l.map((f) => f.path.slice(top.length)) }))) return;
    this.shell.say(`${plural(l.length, 'file')} added`);
    this.again();
  }
  protected async remove(): Promise<void> {
    const l = [...this.chosen()].map((f) => f.path);
    if ((await ask(this.shell, `Take ${plural(l.length, 'file')} out of the table?`, ['Their rows are no longer in it. The files stay until old files are cleared.'], [['Leave them'], ['Take out', true]])) !== 1) return;
    if (await this.does<object>('folder', { do: 'remove', files: l })) this.again();
  }
  protected async join(): Promise<void> {
    const r = await this.does<{ readonly merged: number }>('folder', { do: 'compact' });
    if (!r) return;
    this.shell.say(r.merged ? `${plural(r.merged, 'file')} joined` : 'There was nothing to join');
    this.again();
  }
  protected async clear(): Promise<void> {
    const r = await this.does<Old>('folder', { do: 'vacuum' });
    if (!r) return;
    if (!r.files && !r.snapshots && !r.temporary) return this.shell.say('Nothing is older than a day and unused');
    if ((await ask(this.shell, `Delete ${plural(r.files + r.temporary, 'old file')}?`, [`${size(r.bytes)} become free. They were replaced more than a day ago, and the table does not use them any more.`, 'They cannot be brought back.'], [['Keep them'], ['Delete', true]])) !== 1) return;
    if (await this.does<Old>('folder', { do: 'vacuum', apply: true })) this.shell.say(`${size(r.bytes)} are free again`);
  }
  protected async read(first: number): Promise<void> {
    const at = Math.max(0, first);
    const r = await this.does<Rows>('folder', { do: 'read', skip: at, most: STEP });
    if (!r) return;
    this.first.set(at);
    this.rows.set(r);
  }
  protected async check(what: Check): Promise<void> {
    this.looked.set(null);
    const r = await this.does<Many>('many', { do: what, pattern: '*.vcol' });
    if (!r) return;
    this.done.set(what);
    this.looked.set(r);
  }
}

export function folderTable(shell: Shell, u: Use, at: Place): void {
  shell.open(new Page(u, `folder-table:${at.folder}:${aboveOf(at.path)}`, nameOf(aboveOf(at.path)) || 'A folder of files', FolderTable, { u, at }));
}
