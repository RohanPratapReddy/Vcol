import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { count, plural, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Col, List } from '../../../packages/common/ui/list';
import { Pick, Seg, Tick } from '../../../packages/common/ui/parts';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import type { DatasetUse } from '../spreadsheet';
import { Cls, SIGN, Val, guess, nameFrom, pasted, shown, take } from '../values';

/** A part of a file from elsewhere that can become a table. */
interface Sheet {
  readonly name: string;
  readonly table: boolean;
  readonly rows: number;
  readonly columns: readonly { readonly name: string; readonly type: Cls }[];
  readonly notes: readonly string[];
}
interface Source {
  readonly kind: 'xlsx' | 'csv' | 'jsonl' | 'parquet' | 'database' | '';
  readonly bytes: number;
  readonly sheets: readonly Sheet[];
}
interface How {
  readonly header: boolean;
  readonly dates: string;
  readonly comma: boolean;
  readonly empty: readonly string[];
}
const KINDS = [['xlsx', 'Spreadsheet'], ['csv', 'CSV'], ['jsonl', 'JSON lines'], ['parquet', 'Parquet']] as const;
/** The file that gets the tables: the open one, or a new one that the person names. */
async function target(u: DatasetUse, first: string): Promise<Place | null> {
  const d = u.d();
  if (d) return d.place;
  return (await chooseFile(u.shell, { title: 'Where should the new file be?', want: 'new', first: `${first}.vcol`, end: '.vcol', button: 'Make it' })) ?? null;
}

