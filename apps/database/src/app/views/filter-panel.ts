import { Component, ElementRef, afterNextRender, computed, effect, inject, input, linkedSignal, signal, untracked } from '@angular/core';
import { count } from '../data/format';
import { Condition, Filter, TEST_WORDS, TestName, WrongValue, needsValue, testsOf, where, whereText } from '../data/sql';
import { TableTab, Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { VcolError, messageOf } from '../wire/connection';

/** Nothing changes in the rows before "Apply"; how many rows would fit is shown while it is written. */
@Component({
  selector: 'v-filter-panel',
  imports: [Icon],
  host: { class: 'panel filter-panel', role: 'dialog', 'aria-label': 'Filter', '(keydown.escape)': 'leave()' },
  template: `
    <div class="panel-head">
      <h2>Filter</h2>
      @if (text() === null) {
        <label class="radio"><input type="radio" name="any" [checked]="!any()" (change)="any.set(false)" />all of these</label>
        <label class="radio"><input type="radio" name="any" [checked]="any()" (change)="any.set(true)" />any of these</label>
      }
    </div>
    @if (text() === null) {
      @for (c of conditions(); track $index; let k = $index) {
        <div class="condition">
          <select class="field code" aria-label="Column" #column (change)="setColumn(k, column.value)">
            @for (x of tab().rows.columns(); track x.name) {
              <option [value]="x.name" [selected]="x.name === c.column">{{ x.name }}</option>
            }
          </select>
          <select class="field" aria-label="Test" #test (change)="set(k, { test: asTest(test.value) })">
            @for (t of tests(c); track t) {
              <option [value]="t" [selected]="t === c.test">{{ words[t] }}</option>
            }
          </select>
          @if (takesValue(c.test)) {
            <input #value class="field code" aria-label="Value" [value]="c.value" (input)="set(k, { value: value.value })" (keydown.enter)="apply()" />
          } @else {
            <span></span>
          }
          <button type="button" class="plain small" title="Remove" aria-label="Remove this condition" (click)="remove(k)"><v-icon name="close" /></button>
        </div>
      }
      <div class="panel-more">
        <button type="button" class="button" (click)="add()">Add condition</button>
        <button type="button" class="button" (click)="write()">Write as text</button>
      </div>
    } @else {
      <textarea
        #written
        class="field code"
        rows="4"
        spellcheck="false"
        aria-label="Condition"
        placeholder="amount > 2 AND state = 'open'"
        [value]="text()"
        (input)="text.set(written.value)"
        (keydown.control.enter)="apply()"
      ></textarea>
      <div class="panel-more"><button type="button" class="button" (click)="text.set(null)">Use the list</button></div>
    }
    <div class="panel-foot">
      <p [class.wrong]="wrong()" role="status">{{ wrong() ?? said() }}</p>
      <button type="button" class="button" (click)="clear()">Clear</button>
      <button type="button" class="button main" [disabled]="!!wrong()" (click)="apply()">Apply</button>
    </div>
  `,
})
export class FilterPanel {
  readonly tab = input.required<TableTab>();
  protected readonly work = inject(Workspace);
  protected readonly words = TEST_WORDS;
  protected readonly takesValue = needsValue;
  protected readonly any = linkedSignal(() => this.tab().rows.filter().any);
  protected readonly text = linkedSignal(() => this.tab().rows.filter().text);
  protected readonly conditions = linkedSignal<readonly Condition[]>(() => {
    const c = this.tab().rows.filter().conditions;
    return c.length ? c : this.fresh();
  });
  /** What the service said about it; what the page itself sees is in `broken`. */
  private readonly refused = signal<string | null>(null);
  protected readonly said = signal('');

  private readonly draft = computed<Filter>(() => ({
    any: this.any(),
    text: this.text(),
    // a line that nobody has filled in yet is no condition
    conditions: this.conditions().filter((c) => !needsValue(c.test) || c.value !== ''),
  }));
  private readonly broken = computed(() => {
    try {
      where(this.draft(), this.tab().rows.columns());
      return null;
    } catch (e) {
      return e instanceof WrongValue ? e.message : messageOf(e);
    }
  });
  protected readonly wrong = computed(() => this.broken() ?? this.refused());

  private readonly before = document.activeElement as HTMLElement | null;

  constructor() {
    const host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
    afterNextRender(() => host.querySelector<HTMLElement>('select, textarea')?.focus());
    effect((over) => {
      const draft = this.draft();
      const rows = this.tab().rows;
      this.refused.set(null);
      this.said.set('');
      if (this.broken()) return;
      const stop = new AbortController();
      const timer = setTimeout(() => void untracked(() => this.count(draft, rows, stop.signal)), 250);
      over(() => {
        clearTimeout(timer);
        stop.abort();
      });
    });
  }

  private async count(draft: Filter, rows: TableTab['rows'], stop: AbortSignal): Promise<void> {
    try {
      const n = await rows.fits(draft, stop);
      if (stop.aborted) return;
      const all = this.tab().info()?.rows;
      this.said.set(all === undefined ? `${count(n)} rows fit` : `${count(n)} of ${count(all)} rows fit`);
    } catch (e) {
      if (!stop.aborted && !(e instanceof VcolError && e.quiet)) this.refused.set(messageOf(e));
    }
  }

  protected leave(): void {
    this.work.panel.set(null);
    this.before?.focus();
  }

  private fresh(): Condition[] {
    const c = this.tab().rows.columns()[0];
    return c ? [{ column: c.name, test: testsOf(c.kind)[0]!, value: '' }] : [];
  }

  private kind(name: string) {
    return this.tab().rows.columns().find((c) => c.name === name)?.kind ?? 'other';
  }

  protected tests(c: Condition): readonly TestName[] {
    return testsOf(this.kind(c.column));
  }

  protected asTest(s: string): TestName {
    return s as TestName; // the list holds nothing else
  }

  protected set(at: number, more: Partial<Condition>): void {
    this.conditions.update((all) => all.map((c, k) => (k === at ? { ...c, ...more } : c)));
  }

  protected setColumn(at: number, column: string): void {
    const tests = testsOf(this.kind(column));
    const now = this.conditions()[at]?.test;
    this.set(at, { column, test: now && tests.includes(now) ? now : tests[0]! });
  }

  protected add(): void {
    this.conditions.update((all) => [...all, ...this.fresh()]);
  }

  protected remove(at: number): void {
    this.conditions.update((all) => all.filter((_, k) => k !== at));
  }

  protected write(): void {
    let text = '';
    if (!this.broken()) text = whereText(this.draft(), this.tab().rows.columns());
    this.text.set(text);
  }

  protected clear(): void {
    this.work.choose(this.tab(), { any: false, conditions: [], text: null }, this.tab().rows.sort());
  }

  protected apply(): void {
    if (!this.wrong()) this.work.choose(this.tab(), this.draft(), this.tab().rows.sort());
  }
}
