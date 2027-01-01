import { Component, computed, effect, inject, input, signal, untracked, viewChild } from '@angular/core';
import { count, later, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { askText } from '../ui/ask';
import { Kv, Pick, Seg } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { CellAt, Grid, GridCol } from '../../../apps/dataset/grid';
import type { Dataset } from '../../../apps/dataset/model';
import { Edits, Row, Rows } from '../../../apps/dataset/rows';
import type { Cls, Val } from '../../../apps/dataset/values';
import { DataState, Viewed } from './viewed';

/** What a type of the file is for the grid: how it is written, and what may be typed. */
function clsOf(type: string): Cls {
  const t = type.toLowerCase();
  if (/^bool/.test(t)) return 'logical';
  if (/^(unsigned|u?int|float|double|real|decimal|numeric|number|half)/.test(t)) return 'number';
  if (/^(timestamp|datetime)/.test(t)) return 'datetime';
  if (/^date/.test(t)) return 'date';
  if (/^(json|struct|map|object)/.test(t)) return 'object';
  return /^list/.test(t) ? 'list' : 'text';
}
interface Spot {
  readonly row: number;
  readonly column: number;
}
/** Without a row: not found so far, and `next` is where to go on. */
type FoundAt = { readonly row: number | null; readonly column: number | null; readonly next?: Spot } | null;

/** Everything goes to the service at once, which knows what the format can hold and takes back what it has done. */
class Direct extends Edits {
  constructor(private readonly tell: (cells: readonly { readonly row: number; readonly column: string; readonly value: Val }[]) => void) {
    super();
  }
  override put(_word: string, cells: readonly { readonly row: number; readonly column: string; readonly old: Val; readonly now: Val }[]): void {
    const real = cells.filter((c) => JSON.stringify(c.old) !== JSON.stringify(c.now)).map((c) => ({ row: c.row, column: c.column, value: c.now }));
    if (real.length) this.tell(real);
  }
}

export class TableModel {
  readonly rows: Rows;
  readonly edits: Edits;
  readonly find = signal('');
  readonly with = signal('');
  readonly letters = signal(false);
  readonly wrong = signal<readonly { readonly row: number; readonly column: string; readonly why: string }[]>([]);
  private queue: Promise<unknown> = Promise.resolve();
  constructor(readonly v: Viewed) {
    const rowsOf = async (_t: string, _s: unknown, o: { start: number; count: number }) => {
      const s = v.data.state()!;
      const r = await v.data.ask<{ rows: readonly Row[] }>({ do: 'rows', at: o.start, count: o.count });
      return { columns: s.columns.map((c) => ({ name: c.name, type: clsOf(c.type) })), rows: r.rows, total: s.rows };
    };
    this.rows = new Rows({ rowsOf } as unknown as Dataset);
    this.edits = new Direct((cells) => this.does({ do: 'change', cells, typed: true }));
  }
  private static readonly all = new WeakMap<Viewed, TableModel>();
  static of(v: Viewed): TableModel {
    let m = TableModel.all.get(v);
    if (!m) TableModel.all.set(v, (m = new TableModel(v)));
    return m;
  }
  load(): Promise<void> {
    return this.rows.set('', []);
  }
  /** Questions that change something go one after the other. */
  does(q: { readonly do: string } & Readonly<Record<string, unknown>>, then?: (r: DataState & { readonly cells?: number }) => void): void {
    this.queue = this.queue.then(() =>
      this.v.shell.try(async () => {
        const r = await this.v.data.do<DataState & { readonly cells?: number }>(q);
        await this.load();
        then?.(r);
      }),
    );
  }
  get quiet(): Promise<unknown> {
    return this.queue;
  }
}

/** A table that another program made: CSV, TSV, JSON, Excel, Parquet. It is shown and changed as it is, and saved in its own format. */
@Component({
  selector: 'v-table',
  imports: [Grid],
  host: { class: 'sheet', '(keydown)': 'key($event)' },
  template: `
    <div class="view-bar">
      <input #f class="field" [style.width.px]="writes() ? 200 : 240" placeholder="Find" aria-label="Find" [value]="m().find()" (input)="m().find.set(f.value); look()" (keydown.enter)="step(1)" />
      @if (writes() && s()?.finds) {
        <input #r class="field" [style]="'width: 200px'" placeholder="Replace" aria-label="Replace with" [value]="m().with()" (input)="m().with.set(r.value)" />
        <button type="button" class="btn" [disabled]="!m().find()" (click)="replace(false)">In this column</button>
        <button type="button" class="btn" [disabled]="!m().find()" (click)="replace(true)">Everywhere</button>
      } @else {
        <button type="button" class="btn" [disabled]="!m().find()" (click)="step(-1)">Before</button>
        <button type="button" class="btn" [disabled]="!m().find()" (click)="step(1)">Next</button>
      }
      <label class="tick" [style]="'min-height: 18px; margin-left: 12px'"><input type="checkbox" [checked]="m().letters()" (change)="m().letters.set(!m().letters())" /><span>large and small letters differ</span></label>
      @if (writes()) {
        <span [style]="'flex: 1'"></span>
        <button type="button" class="btn" [disabled]="!s()?.undo" (click)="m().does({ do: 'undo' })">Undo</button>
        <button type="button" class="btn" [disabled]="!s()?.redo" (click)="m().does({ do: 'redo' })">Redo</button>
      }
    </div>
    <div class="view-main">
      @if (problem() || m().rows.wrong(); as w) {
        <p class="wait">{{ w }}</p>
      } @else if (!m().rows.ready()) {
        <p class="wait">Reading the table ..</p>
      } @else if (!cols().length) {
        <p class="wait">There are no columns in it.</p>
      } @else {
        <d-grid [name]="v().name" [rows]="m().rows" [cols]="cols()" [edits]="m().edits" [writes]="writes()" [menus]="writes() && shape()" (cellMenu)="cell($event)" (colMenu)="column($event)" (pasted)="pasted($event)" />
      }
    </div>
    <div class="foot">
      <span class="said">{{ writes() ? v().keeper.saves : (v().keeper.why() ?? s()?.why ?? facts()) }}</span>
      @if (writes()) {
        <button type="button" class="btn" (click)="add()">Add a row</button>
        <button type="button" class="btn" [disabled]="!s()?.changed" (click)="away()">Throw my changes away</button>
        <button type="button" class="btn main" [disabled]="!s()?.changed" (click)="save()">Save</button>
      } @else {
        <button type="button" class="btn main" [disabled]="v().keeper.why() !== null || !(s()?.change || v().waits())" (click)="v().write(v().data, 'data')">Write</button>
      }
    </div>
  `,
})
export class TableView {
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  private readonly grid = viewChild(Grid);
  protected readonly m = computed(() => TableModel.of(this.v()));
  protected readonly s = computed(() => this.v().data.state());
  protected readonly writes = computed(() => this.v().change() && !!this.s()?.change);
  /** Columns can be added and named anew; Excel and Parquet do not let. */
  protected readonly shape = computed(() => !['excel', 'parquet'].includes(this.s()?.format ?? ''));
  protected readonly cols = computed<readonly GridCol[]>(() => (this.s()?.columns ?? []).map((c) => ({ name: c.name, type: clsOf(c.type) })));
  protected readonly problem = signal('');
  protected readonly look = later(300, () => void this.step(1, true));
  constructor() {
    effect(() => {
      const v = this.v();
      untracked(() => void this.begin(v));
    });
    effect(() => {
      const s = this.s();
      const g = this.grid();
      if (!s) return;
      const [a, b] = g?.span() ?? [0, 0];
      this.v().tell(s.changed ? 'Changed, not saved' : `${this.facts()}${b ? `, rows ${count(a)} to ${count(b)} shown` : ''}`);
    });
  }
  protected facts(): string {
    const s = this.s();
    return s ? `${plural(s.rows, 'row')}, ${plural(s.columns.length, 'column')}` : '';
  }
  private async begin(v: Viewed): Promise<void> {
    try {
      await v.session('data');
      if (!this.m().rows.ready()) await this.m().load();
    } catch (e) {
      this.problem.set(messageOf(e));
    }
  }

  // ---- finding
  protected async step(way: number, here = false): Promise<void> {
    const g = this.grid();
    const find = this.m().find();
    if (!g || !find) return;
    const [r, c] = g.at();
    let from: Spot | null = { row: r, column: here || way < 0 ? c : c + 1 };
    while (from) {
      const at: Spot = from;
      const f: FoundAt | undefined = await this.shell.try(() => this.v().data.ask<FoundAt>({ do: 'find', find, case: this.m().letters(), from: at, back: way < 0 }));
      if (f === undefined || find !== this.m().find()) return;
      if (f && f.row !== null && f.column !== null) return g.go(f.row, f.column);
      from = f?.next ?? null;
    }
    this.v().tell(`"${find}" is not there${here ? '' : ' in this direction'}`);
  }
  protected replace(all: boolean): void {
    const c = this.cols()[this.grid()?.at()[1] ?? 0];
    const m = this.m();
    m.does({ do: 'replace', find: m.find(), with: m.with(), case: m.letters(), ...(all || !c ? {} : { column: c.name }) }, (r) => {
      m.wrong.set(r.wrong ?? []);
      this.shell.say(`${plural(r.cells ?? 0, 'cell')} changed${r.wrong?.length ? `, ${count(r.wrong.length)} left as they were: the new value does not fit there` : ''}`);
    });
  }

  // ---- changing
  protected add(): void {
    this.m().does({ do: 'change', add: [{}] }, (s) => this.grid()?.go(s.rows - 1, 0));
  }
  private rowsIn(): readonly number[] {
    const a = this.grid()!.chosen();
    return Array.from({ length: a.r1 - a.r0 + 1 }, (_, k) => a.r0 + k);
  }
  protected cell(e: CellAt): void {
    const rows = this.rowsIn();
    this.shell.menu(e.event instanceof MouseEvent ? e.event : { clientX: innerWidth / 2, clientY: innerHeight / 3 }, [
      { label: 'Copy this value', icon: 'copy', run: () => navigator.clipboard.writeText(e.value === null ? '' : typeof e.value === 'object' ? JSON.stringify(e.value) : String(e.value)).then(() => this.shell.say('Copied')) },
      { label: 'Change it', note: 'Enter', icon: 'edit', run: this.writes() ? () => this.grid()!.begin(e.row, e.col) : null, why: 'Press "Write" below first' },
      { label: rows.length === 1 ? 'Delete this row' : `Delete these ${count(rows.length)} rows`, icon: 'delete-row', line: true, run: this.writes() ? () => this.m().does({ do: 'change', remove: rows }) : null, why: 'Press "Write" below first' },
    ]);
  }
  protected column(e: { readonly col: number; readonly event: MouseEvent }): void {
    const c = this.cols()[e.col];
    if (!c || !this.writes() || !this.shape()) return;
    const name = async (title: string, value: string): Promise<string | undefined> => askText(this.shell, { title, value, button: 'Take over' });
    this.shell.menu(e.event, [
      { label: 'Rename ..', icon: 'edit', run: async () => { const to = await name(`Rename ${c.name}`, c.name); if (to && to !== c.name) this.m().does({ do: 'column', rename: c.name, to }); } },
      { label: 'Add a column at the end ..', icon: 'addcol', run: async () => { const add = await name('New column', ''); if (add) this.m().does({ do: 'column', add }); } },
      { label: `Delete ${c.name}`, icon: 'trash', line: true, run: () => this.m().does({ do: 'column', drop: c.name }) },
    ]);
  }
  /** Cells from another program, from the chosen cell on; what is too much below becomes new rows. */
  protected pasted(e: { readonly text: string; readonly row: number; readonly col: number }): void {
    const cols = this.cols();
    const lines = e.text.replace(/\r\n?/g, '\n').replace(/\n$/, '').split('\n').map((l) => l.split('\t'));
    const all = this.s()?.rows ?? 0;
    const cells = lines.flatMap((l, r) => (e.row + r < all ? l.flatMap((value, c) => (cols[e.col + c] ? [{ row: e.row + r, column: cols[e.col + c]!.name, value: value === '' ? null : value }] : [])) : []));
    const add = lines.slice(Math.max(0, all - e.row)).map((l) => Object.fromEntries(l.flatMap((value, c) => (cols[e.col + c] && value !== '' ? [[cols[e.col + c]!.name, value]] : []))));
    this.m().does({ do: 'change', typed: true, ...(cells.length ? { cells } : {}), ...(add.length ? { add } : {}) });
  }
  protected async save(): Promise<void> {
    await this.m().quiet;
    const c = await this.shell.try(() => this.v().data.ask<{ wrong: readonly { row: number; column: string; why: string }[] }>({ do: 'check' }));
    if (!c) return;
    this.m().wrong.set(c.wrong);
    if (c.wrong.length) {
      const w = c.wrong[0]!;
      this.shell.say(`Row ${count(w.row + 1)}, ${w.column}: ${w.why}`, 'Go there', () => this.grid()?.go(w.row, Math.max(0, this.cols().findIndex((x) => x.name === w.column))));
      return;
    }
    await this.v().save(this.v().data);
  }
  protected async away(): Promise<void> {
    await this.shell.try(() => this.v().throwAway(this.v().data, 'data'));
    this.m().wrong.set([]);
    this.v().change.set(false);
    await this.m().load();
  }
  protected key(e: KeyboardEvent): void {
    if (!(e.ctrlKey || e.metaKey) || e.defaultPrevented) return;
    const k = e.key.toLowerCase();
    if (k === 's' && this.writes()) void this.save();
    else if (k === 'f') (e.currentTarget as HTMLElement).querySelector<HTMLInputElement>('.view-bar input')?.focus();
    else if (k === 'z' && this.writes() && !(e.target instanceof HTMLInputElement)) this.m().does({ do: e.shiftKey ? 'redo' : 'undo' });
    else return;
    e.preventDefault();
    e.stopPropagation();
  }
}

const NAMES: Readonly<Record<string, string>> = { csv: 'CSV', tsv: 'TSV', json: 'JSON', jsonl: 'JSON lines', excel: 'Excel', parquet: 'Parquet' };
const SIGNS = [[',', 'comma'], [';', 'semicolon'], ['\t', 'tab'], ['|', 'upright line']] as const;

@Component({
  selector: 'v-table-side',
  imports: [Kv, Pick, Seg],
  template: `
    <section class="part"><h3>This file</h3><v-kv [of]="facts()" /></section>
    @if (s(); as s) {
      @if (s.sheets && s.sheets.length > 1) {
        <section class="part"><h3>Sheet</h3><v-pick name="Sheet" [of]="sheets()" [value]="s.sheet ?? ''" (valueChange)="anew({ sheet: $event })" /></section>
      }
      @if (s.format === 'csv' || s.format === 'tsv' || s.format === 'excel') {
        <section class="part">
          <h3>How it is read</h3>
          <div class="line"><span class="half">First line holds the names</span><v-seg name="First line holds the names" [width]="44" [of]="[[true, 'Yes'], [false, 'No']]" [value]="s.header !== false" (valueChange)="anew({ header: $event })" /></div>
          @if (s.format !== 'excel') {
            <div class="line"><span class="half">Between the cells</span><v-pick name="Between the cells" [of]="signs" [value]="$any(s.separator ?? ',')" (valueChange)="anew({ separator: $event })" /></div>
          }
          @if (s.changed) {
            <p class="small">Save or throw your changes away first.</p>
          }
        </section>
      }
      <section class="part"><h3>Columns</h3><v-kv [of]="columns()" /></section>
      @if (m().wrong().length) {
        <section class="part"><h3>What does not fit</h3>
          @for (w of m().wrong().slice(0, 20); track $index) {
            <p class="small amb">Row {{ w.row + 1 }}, {{ w.column }}: {{ w.why }}</p>
          }
        </section>
      }
    }
  `,
})
export class TableSide {
  readonly v = input.required<Viewed>();
  protected readonly signs = SIGNS;
  protected readonly s = computed(() => this.v().data.state());
  protected readonly m = computed(() => TableModel.of(this.v()));
  protected readonly sheets = computed(() => (this.s()?.sheets ?? []).map((x) => [x, x] as const));
  protected readonly columns = computed(() => (this.s()?.columns ?? []).slice(0, 200).map((c) => [c.name, c.type] as const));
  protected readonly facts = computed(() => {
    const s = this.s();
    return s ? [['Kind', NAMES[s.format] ?? s.format], ['Rows', count(s.rows)], ['Columns', count(s.columns.length)], ...(s.as ? [['Letters', s.as.toUpperCase()] as const] : []), ['Size', size(this.v().bytes)]] as const : [];
  });
  /** Read once more, in another way. */
  protected async anew(o: Readonly<Record<string, unknown>>): Promise<void> {
    const v = this.v();
    if (this.s()?.changed) return v.shell.say('Save or throw your changes away first');
    const s = this.s()!;
    const was = v.reads;
    v.reads = { ...(s.format === 'excel' ? {} : { separator: s.separator }), ...(s.sheet ? { sheet: s.sheet } : {}), ...v.reads, ...o };
    if ((await v.shell.try(() => v.throwAway(v.data, 'data').then(() => true))) === undefined) {
      v.reads = was;
      await v.shell.try(() => v.session('data'));
    }
    await this.m().load();
  }
}