@Component({
  selector: 'd-import',
  imports: [Seg, Pick, Tick, List],
  template: `
    <div class="body">
      <div class="head"><h1>Import</h1><span class="mut">{{ at() ? nameOf(at()!.path) + ', ' + size(source.value()?.bytes ?? 0) : 'a spreadsheet, CSV, JSON lines or Parquet' }}</span><span class="end"><button type="button" class="btn" (click)="choose()">{{ at() ? 'Another file' : 'Choose a file' }}</button></span></div>
      <div class="line">
        @for (k of kinds; track k[0]) {
          <span class="pick" [class.strong]="source.value()?.kind === k[0]">{{ k[1] }}</span>
        }
        <span class="mut">the kind is seen from the file itself</span>
      </div>
      @if (source.error(); as e) {
        <div class="note gap"><b>This file cannot be read.</b><span>{{ e.message }}</span></div>
      } @else if (source.value(); as s) {
        @if (!s.kind) {
          <div class="note gap"><b>This kind is not known.</b><span>Another database is brought in with "Import" in the database window, or with the command vcol db import.</span></div>
        } @else {
          <h2 class="gap">What to take <span class="mut">{{ s.kind === 'xlsx' ? 'each sheet becomes one table' : 'the file becomes one table' }}</span></h2>
          <table class="plain">
            <thead><tr><th>In the file</th><th>Name here</th><th [style]="'text-align: right'">Rows</th><th>Columns</th><th>To know</th></tr></thead>
            <tbody>
              @for (x of s.sheets; track x.name; let k = $index) {
                <tr><td><v-tick [value]="taken().has(k)" [off]="!x.table" (valueChange)="turn(k, $event)">{{ x.name }}</v-tick></td><td><input #n class="field" [attr.aria-label]="'Name of ' + x.name" [value]="name(k, x)" [disabled]="!taken().has(k)" [attr.aria-invalid]="taken().has(k) && !!bad(k, x)" [title]="bad(k, x)" (change)="names.set(withName(k, n.value))" /></td><td class="num" [style]="'text-align: right'">{{ x.table ? count(x.rows) : '' }}</td><td class="cut">{{ x.table ? columns(x) : 'no table: text in single cells' }}</td><td class="mut">{{ x.table ? x.notes.join(', ') : 'left out' }}</td></tr>
              }
            </tbody>
          </table>
          @if (s.kind === 'xlsx') {
            <div class="note plain gap"><b>Only values are taken over.</b><span>Formulas, colours, charts and pivot tables of the spreadsheet stay behind. The numbers they show now come along.</span></div>
          }
          <div class="two gap">
            <section>
              <h2>How to read it</h2>
              @if (s.kind === 'xlsx' || s.kind === 'csv') {
                <div class="line"><span [style]="'width: 180px'">First line holds the names</span><v-seg name="First line holds the names" [width]="60" [of]="[[true, 'Yes'], [false, 'No']]" [value]="how().header" (valueChange)="set({ header: $event })" /></div>
              }
              @if (s.kind === 'csv') {
                <div class="line"><span [style]="'width: 180px'">Dates written as</span><v-pick name="Dates written as" [of]="[['ymd', 'year-month-day'], ['dmy', 'day.month.year'], ['mdy', 'month/day/year']]" [value]="how().dates" (valueChange)="set({ dates: $event })" /></div>
                <div class="line"><span [style]="'width: 180px'">Decimal sign</span><v-seg name="Decimal sign" [width]="70" [of]="[[false, 'Point'], [true, 'Comma']]" [value]="how().comma" (valueChange)="set({ comma: $event })" /></div>
              }
              <div class="line"><span [style]="'width: 180px'">Cells that count as empty</span><input #e class="field" aria-label="Cells that count as empty" placeholder="n/a, -" [value]="how().empty.join(', ')" (change)="set({ empty: words(e.value) })" /></div>
            </section>
            <section>
              <h2>Looks like <span class="mut">the first rows of {{ first()?.name }}</span></h2>
              @if (sample.value(); as r) {
                <v-list name="First rows" whole [picks]="false" [height]="30" [rows]="r.rows" [cols]="sampleCols()" />
              }
            </section>
          </div>
        }
      } @else if (at()) {
        <p class="wait">Looking into the file ..</p>
      } @else {
        <div class="center"><h2>Choose a file</h2><p>It is only looked at. Nothing is written before you say so.</p></div>
      }
    </div>
    <div class="foot"><span class="said">{{ taken().size ? plural(taken().size, 'table') + ', ' + plural(total(), 'row') : 'Import: nothing is written yet' }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!ready()" (click)="go()">Import {{ taken().size ? plural(taken().size, 'table') : '' }}</button></div>
  `,
})
export class ImportData {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  readonly u = input.required<DatasetUse>();
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  protected readonly nameOf = nameOf;
  protected readonly size = size;
  protected readonly count = count;
  protected readonly plural = plural;
  protected readonly kinds = KINDS;
  readonly from = input<Place | null>(null);
  protected readonly at = linkedSignal(() => this.from());
  protected readonly how = signal<How>({ header: true, dates: 'ymd', comma: false, empty: [] });
  protected readonly names = signal<ReadonlyMap<number, string>>(new Map());
  protected readonly source = resource({
    params: () => (this.at() ? { at: this.at()!, how: this.how() } : undefined),
    loader: ({ params: p, abortSignal }) => this.link.use<Source>('pages', p.at, { do: 'source', ...p.how }, { stop: abortSignal }),
  });
  protected readonly taken = linkedSignal<ReadonlySet<number>>(() => new Set((this.source.value()?.sheets ?? []).flatMap((s, k) => (s.table ? [k] : []))));
  protected readonly first = computed(() => (this.source.value()?.sheets ?? []).find((_, k) => this.taken().has(k)) ?? null);
  protected readonly total = computed(() => (this.source.value()?.sheets ?? []).reduce((a, s, k) => a + (this.taken().has(k) ? s.rows : 0), 0));
  protected readonly sample = resource({
    params: () => (this.at() && this.first() ? { at: this.at()!, how: this.how(), sheet: this.first()!.name } : undefined),
    loader: ({ params: p, abortSignal }) => this.link.use<{ readonly rows: readonly (readonly Val[])[] }>('pages', p.at, { do: 'source_rows', sheet: p.sheet, count: 6, ...p.how }, { stop: abortSignal }),
  });
  protected readonly sampleCols = computed<readonly Col<readonly Val[]>[]>(() => (this.first()?.columns ?? []).slice(0, 7).map((c, k) => ({ title: c.name, text: (r) => shown(r[k], c.type), ...(c.type === 'number' ? { look: 'num', right: true } : {}) })));
  constructor() {
    effect(() => this.u().status.set(this.at() ? 'Import: nothing is written yet' : 'Import: choose a file'));
  }
  protected async choose(): Promise<void> {
    const p = await chooseFile(this.shell, { title: 'What should be imported?' });
    if (!p) return;
    this.names.set(new Map());
    this.at.set(p);
  }
  protected columns(s: Sheet): string {
    return s.columns.map((c) => c.name).join(', ');
  }
  protected name(k: number, s: Sheet): string {
    const one = this.source.value()?.sheets.length === 1;
    return this.names().get(k) ?? nameFrom(one ? nameOf(this.at()!.path).replace(/\.[^.]*$/, '') : s.name);
  }
  protected bad(k: number, s: Sheet): string {
    const n = this.name(k, s);
    if (!n) return 'it needs a name';
    if (this.u().d()?.table(n)) return `there is a table ${n} already`;
    return (this.source.value()?.sheets ?? []).some((x, i) => i !== k && this.taken().has(i) && this.name(i, x) === n) ? 'two have this name' : '';
  }
  protected withName(k: number, n: string): ReadonlyMap<number, string> {
    return new Map(this.names()).set(k, nameFrom(n));
  }
  protected turn(k: number, on: boolean): void {
    this.taken.update((s) => {
      const n = new Set(s);
      if (on) n.add(k);
      else n.delete(k);
      return n;
    });
  }
  protected set(o: Partial<How>): void {
    this.how.update((h) => ({ ...h, ...o }));
  }
  protected words(t: string): readonly string[] {
    return t.split(',').map((x) => x.trim()).filter(Boolean);
  }
  protected readonly ready = computed(() => this.taken().size > 0 && (this.source.value()?.sheets ?? []).every((s, k) => !this.taken().has(k) || !this.bad(k, s)));
  protected close(): void {
    void this.u().shell.close(this.thisPage, true);
  }
  protected async go(): Promise<void> {
    const u = this.u();
    const at = this.at()!;
    const to = await target(u, nameOf(at.path).replace(/\.[^.]*$/, ''));
    if (!to) return;
    const tables = (this.source.value()?.sheets ?? []).flatMap((s, k) => (this.taken().has(k) ? [{ sheet: s.name, name: this.name(k, s) }] : []));
    const done = await u.job(`Import ${nameOf(at.path)}`, (stop, on) => this.link.use<{ readonly rows: number }>('pages', to, { do: 'import', tables, ...this.how() }, { to: at, stop, on: (p) => on(p.done, p.total) }));
    if (!done) return;
    this.close();
    if (u.d()) await u.again();
    else await u.openFile(to);
    u.table(tables[0]!.name);
    u.status.set(`${plural(tables.length, 'table')} with ${plural(done.rows, 'row')} came in`);
  }
}

