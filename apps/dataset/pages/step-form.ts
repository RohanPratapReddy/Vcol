import { Component, computed, inject, input, resource } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { Pick, Seg, Tick } from '../../../packages/common/ui/parts';
import { By, Cond, Format, Measure, Step, columnOfBy, doesWord, listOf, unitOf } from '../model';
import { FieldOf, stepKind } from '../steps';
import { Cls, Val } from '../values';
import { ColoursForm } from './colours-form';
import { RulesForm } from './cond';
import { FormulaField } from './formula-field';
import type { SheetDraft } from './sheet';

const UNITS: readonly (readonly [string, string, boolean])[] = [['year', 'year', false], ['quarter', 'quarter', false], ['month', 'month', false], ['week', 'week', false], ['day', 'day', false], ['hour', 'hour', true], ['month_of_year', 'month of the year', false], ['day_of_month', 'day of the month', false], ['day_of_week', 'day of the week', false], ['hour_of_day', 'hour of the day', true]];
export const unitsFor = (c?: Cls): readonly (readonly [string, string])[] => UNITS.filter((u) => !u[2] || c === 'datetime').map((u) => [u[0], u[1]] as const);
const DOES = ['sum', 'average', 'median', 'min', 'max', 'count_values', 'count_unique', 'stdev', 'percent_of_total'] as const;

