import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { count, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { Page, Use } from '../frame/use';
import { ask, askText } from '../ui/ask';
import { chooseFile, chooseFiles } from '../ui/files';
import { Col, List } from '../ui/list';
import { Pick, Seg } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { Link, Place, aboveOf, nameOf, under } from '../wire/link';

/** What a set says of itself: `list` in backend/utils/partitions/sets.h. */
interface SetColumn {
  readonly name: string;
  readonly type: string;
}
interface SetTable {
  readonly name: string;
  readonly rows: number;
  readonly split?: string;
  readonly columns?: readonly SetColumn[];
  readonly files?: readonly { readonly file: number; readonly rows: number }[];
}
interface SetFile {
  readonly file: number;
  readonly state: string;
  readonly name: string;
  readonly bytes?: number;
}
interface SetInfo {
  readonly limit_rows?: number;
  readonly limit_bytes?: number;
  readonly tables: readonly SetTable[];
  readonly files: readonly SetFile[];
  readonly warnings?: readonly string[];
}
interface Rows {
  readonly rows: number;
  readonly ids: readonly number[];
  readonly data: readonly Readonly<Record<string, unknown>>[];
}
type Split = 'none' | 'rows' | 'files' | 'value' | 'hash';
const END = '.ptn.lku';
const STEP = 200;
const STATE: Readonly<Record<string, string>> = { good: 'in order', rotating: 'getting new keys', missing: 'missing', ahead: 'newer than the list', conflict: 'changed elsewhere', copy: 'a copy' };
const shown = (v: unknown): string => (v === null || v === undefined ? '' : typeof v === 'object' ? JSON.stringify(v) : String(v));

/** Tables that are cut into many files, and stay one table for whoever reads them. */
@Component({
  selector: 'v-sets',
  imports: [List, Pick, Seg],
  template: `
    <div class="body">
      <div class="head"><h1>Tables in many files</h1><span class="mut cut">{{ name() ? short(name()) : 'no set is chosen' }}</span></div>
      <div class="line">
        @if (names().length) {
          <v-pick name="Set" [of]="choices()" [value]="name()" (valueChange)="own.set($event)" />
        }
        <button type="button" class="btn" (click)="other()">Another name ..</button>
        <button type="button" class="btn" (click)="fresh()">New set ..</button>
      </div>
      @if (!name()) {
        <p class="mut gap">There is no set in this folder yet. A set holds tables whose rows lie in several files.</p>
      } @else if (info.isLoading() && !now()) {
        <p class="mut gap">Looking ..</p>
      } @else if (why()) {
        <p class="amb gap" role="alert">{{ why() }}</p>
        <button type="button" class="btn gap" (click)="rebuild()">Make the list again from the files ..</button>
      }
      @if (now(); as s) {
        @for (w of s.warnings ?? []; track $index) {
          <p class="amb gap" role="status">{{ w }}</p>
        }
        <section class="block gap"><h2>{{ plural(s.tables.length, 'table') }}</h2>
          <v-list whole name="Tables of the set" [cols]="tables" [rows]="s.tables" [(chosen)]="chosen" (opened)="look($event)" none="No tables yet." />
          <div class="line gap">
            <button type="button" class="btn" [disabled]="!table()" (click)="look(table()!)">Look into it</button>
            <button type="button" class="btn" [disabled]="!table() || !!busy()" (click)="append()">Add rows from a file ..</button>
            <button type="button" class="btn" [disabled]="!table() || !!busy()" (click)="out()">Save as one file ..</button>
          </div>
        </section>
        @if (rows(); as r) {
          <section class="block gap"><h2>{{ seen() }}</h2><p class="small">{{ r.rows ? count(first() + 1) + ' to ' + count(first() + r.data.length) + ' of ' + plural(r.rows, 'row') : 'It has no rows.' }}</p>
            <div [style]="'height: 320px; display: flex; flex-direction: column'"><v-list [style]="'flex: 1; min-height: 0'" name="Rows" many [cols]="cells()" [rows]="lines()" [(chosen)]="marked" [height]="30" /></div>
            <div class="line gap">
              <button type="button" class="btn" [disabled]="!first()" (click)="turn(-1)">Rows before</button>
              <button type="button" class="btn" [disabled]="first() + r.data.length >= r.rows" (click)="turn(1)">Rows after</button>
              <button type="button" class="btn" [disabled]="!marked().size || !!busy()" (click)="remove()">Delete the chosen rows ..</button>
            </div>
          </section>
        }
        <section class="block gap"><h2>A new table</h2>
          <v-seg name="How it is cut" [of]="ways" [width]="120" [(value)]="split" />
          @if (split() === 'rows' || split() === 'files' || split() === 'hash') {
            <label class="line gap"><span class="mut" [style]="'width: 130px'">{{ split() === 'rows' ? 'Rows in each file' : 'How many files' }}</span><input #n class="field mono" [style]="'width: 160px'" inputmode="numeric" [value]="number()" (input)="number.set(n.value)" /></label>
          }
          @if (split() === 'value' || split() === 'hash') {
            <label class="line gap"><span class="mut" [style]="'width: 130px'">Column</span><input #c class="field" [style]="'width: 260px'" autocomplete="off" [value]="column()" (input)="column.set(c.value)" /></label>
          }
          <div class="line gap">
            <button type="button" class="btn main" [disabled]="!ready() || !!busy()" (click)="write()">Make it from a file ..</button>
            <button type="button" class="btn" [disabled]="!!busy()" (click)="pack()">Put small tables into one file ..</button>
          </div>
        </section>
        <section class="block gap"><h2>{{ plural(s.files.length, 'file') }}</h2>
          <v-list whole name="Files of the set" [cols]="files" [rows]="s.files" [picks]="false" none="No files yet." />
          <div class="line gap">
            <button type="button" class="btn" [disabled]="!!busy()" (click)="limit()">When a new file begins ..</button>
            <button type="button" class="btn" [disabled]="!!busy()" (click)="clean()">Clear what a crash left</button>
          </div>
          <p class="small gap">{{ limits() }}</p>
        </section>
      }
      @if (busy(); as b) {
        <div class="line gap" role="status"><span class="mut">Working ..</span><button type="button" class="btn" (click)="b.abort()">Stop</button></div>
      }
    </div>
  `,
})
export class Sets {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<Use>();
  /** The file beside which the sets lie. */
  readonly at = input.required<Place>();
  protected readonly plural = plural;
  protected readonly count = count;
  protected readonly ways: readonly (readonly [Split, string])[] = [['none', 'One file'], ['rows', 'By rows'], ['files', 'Equal files'], ['value', 'By a value'], ['hash', 'By a hash']];
  protected readonly own = signal('');
  protected readonly split = signal<Split>('none');
  protected readonly number = signal('1000000');
  protected readonly column = signal('');
  protected readonly busy = signal<AbortController | null>(null);
  protected readonly chosen = signal<ReadonlySet<SetTable>>(new Set());
  protected readonly marked = signal<ReadonlySet<number>>(new Set());
  protected readonly rows = signal<Rows | null>(null);
  protected readonly seen = signal('');
  protected readonly first = signal(0);

  private readonly kept = resource({ params: () => this.at(), loader: ({ params, abortSignal }) => this.link.use<{ readonly files?: readonly { readonly name: string; readonly kind: string }[] }>('config', params, { do: 'list' }, { stop: abortSignal }) });
  protected readonly names = computed(() => (this.kept.hasValue() ? (this.kept.value().files ?? []) : []).map((f) => f.name).filter((n) => n.endsWith(END)));
  protected readonly name = computed(() => this.own() || this.names()[0] || '');
  protected readonly choices = computed(() => [...new Set([...this.names(), this.name()])].map((n) => [n, this.short(n)] as const));
  private readonly place = computed<Place | undefined>(() => (this.name() ? { folder: this.at().folder, path: under(aboveOf(this.at().path), this.name()) } : undefined), { equal: (a, b) => a?.folder === b?.folder && a?.path === b?.path });
  protected readonly info = resource({ params: () => this.place(), loader: ({ params, abortSignal }) => this.link.use<SetInfo>('set', params, { do: 'list' }, { stop: abortSignal }) });
  protected readonly now = computed(() => (this.info.hasValue() ? this.info.value() : null));
  protected readonly why = computed(() => (this.info.error() ? messageOf(this.info.error()) : ''));
  protected readonly table = computed(() => [...this.chosen()][0]);
  protected readonly ready = computed(() => {
    const s = this.split();
    return (s === 'none' || s === 'value' || /^[1-9]\d*$/.test(this.number().trim())) && ((s !== 'value' && s !== 'hash') || !!this.column().trim());
  });
  protected readonly limits = computed(() => {
    const s = this.now();
    const l = [s?.limit_rows ? plural(s.limit_rows, 'row') : '', s?.limit_bytes ? size(s.limit_bytes) : ''].filter((x) => x);
    return l.length ? `Rows that are added begin a new file after ${l.join(' or ')}.` : 'Rows that are added go into the last file, however large it gets.';
  });
  protected readonly tables: readonly Col<SetTable>[] = [
    { title: 'Table', text: (t) => t.name, grow: 1 },
    { title: 'Rows', text: (t) => count(t.rows), width: 130, right: true, look: 'num mono' },
    { title: 'Files', text: (t) => count(t.files?.length ?? 0), width: 80, right: true, look: 'num mono' },
    { title: 'Columns', text: (t) => (t.columns ?? []).map((c) => c.name).join(', '), grow: 1.4, look: 'mut' },
  ];
  protected readonly files: readonly Col<SetFile>[] = [
    { title: 'File', text: (f) => f.name, grow: 1 },
    { title: 'State', text: (f) => STATE[f.state] ?? f.state, width: 160, look: (f) => (f.state === 'good' ? 'mut' : 'amb') },
    { title: 'Size', text: (f) => size(f.bytes ?? 0), width: 110, right: true, look: 'num mono' },
  ];
  /** Places in what was read: the list wants a row to be the same thing each time. */
  protected readonly lines = computed(() => (this.rows()?.data ?? []).map((_, k) => k));
  protected readonly cells = computed<readonly Col<number>[]>(() => {
    const r = this.rows();
    return [{ title: 'Id', text: (k) => String(r?.ids[k] ?? ''), width: 90, right: true, look: 'num mono' }, ...Object.keys(r?.data[0] ?? {}).map((c) => ({ title: c, text: (k: number) => shown(r?.data[k]?.[c]), grow: 1 }))];
  });

  constructor() {
    // another set: nothing of the one before stays
    effect(() => {
      this.place();
      this.rows.set(null);
      this.chosen.set(new Set());
      this.marked.set(new Set());
    });
  }
  protected short(n: string): string {
    return n.slice(0, -END.length);
  }
  private async does<R>(o: { readonly do: string } & Readonly<Record<string, unknown>>, to?: Place, at = this.place()): Promise<R | undefined> {
    if (!at) return undefined;
    const stop = new AbortController();
    this.busy.set(stop);
    try {
      return await this.shell.try(() => this.link.use<R>('set', at, o, { stop: stop.signal, ...(to ? { to } : {}) }));
    } finally {
      this.busy.set(null);
    }
  }
  private async named(title: string): Promise<string | undefined> {
    const n = (await askText(this.shell, { title, word: 'Name of the set', button: 'Take it' }))?.trim();
    if (!n) return undefined;
    if (/[\\/]/.test(n)) {
      this.shell.say('A name without folders: the set lies beside the open file');
      return undefined;
    }
    return n.endsWith(END) ? n : n + END;
  }
  protected async other(): Promise<void> {
    const n = await this.named('Which set?');
    if (n) this.own.set(n);
  }
  protected async fresh(): Promise<void> {
    const n = await this.named('A new set');
    if (!n) return;
    if (!(await this.does<object>({ do: 'create' }, undefined, { folder: this.at().folder, path: under(aboveOf(this.at().path), n) }).then((r) => r !== undefined))) return;
    this.own.set(n);
    this.kept.reload();
    this.info.reload();
  }
  private again(): void {
    this.chosen.set(new Set());
    this.info.reload();
    this.kept.reload();
  }
  private source(title: string): Promise<Place | undefined> {
    return chooseFile(this.shell, { title, button: 'Take it', start: { folder: this.at().folder, path: aboveOf(this.at().path) } });
  }
  protected async look(t: SetTable, first = 0): Promise<void> {
    const r = await this.does<Rows>({ do: 'read', table: t.name, start: first, count: STEP });
    if (!r) return;
    this.marked.set(new Set());
    this.first.set(first);
    this.seen.set(t.name);
    this.rows.set(r);
  }
  private current(): SetTable | undefined {
    return this.now()?.tables.find((t) => t.name === this.seen());
  }
  protected turn(by: number): void {
    const t = this.current();
    if (t) void this.look(t, Math.max(0, this.first() + by * STEP));
  }
  protected async remove(): Promise<void> {
    const t = this.current();
    const ids = [...this.marked()].map((k) => this.rows()?.ids[k]).filter((i) => i !== undefined);
    if (!t || !ids.length) return;
    if ((await ask(this.shell, `Delete ${plural(ids.length, 'row')} of ${t.name}?`, ['This cannot be undone here.'], [['Keep them'], ['Delete', true]])) !== 1) return;
    const r = await this.does<{ readonly rows: number }>({ do: 'delete', table: t.name, ids });
    if (!r) return;
    this.shell.say(`${plural(r.rows, 'row')} deleted`);
    this.again();
    await this.look(t, this.first());
  }
  protected async append(): Promise<void> {
    const t = this.table();
    const f = t && (await this.source(`Rows for ${t.name}`));
    if (!f) return;
    const r = await this.does<{ readonly rows: number }>({ do: 'append', table: t.name }, f);
    if (!r) return;
    this.shell.say(`${plural(r.rows, 'row')} added to ${t.name}`);
    this.again();
    if (this.seen() === t.name) await this.look(t, this.first());
  }
  protected async out(): Promise<void> {
    const t = this.table();
    const f = t && (await chooseFile(this.shell, { title: `${t.name} as one file`, want: 'new', first: t.name, end: '.vcol', button: 'Save' }));
    if (!f) return;
    const r = await this.does<{ readonly rows: number }>({ do: 'export', table: t.name }, f);
    if (r) this.shell.say(`${plural(r.rows, 'row')} are in ${nameOf(f.path)}`);
  }
  protected async write(): Promise<void> {
    const f = await this.source('Which file becomes the table?');
    if (!f) return;
    const table = (await askText(this.shell, { title: 'The new table', word: 'Its name', value: nameOf(f.path).replace(/\.[^.]*$/, ''), button: 'Make it' }))?.trim();
    if (!table) return;
    const s = this.split();
    const n = Number(this.number().trim());
    const column = this.column().trim();
    const split = { none: undefined, rows: { by: 'rows', rows: n }, files: { by: 'rows', files: n }, value: { by: 'value', column }, hash: { by: 'hash', column, files: n } }[s];
    const r = await this.does<{ readonly rows: number }>({ do: 'write', table, ...(split ? { split } : {}) }, f);
    if (!r) return;
    this.shell.say(`${table} has ${plural(r.rows, 'row')}`);
    this.again();
  }
  protected async pack(): Promise<void> {
    const l = await chooseFiles(this.shell, { title: 'Whose tables?', many: true, button: 'Take them', start: { folder: this.at().folder, path: aboveOf(this.at().path) } });
    if (!l.length) return;
    const r = await this.does<{ readonly tables: readonly object[] }>({ do: 'pack', files: l.map((f) => ({ folder: f.folder, path: f.path })) });
    if (!r) return;
    this.shell.say(`${plural(r.tables.length, 'table')} in one new file`);
    this.again();
  }
  protected async limit(): Promise<void> {
    const v = (await askText(this.shell, { title: 'When does a new file begin?', word: 'After so many rows', value: String(this.now()?.limit_rows ?? 0), note: '0: never. It counts for rows that are added from now on.', button: 'Take it' }))?.trim();
    if (v === undefined) return;
    if (!/^\d+$/.test(v)) return this.shell.say('That is not a number');
    if (await this.does<object>({ do: 'limits', limit_rows: Number(v), limit_bytes: this.now()?.limit_bytes ?? 0 }).then((r) => r !== undefined)) this.info.reload();
  }
  protected async clean(): Promise<void> {
    if ((await this.does<object>({ do: 'clean' })) === undefined) return;
    this.shell.say('It is clean');
    this.info.reload();
  }
  protected async rebuild(): Promise<void> {
    if ((await ask(this.shell, 'Make the list of files again?', ['Vcol looks at the files beside it and writes the list anew. The data itself is not touched.'], [['Leave it'], ['Make it', true]])) !== 1) return;
    if ((await this.does<object>({ do: 'rebuild' })) !== undefined) this.again();
  }
}

export function sets(shell: Shell, u: Use, at: Place): void {
  shell.open(new Page(u, `sets:${at.folder}:${aboveOf(at.path)}`, 'Tables in many files', Sets, { u, at }));
}
