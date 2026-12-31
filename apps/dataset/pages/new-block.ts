import { Component, DestroyRef, computed, effect, inject, input, linkedSignal, resource, signal, untracked } from '@angular/core';
import { LendSide } from '../../../packages/common/frame/lend';
import { count, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { askText } from '../../../packages/common/ui/ask';
import { Icon } from '../../../packages/common/ui/icon';
import type { IconName } from '../../../packages/common/ui/icons';
import { Pick, Tick } from '../../../packages/common/ui/parts';
import { ownSteps, withFar } from '../behind';
import { Block, By, ChartOf, Cond, Drawing, Drawn, LineOf, Measure, Step, columnOfBy, dimWord, doesWord, listOf, measureWord, say, unitOf } from '../model';
import { Val, asNumber, nameFrom, shown } from '../values';
import { NEW, pictures } from './add-block';
import { BlockView } from './block';
import { RulesForm } from './cond';
import type { PageDraft } from './page';
import { unitsFor } from './step-form';

type Need = 'x' | 'series' | 'x2' | 'x3' | 'one' | 'none';
interface Form {
  readonly kind: string;
  readonly word: string;
  readonly icon: IconName;
  readonly note?: string;
  readonly need: Need;
}
export const FORMS: readonly Form[] = [
  { kind: 'line', word: 'lines', icon: 'lines', need: 'series' }, { kind: 'area', word: 'area', icon: 'area', need: 'series' }, { kind: 'stacked', word: 'stacked', icon: 'stack', need: 'series' }, { kind: 'column', word: 'columns', icon: 'chart', need: 'series' }, { kind: 'heatmap', word: 'heat map', icon: 'grid', need: 'series' }, { kind: 'bar', word: 'bars', icon: 'chart', need: 'x' }, { kind: 'waterfall', word: 'waterfall', icon: 'sort', need: 'x' }, { kind: 'kpi', word: 'number', icon: 'sigma', need: 'none' }, { kind: 'radar', word: 'radar', icon: 'globe', need: 'series' }, { kind: 'pie', word: 'pie', icon: 'half', need: 'x' }, { kind: 'treemap', word: 'tree map', icon: 'tiles', need: 'x' },
  { kind: 'funnel', word: 'funnel', icon: 'filter', note: 'steps in order', need: 'x' }, { kind: 'scatter', word: 'points', icon: 'more', note: 'two numbers', need: 'x2' }, { kind: 'bubble', word: 'bubbles', icon: 'person', note: 'three numbers', need: 'x3' }, { kind: 'histogram', word: 'histogram', icon: 'chart', note: 'one number', need: 'one' }, { kind: 'box', word: 'box', icon: 'comp', note: 'spread by group', need: 'one' },
];
export const formWord = (kind: string): string => FORMS.find((f) => f.kind === kind)?.word ?? kind;

/** The settings of a chart, one row each. Whatever is changed, the picture below follows with real numbers. */
@Component({
  selector: 'd-new-block',
  host: { class: 'sheet', '[style.flex]': '1' },
  imports: [LendSide, BlockView, Pick, Tick, RulesForm, Icon],
  template: `
    @let d = v().d;
    @let x = b();
    <div class="view-main" [style]="'flex-direction: row'">
      <div class="body" [style]="'flex: 1'" (keydown.escape)="open.set('')">
        <div class="head"><h1>{{ fresh ? word() : v().titleOf(first()) }}</h1><span class="mut">One row for each setting. The title is made from them.</span></div>
        @switch (x.kind) {
          @case ('chart') {
            <div class="settings">
              @for (r of rows(); track r.key) {
                <div class="anchor">
                  <button type="button" class="setting" [attr.aria-expanded]="open() === r.key" (click)="open.set(open() === r.key ? '' : r.key)"><span class="mut">{{ r.name }}</span><b class="cut">{{ r.value }}</b><v-icon name="fold" /></button>
                  @if (open() === r.key) {
                    <div class="menu wide">
                      @switch (r.key) {
                        @case ('what') {
                          @if (free()) {
                            @for (c of numbers(); track c.name) {
                              <button type="button" class="stepline" [class.now]="yColumn() === c.name" (click)="chart({ y: [{ column: c.name }] })">{{ c.name }}</button>
                            }
                          } @else {
                            <div class="menu-head">Summaries</div>
                            @for (s of mine(); track s.number) {
                              <button type="button" class="stepline" [class.now]="isY(s.number)" (click)="what({ summary: s.number })"><span class="cut">{{ d.title(s) }}</span><span class="mut">{{ now(s.number) }}</span></button>
                            }
                            <button type="button" class="stepline" [class.now]="isY('count')" (click)="what({ do: 'count', name: 'Number of rows' })">Number of rows</button>
                            <div class="menu-head">From the columns of {{ x.table }}</div>
                            <div class="line part"><v-pick name="How" [of]="does" [(value)]="how" />
                              <v-pick name="Column" [of]="numberNames()" [value]="''" (valueChange)="$event && what({ do: how(), column: $event, name: doesWord(how()) + ' ' + $event })" /></div>
                            @if (chartOf().kind !== 'pie' && chartOf().kind !== 'treemap') {
                              <v-tick class="part" [value]="several()" [off]="!!chartOf().series" (valueChange)="setSeveral($event)" note="up to 4 with the same unit">Several numbers</v-tick>
                            }
                            <button type="button" class="stepline" (click)="v().u.editSummary(0, x.table)"><v-icon name="sigma" />A new formula</button>
                          }
                        }
                        @case ('along') {
                          @if (dates().length && !free()) {
                            <div class="menu-head">Dates</div>
                            @for (c of dates(); track c.name) {
                              <div class="line part"><b>{{ c.name }}</b><v-pick name="Unit" [of]="units(c.type)" [value]="column(chartOf().x) === c.name ? (unit(chartOf().x) ?? 'month') : ''" (valueChange)="along({ column: c.name, unit: $event })" /></div>
                            }
                          }
                          <div class="menu-head">{{ free() ? 'Numbers' : 'Few values' }}</div>
                          @for (c of free() ? numbers() : few(); track c.name) {
                            <button type="button" class="stepline" [class.now]="column(chartOf().x) === c.name" [disabled]="tooMany(c.name)" (click)="along(c.name)"><span class="cut">{{ c.name }}</span><span class="mut">{{ far(c) }}</span></button>
                          }
                          @if (!free()) {
                            <button type="button" class="stepline" (click)="along(null)">Nothing<span class="mut">one number</span></button>
                          }
                        }
                        @case ('series') {
                          <button type="button" class="stepline" [class.now]="!chartOf().series" (click)="series(null)">nothing<span class="mut">one line</span></button>
                          @for (c of few(); track c.name) {
                            <button type="button" class="stepline" [class.now]="column(chartOf().series) === c.name" [disabled]="tooMany(c.name)" (click)="series(c.name)"><span class="cut">{{ c.name }}</span><span class="mut">{{ far(c) }}</span></button>
                          }
                        }
                        @case ('size') {
                          <button type="button" class="stepline" (click)="chart({ size: undefined })">nothing</button>
                          @for (c of numbers(); track c.name) {
                            <button type="button" class="stepline" [class.now]="chartOf().size === c.name" (click)="chart({ size: c.name })">{{ c.name }}</button>
                          }
                        }
                        @case ('as') {
                          <div class="three" [style]="'gap: 0'">
                            @for (g of forms(); track g.title) {
                              <div><div class="menu-head">{{ g.title }}</div>
                                @for (f of g.of; track f.kind) {
                                  <button type="button" class="stepline" [class.now]="f.kind === chartOf().kind" (click)="form(f)"><v-icon [name]="f.icon" /><span>{{ f.word }}@if (g.need) {<br /><span class="mut half">{{ f.note }}</span>}</span></button>
                                }
                              </div>
                            }
                          </div>
                        }
                        @case ('only') {
                          <button type="button" class="stepline" [class.now]="!only().length" (click)="where(null)">all rows</button>
                          @for (c of dates(); track c.name) {
                            <button type="button" class="stepline" (click)="where({ column: c.name, is: 'period', value: 'this_year' })">{{ c.name }}: this year</button>
                            <button type="button" class="stepline" (click)="where({ column: c.name, is: 'period', value: 'last_days', count: 30 })">{{ c.name }}: last 30 days</button>
                          }
                          @if (sheets().length) {
                            <div class="menu-head">By a sheet</div>
                            @for (s of sheets(); track s.number) {
                              <button type="button" class="stepline" (click)="put({ steps: s.text.steps ?? [] })">{{ d.title(s) }}</button>
                            }
                          }
                          <div class="menu-head">By rules</div>
                          <div class="part"><d-rules [d]="d" [table]="x.table ?? ''" [steps]="reach()" [columns]="known()" [where]="cond()" (whereChange)="where($event)" /></div>
                        }
                        @case ('order') {
                          @for (o of orders(); track o[1]) {
                            <button type="button" class="stepline" [class.now]="order() === o[1]" (click)="setOrder(o)">{{ o[1] }}</button>
                          }
                        }
                        @case ('more') {
                          <div class="part">
                            @let o = x.drawn ?? {};
                            <div class="line"><span class="key">at most</span><input #m class="field" type="number" min="1" [value]="chartOf().limit ?? 12" (change)="chart({ limit: +m.value || undefined })" /><span class="mut">values{{ chartOf().kind === 'pie' || chartOf().kind === 'treemap' ? ', the rest becomes "others"' : '' }}</span></div>
                            @if (chartOf().kind === 'histogram') {
                              <div class="line"><span class="key">parts</span><input #n class="field" type="number" min="2" max="200" [value]="chartOf().count ?? 10" (change)="chart({ count: +n.value || undefined })" /></div>
                            }
                            <v-tick [value]="!!o.before" [off]="!unit(chartOf().x)" (valueChange)="draw({ before: $event })" note="a pale line">compared with the time before</v-tick>
                            <v-tick [value]="!!o.running" (valueChange)="draw({ running: $event })">running sum</v-tick>
                            <div class="line"><span class="key">as shares</span><v-pick name="As shares" [of]="[['', 'no'], ['place', 'of each place'], ['all', 'of all']]" [value]="o.shares ?? ''" (valueChange)="draw({ shares: $event || undefined })" /></div>
                            <v-tick [value]="o.zero !== false" (valueChange)="draw({ zero: $event })">axis begins at 0</v-tick>
                            <v-tick [value]="o.ends !== false" (valueChange)="draw({ ends: $event })">numbers at the ends</v-tick>
                            <v-tick [value]="!!o.small" [off]="!chartOf().series" (valueChange)="draw({ small: $event })" note="instead of colours">one small chart for each</v-tick>
                            <div class="line"><span class="key">line of a goal</span><input #g class="field" type="number" step="any" [value]="o.goal ?? ''" (change)="draw({ goal: g.value === '' ? undefined : +g.value })" /></div>
                            <div class="line"><span class="key">without rows</span><v-pick name="Places without rows" [of]="[['gap', 'show a gap'], ['zero', 'count as 0'], ['join', 'join the line']]" [value]="o.gap ?? 'gap'" (valueChange)="draw({ gap: $event })" /></div>
                          </div>
                        }
                      }
                    </div>
                  }
                </div>
              }
            </div>
          }
          @case ('number') {
            <div class="line"><span [style]="'width: 140px'">What</span><v-pick name="What" [of]="allSummaries()" [value]="x.summary ?? 0" (valueChange)="put({ summary: $event })" /></div>
            <div class="line"><span [style]="'width: 140px'">Compared with</span><v-pick name="Compared with" [of]="[['', 'nothing'], ['before', 'the time before the chosen one']]" [value]="x.compare === 'before' ? 'before' : ''" (valueChange)="put({ compare: $event || undefined })" /></div>
            <div class="line"><span [style]="'width: 140px'">A small line by</span><v-pick name="A small line by" [of]="lineOf()" [value]="x.line ?? ''" (valueChange)="put($event ? { line: $event, date: datesOf()[0] } : { line: undefined, date: undefined })" /></div>
          }
          @case ('cross') {
            <div class="line"><span [style]="'width: 140px'">From</span><v-pick name="From" [of]="tables()" [value]="x.table ?? ''" (valueChange)="table($event)" /></div>
            @for (side of sides; track side[0]) {
              <div class="line" [style]="'flex-wrap: wrap'"><span [style]="'width: 140px'">{{ side[1] }}</span>
                @for (dim of dims(side[0]); track $index; let k = $index) {
                  <v-pick [name]="side[1]" [of]="dimNames()" [value]="column(dim)" (valueChange)="dim_(side[0], k, $event)" />
                  @if (unit(dim)) {
                    <v-pick name="Unit" [of]="units('datetime')" [value]="unit(dim)!" (valueChange)="dim_(side[0], k, column(dim), $event)" />
                  }
                  <button type="button" class="sq" aria-label="Take it out" (click)="noDim(side[0], k)"><v-icon name="cross" /></button>
                }
                <button type="button" class="link" (click)="dim_(side[0], dims(side[0]).length, known()[0]?.name ?? '')">Add</button>
              </div>
            }
            <div class="line" [style]="'flex-wrap: wrap'"><span [style]="'width: 140px'">Values</span>
              @for (m of x.values ?? []; track $index; let k = $index) {
                <span class="pick">{{ measureWord(d, m) }}</span><button type="button" class="sq" aria-label="Take it out" (click)="put({ values: gone(x.values!, k) })"><v-icon name="cross" /></button>
              }
              <v-pick name="Add a value" [of]="values()" value="" (valueChange)="value($event)" />
            </div>
            <h3 class="gap">Only</h3><d-rules [d]="d" [table]="x.table ?? ''" [steps]="reach()" [columns]="known()" [where]="cond()" (whereChange)="where($event)" />
          }
          @case ('sheet') {
            <div class="line"><span [style]="'width: 140px'">Sheet</span><v-pick name="Sheet" [of]="allSheets()" [value]="x.sheet ?? 0" (valueChange)="put({ sheet: $event })" /></div>
            <div class="line"><span [style]="'width: 140px'">Rows</span><input #n class="field" type="number" min="1" max="1000" aria-label="Rows" [value]="x.count ?? 10" (change)="put({ count: +n.value || 10 })" /></div>
          }
          @case ('input') {
            <div class="line"><span [style]="'width: 140px'">Input</span><v-pick name="Input" [of]="inputs()" [value]="x.input ?? 0" (valueChange)="put({ input: $event })" /></div>
          }
          @case ('whatif') {
            <div class="line"><span [style]="'width: 140px'">What is</span><v-pick name="What is" [of]="allSummaries()" [value]="x.of ?? 0" (valueChange)="put({ of: $event })" /></div>
            <div class="line"><span [style]="'width: 140px'">when</span><v-pick name="when" [style]="'flex: none'" [of]="inputs()" [value]="x.rows?.input ?? 0" (valueChange)="axis('rows', { input: $event })" /><span [style]="'white-space: nowrap'">goes from</span><input #f class="field" type="number" step="any" aria-label="from" [value]="x.rows?.from ?? 0" (change)="axis('rows', { from: +f.value })" /><span>to</span><input #t class="field" type="number" step="any" aria-label="to" [value]="x.rows?.to ?? 1" (change)="axis('rows', { to: +t.value })" /><span [style]="'white-space: nowrap'">in steps of</span><input #s class="field" type="number" step="any" min="0" aria-label="step" [value]="x.rows?.step ?? 1" (change)="axis('rows', { step: +s.value || 1 })" /></div>
          }
          @case ('picture') {
            <div class="line"><span [style]="'width: 140px'">From</span><v-pick name="From" [of]="albums()" [value]="x.table ?? ''" (valueChange)="put({ table: $event, column: '', row: {} })" /></div>
            <div class="line"><span [style]="'width: 140px'">Column</span><v-pick name="Column" [of]="album()" [value]="x.column ?? ''" (valueChange)="put({ column: $event })" /></div>
            @for (k of d.key(x.table ?? ''); track k) {
              <div class="line"><span [style]="'width: 140px'">where {{ k }} is</span><input #kv class="field" [attr.aria-label]="k" [value]="$any(x.row?.[k] ?? '')" (change)="put({ row: keyed(k, kv.value) })" /></div>
            }
          }
          @case ('text') {
            <textarea #t class="field" [style]="'width: 100%; height: 180px; resize: vertical'" aria-label="Text" [value]="x.text ?? ''" (input)="put({ text: t.value })"></textarea>
            <p class="small"># and ## make headings, - a point of a list, **words** are strong. {{ '{' }}revenue{{ '}' }} stands for the number of a summary.</p>
          }
          @case ('calculation') {
            <table class="plain lines">
              <thead><tr><th>Line</th><th>Formula</th><th></th><th [style]="'text-align: right'">Value</th></tr></thead>
              <tbody>
                @for (l of x.lines ?? []; track $index; let k = $index) {
                  <tr [style.background]="k === line() ? 'var(--cho)' : null" (click)="line.set(k)"><td><button type="button">{{ l.title ?? l.name }}</button></td><td class="mono">= {{ formulaOf(l) }}</td><td class="mut">{{ l.summary ? 'summary' : l.value !== undefined ? 'typed' : '' }}</td><td class="num" [style]="'text-align: right'" [class.amb]="values_.value()?.[k]?.error">{{ values_.value()?.[k]?.error || shown(values_.value()?.[k]?.value, undefined, l.look ?? {}) }}</td></tr>
                }
              </tbody>
            </table>
            <button type="button" class="link gap" (click)="addLine()"><v-icon name="add" /> Add a line</button>
          }
        }
        @if (x.kind !== 'line') {
          <h2 class="gap">{{ x.kind === 'calculation' ? 'As the reader sees it' : 'With your data' }} <span class="mut">{{ v().titleOf(made()) }}</span></h2>
          <div class="dblock lined"><d-block [v]="v()" [b]="made()" /></div>
        }
      </div>
      <ng-template [vSide]="x.kind === 'calculation' && x.lines?.[line()] ? 'Line: ' + (x.lines![line()]!.title ?? x.lines![line()]!.name) : 'Block'">
        @if (x.kind === 'calculation' && x.lines?.[line()]; as l) {
          <section class="part"><h3>Title</h3><input #t class="field" aria-label="Title" [value]="l.title ?? ''" (change)="setLine({ title: t.value.trim() || undefined })" />
            <h3 class="gap">Name in formulas</h3><input #n class="field mono" aria-label="Name in formulas" [value]="l.name" (change)="rename(n.value)" />
            <h3 class="gap">Formula or value</h3><input #f class="field mono" aria-label="Formula or value" [value]="formulaOf(l)" (change)="setFormula(f.value)" />
            <h3 class="gap">Look</h3><v-pick name="Look" [of]="looks" [value]="JSON_(l.look ?? {})" (valueChange)="setLine({ look: parse($event) })" />
          </section>
          <section class="part"><h3>May use</h3>
            @for (n of mayUse(); track n) {
              <button type="button" class="link mono" (click)="setFormula(formulaOf(l) + ' ' + n)">{{ n }}</button>
            }
          </section>
          <section class="part line"><button type="button" class="link" [disabled]="line() === 0" (click)="moveLine(-1)">Move up</button><button type="button" class="link" [disabled]="line() === x.lines!.length - 1" (click)="moveLine(1)">Move down</button><button type="button" class="link" (click)="put({ lines: gone(x.lines!, line()) }); line.set(0)">Delete</button></section>
        } @else {
          <section class="part"><h3>What it means</h3><p>{{ help() }}</p></section>
          <section class="part"><h3>It reads</h3><p>{{ reads() }}</p></section>
          <section class="part"><h3>Title</h3><input #t class="field" aria-label="Title" placeholder="made from the settings" [value]="x.title ?? ''" (change)="put({ title: t.value.trim() || undefined })" /></section>
          <section class="part"><p class="small">Tab goes from row to row, Enter opens a list, Escape closes it.</p></section>
        }
      </ng-template>
    </div>
    <div class="foot"><span class="said">{{ v().title() }}: {{ fresh ? 'a new block' : 'a block is being changed' }}, not saved yet{{ lacks() ? '. ' + lacks() : '' }}</span><button type="button" class="btn" (click)="v().edits.set(null)">Cancel</button><button type="button" class="btn main" [disabled]="!!lacks()" [title]="lacks()" (click)="done()">{{ fresh ? 'Add to page' : 'Take it' }}</button></div>
  `,
})
export class NewBlock {
  readonly v = input.required<PageDraft>();
  readonly first = input.required<Block>();
  private readonly shell = inject(Shell);
  protected readonly b = linkedSignal(() => this.first());
  protected readonly open = signal('');
  protected readonly how = signal('average');
  protected readonly line = signal(0);
  protected readonly column = (b?: By | null): string => (b ? columnOfBy(b) : '');
  protected readonly unit = unitOf;
  protected readonly units = unitsFor;
  protected readonly doesWord = doesWord;
  protected readonly measureWord = measureWord;
  protected readonly shown = shown;
  protected readonly JSON_ = JSON.stringify as (x: unknown) => string;
  protected readonly parse = (t: string): object => JSON.parse(t) as object;
  protected readonly does = ['sum', 'average', 'median', 'min', 'max', 'count_unique', 'stdev'].map((k) => [k, doesWord(k)] as const);
  protected readonly looks = [['{}', 'as it is'], ['{"places":0}', '1,234'], ['{"places":2}', '1,234.00'], ['{"places":0,"unit":"EUR"}', '1,234 EUR'], ['{"places":2,"unit":"EUR"}', '1,234.00 EUR'], ['{"percent":true}', '12 %'], ['{"percent":true,"places":1}', '12.3 %']] as const;
  protected readonly sides = [['down', 'Down'], ['across', 'Across']] as const;
  protected get fresh(): boolean {
    return this.first().id === NEW;
  }
  protected readonly made = computed(() => withFar(this.v().d, this.b()));
  protected readonly word = computed(() => ({ number: 'New number', cross: 'New pivot table', sheet: 'New table', input: 'New input', calculation: 'Calculation', whatif: 'What if', text: 'New text', picture: 'New picture' })[this.b().kind] ?? 'New block');
  protected put(o: Partial<Record<keyof Block, unknown>>): void {
    this.b.update((b) => JSON.parse(JSON.stringify({ ...b, ...o })) as Block);
  }
  protected chart(o: Partial<Record<keyof ChartOf, unknown>>, shut = true): void {
    this.put({ chart: { ...this.b().chart, ...o } });
    if (shut && !('limit' in o) && !('count' in o)) this.open.set('');
  }
  protected draw(o: Partial<Record<keyof Drawn, unknown>>): void {
    this.put({ drawn: { ...(this.b().drawn ?? {}), ...o } });
  }
  protected gone<T>(l: readonly T[], k: number): readonly T[] {
    return l.filter((_, i) => i !== k);
  }

  // ---- what there is
  protected readonly known = computed(() => this.v().d.known(this.b().table ?? ''));
  protected readonly numbers = computed(() => this.known().filter((c) => c.type === 'number'));
  protected readonly numberNames = computed(() => [['', 'choose a column'], ...(this.how() === 'count_unique' ? this.known() : this.numbers()).map((c) => [c.name, c.name])] as unknown as (readonly [string, string])[]);
  protected readonly dates = computed(() => this.known().filter((c) => c.type.startsWith('date')));
  protected readonly few = computed(() => this.known().filter((c) => !c.type.startsWith('date')));
  /** How many values each column has: many values make no chart that one can read. */
  private readonly many = resource({
    params: () => ({ t: this.b().table, open: this.open() === 'along' || this.open() === 'series' }),
    loader: async ({ params: p, previous, abortSignal }) => {
      const d = this.v().d;
      void previous;
      if (!p.t || !p.open) return new Map<string, number>();
      const l = untracked(() => this.few());
      const g = await d.rowsOf(p.t, [...d.fetch(p.t, l.map((c) => c.name)), { do: 'group', by: [], values: l.map((c, k) => ({ do: 'count_unique', column: c.name, name: `n${k}` })) }], { count: 1, stop: abortSignal });
      return new Map(l.map((c, k) => [c.name, asNumber(g.rows[0]?.[k])]));
    },
  });
  protected tooMany(name: string): boolean {
    return !this.free() && (this.many.value()?.get(name) ?? 0) > 1000;
  }
  protected far(c: { readonly name: string; readonly from: string }): string {
    if (this.free()) return '';
    const n = this.many.value()?.get(c.name);
    const from = c.from === this.b().table ? '' : `, from ${c.from}`;
    return n === undefined ? from.slice(2) : `${n > 1000 ? 'too many values' : plural(n, 'value')}${from}`;
  }
  protected readonly mine = computed(() => this.v().d.summaries().filter((s) => s.text.table === this.b().table));
  protected now(n: number): string {
    return shown(this.v().u.now().get(n), 'number', this.v().d.object('summary', n)?.text.look);
  }
  protected readonly sheets = computed(() => this.v().d.sheets().filter((s) => s.text.table === this.b().table));
  protected readonly allSheets = computed(() => this.v().d.sheets().map((s) => [s.number, this.v().d.title(s)] as const));
  protected readonly allSummaries = computed(() => this.v().d.summaries().map((s) => [s.number, this.v().d.title(s)] as const));
  protected readonly inputs = computed(() => this.v().d.inputs().map((s) => [s.number, this.v().d.title(s)] as const));
  protected readonly tables = computed(() => this.v().d.tables().map((t) => [t.name, t.name] as const));
  protected readonly albums = computed(() => [...new Set(pictures(this.v().d).map((p) => p[0]))].map((t) => [t, t] as const));
  protected readonly album = computed(() => [['', 'choose a column'], ...pictures(this.v().d).filter((p) => p[0] === this.b().table).map((p) => [p[1], p[1]])] as unknown as (readonly [string, string])[]);
  protected readonly names = computed(() => [['', 'choose a column'], ...this.known().map((c) => [c.name, c.name])] as unknown as (readonly [string, string])[]);
  protected readonly datesOf = computed(() => (this.v().d.table(this.v().d.object('summary', this.b().summary ?? 0)?.text.table ?? '')?.columns ?? []).filter((c) => c.type.startsWith('date')).map((c) => c.name));
  protected readonly lineOf = computed(() => [['', 'none'], ...(this.datesOf().length ? [['month', 'month'], ['week', 'week'], ['day', 'day']] : [])] as unknown as (readonly [string, string])[]);

  // ---- a chart
  protected readonly chartOf = computed<ChartOf>(() => this.b().chart ?? { kind: 'bar' });
  /** Points, bubbles, histogram and box take the values as they are. */
  protected readonly free = computed(() => ['scatter', 'bubble', 'histogram', 'box'].includes(this.chartOf().kind));
  protected readonly rows = computed(() => {
    const [c, d] = [this.chartOf(), this.v().d];
    const y = listOf(c.y);
    const r = [{ key: 'what', name: 'What', value: y.map((m) => ('do' in m || 'summary' in m || 'formula' in m ? measureWord(d, m) : (m.column ?? ''))).join(', ') || 'choose a number' }, { key: 'along', name: 'Along', value: c.x ? dimWord(c.x) : 'nothing' }, { key: 'series', name: 'Colours for', value: c.series ? columnOfBy(c.series) : 'nothing' }, { key: 'as', name: 'Drawn as', value: formWord(c.kind) }, { key: 'only', name: 'Only', value: this.only().length ? this.only().map((s) => this.stepWord(s)).join(', ') : 'all rows' }, { key: 'order', name: 'Order', value: this.order() }, { key: 'more', name: 'More', value: 'further settings' }];
    if (c.kind === 'bubble') r.splice(3, 0, { key: 'size', name: 'Size for', value: c.size ?? 'nothing' });
    return r.filter((x) => !(x.key === 'along' && c.kind === 'histogram') && !(x.key === 'series' && ['histogram', 'box', 'pie', 'treemap', 'waterfall', 'funnel', 'kpi'].includes(c.kind)) && !(x.key === 'order' && (this.free() || c.kind === 'kpi')));
  });
  private stepWord(s: Step): string {
    const w = s['where'];
    return s.do === 'filter' ? listOf(w as Cond | readonly Cond[]).map((c) => say(c)).join(' and ') : s.do;
  }
  protected readonly yColumn = computed(() => {
    const y = listOf(this.chartOf().y)[0];
    return y && 'column' in y ? (y.column ?? '') : '';
  });
  protected isY(n: number | string): boolean {
    return listOf(this.chartOf().y).some((m) => ('summary' in m ? m.summary === n : 'do' in m && m.do === n));
  }
  protected readonly several = linkedSignal(() => listOf(this.first().chart?.y).length > 1);
  protected setSeveral(on: boolean): void {
    this.several.set(on);
    if (!on) this.put({ chart: { ...this.chartOf(), y: listOf(this.chartOf().y)[0] } });
  }
  protected what(m: Measure): void {
    if (!this.several() || this.chartOf().series) return this.chart({ y: m });
    const l = listOf(this.chartOf().y) as readonly Measure[];
    const key = JSON.stringify(m);
    const next = l.some((x) => JSON.stringify(x) === key) ? l.filter((x) => JSON.stringify(x) !== key) : [...l, m];
    // two scales in one chart would let any two lines look alike
    const units = new Set(next.map((x) => ('summary' in x ? (this.v().d.object('summary', x.summary)?.text.look?.unit ?? '') : '')));
    if (units.size > 1) return this.shell.say('These numbers have different units. Put them into two charts.');
    if (next.length && next.length <= 4) this.chart({ y: next }, false);
  }
  protected along(x: By | null): void {
    const c = this.chartOf();
    const time = !!x && !!unitOf(x);
    this.chart({ x: x ?? undefined, ...(x ? {} : { series: undefined, kind: 'kpi' }), ...(x && c.kind === 'kpi' ? { kind: time ? 'line' : 'bar' } : {}), ...(x && !time && !this.free() && !c.series && (c.kind === 'line' || c.kind === 'area') ? { kind: 'bar' } : {}), sort: x && !time && !this.free() ? 'value' : undefined });
  }
  protected series(name: string | null): void {
    const c = this.chartOf();
    this.several.set(false);
    this.chart({ series: name ?? undefined, ...(name ? { y: listOf(c.y)[0] } : {}), ...(name && c.kind === 'bar' ? { kind: 'column' } : {}) });
  }
  protected readonly forms = computed(() => {
    const c = this.chartOf();
    const fit = (f: Form): 0 | 1 | 2 => (f.note ? 2 : c.series ? (f.need === 'series' ? 0 : 1) : f.kind === 'stacked' || f.kind === 'heatmap' ? 1 : 0);
    return [['Fit this data', 0], [c.series ? 'Fit with "Colours for: nothing"' : 'Fit with "Colours for"', 1], ['Need other columns', 2]].map(([title, k]) => ({ title: title as string, need: k === 2, of: FORMS.filter((f) => fit(f) === k) }));
  });
  protected form(f: Form): void {
    const c = this.chartOf();
    const was = this.free();
    const n = this.numbers();
    const o: Partial<Record<keyof ChartOf, unknown>> = { kind: f.kind };
    if (f.need === 'x2' || f.need === 'x3') Object.assign(o, { x: n[0]?.name, y: [{ column: n[1]?.name ?? n[0]?.name }], sort: undefined, ...(f.need === 'x3' ? { size: n[2]?.name ?? n[0]?.name } : { size: undefined }) });
    else if (f.need === 'one') Object.assign(o, { y: [{ column: this.yColumn() || n[0]?.name }], size: undefined, series: undefined, sort: undefined, x: f.kind === 'histogram' ? undefined : (c.x && !unitOf(c.x) ? c.x : this.few().find((x) => x.type === 'text')?.name) });
    else {
      if (was) Object.assign(o, { y: this.mine()[0] ? { summary: this.mine()[0]!.number } : { do: 'count', name: 'Number of rows' }, size: undefined, x: this.dates()[0] ? { column: this.dates()[0]!.name, unit: 'month' } : this.few()[0]?.name });
      if (f.need === 'x') o.series = undefined;
      if (f.need === 'none') Object.assign(o, { x: undefined, series: undefined });
      if ((f.kind === 'heatmap' || f.kind === 'stacked') && !c.series) o.series = this.few().find((x) => x.type === 'text' && x.name !== this.column(c.x))?.name;
    }
    if (f.need !== 'none' && f.need !== 'one' && !o.x && !c.x) o.x = this.few().find((x) => x.type === 'text')?.name;
    this.chart(o);
  }
  // which rows
  protected readonly only = computed(() => ownSteps(this.v().d, this.b()));
  protected readonly reach = computed(() => this.v().d.fetch(this.b().table ?? '', this.known().map((c) => c.name)));
  protected readonly cond = computed<Cond>(() => {
    const w = this.only().find((s) => s.do === 'filter')?.['where'] as Cond | readonly Cond[] | undefined;
    return Array.isArray(w) ? { all: w as readonly Cond[] } : ((w as Cond | undefined) ?? { all: [] });
  });
  protected where(c: Cond | null): void {
    const rest = this.only().filter((s) => s.do !== 'filter');
    const none = !c || ('all' in c && !c.all.length) || ('any' in c && !c.any.length);
    this.put({ steps: none ? rest : [{ do: 'filter', where: c }, ...rest] });
  }
  // order
  protected readonly orders = computed<readonly (readonly [string | undefined, string, boolean])[]>(() => (unitOf(this.chartOf().x) ? [[undefined, 'in the order of time', false], [undefined, 'latest first', true], ['value', 'largest first', false]] : [['value', 'largest first', false], ['value', 'smallest first', true], [undefined, 'A to Z', false], [undefined, 'Z to A', true]]));
  protected readonly order = computed(() => this.orders().find((o) => o[0] === this.chartOf().sort && o[2] === !!this.b().drawn?.turned)?.[1] ?? this.orders()[0]![1]);
  protected setOrder(o: readonly [string | undefined, string, boolean]): void {
    this.draw({ turned: o[2] || undefined });
    this.chart({ sort: o[0] });
  }

  // ---- a pivot table
  protected table(name: string): void {
    this.put({ table: name, down: [], across: [], values: [{ do: 'count', name: 'Number of rows' }], steps: [] });
  }
  protected dims(side: 'down' | 'across'): readonly By[] {
    return (this.b()[side] ?? []) as readonly By[];
  }
  protected readonly dimNames = computed(() => this.known().map((c) => [c.name, c.from === this.b().table ? c.name : `${c.name}, from ${c.from}`] as const));
  protected dim_(side: 'down' | 'across', k: number, name: string, unit?: string): void {
    const date = this.known().find((c) => c.name === name)?.type.startsWith('date');
    const l = [...this.dims(side)];
    l[k] = date ? { column: name, unit: unit ?? 'month' } : name;
    this.put({ [side]: l });
  }
  protected noDim(side: 'down' | 'across', k: number): void {
    this.put({ [side]: this.gone(this.dims(side), k) });
  }
  protected readonly values = computed(() => [['', 'Add'], ...this.mine().map((s) => [`s:${s.number}`, this.v().d.title(s)]), ['count', 'number of rows'], ...this.numbers().flatMap((c) => ['sum', 'average', 'min', 'max'].map((k) => [`${k}:${c.name}`, `${doesWord(k)} ${c.name}`]))] as unknown as (readonly [string, string])[]);
  protected value(id: string): void {
    if (!id) return;
    const at = id.indexOf(':');
    const [k, column] = [at < 0 ? id : id.slice(0, at), id.slice(at + 1)];
    const m: Measure = k === 's' ? { summary: Number(column) } : k === 'count' ? { do: 'count', name: 'Number of rows' } : { do: k, column, name: `${doesWord(k)} ${column}` };
    this.put({ values: [...(this.b().values ?? []), m] });
  }
  protected axis(side: 'rows' | 'columns', o: object): void {
    this.put({ [side]: { ...(this.b()[side] ?? {}), ...o } });
  }
  protected keyed(k: string, t: string): Readonly<Record<string, Val>> {
    const number = this.v().d.table(this.b().table ?? '')?.columns.find((c) => c.name === k)?.type === 'number';
    return { ...(this.b().row ?? {}), [k]: number ? Number(t) : t };
  }

  // ---- a calculation
  protected readonly values_ = resource({
    params: () => (this.b().kind === 'calculation' && this.b().lines?.length ? { b: this.b(), t: this.v().d.tried(), c: this.v().chosen() } : undefined),
    loader: ({ params: p, abortSignal }) => this.v().run<{ lines: readonly { name: string; value: Val; error?: string }[] }>(p.b, { stop: abortSignal }).then((r) => r.answer.lines),
  });
  protected formulaOf(l: LineOf): string {
    return l.summary ? (this.v().d.object('summary', l.summary)?.name ?? '') : l.value !== undefined ? String(l.value) : (l.formula ?? '').replace(/^=\s*/, '');
  }
  protected readonly mayUse = computed(() => [...(this.b().lines ?? []).slice(0, this.line()).map((l) => l.name), ...this.v().d.inputs().map((i) => i.name), ...this.v().d.summaries().map((s) => s.name)]);
  protected setLine(o: Partial<Record<keyof LineOf, unknown>>): void {
    this.put({ lines: (this.b().lines ?? []).map((l, k) => (k === this.line() ? { ...l, ...o } : l)) });
  }
  protected setFormula(t: string): void {
    const f = t.trim().replace(/^=\s*/, '');
    const s = this.v().d.summaries().find((x) => x.name.toLowerCase() === f.toLowerCase());
    const n = f === '' ? NaN : Number(f);
    this.setLine({ formula: undefined, summary: undefined, value: undefined, ...(s ? { summary: s.number } : Number.isFinite(n) ? { value: n } : { formula: `=${f}` }) });
  }
  /** Lines below that use the old name follow. */
  protected rename(to: string): void {
    const l = this.b().lines ?? [];
    const old = l[this.line()]!.name;
    const name = nameFrom(to);
    if (!name || l.some((x) => x.name === name)) return;
    const word = new RegExp(`(?<![\\p{L}\\p{N}_.\\["])${old}(?![\\p{L}\\p{N}_.(])`, 'giu');
    this.put({ lines: l.map((x, k) => (k === this.line() ? { ...x, name } : x.formula ? { ...x, formula: x.formula.replace(word, name) } : x)) });
  }
  protected moveLine(by: number): void {
    const l = [...(this.b().lines ?? [])];
    const [x] = l.splice(this.line(), 1);
    l.splice(this.line() + by, 0, x!);
    this.line.update((k) => k + by);
    this.put({ lines: l });
  }
  protected async addLine(): Promise<void> {
    const t = await askText(this.shell, { title: 'A new line', word: 'Title', note: 'Its formula comes next, at the right.', button: 'Add it' });
    if (!t) return;
    let name = nameFrom(t);
    while (this.b().lines?.some((l) => l.name === name)) name += '_2';
    this.put({ lines: [...(this.b().lines ?? []), { name, title: t, value: 0 }] });
    this.line.set(this.b().lines!.length - 1);
  }

  // ---- in words
  protected readonly help = computed(() => ({
    what: 'The number that the chart shows. Summaries stand first, because they mean the same on every page.', along: 'What stands along the chart: one point or bar for each value. A date also needs its unit.', series: 'One line, bar or part for each value, each in its own colour. A value has the same colour on all pages.', as: 'The form of the chart. Those that fit the data stand first; the others say what they need.', only: 'Which rows count in this block. The choices of the page are added to it: both have to fit.', order: 'The order of the bars or points. Dates stay in the order of time unless you choose something else.', more: 'Rarely needed, therefore behind one row.', size: 'The third number: a larger circle is more.',
  })[this.open()] ?? { number: 'One summary, large. With a period chosen it can be compared with the time before.', cross: 'Rows by columns. Every total is worked out from the rows, not from the cells.', sheet: 'The first rows of a sheet. It follows the choices of the page.', input: 'A value that a reader can try out. It is changed only for them.', calculation: 'Named lines that build on each other. A line can never point to a wrong cell.', whatif: 'One result for each value of an input.', text: 'Headings, lists, numbers in a sentence.', picture: 'One picture from a column with pictures.' }[this.b().kind] ?? 'Choose a row at the left. It shows what can be put there, and here stands what it means.');
  protected readonly reads = computed(() => {
    const [b, c] = [this.b(), this.chartOf()];
    const rows = this.only().length ? `only ${this.only().map((s) => this.stepWord(s)).join(', ')}` : 'all rows';
    if (b.kind === 'chart') return `${this.v().titleOf({ ...b, title: '' })}, as ${formWord(c.kind)}, ${rows}, ${this.order()}.`;
    if (b.kind === 'cross') return `${(b.values ?? []).map((m) => measureWord(this.v().d, m)).join(' and ')} down ${this.dims('down').map(dimWord).join(', then ') || 'nothing'}, across ${this.dims('across').map(dimWord).join(', then ') || 'nothing'}, from ${b.table}, ${rows}.`;
    return this.v().titleOf(b);
  });
  constructor() {
    // the title of the pane says what is open
    effect(() => this.v().u.status.set(`${this.v().title()}: ${this.fresh ? 'a new block' : 'a block is changed'}, not saved yet`));
    inject(DestroyRef).onDestroy(() => this.v().u.status.set(this.v().u.usual() ?? ''));
  }
  /** What is still missing before the block can stand on a page. */
  protected readonly lacks = computed(() => {
    const b = this.b();
    if (b.kind === 'picture') return !b.column ? 'Choose the column with the pictures' : this.v().d.key(b.table ?? '').some((k) => (b.row?.[k] ?? '') === '') ? 'Say which row it is' : '';
    if (b.kind === 'text') return b.text?.trim() ? '' : 'Write something first';
    if (b.kind === 'calculation') return b.lines?.length ? '' : 'Add a line first';
    return '';
  });
  protected async done(): Promise<void> {
    const b = this.made();
    const c = b.chart;
    this.v().put(b);
    if (!c?.series) return;
    // the same value gets the same colour everywhere, from now on
    const r = await this.v().run<Drawing>(b).catch(() => null);
    const names = r?.answer.series?.map((s) => s.name) ?? [];
    if (names.length && names.length <= 40) this.v().colour(this.v().far(b, columnOfBy(c.series)), names);
  }
  protected readonly count = count;
}