/** The settings of one step, in the right pane. Every change is seen at once in the rows. */
@Component({
  selector: 'd-step-form',
  imports: [Pick, Seg, Tick, Icon, RulesForm, ColoursForm, FormulaField],
  template: `
    @let s = step();
    @let cols = columns.value() ?? [];
    <section class="part">
      @switch (s.do) {
        @case ('filter') {
          <d-rules [d]="v().d" [table]="v().text().table" [steps]="before()" [columns]="cols" [where]="where()" (whereChange)="put({ where: $event })" />
        }
        @case ('formula') {
          <h3>Name</h3><input #n class="field" aria-label="Name of the column" [value]="text('name')" (change)="put({ name: n.value.trim() })" />
          <h3>Formula</h3><d-formula-field [d]="v().d" [table]="v().text().table" [steps]="before()" [value]="text('formula')" (valueChange)="put({ formula: $event })" />
        }
        @case ('sort') {
          <p class="small">First by the first line, then by the next.</p>
          @for (b of sorts(); track $index; let k = $index) {
            <div class="steppart gap">
              <div class="line"><v-pick name="Column" [of]="names()" [value]="b.column" (valueChange)="sort(k, { column: $event })" /><button type="button" class="sq end" aria-label="Move up" [disabled]="k === 0" (click)="swap(k)"><v-icon name="fold" /></button><button type="button" class="sq" aria-label="Take it out" (click)="put({ by: without(sorts(), k) })"><v-icon name="cross" /></button></div>
              <div class="line gap"><v-seg name="Order" [of]="number(b.column) ? [[false, 'smallest'], [true, 'largest']] : [[false, 'A to Z'], [true, 'Z to A']]" [value]="!!b.desc" (valueChange)="sort(k, { desc: $event })" /></div>
            </div>
          }
          <button type="button" class="link gap" (click)="put({ by: sorts().concat({ column: cols[0]?.name ?? '' }) })">Add a column</button>
          <h3 class="gap">Empty cells</h3><v-seg name="Empty cells" [of]="[['first', 'first'], ['last', 'last']]" [value]="sorts()[0]?.blanks ?? 'last'" (valueChange)="all({ blanks: $any($event) })" />
          <h3 class="gap">Text</h3><v-seg name="Text" [width]="100" [of]="[[false, 'A = a'], [true, 'A before a']]" [value]="!!sorts()[0]?.match_case" (valueChange)="all({ match_case: $event })" />
        }
        @case ('group') {
          <h3>Group by</h3>
          @for (b of bys(); track $index; let k = $index) {
            <div class="line"><v-pick name="Group by" [of]="names()" [value]="column(b)" (valueChange)="by(k, $event)" />
              @if (dated(b); as c) {
                <v-pick name="One group for each" [of]="units(c)" [value]="unit(b) ?? 'month'" (valueChange)="by(k, column(b), $event)" />
              }
              <button type="button" class="sq end" aria-label="Take it out" (click)="put({ by: without(bys(), k) })"><v-icon name="cross" /></button></div>
          }
          <button type="button" class="link gap" (click)="put({ by: bys().concat(cols[0]?.name ?? '') })">Add a column</button>
          <h3 class="gap">In the line of the group</h3>
          @for (m of measures('values'); track $index; let k = $index) {
            <div class="line"><v-pick name="Number" [of]="numbers()" [value]="id(m)" (valueChange)="measure('values', k, $event)" /><button type="button" class="sq end" aria-label="Take it out" (click)="put({ values: without(measures('values'), k) })"><v-icon name="cross" /></button></div>
          }
          <button type="button" class="link gap" (click)="put({ values: measures('values').concat({ do: 'count', name: 'Rows' }) })">Add a number</button>
        }
        @case ('mark') {
          <d-colours [d]="v().d" [table]="v().text().table" [steps]="before()" [columns]="cols" [formats]="v().text().formats ?? []" (formatsChange)="formats($event)" />
        }
        @default {
          @for (f of kind()?.fields ?? []; track f.name) {
            @switch (f.kind) {
              @case ('column') { <h3 class="gap">{{ f.word }}</h3><v-pick [name]="f.word" [of]="names(!f.must)" [value]="text(f.name)" (valueChange)="one(f.name, $event || undefined)" /> }
              @case ('columns') {
                <h3 class="gap">{{ f.word }}</h3>
                @for (c of cols; track c.name) {
                  <v-tick [value]="has(f.name, c.name)" (valueChange)="tick(f.name, c.name, $event)">{{ c.name }}</v-tick>
                }
              }
              @case ('text') { <h3 class="gap">{{ f.word }}</h3><input #x class="field" [attr.aria-label]="f.word" [value]="text(f.name)" (change)="typed(f, x.value)" /> }
              @case ('number') { <h3 class="gap">{{ f.word }}</h3><input #x class="field" type="number" min="0" [attr.aria-label]="f.word" [value]="text(f.name)" (change)="one(f.name, x.value === '' ? undefined : +x.value)" /> }
              @case ('tick') { <v-tick class="gap" [value]="!!s[f.name]" (valueChange)="one(f.name, $event || undefined)">{{ f.word }}</v-tick> }
              @case ('pick') { <h3 class="gap">{{ f.word }}</h3><v-pick [name]="f.word" [of]="f.of!" [value]="$any(s[f.name] ?? f.of![0]![0])" (valueChange)="one(f.name, $event)" /> }
              @case ('values') {
                <h3 class="gap">{{ f.word }}</h3>
                @for (m of measures(f.name); track $index; let k = $index) {
                  <div class="line"><v-pick [name]="f.word" [of]="numbers()" [value]="id(m)" (valueChange)="measure(f.name, k, $event)" /><button type="button" class="sq end" aria-label="Take it out" (click)="one(f.name, without(measures(f.name), k))"><v-icon name="cross" /></button></div>
                }
                <button type="button" class="link" (click)="one(f.name, measures(f.name).concat({ do: 'count', name: 'Rows' }))">Add a number</button>
              }
              @case ('names') {
                @for (c of cols; track c.name) {
                  <div class="line"><span class="key cut" [style]="'width: 110px'">{{ c.name }}</span><input #x class="field" [attr.aria-label]="'New name of ' + c.name" [value]="newName(c.name)" (change)="rename(c.name, x.value)" /></div>
                }
              }
              @case ('table') { <h3 class="gap">{{ f.word }}</h3><v-pick [name]="f.word" [of]="tables()" [value]="text(f.name)" (valueChange)="lookup($event)" /> }
              @case ('take') {
                <h3 class="gap">Where</h3>
                @for (p of pairs(); track $index; let k = $index) {
                  <div class="line"><v-pick name="Here" [of]="names()" [value]="p[0]" (valueChange)="pair(k, $event, p[1])" /><span>=</span><v-pick name="There" [of]="far()" [value]="p[1]" (valueChange)="pair(k, p[0], $event)" /></div>
                }
                <button type="button" class="link" (click)="pair(pairs().length, cols[0]?.name ?? '', far()[0]?.[0] ?? '')">Another pair</button>
                <h3 class="gap">{{ f.word }}</h3>
                @for (c of far(); track c[0]) {
                  <v-tick [value]="has('take', c[0])" (valueChange)="tick('take', c[0], $event)">{{ c[0] }}</v-tick>
                }
              }
            }
            @if (f.note) {
              <p class="small">{{ f.note }}</p>
            }
          }
        }
      }
    </section>
  `,
})
export class StepForm {
  readonly v = input.required<SheetDraft>();
  readonly step = input.required<Step>();
  readonly at = input.required<number>();
  protected readonly shell = inject(Shell);
  protected readonly column = columnOfBy;
  protected readonly unit = unitOf;
  protected readonly units = unitsFor;
  protected readonly kind = computed(() => stepKind(this.step()));
  protected readonly before = computed(() => this.v().steps().slice(0, this.at()).filter((s) => !s.off && s.do !== 'mark'), { equal: (a, b) => JSON.stringify(a) === JSON.stringify(b) });
  protected readonly columns = resource({
    params: () => ({ table: this.v().text().table, steps: this.before() }),
    loader: ({ params: p, abortSignal }) => this.v().d.rowsOf(p.table, p.steps, { start: 0, count: 1, stop: abortSignal }).then((g) => g.columns),
  });
  protected names(none = false): readonly (readonly [string, string])[] {
    return [...(none ? [['', 'as they stand'] as const] : []), ...(this.columns.value() ?? []).map((c) => [c.name, c.name] as const)];
  }
  protected put(o: Readonly<Record<string, unknown>>): void {
    this.v().change(this.at(), JSON.parse(JSON.stringify({ ...this.step(), ...o })) as Step);
  }
  protected text(name: string): string {
    const x = this.step()[name];
    return Array.isArray(x) ? x.join(', ') : x === undefined || x === null ? '' : String(x as Val);
  }
  protected typed(f: FieldOf, t: string): void {
    this.put({ [f.name]: f.name === 'into' ? t.split(',').map((x) => x.trim()).filter(Boolean) : t });
  }
  protected without<T>(l: readonly T[], k: number): readonly T[] {
    return l.filter((_, i) => i !== k);
  }
  protected number(name: string): boolean {
    return this.columns.value()?.find((c) => c.name === name)?.type === 'number';
  }
  protected readonly where = computed(() => (Array.isArray(this.step()['where']) ? { all: this.step()['where'] as Cond[] } : ((this.step()['where'] as Cond | undefined) ?? { all: [] })));
  // sort
  protected readonly sorts = computed(() => listOf(this.step()['by'] as string | Sorted | readonly (string | Sorted)[]).map((b): Sorted => (typeof b === 'string' ? { column: b.replace(/^-/, ''), desc: b.startsWith('-') } : b)));
  protected sort(k: number, o: Partial<Sorted>): void {
    this.put({ by: this.sorts().map((b, i) => (i === k ? { ...b, ...o } : b)) });
  }
  protected all(o: Partial<Sorted>): void {
    this.put({ by: this.sorts().map((b) => ({ ...b, ...o })) });
  }
  protected swap(k: number): void {
    const l = [...this.sorts()];
    [l[k - 1], l[k]] = [l[k]!, l[k - 1]!];
    this.put({ by: l });
  }
  // group
  protected readonly bys = computed(() => listOf(this.step()['by'] as By | readonly By[]));
  protected dated(b: By): Cls | null {
    const t = this.columns.value()?.find((c) => c.name === columnOfBy(b))?.type;
    return t === 'date' || t === 'datetime' ? t : null;
  }
  protected by(k: number, column: string, unit?: string): void {
    const c = this.columns.value()?.find((x) => x.name === column)?.type;
    const b: By = c === 'date' || c === 'datetime' ? { column, unit: unit ?? 'month' } : column;
    this.put({ by: this.bys().map((x, i) => (i === k ? b : x)) });
  }
  // numbers: summaries first, because they mean the same everywhere
  protected one(name: string, to: unknown): void {
    this.put({ [name]: to });
  }
  protected measures(name: string): readonly Measure[] {
    return listOf(this.step()[name] as Measure | readonly Measure[]);
  }
  protected readonly numbers = computed<readonly (readonly [string, string])[]>(() => [
    ...this.v().d.summaries().filter((s) => s.text.table === this.v().text().table).map((s) => [`s:${s.number}`, this.v().d.title(s)] as const),
    ['count', 'number of rows'],
    ...(this.columns.value() ?? []).flatMap((c) => DOES.filter((k) => c.type === 'number' || k === 'count_values' || k === 'count_unique' || ((k === 'min' || k === 'max') && c.type.startsWith('date'))).map((k) => [`${k}:${c.name}`, `${doesWord(k)} ${c.name}`] as const)),
  ]);
  protected id(m: Measure): string {
    return 'summary' in m ? `s:${m.summary}` : 'do' in m ? (m.do === 'count' ? 'count' : `${m.do}:${m.column}`) : '';
  }
  protected measure(name: string, k: number, id: string): void {
    const [what, ...rest] = id.split(':');
    const column = rest.join(':');
    const m: Measure = what === 's' ? { summary: Number(column), name: this.v().d.title(this.v().d.object('summary', Number(column))!) } : what === 'count' ? { do: 'count', name: 'Rows' } : { do: what!, column, name: `${doesWord(what!)} ${column}` };
    this.put({ [name]: this.measures(name).map((x, i) => (i === k ? m : x)) });
  }
  protected formats(f: readonly Format[]): void {
    this.v().put('colours', this.v().steps(), { formats: f });
  }
  protected has(name: string, column: string): boolean {
    return listOf(this.step()[name] as string[]).includes(column);
  }
  protected tick(name: string, column: string, on: boolean): void {
    const l = listOf(this.step()[name] as string[]).filter((x) => x !== column);
    this.put({ [name]: on ? [...l, column] : l });
  }
  protected newName(c: string): string {
    return ((this.step()['names'] ?? {}) as Record<string, string>)[c] ?? '';
  }
  protected rename(c: string, to: string): void {
    const n = { ...((this.step()['names'] ?? {}) as Record<string, string>) };
    if (to.trim() && to.trim() !== c) n[c] = to.trim();
    else delete n[c];
    this.put({ names: n });
  }
  // look up
  protected readonly tables = computed(() => this.v().d.tables().filter((t) => t.name !== this.v().text().table).map((t) => [t.name, t.name] as const));
  protected readonly pairs = computed(() => listOf(this.step()['on'] as readonly (readonly [string, string])[]));
  protected readonly far = computed(() => (this.v().d.table(this.text('table'))?.columns ?? []).map((c) => [c.name, c.name] as const));
  protected lookup(table: string): void {
    const l = this.v().d.links().find((x) => x.text.from[0] === this.v().text().table && x.text.to[0] === table);
    this.put({ table, take: [], on: l ? [[l.text.from[1], l.text.to[1]]] : [] });
  }
  protected pair(k: number, mine: string, theirs: string): void {
    const l = [...this.pairs()];
    l[k] = [mine, theirs];
    this.put({ on: l });
  }
}
interface Sorted {
  readonly column: string;
  readonly desc?: boolean;
  readonly blanks?: 'first' | 'last';
  readonly match_case?: boolean;
}
