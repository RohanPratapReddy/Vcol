import { Component, computed, inject, input, linkedSignal, resource, signal, viewChild } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { LendSide } from '../../../packages/common/frame/lend';
import { copyText, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { Col, List } from '../../../packages/common/ui/list';
import { Pick } from '../../../packages/common/ui/parts';
import { Obj, SummaryOf } from '../model';
import type { DatasetUse } from '../spreadsheet';
import { Look, Val, nameFrom, shown } from '../values';
import { FormulaField } from './formula-field';

/** Few values that rows can be told apart by: the first text column that is not too long. */
async function groupOf(u: DatasetUse, table: string): Promise<string> {
  const d = u.d()!;
  for (const c of d.known(table).filter((x) => x.type === 'text')) {
    const v = await d.values(table, c.name, d.fetch(table, [c.name]), '', 13).catch(() => null);
    if (v && !v.more && v.values.length > 1) return c.name;
  }
  return '';
}

@Component({
  selector: 'd-summaries',
  imports: [List],
  template: `
    @let d = u().d()!;
    <div class="body">
      <div class="head"><h1>Summaries</h1><span class="mut">One formula for many rows, used by its name everywhere.</span><span class="end"><button type="button" class="btn" (click)="u().editSummary(0)">New summary</button></span></div>
      <v-list name="Summaries" whole [rows]="d.summaries()" [cols]="cols()" [chosen]="chosen()" (chosenChange)="pick($event)" (opened)="u().editSummary($event.number)" (menu)="shell.menu($event.event, u().menuOf($event.row))" none="No summary yet." />
      @if (trial.value(); as t) {
        <h2 class="gap">{{ d.title(one()!) }} by {{ t.by }} <span class="mut">a trial: the same formula for each group</span></h2>
        <v-list name="By group" whole [picks]="false" [rows]="t.rows" [cols]="trialCols()" />
        <p class="mut gap">Each line is worked out anew from its rows, never from the other lines.</p>
      }
    </div>
  `,
})
export class Summaries {
  readonly u = input.required<DatasetUse>();
  protected readonly shell = inject(Shell);
  protected readonly one = computed(() => this.u().d()!.object('summary', this.u().summary()));
  protected readonly chosen = computed<ReadonlySet<Obj<'summary'>>>(() => new Set(this.one() ? [this.one()!] : []));
  private readonly uses = resource({
    params: () => this.u().d()!.summaries(),
    loader: async ({ params }) => new Map(await Promise.all(params.map(async (s) => [s.number, await this.u().d()!.uses(s.number)] as const))),
  });
  protected readonly cols = computed<readonly Col<Obj<'summary'>>[]>(() => [
    { title: 'Title', text: (o) => this.u().d()!.title(o) },
    { title: 'Name', text: (o) => o.name, look: 'mono' },
    { title: 'Formula', text: (o) => o.text.formula.replace(/^=/, ''), look: 'mono', grow: 2 },
    { title: 'Value now', text: (o) => shown(this.u().now().get(o.number), 'number', this.u().lookOf(o.number)), look: 'num', right: true },
    { title: 'Used in', text: (o) => (this.uses.value()?.get(o.number)?.length ? plural(this.uses.value()!.get(o.number)!.length, 'thing') : 'nothing yet'), look: 'mut' },
  ]);
  protected pick(s: ReadonlySet<Obj<'summary'>>): void {
    const o = [...s][0];
    if (o) this.u().summary.set(o.number);
  }
  protected readonly trial = resource({
    params: () => this.one() ?? undefined,
    loader: async ({ params: o, abortSignal }) => {
      const d = this.u().d()!;
      const by = await groupOf(this.u(), o.text.table);
      if (!by) return null;
      const g = await d.rowsOf(o.text.table, [...d.fetch(o.text.table, [by]), { do: 'group', by: [by], values: [{ summary: o.number, name: 'value' }] }], { count: 12, stop: abortSignal });
      return { by, rows: g.rows };
    },
  });
  protected readonly trialCols = computed<readonly Col<readonly Val[]>[]>(() => [{ title: this.trial.value()?.by ?? '', text: (r) => shown(r[0], 'text', { empty: 'empty' }), width: 200 }, { title: this.one() ? this.u().d()!.title(this.one()!) : '', text: (r) => shown(r[1], 'number', this.one() ? this.u().lookOf(this.one()!.number) : {}), look: 'num', right: true, width: 180 }]);
}

@Component({
  selector: 'd-summary-side',
  imports: [Icon],
  template: `
    @let d = u().d()!;
    @if (d.object('summary', u().summary()); as o) {
      <section class="part"><span class="big" [style]="'font-size: 28px; font-weight: 700; line-height: 36px'">{{ value(o) }}</span><p class="mut">all rows of {{ o.text.table }}</p></section>
      <section class="part"><p class="mono text">{{ o.text.formula }}</p><p class="mut">{{ o.text.about }}</p></section>
      <section class="part">
        <h3>Used in</h3>
        @for (x of uses.value() ?? []; track x.number) {
          <button type="button" class="link" (click)="go(x.number)"><v-icon [name]="x.kind === 'page' ? 'page' : x.kind === 'sheet' ? 'rowsv' : 'sigma'" /> {{ x.name }}</button>
        } @empty {
          <p class="mut">nothing yet</p>
        }
      </section>
      <section class="part line"><button type="button" class="link" (click)="sql(o)">Show as SQL</button><button type="button" class="link" (click)="copy(o)">Copy</button><button type="button" class="link" (click)="u().remove(o)">Delete</button></section>
      <section class="part"><button type="button" class="btn main" (click)="u().editSummary(o.number)">Edit</button></section>
    }
  `,
})
export class SummarySide {
  readonly u = input.required<DatasetUse>();
  private readonly shell = inject(Shell);
  protected readonly uses = resource({ params: () => ({ n: this.u().summary(), r: this.u().d()!.revision() }), loader: ({ params }) => this.u().d()!.uses(params.n) });
  protected value(o: Obj<'summary'>): string {
    return shown(this.u().now().get(o.number), 'number', this.u().lookOf(o.number));
  }
  protected go(n: number): void {
    const o = this.u().d()!.objects().find((x) => x.number === n);
    if (o) this.u().show(o);
  }
  protected sql(o: Obj<'summary'>): void {
    void this.u().sql(o.text.table, [{ do: 'group', by: [], values: [{ summary: o.number, name: o.name }] }]);
  }
  protected copy(o: Obj<'summary'>): void {
    void copyText(o.text.formula).then(() => this.shell.say('Copied'));
  }
}

const LOOKS: readonly (readonly [Look, string])[] = [[{}, 'as it is'], [{ places: 0 }, '1,234'], [{ places: 2 }, '1,234.00'], [{ places: 2, unit: 'EUR' }, '1,234.00 EUR'], [{ percent: true, places: 1 }, '12.3 %']];
@Component({
  selector: 'd-edit-summary',
  imports: [LendSide, FormulaField, Pick, List],
  template: `
    @let d = u().d()!;
    <div class="view-main" [style]="'flex-direction: row'">
      <div class="body" [style]="'flex: 1'">
        <div class="head"><h1>{{ title() || 'New summary' }}</h1><span class="mut">a summary of {{ from() }}</span></div>
        <div class="line"><span [style]="'width: 140px'">Title</span><input #t class="field" [style]="'width: 290px'" aria-label="Title" [value]="title()" (input)="title.set(t.value)" /><span class="mut">what people read</span></div>
        <div class="line"><span [style]="'width: 140px'">Name in formulas</span><input #n class="field mono" [style]="'width: 290px'" aria-label="Name in formulas" [value]="name()" [disabled]="number() > 0" [attr.aria-invalid]="!!badName()" (input)="own.set(n.value)" /><span [class]="badName() ? 'amb' : 'mut'">{{ badName() || 'letters, digits, _' }}</span></div>
        <div class="line"><span [style]="'width: 140px'">Counts the rows of</span><v-pick name="Table" [of]="tables()" [value]="from()" (valueChange)="from.set($event)" /></div>
        <div class="line" [style]="'align-items: flex-start'"><span [style]="'width: 140px; line-height: 32px'">Formula</span><d-formula-field #f [style]="'flex: 1'" group [d]="d" [table]="from()" [value]="text()" (valueChange)="text.set($event)" (fine)="fine.set($event)" /></div>
        <div class="line"><span [style]="'width: 140px'">In words</span><input #a class="field" [style]="'flex: 1'" aria-label="In words" [value]="about()" (input)="about.set(a.value)" /></div>
        <div class="line"><span [style]="'width: 140px'">Look</span><v-pick name="Look" [of]="looks()" [value]="look()" (valueChange)="look.set($event)" /></div>
        @if (mean()) {
          <p class="note"><b>Not the same as the mean of the values</b><span>A division of two sums counts each piece, AVERAGE counts each row. Choose the one that answers your question.</span></p>
        }
        @if (trial.value(); as r) {
          <h2 class="gap">For each {{ r.by || 'all' }}</h2>
          <v-list name="For each" whole [picks]="false" [rows]="r.rows" [cols]="cols()" />
        }
      </div>
      <ng-template vSide="Put in">
        <section class="part">
          @for (g of parts(); track g.title) {
            <p class="mut half gap">{{ g.title }}</p>
            @for (x of g.of; track x) {
              <button type="button" class="link mono" (click)="put(x)">{{ x }}</button>
            }
          }
        </section>
      </ng-template>
    </div>
    <div class="foot"><span class="said">{{ users() }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!fine() || !!badName() || !title().trim()" (click)="save()">Save summary</button></div>
  `,
})
export class EditSummary {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  readonly u = input.required<DatasetUse>();
  readonly number = input(0);
  readonly table = input('');
  readonly formula = input('');
  private readonly shell = inject(Shell);
  private readonly field = viewChild.required<FormulaField>('f');
  private readonly o = computed(() => this.u().d()!.object('summary', this.number()));
  protected readonly title = linkedSignal(() => this.o()?.text.title ?? '');
  protected readonly own = signal('');
  protected readonly name = computed(() => this.o()?.name ?? (this.own() || (this.title().trim() ? nameFrom(this.title()) : '')));
  protected readonly from = linkedSignal(() => this.o()?.text.table ?? this.table());
  protected readonly text = linkedSignal(() => this.o()?.text.formula ?? (this.formula() || '='));
  protected readonly about = linkedSignal(() => this.o()?.text.about ?? '');
  protected readonly look = linkedSignal<Look>(() => this.o()?.text.look ?? LOOKS[2]![0]);
  protected readonly fine = signal(false);
  protected readonly looks = computed(() => (LOOKS.some(([l]) => JSON.stringify(l) === JSON.stringify(this.o()?.text.look)) || !this.o()?.text.look ? LOOKS.map(([l, w]) => [JSON.stringify(l) === JSON.stringify(this.look()) ? this.look() : l, w] as const) : [[this.o()!.text.look!, shown(1234, 'number', this.o()!.text.look)] as const, ...LOOKS]));
  protected readonly tables = computed(() => this.u().d()!.tables().map((t) => [t.name, t.name] as const));
  protected readonly badName = computed(() => {
    const [n, d] = [this.name(), this.u().d()!];
    if (!n) return '';
    if (!/^[\p{L}_][\p{L}\p{N}_.]*$/u.test(n)) return 'letters, digits and _, a letter first';
    if ([...d.summaries(), ...d.inputs()].some((x) => x.number !== this.number() && x.name.toLowerCase() === n.toLowerCase())) return 'another one is called so';
    return d.catalog()?.functions.some((f) => f.name.toLowerCase() === n.toLowerCase()) ? 'a function is called so' : '';
  });
  /** A ratio of sums is often mistaken for a mean. */
  protected readonly mean = computed(() => /[)\w\]]\s*\/\s*[\w([]/.test(this.text()) && !/AVERAGE/i.test(this.text()));
  protected readonly parts = computed(() => {
    const d = this.u().d()!;
    return [
      { title: 'Summaries', of: d.summaries().filter((s) => s.number !== this.number() && s.text.table === this.from()).map((s) => s.name) },
      { title: `Columns of ${this.from()}`, of: (d.table(this.from())?.columns ?? []).map((c) => `[${c.name}]`) },
      { title: 'Through the link', of: d.reached(this.from()).flatMap((r) => r.table.columns.filter((c) => c.name !== r.link.text.to[1]).map((c) => `${r.table.name}[${c.name}]`)) },
      { title: 'Inputs', of: d.inputs().map((s) => s.name) },
      { title: 'Functions', of: ['SUM(', 'AVERAGE(', 'COUNT(', 'MIN(', 'MAX('] },
    ].filter((g) => g.of.length);
  });
  protected put(x: string): void {
    this.field().insert(x);
  }
  protected readonly trial = resource({
    params: () => (this.fine() ? { f: this.text(), table: this.from() } : undefined),
    loader: async ({ params: p, abortSignal }) => {
      const d = this.u().d()!;
      const by = await groupOf(this.u(), p.table);
      const open = d.whole([{ do: 'group', by: by ? [by] : [], values: [{ formula: p.f, name: 'value' }] }]);
      return { by, rows: (await d.rowsOf(p.table, [...(by ? d.fetch(p.table, [by]) : []), ...open], { count: 12, stop: abortSignal })).rows };
    },
  });
  protected readonly cols = computed<readonly Col<readonly Val[]>[]>(() => {
    const by = this.trial.value()?.by;
    return [...(by ? [{ title: by, text: (r: readonly Val[]) => shown(r[0], 'text', { empty: 'empty' }), width: 160 }] : []), { title: this.title() || 'value', text: (r) => shown(r[by ? 1 : 0], 'number', this.look()), look: 'num', right: true, width: 200 }];
  });
  private readonly used = resource({ params: () => this.number() || undefined, loader: ({ params }) => this.u().d()!.uses(params) });
  protected readonly users = computed(() => {
    const n = this.used.value()?.length ?? 0;
    return n ? `${plural(n, 'thing')} ${n === 1 ? 'uses' : 'use'} it and will show the new value` : 'Nothing uses it yet';
  });
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
  protected async save(): Promise<void> {
    const text: SummaryOf = { title: this.title().trim(), table: this.from(), formula: this.text(), ...(this.about().trim() ? { about: this.about().trim() } : {}), ...(Object.keys(this.look()).length ? { look: this.look() } : {}) };
    const n = await this.u().keep([{ number: this.number(), kind: 'summary', name: this.name(), text }], `${text.title} is saved`);
    if (!n) return;
    this.close();
    this.u().summaries(n[0]);
  }
}
