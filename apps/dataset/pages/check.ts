import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { Page } from '../../../packages/common/frame/use';
import { ask } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import { Choice, Tick } from '../../../packages/common/ui/parts';
import { Cond, Step } from '../model';
import type { DatasetUse } from '../spreadsheet';

/** Something in a table that may be wrong. The engine finds it, a person decides. */
interface Finding {
  readonly id: string;
  readonly column: string;
  readonly title: string;
  readonly rows: number;
  readonly note: string;
  /** The rows it speaks of. */
  readonly where: Cond;
  /** What would mend it: a word for the button, and the same as steps of a sheet. */
  readonly fix?: { readonly word: string; readonly steps: readonly Step[]; readonly rule?: boolean };
  readonly now?: readonly (readonly [string, string])[];
}
interface CheckOf {
  readonly rows: number;
  readonly columns: number;
  readonly findings: readonly Finding[];
  readonly fine: readonly string[];
}
const picked = new WeakMap<Page, ReturnType<typeof signal<Finding | null>>>();
const pickOf = (p: Page): ReturnType<typeof signal<Finding | null>> => {
  if (!picked.has(p)) picked.set(p, signal<Finding | null>(null));
  return picked.get(p)!;
};
async function mend(u: DatasetUse, table: string, f: Finding, way: 'sheet' | 'table', also: boolean): Promise<boolean> {
  if (way === 'sheet') {
    u.sheetFrom(table, undefined, f.fix!.steps, `${table}, ${f.fix!.word.toLowerCase()}`);
    return true;
  }
  if ((await ask(u.shell, `${f.fix!.word}?`, [`${plural(f.rows, 'row')} of ${table} are changed. The state of before stays in the versions, if they are kept.`], [['Cancel'], [f.fix!.word, true]])) !== 1) return false;
  if (!(await u.shell.try(() => u.d()!.ask({ do: 'mend', table, id: f.id, also }).then(() => true)))) return false;
  await u.again();
  u.shell.say(`${plural(f.rows, 'row')} changed`);
  return true;
}

@Component({
  selector: 'd-check',
  imports: [Icon],
  template: `
    <div class="body">
      <div class="head"><h1>Check of {{ table() }}</h1><span class="mut">{{ found.value() ? plural(found.value()!.findings.length, 'finding') + ' in ' + plural(found.value()!.columns, 'column') : '' }}</span></div>
      @if (found.error(); as e) {
        <div class="note">{{ e.message }}</div>
      } @else if (found.value(); as r) {
        @for (f of r.findings; track f.id) {
          <section class="box pad gap" [class.now]="one()?.id === f.id" (click)="pick(f)">
            <div class="line"><b>{{ f.column }}</b><span>{{ f.title }}</span><span class="end"><button type="button" class="btn" (click)="show(f)">{{ f.rows === 1 ? 'Look at the row' : 'Show them' }}</button>@if (f.fix) {<button type="button" class="btn main" (click)="pick(f)">{{ f.fix.word }}</button>}</span></div>
            <div class="line"><span class="num">{{ plural(f.rows, 'row') }}</span><span class="mut">{{ f.note }}</span></div>
          </section>
        }
        <h2 class="gap">Without a finding</h2>
        @for (l of r.fine; track l) {
          <p class="line"><v-icon name="check" />{{ l }}</p>
        }
      } @else {
        <p class="wait">Looking at every row ..</p>
      }
    </div>
    <div class="foot"><span class="said">{{ found.value() ? 'Checked ' + plural(found.value()!.rows, 'row') + ', nothing is repaired by itself' : '' }}</span><button type="button" class="btn" (click)="found.reload()">Check again</button></div>
  `,
})
export class CheckTable {
  readonly u = input.required<DatasetUse>();
  readonly table = input.required<string>();
  private readonly page = inject(Shell).now()!;
  protected readonly plural = plural;
  protected readonly one = pickOf(this.page);
  protected readonly found = resource({ params: () => ({ t: this.table(), s: this.u().d()!.state() }), loader: ({ params: p, abortSignal }) => this.u().d()!.ask<CheckOf>({ do: 'check_table', table: p.t }, { stop: abortSignal }) });
  constructor() {
    effect(() => {
      const r = this.found.value();
      if (r && !r.findings.some((f) => f.id === this.one()?.id)) this.one.set(r.findings[0] ?? null);
    });
  }
  protected pick(f: Finding): void {
    this.one.set(f);
  }
  protected show(f: Finding): void {
    this.u().sheetFrom(this.table(), undefined, [{ do: 'filter', where: f.where }], `${this.table()}: ${f.title.toLowerCase()}`);
  }
}

@Component({
  selector: 'd-finding',
  imports: [Choice, Tick],
  template: `
    @if (one(); as f) {
      <section class="part"><h3>{{ f.title }}</h3><p class="mut">{{ plural(f.rows, 'row') }} in {{ f.column }}</p></section>
      @if (f.now?.length) {
        <section class="part"><table class="plain"><thead><tr><th>Now</th><th>After</th></tr></thead><tbody>@for (l of f.now; track $index) {<tr><td class="mono">"{{ l[0] }}"</td><td class="mono">{{ l[1] }}</td></tr>}</tbody></table></section>
      }
      @if (f.fix) {
        <section class="part"><h3>What to do</h3><v-choice name="What to do" [of]="[['sheet', 'A step in a sheet', 'the table stays as it is'], ['table', 'Change the table', 'can be undone from the versions']]" [(value)]="way" />
          @if (f.fix.rule && way() === 'table') {
            <v-tick class="gap" [(value)]="also">Also for new rows</v-tick>
          }
        </section>
        <section class="part"><button type="button" class="btn main" (click)="go(f)">{{ f.fix.word }}</button></section>
      } @else {
        <section class="part"><p class="mut">Only you can know whether this is right. Look at the rows.</p></section>
      }
    }
  `,
})
export class FindingSide {
  readonly u = input.required<DatasetUse>();
  readonly page = input.required<Page>();
  protected readonly plural = plural;
  protected readonly one = computed(() => pickOf(this.page())());
  protected readonly way = signal<'sheet' | 'table'>('sheet');
  protected readonly also = signal(false);
  protected go(f: Finding): void {
    void mend(this.u(), String(this.page().inputs['table']), f, this.way(), this.also());
  }
}