/** Rows that were pasted, or a CSV text that was dropped, become a table; without a text one names the columns. */
@Component({
  selector: 'd-paste-table',
  imports: [Pick, Tick, List],
  template: `
    <div class="body">
      @if (text() && lines().length) {
        <div class="head"><h1>What you pasted</h1><span class="mut">{{ plural(lines().length, 'line') }}, {{ plural(wide(), 'column') }}</span></div>
      } @else {
        <div class="head"><h1>Make a table</h1><span class="mut">Name the columns, then type.</span></div>
      }
      <div class="line"><span>Name of the table</span><input #n class="field" aria-label="Name of the table" [value]="name()" [attr.aria-invalid]="!!bad()" (input)="name.set(n.value)" />
        @if (lines().length) {
          <v-tick [(value)]="header">The first line holds the names</v-tick><v-tick [(value)]="whole">Leave out lines without a value</v-tick>
        }
        <span class="amb">{{ bad() }}</span>
      </div>
      <table class="plain gap" [style]="'max-width: 760px'">
        <thead><tr><th>Column</th><th>Kind</th>@if (lines().length) {<th>In it</th>}<th></th></tr></thead>
        <tbody>
          @for (c of columns(); track $index; let k = $index) {
            <tr><td><input #x class="field" [attr.aria-label]="'Name of column ' + (k + 1)" [value]="c.name" (change)="change(k, { name: x.value.trim() })" /></td><td><v-pick [name]="'Kind of ' + c.name" [of]="kinds" [value]="c.type" (valueChange)="change(k, { type: $event })" /></td>@if (lines().length) {<td [class]="c.wrong ? 'amb' : 'mut'">{{ c.note }}</td>}<td><button type="button" class="link" (click)="drop(k)">Take out</button></td></tr>
          }
        </tbody>
      </table>
      <button type="button" class="link gap" (click)="add()">Add a column</button>
      @if (lines().length) {
        <v-list class="gap" name="What you pasted" whole [picks]="false" [height]="30" [rows]="body().slice(0, 12)" [cols]="cols()" />
        <p class="mut gap">The kinds are a proposal. Change any of them before the table is made.</p>
      }
    </div>
    <div class="foot"><span class="said">{{ body().length ? plural(body().length, 'row') + ', ' : '' }}{{ plural(columns().length, 'column') }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!ready()" (click)="make()">Make the table</button></div>
  `,
})
export class PasteTable {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  readonly u = input.required<DatasetUse>();
  readonly text = input('');
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  protected readonly plural = plural;
  protected readonly kinds = (['text', 'number', 'date', 'datetime', 'logical'] as const).map((k) => [k, SIGN[k]] as const);
  protected readonly name = signal('');
  protected readonly lines = computed(() => pasted(this.text()));
  protected readonly wide = computed(() => Math.max(0, ...this.lines().map((l) => l.length)));
  /** Names stand above when the first line is of another kind than what follows. */
  protected readonly header = linkedSignal(() => {
    const l = this.lines();
    return l.length > 1 && l[0]!.every((c, k) => c.trim() !== '' && (guess([c]) === 'text' || guess([c]) !== guess(l.slice(1, 50).map((r) => r[k] ?? '')))) && new Set(l[0]).size === l[0]!.length;
  });
  protected readonly whole = signal(false);
  protected readonly body = computed(() => this.lines().slice(this.header() ? 1 : 0).filter((r) => r.some((c) => c.trim()) && (!this.whole() || (r.length === this.wide() && r.every((c) => c.trim())))));
  private readonly own = linkedSignal<readonly { readonly name: string; readonly type: Cls }[]>(() => {
    const l = this.lines();
    if (!l.length) return [{ name: 'id', type: 'number' }, { name: 'name', type: 'text' }];
    const rest = l.slice(this.header() ? 1 : 0, 2000);
    return Array.from({ length: this.wide() }, (_, k) => ({ name: (this.header() ? l[0]![k]?.trim() : '') || `column_${k + 1}`, type: guess(rest.map((r) => r[k] ?? '')) }));
  });
  protected readonly columns = computed(() => this.own().map((c, k) => {
    let wrong = 0;
    let none = 0;
    const seen = new Set<string>();
    for (const r of this.body()) {
      const t = (r[k] ?? '').trim();
      if (!t) none++;
      else {
        if (seen.size < 100) seen.add(t);
        try {
          take(t, c.type);
        } catch {
          wrong++;
        }
      }
    }
    return { ...c, wrong, note: wrong ? `${plural(wrong, 'cell')} do not fit` : `${seen.size < 100 ? plural(seen.size, 'value') : 'many values'}${none ? `, ${count(none)} empty` : ', each complete'}` };
  }));
  protected change(k: number, o: Partial<{ name: string; type: Cls }>): void {
    this.own.update((l) => l.map((c, i) => (i === k ? { ...c, ...o } : c)));
  }
  protected drop(k: number): void {
    this.out.update((s) => [...s, this.index()[k]!]);
    this.own.update((l) => l.filter((_, i) => i !== k));
  }
  /** Columns of the text that were taken out, by their first place. */
  private readonly out = signal<readonly number[]>([]);
  private readonly index = computed(() => Array.from({ length: Math.max(this.wide(), this.own().length + this.out().length) }, (_, k) => k).filter((k) => !this.out().includes(k)));
  protected add(): void {
    this.own.update((l) => [...l, { name: `column_${l.length + 1}`, type: 'text' }]);
  }
  protected readonly cols = computed<readonly Col<readonly string[]>[]>(() => this.own().map((c, k) => ({ title: c.name, text: (r) => r[this.index()[k]!] ?? '', ...(c.type === 'number' ? { look: 'num', right: true } : {}) })));
  protected readonly bad = computed(() => {
    const n = this.name().trim();
    if (!n) return '';
    if (this.u().d()?.table(n)) return `there is a table ${n} already`;
    return new Set(this.own().map((c) => c.name.toLowerCase())).size < this.own().length ? 'two columns have the same name' : '';
  });
  protected readonly ready = computed(() => !!this.name().trim() && !this.bad() && this.own().length > 0 && this.own().every((c) => c.name) && this.columns().every((c) => !c.wrong));
  constructor() {
    effect(() => this.u().status.set(this.text() ? 'A look at what you pasted, nothing is written yet' : 'A new table, nothing is written yet'));
  }
  protected close(): void {
    void this.u().shell.close(this.thisPage, true);
  }
  protected async make(): Promise<void> {
    const u = this.u();
    const table = this.name().trim();
    const to = await target(u, table);
    if (!to) return;
    const columns = this.own();
    const at = this.index();
    const rows = this.body().map((r) => columns.map((c, k) => ((r[at[k]!] ?? '').trim() ? take(r[at[k]!]!, c.type) : null)));
    const ok = await this.shell.try(() => this.link.use('pages', to, { do: 'table_new', table, columns: columns.map((c) => ({ name: c.name, type: c.type })) }, { data: new TextEncoder().encode(JSON.stringify(rows)) }).then(() => true));
    if (!ok) return;
    this.close();
    if (u.d()) await u.again();
    else await u.openFile(to);
    u.table(table);
    u.status.set(`${table} is there, with ${plural(rows.length, 'row')}`);
  }
}
