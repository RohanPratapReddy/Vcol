import { Component, computed, input, model, output, resource, signal } from '@angular/core';
import { count } from '../../../packages/common/data';
import { Icon } from '../../../packages/common/ui/icon';
import { Pick, Tick } from '../../../packages/common/ui/parts';
import { Column, Cond, Dataset, Step, testWord, testsFor } from '../model';
import { Val, shown, take } from '../values';

type Leaf = Extract<Cond, { readonly column: string }>;
type Many = { readonly how: 'all' | 'any'; readonly of: readonly Cond[] };
export const manyOf = (c: Cond | readonly Cond[] | undefined): Many => {
  if (!c) return { how: 'all', of: [] };
  if (Array.isArray(c)) return { how: 'all', of: c as readonly Cond[] };
  const x = c as Cond;
  return 'all' in x ? { how: 'all', of: x.all } : 'any' in x ? { how: 'any', of: x.any } : { how: 'all', of: [x] };
};
const PERIODS: readonly (readonly [string, string])[] = [['today', 'today'], ['yesterday', 'yesterday'], ['last_days', 'last .. days'], ['this_week', 'this week'], ['last_week', 'last week'], ['this_month', 'this month'], ['last_month', 'last month'], ['this_quarter', 'this quarter'], ['last_quarter', 'last quarter'], ['this_year', 'this year'], ['year_to_date', 'this year until today'], ['last_year', 'last year'], ['next_days', 'next .. days'], ['next_month', 'next month']];

/** One rule: a column, how it is tested, against what. */
@Component({
  selector: 'd-rule',
  imports: [Pick, Tick, Icon],
  host: { class: 'steppart', '[style]': '\'display: block\'' },
  template: `
    @let r = rule();
    <div class="line"><v-pick name="Column" [of]="names()" [value]="r.column" (valueChange)="column($event)" /><button type="button" class="sq end" aria-label="Take the rule out" (click)="gone.emit()"><v-icon name="cross" /></button></div>
    <div class="line gap"><v-pick name="How" [of]="tests()" [value]="r.is" (valueChange)="test($event)" /></div>
    @switch (form()) {
      @case ('list') {
        @if ((values.value()?.values?.length ?? 0) >= 8 || search()) {
          <input #q class="field gap" type="search" placeholder="Find" aria-label="Find a value" [value]="search()" (input)="search.set(q.value)" />
        }
        <div class="gap" [style]="'max-height: 260px; overflow: auto'">
          @for (x of values.value()?.values ?? []; track $index) {
            <div class="line"><v-tick [value]="has(x[0])" (valueChange)="turn(x[0], $event)">{{ say(x[0]) }}</v-tick><span class="mut end">{{ count(x[1]) }}</span></div>
          }
        </div>
        @if (values.value()?.more) {
          <p class="small">There are more values. Type a part of one to find it.</p>
        }
      }
      @case ('two') {
        <div class="line gap"><input #a class="field" [type]="kind()" aria-label="From" [value]="text(r.from)" (change)="put({ from: read(a.value) })" /><span>to</span><input #b class="field" [type]="kind()" aria-label="To" [value]="text(r.to)" (change)="put({ to: read(b.value) })" /></div>
      }
      @case ('count') {
        <div class="line gap"><input #n class="field" type="number" min="1" aria-label="How many" [value]="r.count ?? 10" (input)="put({ count: +n.value || 1 })" /><v-tick [value]="!!r.percent" (valueChange)="put({ percent: $event })">per cent</v-tick></div>
      }
      @case ('period') {
        <div class="line gap"><v-pick name="Time" [of]="periods" [value]="$any(r.value)" (valueChange)="put({ value: $event })" />
          @if (r.value === 'last_days' || r.value === 'next_days') {
            <input #n class="field" type="number" min="1" aria-label="Days" [style]="'width: 80px'" [value]="r.count ?? 7" (input)="put({ count: +n.value || 1 })" />
          }
        </div>
      }
      @case ('one') {
        <input #x class="field gap" [type]="kind()" aria-label="Value" [value]="text(r.value)" (change)="put({ value: read(x.value) })" />
      }
    }
    @if (wrong()) {
      <p class="small amb">{{ wrong() }}</p>
    }
  `,
})
export class RuleForm {
  readonly d = input.required<Dataset>();
  readonly table = input.required<string>();
  readonly steps = input<readonly Step[]>([]);
  readonly columns = input.required<readonly Column[]>();
  readonly rule = model.required<Leaf>();
  readonly gone = output<void>();
  protected readonly count = count;
  protected readonly periods = PERIODS;
  protected readonly search = signal('');
  protected readonly wrong = signal('');
  protected readonly names = computed(() => this.columns().map((c) => [c.name, c.name] as const));
  private readonly cls = computed(() => this.columns().find((c) => c.name === this.rule().column)?.type ?? 'text');
  protected readonly tests = computed(() => testsFor(this.cls()).flatMap(([, l]) => l.map((t) => [t, testWord(t)] as const)));
  protected readonly kind = computed(() => (this.cls() === 'number' ? 'number' : this.cls().startsWith('date') ? 'date' : 'text'));
  protected readonly form = computed(() => {
    const is = this.rule().is;
    if (is === 'in' || is === 'not_in') return 'list';
    if (is.endsWith('between')) return 'two';
    if (is === 'top' || is === 'bottom') return 'count';
    if (is === 'period') return 'period';
    return ['blank', 'not_blank', 'duplicate', 'single', 'true', 'false', 'above_average', 'below_average'].includes(is) ? '' : 'one';
  });
  protected readonly values = resource({
    params: () => (this.form() === 'list' ? { column: this.rule().column, table: this.table(), steps: this.steps(), search: this.search() } : undefined),
    loader: ({ params: p, abortSignal }) => this.d().values(p.table, p.column, p.steps, p.search, 200, abortSignal),
  });
  protected say(v: Val): string {
    return v === null ? '(empty)' : shown(v, this.cls(), this.d().look(this.table(), this.rule().column));
  }
  protected text(v: Val | undefined): string {
    return v === null || v === undefined ? '' : String(v);
  }
  protected put(o: Partial<Leaf>): void {
    this.rule.set({ ...this.rule(), ...o });
  }
  protected read(t: string): Val {
    this.wrong.set('');
    try {
      return take(t, this.cls());
    } catch (e) {
      this.wrong.set(e instanceof Error ? e.message : '');
      return null;
    }
  }
  protected column(name: string): void {
    const cls = this.columns().find((c) => c.name === name)?.type;
    this.search.set('');
    this.rule.set({ column: name, ...first(cls) });
  }
  protected test(is: string): void {
    const { column } = this.rule();
    this.rule.set(is === 'in' || is === 'not_in' ? { column, is, values: this.rule().values ?? [] } : is === 'period' ? { column, is, value: 'this_year' } : is === 'top' || is === 'bottom' ? { column, is, count: 10 } : { column, is, ...(this.rule().value === undefined || this.form() === 'period' ? {} : { value: this.rule().value }) });
  }
  protected has(v: Val): boolean {
    return (this.rule().values ?? []).some((x) => x === v);
  }
  protected turn(v: Val, on: boolean): void {
    const l = (this.rule().values ?? []).filter((x) => x !== v);
    this.put({ values: on ? [...l, v] : l });
  }
}
const first = (cls?: string): { is: string; value?: Val; values?: Val[] } => (cls === 'number' ? { is: 'at_least', value: 0 } : cls === 'date' || cls === 'datetime' ? { is: 'period', value: 'this_year' } : cls === 'logical' ? { is: 'true' } : { is: 'in', values: [] });

