import { Component, computed, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { copyText, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { askText } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import { Pick, Seg } from '../../../packages/common/ui/parts';
import { Chart } from '../chart';
import { Axis, Drawing, InputOf, Obj } from '../model';
import type { DatasetUse } from '../spreadsheet';
import { Val, asCells, asNumber, numberText, shown } from '../values';

interface Grid2 {
  readonly rows: readonly Val[];
  readonly columns: readonly Val[];
  readonly cells: readonly (readonly Val[] | Val)[];
}
interface Set_ {
  readonly name: string;
  readonly values: Readonly<Record<string, Val>>;
}
/** Results for many values, the value for a wished result, and named sets of inputs. */
@Component({
  selector: 'd-what-if',
  imports: [Seg, Pick, Chart, Icon],
  template: `
    @let d = u().d()!;
    <div class="body">
      <div class="head"><h1>What if</h1><span class="mut">{{ { table: 'one result for each value of an input', find: 'which input gives a wished result', sets: 'sets of inputs with names' }[tab()] }}</span><span class="end"><v-seg name="What if" [width]="110" [of]="[['table', 'Table'], ['find', 'Find'], ['sets', 'Sets']]" [(value)]="tab" /></span></div>
      @if (!d.inputs().length || !d.summaries().length) {
        <div class="center"><h2>It needs an input and a summary</h2><p>An input is a value that one may try out, such as a raise. A summary uses it by its name.</p></div>
      } @else {
        @switch (tab()) {
          @case ('table') {
            <div class="line" [style]="'flex-wrap: wrap'"><span>What is</span><v-pick name="What is" [of]="results()" [value]="of()" (valueChange)="of.set($event)" /><span>when</span><v-pick name="when" [of]="inputs()" [value]="a().input" (valueChange)="a.set(first($event))" /><span>goes from</span><input #f class="field" [style]="'width: 90px'" type="number" step="any" aria-label="from" [value]="a().from" (change)="a.set(axis(a(), { from: +f.value }))" /><span>to</span><input #t class="field" [style]="'width: 90px'" type="number" step="any" aria-label="to" [value]="a().to" (change)="a.set(axis(a(), { to: +t.value }))" /><span>in steps of</span><input #s class="field" [style]="'width: 90px'" type="number" step="any" min="0" aria-label="steps" [value]="a().step" (change)="a.set(axis(a(), { step: +s.value }))" /></div>
            @if (many() > 10000) {
              <div class="note gap">These are {{ many() }} results. Up to 10,000 fit into one table: take larger steps.</div>
            } @else if (table.error(); as e) {
              <div class="note gap">{{ e.message }}</div>
            } @else if (table.value(); as r) {
              <div class="two gap">
                <table class="plain"><thead><tr><th>{{ title(a().input) }}</th>@for (h of heads(); track $index) {<th [style]="'text-align: right'">{{ h }}</th>}</tr></thead>
                  <tbody>@for (x of r.rows; track $index; let k = $index) {<tr [class.strong]="same(x)"><td>{{ say(a().input, x) }}{{ same(x) ? ', now' : '' }}</td>@for (c of line(r.cells[k]); track $index) {<td class="num" [style]="'text-align: right'">{{ result(c) }}</td>}</tr>}</tbody></table>
                <d-chart [of]="drawing()!" [chart]="{ kind: 'line', x: 'x' }" [drawn]="{ zero: false }" [look]="look()" [title]="resultName()" />
              </div>
            } @else {
              <p class="wait gap">Working it out ..</p>
            }
            <div class="gap line">
              @if (b(); as y) {
                <span>and</span><v-pick name="Second input" [of]="inputs()" [value]="y.input" (valueChange)="b.set(first($event))" /><span>from</span><input #f2 class="field" [style]="'width: 90px'" type="number" step="any" aria-label="second from" [value]="y.from" (change)="b.set(axis(y, { from: +f2.value }))" /><span>to</span><input #t2 class="field" [style]="'width: 90px'" type="number" step="any" aria-label="second to" [value]="y.to" (change)="b.set(axis(y, { to: +t2.value }))" /><span>in steps of</span><input #s2 class="field" [style]="'width: 90px'" type="number" step="any" min="0" aria-label="second steps" [value]="y.step" (change)="b.set(axis(y, { step: +s2.value }))" /><button type="button" class="link" (click)="b.set(null)">Take it out</button>
              } @else if (d.inputs().length > 1) {
                <button type="button" class="link" (click)="second()"><v-icon name="add" /> Add a second input</button>
              }
            </div>
          }
          @case ('find') {
            <div class="line" [style]="'flex-wrap: wrap'"><span>Which</span><v-pick name="Which input" [of]="inputs()" [value]="a().input" (valueChange)="a.set(first($event))" /><span>makes</span><v-pick name="makes" [of]="results()" [value]="of()" (valueChange)="of.set($event)" /><span>equal to</span><input #g class="field mono" type="number" step="any" aria-label="equal to" [value]="goal() ?? ''" (input)="goal.set(g.value === '' ? null : +g.value)" (keydown.enter)="find()" /><button type="button" class="btn main" [disabled]="goal() === null || busy()" (click)="find()">Find</button></div>
            <div class="line"><span class="mut">Limits: {{ title(a().input) }} from</span><input #lo class="field" [style]="'width: 90px'" type="number" step="any" aria-label="Limit from" [value]="limits()[0]" (change)="limits.set([+lo.value, limits()[1]])" /><span class="mut">to</span><input #hi class="field" [style]="'width: 90px'" type="number" step="any" aria-label="Limit to" [value]="limits()[1]" (change)="limits.set([limits()[0], +hi.value])" /></div>
            @if (found(); as r) {
              <h2 class="gap">Result</h2>
              @if (r.found) {
                <div class="line"><span [style]="'font-size: 28px; font-weight: 700'">{{ exact(r.value) }}</span><span>is the {{ title(a().input) }} that gives {{ result(r.result) }}</span><button type="button" class="btn end" (click)="takeIt(r.value)">Take it as {{ title(a().input) }}</button></div>
              } @else {
                <div class="note"><b>Not reached.</b><span>The nearest is {{ result(r.result) }} at {{ exact(r.value) }}. {{ title(a().input) }} goes only from {{ exact(limits()[0]) }} to {{ exact(limits()[1]) }}.</span></div>
              }
              @if (way.value(); as w) {
                <h2 class="gap">The way there</h2>
                <d-chart [of]="w" [chart]="{ kind: 'line', x: 'x' }" [drawn]="{ goal: goal() ?? undefined, zero: false }" [look]="look()" [title]="resultName()" />
              }
            }
          }
          @case ('sets') {
            <table class="plain">
              <thead><tr><th>Inputs</th>@for (s of sets(); track $index; let k = $index) {<th [style]="'text-align: right'">{{ s.name }}@if (k) {<button type="button" class="sq" [attr.aria-label]="'Delete ' + s.name" (click)="drop(k)"><v-icon name="cross" /></button>}</th>}<th><button type="button" class="link" (click)="newSet()">New set</button></th></tr></thead>
              <tbody>
                @for (i of d.inputs(); track i.number) {
                  <tr><td>{{ d.title(i) }}</td>@for (s of sets(); track $index; let k = $index) {<td [style]="'text-align: right'">@if (k) {<input #x class="field mono" [style]="'width: 130px; text-align: right'" [attr.aria-label]="d.title(i) + ' in ' + s.name" [value]="$any(s.values[i.name] ?? i.text.value)" (change)="put(k, i, x.value)" />} @else {<span class="num">{{ say(i.number, i.text.value) }}</span>}</td>}<td></td></tr>
                }
                <tr><th>Results</th>@for (s of sets(); track $index) {<th></th>}<th></th></tr>
                @for (m of d.summaries(); track m.number; let y = $index) {
                  <tr><td><button type="button" [class.strong]="of() === m.number" (click)="of.set(m.number)">{{ d.title(m) }}</button></td>@for (s of sets(); track $index; let k = $index) {<td class="num" [style]="'text-align: right'">{{ cell(k, y, m) }}</td>}<td></td></tr>
                }
                <tr><td class="mut">{{ resultName() }}, against now</td>@for (s of sets(); track $index; let k = $index) {<td class="num" [style]="'text-align: right'">{{ k ? against(k) : '' }}</td>}<td></td></tr>
              </tbody>
            </table>
            @if (bars(); as w) {
              <h2 class="gap">{{ resultName() }}</h2><d-chart [of]="w" [chart]="{ kind: 'bar', x: 'x' }" [look]="look()" [title]="resultName()" [high]="40 + 34 * sets().length" />
            }
            <p class="mut gap">A set is kept with the pages. Readers can choose one, or change values for themselves.</p>
          }
        }
      }
    </div>
    <div class="foot"><span class="said">{{ said() }}</span>
      @if (tab() === 'table') {
        <button type="button" class="btn" [disabled]="!table.hasValue()" (click)="copy()">Copy</button><button type="button" class="btn main" [disabled]="!table.hasValue()" (click)="toPage()">Put it on a page</button>
      } @else if (tab() === 'find') {
        <button type="button" class="btn" [disabled]="!found()" (click)="copyFound()">Copy</button>
      } @else {
        <button type="button" class="btn" [disabled]="!dirty()" (click)="own.set(null)">Cancel</button><button type="button" class="btn main" [disabled]="!dirty()" (click)="keep()">Save sets</button>
      }
    </div>
  `,
})
export class WhatIf {
  readonly u = input.required<DatasetUse>();
  private readonly shell = inject(Shell);
  protected readonly tab = signal<'table' | 'find' | 'sets'>('table');
  protected readonly inputs = computed(() => this.u().d()!.inputs().filter((i) => typeof i.text.value === 'number').map((i) => [i.number, this.u().d()!.title(i)] as const));
  protected readonly results = computed(() => this.u().d()!.summaries().map((s) => [s.number, this.u().d()!.title(s)] as const));
  /** The first result that speaks of an input at all. */
  protected readonly of = linkedSignal(() => {
    const d = this.u().d()!;
    return (d.summaries().find((s) => d.inputs().some((i) => new RegExp(`(?<![\\p{L}\\p{N}_])${i.name}(?![\\p{L}\\p{N}_])`, 'iu').test(d.formula(s.number)))) ?? d.summaries()[0])?.number ?? 0;
  });
  protected readonly a = linkedSignal<Required<Omit<Axis, 'values'>>>(() => this.first(this.inputs()[0]?.[0] ?? 0));
  protected readonly b = signal<Required<Omit<Axis, 'values'>> | null>(null);
  private in(n: number): Obj<'input'> | null {
    return this.u().d()!.object('input', n);
  }
  protected first(n: number): Required<Omit<Axis, 'values'>> {
    const t: InputOf | undefined = this.in(n)?.text;
    const v = asNumber(t?.value);
    const from = t?.min ?? (Math.abs(v) < 1 ? 0 : v * 0.5);
    const to = t?.max ?? (Math.abs(v) < 1 ? 0.2 : v * 1.5);
    return { input: n, from, to, step: t?.step ?? (Number(((to - from) / 4).toPrecision(2)) || 1) };
  }
  protected axis(x: Required<Omit<Axis, 'values'>>, o: Partial<Axis>): Required<Omit<Axis, 'values'>> {
    return { ...x, ...o } as Required<Omit<Axis, 'values'>>;
  }
  protected second(): void {
    this.b.set(this.first(this.inputs().find(([n]) => n !== this.a().input)?.[0] ?? this.a().input));
  }
  private readonly steps = (x: Axis | null): number => (x ? (x.step! > 0 && x.to! >= x.from! ? Math.floor((x.to! - x.from!) / x.step! + 1.000001) : Infinity) : 1);
  protected readonly many = computed(() => this.steps(this.a()) * this.steps(this.b()));
  protected title(n: number): string {
    const i = this.in(n);
    return i ? this.u().d()!.title(i) : '';
  }
  protected say(n: number, v: Val): string {
    return shown(v, undefined, this.in(n)?.text.look ?? {});
  }
  protected exact(v: Val): string {
    const l = this.in(this.a().input)?.text.look ?? {};
    return shown(v, 'number', { ...l, places: l.percent ? 2 : 4 });
  }
  protected readonly look = computed(() => this.u().lookOf(this.of()));
  protected readonly resultName = computed(() => this.results().find(([n]) => n === this.of())?.[1] ?? '');
  protected result(v: Val): string {
    return shown(v, 'number', this.look());
  }
  protected same(v: Val): boolean {
    return Math.abs(asNumber(v) - asNumber(this.in(this.a().input)?.text.value)) < 1e-9;
  }
  protected line(c: readonly Val[] | Val | undefined): readonly Val[] {
    return Array.isArray(c) ? (c as readonly Val[]) : [(c ?? null) as Val];
  }
  private name(n: number): string {
    return this.in(n)?.name ?? '';
  }
  private values(x: Axis): readonly number[] {
    return Array.from({ length: this.steps(x) }, (_, k) => Number((x.from! + k * x.step!).toPrecision(12)));
  }
  private ask(rows: { readonly parameter: string; readonly values: readonly number[] }, columns: { readonly parameter: string; readonly values: readonly number[] } | null, stop?: AbortSignal): Promise<Grid2> {
    const d = this.u().d()!;
    const s = d.object('summary', this.of())!;
    return d.blocks<{ rows: { values: readonly Val[] }; columns?: { values: readonly Val[] }; cells: Grid2['cells'] }>({ do: 'whatif', table: s.text.table, rows, ...(columns ? { columns } : {}), of: { formula: d.formula(this.of()) } }, { stop }).then((r) => ({ rows: r.rows.values, columns: r.columns?.values ?? [], cells: r.cells }));
  }
  protected readonly table = resource({
    params: () => (this.tab() === 'table' && this.of() && this.a().input && this.many() <= 10000 ? { a: this.a(), b: this.b() } : undefined),
    loader: ({ params: p, abortSignal }) => this.ask({ parameter: this.name(p.a.input), values: this.values(p.a) }, p.b ? { parameter: this.name(p.b.input), values: this.values(p.b) } : null, abortSignal),
  });
  protected readonly heads = computed(() => (this.b() ? (this.table.value()?.columns ?? []).map((c) => `${this.title(this.b()!.input)} ${this.say(this.b()!.input, c)}`) : [this.resultName()]));
  private draw(x: readonly Val[], n: number, lines: readonly { readonly name: Val; readonly values: readonly Val[] }[]): Drawing {
    return { kind: 'line', x: { name: this.title(n), type: 'text', values: x.map((v) => this.say(n, v)) }, series: lines };
  }
  protected readonly drawing = computed(() => {
    const r = this.table.value();
    return r ? this.draw(r.rows, this.a().input, this.heads().slice(0, 8).map((name, k) => ({ name, values: r.cells.map((c) => this.line(c)[k] ?? null) }))) : null;
  });
  protected toPage(): void {
    const [x, y] = [this.a(), this.b()];
    void this.u().toPage({ kind: 'whatif', width: 6, title: `${this.resultName()} for each ${this.title(x.input)}`, rows: x, ...(y ? { columns: y } : {}), of: this.of() });
  }
  protected copy(): void {
    const r = this.table.value()!;
    void copyText(asCells([[this.title(this.a().input), ...this.heads()], ...r.rows.map((x, k) => [String(x), ...this.line(r.cells[k]).map(String)])])).then(() => this.shell.say('Copied'));
  }

  // ---- the value for a wished result
  protected readonly goal = signal<number | null>(null);
  protected readonly busy = signal(false);
  protected readonly limits = linkedSignal<readonly [number, number]>(() => {
    const t = this.in(this.a().input)?.text;
    const v = asNumber(t?.value);
    return [t?.min ?? (v < 0 ? v * 10 : 0), t?.max ?? (Math.abs(v) < 1 ? 1 : v * 10)];
  });
  protected readonly found = signal<{ readonly found: boolean; readonly value: Val; readonly result: Val } | null>(null);
  protected async find(): Promise<void> {
    const d = this.u().d()!;
    const s = d.object('summary', this.of())!;
    this.busy.set(true);
    this.found.set((await this.shell.try(() => d.blocks<{ found: boolean; value: Val; result: Val }>({ do: 'seek', table: s.text.table, change: this.name(this.a().input), of: { formula: d.formula(this.of()) }, goal: this.goal(), from: this.limits()[0], to: this.limits()[1] }))) ?? null);
    this.busy.set(false);
    if (this.found()?.found) this.u().status.set(`Found: ${this.title(this.a().input)} ${this.exact(this.found()!.value)}`);
  }
  protected readonly way = resource({
    params: () => (this.found() ? { l: this.limits() } : undefined),
    loader: async ({ params: p, abortSignal }) => {
      const x = Array.from({ length: 11 }, (_, k) => Number((p.l[0] + ((p.l[1] - p.l[0]) * k) / 10).toPrecision(6)));
      const r = await this.ask({ parameter: this.name(this.a().input), values: x }, null, abortSignal);
      return this.draw(r.rows, this.a().input, [{ name: this.resultName(), values: r.cells.map((c) => this.line(c)[0] ?? null) }]);
    },
  });
  protected takeIt(v: Val): void {
    const n = this.name(this.a().input);
    this.u().d()!.tried.update((t) => ({ ...t, [n]: v }));
    void this.u().figures();
    this.shell.say(`${n} is ${this.exact(v)} now, only for you`);
  }
  protected copyFound(): void {
    void copyText(String(this.found()?.value)).then(() => this.shell.say('Copied'));
  }

  // ---- sets
  protected readonly own = signal<readonly Set_[] | null>(null);
  protected readonly dirty = computed(() => this.own() !== null);
  protected readonly sets = computed<readonly Set_[]>(() => [{ name: 'now', values: {} }, ...(this.own() ?? this.u().d()!.self()?.text.sets ?? [])]);
  protected async newSet(): Promise<void> {
    const name = await askText(this.shell, { title: 'New set', word: 'Name', note: 'Such as careful, or hopeful.', button: 'Make it' });
    if (name) this.own.set([...this.sets().slice(1), { name, values: { ...this.u().d()!.tried() } }]);
  }
  protected drop(k: number): void {
    this.own.set(this.sets().slice(1).filter((_, i) => i !== k - 1));
  }
  protected put(k: number, i: Obj<'input'>, t: string): void {
    const n = Number(t);
    const v: Val = typeof i.text.value === 'number' ? n : t;
    if (typeof i.text.value === 'number' && (t.trim() === '' || !Number.isFinite(n))) return this.shell.say(`${this.u().d()!.title(i)} is a number`);
    this.own.set(this.sets().slice(1).map((s, x) => (x === k - 1 ? { ...s, values: { ...s.values, [i.name]: v } } : s)));
  }
  private readonly worked = resource({
    params: () => (this.tab() === 'sets' ? this.sets() : undefined),
    loader: ({ params, abortSignal }) => {
      const d = this.u().d()!;
      const base = Object.fromEntries(d.inputs().map((i) => [i.name, i.text.value]));
      return Promise.all(params.map((s) => Promise.all(d.summaries().map((m) => d.blocks<{ value: Val }>({ do: 'value', table: m.text.table, formula: d.formula(m.number), parameters: { ...base, ...s.values } }, { stop: abortSignal }).then((r) => r.value).catch(() => null)))));
    },
  });
  protected cell(k: number, y: number, m: Obj<'summary'>): string {
    return shown(this.worked.value()?.[k]?.[y], 'number', m.text.look);
  }
  private readonly row = computed(() => this.u().d()!.summaries().findIndex((s) => s.number === this.of()));
  protected against(k: number): string {
    const w = this.worked.value();
    const by = asNumber(w?.[k]?.[this.row()]) - asNumber(w?.[0]?.[this.row()]);
    return Number.isNaN(by) ? '' : `${by >= 0 ? '+ ' : '- '}${numberText(Math.abs(by), this.look())}`;
  }
  protected readonly bars = computed<Drawing | null>(() => (this.worked.hasValue() ? { kind: 'bar', x: { name: 'set', type: 'text', values: this.sets().map((s) => s.name) }, series: [{ name: this.resultName(), values: this.worked.value()!.map((v) => v[this.row()] ?? null) }] } : null));
  protected async keep(): Promise<void> {
    const s = this.u().d()!.self();
    if (await this.u().keep([{ number: s?.number ?? 0, kind: 'dataset', name: 'dataset', text: { ...(s?.text ?? {}), sets: this.own() ?? [] } }], 'The sets are saved')) this.own.set(null);
  }
  protected readonly said = computed(() => (this.tab() === 'table' ? `Up to 10,000 results in one table, here ${plural(this.many() === Infinity ? 0 : this.many(), 'result')}` : this.tab() === 'find' ? 'Nothing is changed until you take the value' : `${plural(this.sets().length, 'set')}, side by side`));
}
