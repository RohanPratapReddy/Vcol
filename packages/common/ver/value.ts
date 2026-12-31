import { Component, computed, input, linkedSignal, resource, signal } from '@angular/core';
import { day, plural } from '../data';
import { Col, List as Rows } from '../ui/list';
import { Kv, Pick } from '../ui/parts';
import { Cell, NOW, Version, columnName, shown, tableName } from './family';
import type { VersionsPlace } from './place';

interface Step {
  readonly value: Cell;
  readonly from: number;
  readonly until: number;
  readonly by: Version;
  readonly row: number;
}
/** One value through all versions: who wrote it, and what stood there before. */
@Component({
  selector: 'v-ver-value',
  imports: [Rows, Pick, Kv],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>One value over time</h1><span class="mut">who wrote it, and what stood there before</span></div>
      <div class="line">
        <span>Table</span><v-pick name="Table" [of]="tables()" [(value)]="t" />
        <span>row</span><input #r class="field mono" [style]="'width: 90px'" type="number" min="0" aria-label="Row" [value]="at()" (change)="at.set(+r.value)" />
        <span>column</span><v-pick name="Column" [of]="columns()" [(value)]="c" />
        <button type="button" class="btn main" (click)="steps.reload()">Show</button>
      </div>
      @if (steps.error(); as e) {
        <p class="amb gap">{{ e.message }}</p>
      } @else if (steps.value(); as all) {
        <div class="box pad gap">
          <div [style]="'display: flex; gap: 2px'" role="img" [attr.aria-label]="'It had ' + all.length + ' values'">
            @for (s of line(); track $index) {
              <div [style]="'min-width: 40px'" [style.flex-grow]="s.wide"><div class="mono strong cut" [style]="'height: 40px; padding: 0 14px; border-radius: 4px; line-height: 40px'" [style.background]="$last ? 'var(--s1)' : 'var(--cho)'" [style.color]="$last ? 'var(--surf)' : null">{{ show(s.value) }}</div><div class="mut cut" [style]="'padding-top: 8px'">{{ day(s.from) }}</div></div>
            }
          </div>
        </div>
        <h2 [style]="'margin: 28px 0 10px'">Every value it had</h2>
        <v-list [whole]="true" [height]="42" name="Values" [rows]="all" [cols]="cols" [(chosen)]="chosen" />
        <h2 [style]="'margin: 28px 0 10px'">The row</h2>
        <v-kv [wide]="true" [of]="row.value() ?? []" />
      } @else {
        <p class="wait">Looking in {{ versions() }} ..</p>
      }
    </div>
    <div class="foot"><span class="said">Looked up in {{ versions() }}</span>
      @if (one(); as s) {
        <button type="button" class="btn" (click)="f().openOld(s.by)">Open the version of {{ day(s.from) }}</button>
        <button type="button" class="btn" [disabled]="s.by.parent === null" (click)="f().undo(s.by)">Take back ..</button>
      }
    </div>
  `,
})
export class OneValue {
  readonly f = input.required<VersionsPlace>();
  readonly version = input(NOW);
  readonly table = input('');
  readonly database = input('');
  readonly column = input('');
  readonly row0 = input(0, { alias: 'row' });
  protected readonly at = linkedSignal(() => this.row0());
  protected readonly t = linkedSignal(() => (this.database() ? `${this.database()}.${this.table()}` : this.table()));
  protected readonly c = linkedSignal(() => this.column());
  protected readonly chosen = signal<ReadonlySet<Step>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? this.steps.value()?.[0] ?? null);
  protected readonly show = shown;
  protected readonly day = day;
  protected readonly versions = computed(() => plural(this.f().count(), this.f().word));
  private readonly v = computed(() => this.version() || this.f().newest()?.version || 1);
  private readonly all = resource({ params: () => this.v(), loader: ({ params: v }) => this.f().tables(v) });
  protected readonly tables = computed(() => (this.all.value() ?? []).map((t) => [tableName(t), tableName(t)] as const));
  private readonly now = computed(() => this.all.value()?.find((t) => tableName(t) === this.t()));
  protected readonly columns = computed(() => (this.now()?.columns ?? []).map((c) => [columnName(c), columnName(c)] as const));
  protected readonly steps = resource({
    params: () => (this.now() && this.c() ? { t: this.now()!, c: this.c(), row: this.at(), v: this.v() } : undefined),
    loader: async ({ params: p }): Promise<readonly Step[]> => {
      // each step asks who wrote it, and goes on from the version before
      const out: Step[] = [];
      let version = p.v;
      let row = p.row;
      let until = 0;
      for (let n = 0; n < 50; n++) {
        const w = await this.f().ask<{ version: number; row: number; value: Cell; before: Cell; by: Version; row_before?: number | null }>({ do: 'who', version, table: p.t.table, database: p.t.database, column: p.c, row });
        out.push({ value: w.value, from: w.by.time, until, by: w.by, row: w.row });
        if (w.by.parent === null || w.row_before == null) break;
        until = w.by.time;
        version = w.by.parent;
        row = w.row_before;
      }
      return out;
    },
  });
  protected readonly row = resource({
    params: () => (this.now() ? { t: this.now()!, row: this.at(), v: this.v() } : undefined),
    loader: async ({ params: p }) => {
      const r = await this.f().rows(p.v, p.t.table, { database: p.t.database, rows: [p.row] });
      return r.columns.map((c, k) => [c, shown(r.rows[0]?.[k])] as const);
    },
  });
  protected readonly line = computed(() => {
    const all = [...(this.steps.value() ?? [])].reverse();
    const end = Date.now();
    return all.map((s) => ({ ...s, wide: Math.max(1, Math.round(((s.until || end) - s.from) / 3600e3)) }));
  });
  protected readonly cols: readonly Col<Step>[] = [
    { title: 'Value', width: 130, look: 'mono', text: (s) => shown(s.value) },
    { title: 'From', width: 120, text: (s) => day(s.from) },
    { title: 'Until', width: 120, text: (s) => (s.until ? day(s.until) : 'now') },
    { title: 'By', width: 90, text: (s) => s.by.author },
    { title: 'Version that brought it', text: (s) => s.by.note.split('\n')[0] || String(s.by.version) },
    { title: 'Why', look: 'mut', text: (s) => s.by.note.split('\n').slice(1).join(' ').trim() },
  ];
}
