import { Component, computed, inject, input, linkedSignal, resource } from '@angular/core';
import { count } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { Pick } from '../../../packages/common/ui/parts';
import { Win } from '../../../packages/common/ui/win';
import { withFar } from '../behind';
import { Chart } from '../chart';
import { Block, By, ChartOf, Column, Measure, Step, doesWord, measureLook } from '../model';
import type { DatasetUse } from '../spreadsheet';
import { NEW } from './add-block';
import { FORMS } from './new-block';
import { chartTitle } from './page';

/** From columns to a chart: all forms are there, nothing is chosen for the person. */
@Component({
  selector: 'd-chart-from',
  imports: [Win, Icon, Pick, Chart],
  template: `
    <v-win title="Which chart?" [width]="660" (closed)="shell.shut()">
      <p class="mut">you choose, nothing is chosen for you</p>
      <div class="gap" [style]="'display: grid; grid-template-columns: repeat(4, 1fr); gap: 6px'">
        @for (f of forms; track f.kind) {
          <button type="button" class="stepline" [class.now]="f.kind === kind()" [disabled]="!!lacks(f.need)" [title]="lacks(f.need)" (click)="kind.set(f.kind)"><v-icon [name]="f.icon" /><span>{{ f.word }}@if (lacks(f.need)) {<br /><span class="mut half">{{ lacks(f.need) }}</span>}</span></button>
        }
      </div>
      <div class="line gap"><span [style]="'width: 60px'">What</span>
        @if (free()) {
          <v-pick name="What" [of]="numbers()" [value]="column()" (valueChange)="column.set($event)" />
        } @else {
          <v-pick name="What is done" [of]="does()" [(value)]="how" />
          @if (how() !== 'count') {
            <v-pick name="What" [of]="numbers()" [value]="column()" (valueChange)="column.set($event)" />
          }
        }
      </div>
      @if (kind() !== 'histogram' && kind() !== 'kpi') {
        <div class="line"><span [style]="'width: 60px'">Along</span><v-pick name="Along" [of]="kind() === 'scatter' || kind() === 'bubble' ? numbers() : places()" [value]="along()" (valueChange)="along.set($event)" />
          @if (isDate(along())) {
            <v-pick name="Unit" [of]="[['day', 'day'], ['week', 'week'], ['month', 'month'], ['quarter', 'quarter'], ['year', 'year']]" [(value)]="unit" />
          }
        </div>
      }
      <div class="line"><span [style]="'width: 60px'">Only</span>{{ steps().length ? 'the rows of the sheet' : 'all rows' }}</div>
      <h3 class="gap">With your data <span class="mut">{{ title() }}</span></h3>
      @if (drawing.value(); as d) {
        <d-chart [of]="d" [chart]="chart()" [look]="look()" [title]="title()" [high]="190" />
      } @else if (drawing.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else {
        <p class="wait">still counting ..</p>
      }
      <p class="small">Every form is always there. If one needs other columns, it says which.</p>
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Cancel</button><button type="button" class="btn main" [disabled]="!drawing.hasValue()" (click)="add()">Add to a page</button></ng-container>
    </v-win>
  `,
})
export class ChartFrom {
  readonly u = input.required<DatasetUse>();
  readonly table = input.required<string>();
  readonly steps = input<readonly Step[]>([]);
  readonly columns = input<readonly string[]>([]);
  readonly sheet = input(0);
  protected readonly shell = inject(Shell);
  protected readonly count = count;
  protected readonly forms = FORMS;
  /** The columns after the steps. */
  private readonly after = resource({
    params: () => ({ t: this.table(), s: this.steps() }),
    loader: ({ params: p, abortSignal }) => (p.s.length ? this.u().d()!.rowsOf(p.t, p.s, { start: 0, count: 1, stop: abortSignal }).then((g) => g.columns) : Promise.resolve(this.u().d()!.known(p.t))),
  });
  private readonly all = computed<readonly Column[]>(() => this.after.value() ?? this.u().d()!.table(this.table())?.columns ?? []);
  private pick(test: (c: Column) => boolean): string {
    return (this.all().find((c) => this.columns().includes(c.name) && test(c)) ?? this.all().find(test))?.name ?? '';
  }
  protected isDate(name: string): boolean {
    return !!this.all().find((c) => c.name === name)?.type.startsWith('date');
  }
  protected readonly numbers = computed(() => this.all().filter((c) => c.type === 'number').map((c) => [c.name, c.name] as const));
  protected readonly places = computed(() => this.all().map((c) => [c.name, c.name] as const));
  protected readonly column = linkedSignal(() => this.pick((c) => c.type === 'number'));
  protected readonly along = linkedSignal(() => this.pick((c) => c.type !== 'number') || this.pick((c) => c.name !== this.column()));
  protected readonly unit = linkedSignal(() => 'month');
  protected readonly how = linkedSignal(() => (this.columns().some((n) => this.numbers().some(([x]) => x === n)) ? 'sum' : 'count'));
  protected readonly kind = linkedSignal<string>(() => (this.isDate(this.along()) ? 'line' : 'bar'));
  protected readonly does = computed(() => [['count', 'number of rows'], ...(this.numbers().length ? ['sum', 'average', 'median', 'min', 'max'].map((k) => [k, doesWord(k)]) : [])] as unknown as (readonly [string, string])[]);
  protected readonly free = computed(() => ['scatter', 'bubble', 'histogram', 'box'].includes(this.kind()));
  protected lacks(need: string): string {
    const n = this.numbers().length;
    return need === 'x2' && n < 2 ? 'needs two numbers' : need === 'x3' && n < 3 ? 'needs three numbers' : need === 'one' && !n ? 'needs a number' : '';
  }
  protected readonly chart = computed<ChartOf>(() => {
    const [kind, name, way] = [this.kind(), this.column(), this.along()];
    const x: By = this.isDate(way) ? { column: way, unit: this.unit() } : way;
    if (kind === 'scatter' || kind === 'bubble') {
      const other = this.numbers().map(([c]) => c);
      const at = other.includes(way) ? way : (other.find((c) => c !== name) ?? name);
      return { kind, x: at, y: [{ column: name }], ...(kind === 'bubble' ? { size: other.find((c) => c !== name && c !== at) ?? name } : {}) };
    }
    if (kind === 'histogram') return { kind, y: [{ column: name }] };
    if (kind === 'box') return { kind, x, y: [{ column: name }] };
    const y: Measure = this.how() === 'count' ? { do: 'count', name: 'Number of rows' } : { do: this.how(), column: name, name: `${doesWord(this.how())} ${name}` };
    if (kind === 'kpi') return { kind, y };
    if (kind === 'heatmap' || kind === 'stacked') return { kind, x, y, series: this.all().find((c) => c.type === 'text' && c.name !== way)?.name ?? way };
    return { kind, x, y, ...(this.isDate(way) ? {} : { sort: 'value' }) };
  });
  private readonly block = computed<Block>(() => withFar(this.u().d()!, { id: NEW, width: 12, kind: 'chart', table: this.table(), ...(this.steps().length ? { steps: this.steps() } : {}), chart: this.chart() }));
  protected readonly title = computed(() => chartTitle(this.u().d()!, this.chart()));
  protected readonly look = computed(() => {
    const y = this.chart().y as Measure;
    return Array.isArray(y) ? this.u().d()!.look(this.table(), this.column()) : measureLook(this.u().d()!, this.table(), y);
  });
  protected readonly drawing = resource({
    params: () => (this.all().length ? this.block() : undefined),
    loader: ({ params: b, abortSignal }) => this.u().d()!.chart(b.table!, b.steps ?? [], b.chart!, abortSignal),
  });
  protected add(): void {
    const { id: _, ...b } = this.block();
    this.shell.shut();
    void this.u().toPage(b);
  }
}
