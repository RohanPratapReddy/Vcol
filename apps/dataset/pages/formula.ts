import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { Shell } from '../../../packages/common/frame/shell';
import { Choice, Pick } from '../../../packages/common/ui/parts';
import { Grid, GridCol } from '../grid';
import { Rows } from '../rows';
import type { DatasetUse } from '../spreadsheet';
import { Look } from '../values';
import { FormulaField } from './formula-field';

const LOOKS: readonly (readonly [Look, string])[] = [[{}, '1,234.56, as it is'], [{ places: 0 }, '1,234'], [{ places: 2 }, '1,234.00'], [{ places: 2, unit: 'EUR' }, '1,234.00 EUR'], [{ percent: true, places: 1 }, '12.3 %']];
/** A new column by a formula: tried on the rows first, then the place where it is kept. */
@Component({
  selector: 'd-formula-page',
  imports: [FormulaField, Grid, Pick, Choice],
  template: `
    @let d = u().d()!;
    <div class="part">
      <div class="line" [style]="'align-items: flex-start'">
        <input #n class="field" [style]="'width: 170px; margin: 0'" aria-label="Name of the column" placeholder="name" [value]="title()" (input)="title.set(n.value)" />
        <d-formula-field [style]="'flex: 1'" [d]="d" [table]="table()" [value]="formula()" (valueChange)="formula.set($event)" (fine)="fine.set($event)" />
      </div>
    </div>
    @if (step() === 1) {
      @if (fine() && title().trim()) {
        <div class="part line"><span>Shown as</span><v-pick name="Shown as" [of]="looks" [(value)]="look" /></div>
        <d-grid name="A trial" [menus]="false" [rows]="rows" [cols]="cols()" />
      } @else {
        <p class="body mut">Results appear as soon as the formula is right and has a name.</p>
      }
      <div class="foot"><span class="said">{{ table() }}: a trial, nothing is changed yet</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!fine() || !title().trim()" (click)="step.set(2)">Next</button></div>
    } @else {
      <div class="body">
        <h2>Where should {{ title() }} be kept?</h2>
        <div class="gap"><v-choice name="Where should it be kept" [of]="ways()" [(value)]="way" /></div>
        @if (sql()) {
          <pre class="box pad pale mono gap text">{{ sql() }}</pre>
        }
        @if (!d.facts()?.database) {
          <p class="note plain">{{ d.name }} is a plain file. The second and third way need a database: "Make it a database" keeps all rows and pages. <button type="button" class="link" (click)="database()">Make it a database</button></p>
        }
      </div>
      <div class="foot"><span class="said">This runs only after a click on "Add the column"</span><button type="button" class="btn" (click)="step.set(1)">Back</button><button type="button" class="btn main" [disabled]="busy()" (click)="add()">Add the column</button></div>
    }
  `,
})
export class FormulaPage {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  readonly u = input.required<DatasetUse>();
  readonly table = input.required<string>();
  readonly name = input('');
  readonly text = input('');
  private readonly shell = inject(Shell);
  protected readonly looks = LOOKS;
  protected readonly title = linkedSignal(() => this.name());
  protected readonly formula = linkedSignal(() => this.text() || '=');
  protected readonly look = signal<Look>(LOOKS[2]![0]);
  protected readonly fine = signal(false);
  protected readonly step = signal(1);
  protected readonly way = signal<'sheet' | 'kept' | 'live' | 'values'>('sheet');
  protected readonly busy = signal(false);
  private made: Rows | null = null;
  protected get rows(): Rows {
    return (this.made ??= new Rows(this.u().d()!));
  }
  protected readonly cols = computed<readonly GridCol[]>(() => this.rows.columns().map((c) => {
    const mine = c.name === this.title().trim();
    const look = mine ? (c.type === 'number' ? this.look() : {}) : this.u().d()!.look(this.table(), c.name);
    return { ...c, look, note: look.unit ?? '', ...(mine ? { tint: 'var(--grnbg)' } : {}) };
  }));
  protected readonly ways = computed(() => {
    const db = !!this.u().d()!.facts()?.database;
    return [
      ['sheet', 'Only in a sheet', `The table does not change at all. A step of the sheet, always up to date for everybody who opens it.${db ? '' : ` Proposed, because ${this.u().d()!.name} is a plain file.`}`],
      ...(db ? ([['kept', 'Keep it up to date', 'Stored in the table, follows each change of its row. Fast to read.'], ['live', 'Work it out when looking', 'Nothing is stored. May use other tables and the date of today.']] as const) : []),
      ['values', 'Values only', 'Worked out once, then ordinary numbers. Does not change when a price changes.'],
    ] as readonly (readonly ['sheet' | 'kept' | 'live' | 'values', string, string])[];
  });
  /** Written by the service, so that what is shown is what runs. */
  private readonly words = resource({
    params: () => (this.step() === 2 && this.way() !== 'sheet' ? { way: this.way(), f: this.formula(), n: this.title().trim() } : undefined),
    loader: ({ params: p, abortSignal }) => this.u().d()!.ask<{ sql: string }>({ do: 'calc', table: this.table(), name: p.n, formula: p.f, way: p.way, dry: true }, { stop: abortSignal }).then((r) => r.sql),
  });
  protected readonly sql = computed(() => (this.way() === 'sheet' || this.words.error() ? '' : (this.words.value() ?? '')));
  constructor() {
    effect(() => {
      const n = this.title().trim();
      if (this.fine() && n) void this.rows.set(this.table(), [{ do: 'formula', name: n, formula: this.formula() }]);
    });
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
  protected async add(): Promise<void> {
    const u = this.u();
    const name = this.title().trim();
    if (this.way() === 'sheet') {
      const v = u.sheetFrom(this.table(), undefined, [{ do: 'formula', name, formula: this.formula() }], `${this.table()} with ${name}`);
      v.set('look', { ...v.text(), look: { ...(v.text().look ?? {}), [name]: this.look() } });
      const p = this.shell.pages().find((x) => x.key === `formula:${this.table()}`);
      if (p) void this.shell.close(p, true);
      return;
    }
    this.busy.set(true);
    const ok = await this.shell.try(() => u.d()!.ask({ do: 'calc', table: this.table(), name, formula: this.formula(), way: this.way() }).then(() => u.d()!.load()).then(() => true));
    this.busy.set(false);
    if (!ok) return;
    this.close();
    u.table(this.table());
    u.status.set(`${name} is a column of ${this.table()} now`);
  }
  protected async database(): Promise<void> {
    const u = this.u();
    if (await this.shell.try(() => u.d()!.ask({ do: 'database' }).then(() => u.d()!.load()).then(() => true))) this.shell.say(`${u.d()!.name} is a database now`);
  }
}