/** Rules that hold together: all of them, one of them; and groups of rules inside. */
@Component({
  selector: 'd-rules',
  imports: [RuleForm, Pick],
  template: `
    <div class="line"><span>Rows that fit</span><v-pick name="Rows that fit" [of]="[['all', 'all'], ['any', 'one']]" [value]="many().how" (valueChange)="set(many().of, $any($event))" /><span>of these:</span></div>
    @for (c of many().of; track $index; let k = $index) {
      @if (leaf(c); as l) {
        <d-rule class="gap" [d]="d()" [table]="table()" [steps]="steps()" [columns]="columns()" [rule]="l" (ruleChange)="put(k, $event)" (gone)="drop(k)" />
      } @else {
        <div class="steppart gap"><d-rules [d]="d()" [table]="table()" [steps]="steps()" [columns]="columns()" [where]="c" (whereChange)="put(k, $event)" /><button type="button" class="link" (click)="drop(k)">Take this group out</button></div>
      }
    }
    <div class="line gap"><button type="button" class="link" (click)="add(false)">Add a rule</button><button type="button" class="link" (click)="add(true)">Add a group of rules</button></div>
  `,
})
export class RulesForm {
  readonly d = input.required<Dataset>();
  readonly table = input.required<string>();
  readonly steps = input<readonly Step[]>([]);
  readonly columns = input.required<readonly Column[]>();
  readonly where = model.required<Cond>();
  protected readonly many = computed(() => manyOf(this.where()));
  protected leaf(c: Cond): Leaf | null {
    return 'column' in c ? c : null;
  }
  protected set(of: readonly Cond[], how = this.many().how): void {
    this.where.set(how === 'all' ? { all: of } : { any: of });
  }
  protected put(k: number, c: Cond): void {
    this.set(this.many().of.map((x, i) => (i === k ? c : x)));
  }
  protected drop(k: number): void {
    this.set(this.many().of.filter((_, i) => i !== k));
  }
  protected add(group: boolean): void {
    const c = this.columns().find((x) => !this.many().of.some((r) => 'column' in r && r.column === x.name)) ?? this.columns()[0];
    if (!c) return;
    const r: Cond = { column: c.name, ...first(c.type) };
    this.set([...this.many().of, group ? { any: [r] } : r]);
  }
}
