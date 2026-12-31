import { Component, ElementRef, afterNextRender, computed, inject, input, linkedSignal, output, signal } from '@angular/core';
import { plural } from '../../../packages/common/data';
import { Icon } from '../../../packages/common/ui/icon';
import { MONTHS, Val } from '../values';

export interface Period {
  readonly value?: string;
  readonly count?: number;
  readonly from?: string;
  readonly to?: string;
}
const TIMES: readonly (readonly [string, string])[] = [['today', 'Today'], ['last_days:7', 'Last 7 days'], ['last_days:30', 'Last 30 days'], ['this_month', 'This month'], ['last_month', 'Last month'], ['this_quarter', 'This quarter'], ['this_year', 'This year'], ['last_year', 'Last year'], ['', 'All'], ['from', 'From .. to ..']];
const DAY = 864e5;
const text = (t: number): string => new Date(t).toISOString().slice(0, 10);
const at = (s: string): number => Date.parse(`${s}T00:00Z`);
/** What somebody typed as a day, or ''. */
const dayOf = (s: string): string => {
  const t = /^\d{4}-\d\d-\d\d$/.test(s.trim()) ? at(s.trim()) : NaN;
  return Number.isNaN(t) || text(t) !== s.trim() ? '' : s.trim();
};
const today = (): string => {
  const n = new Date();
  return text(Date.UTC(n.getFullYear(), n.getMonth(), n.getDate()));
};
/** The first and the last day of a period, for showing it: the engine works it out itself. */
export function daysOf(v: Val): readonly [string, string] {
  if (!v || typeof v !== 'object' || Array.isArray(v)) return ['', ''];
  const p = v as Period;
  if (!p.value) return [p.from ?? '', p.to ?? ''];
  const now = today();
  const [y, m] = [Number(now.slice(0, 4)), Number(now.slice(5, 7)) - 1];
  const months = (a: number, n: number): readonly [string, string] => [text(Date.UTC(y, a, 1)), text(Date.UTC(y, a + n, 0))];
  switch (p.value) {
    case 'today': return [now, now];
    case 'last_days': return [text(at(now) - ((p.count ?? 7) - 1) * DAY), now];
    case 'this_month': return months(m, 1);
    case 'last_month': return months(m - 1, 1);
    case 'this_quarter': return months(m - (m % 3), 3);
    case 'this_year': return months(0, 12);
    case 'last_year': return months(-12, 12);
    default: return ['', ''];
  }
}

/** The list of periods with two months beside it. */
@Component({
  selector: 'd-period',
  imports: [Icon],
  host: { class: 'menu at period', role: 'dialog', 'aria-label': 'Choose a period', '[style.right.px]': 'at().right', '[style.top.px]': 'at().top', '(keydown.escape)': '$event.stopPropagation(); closed.emit()', '(document:pointerdown)': 'outside($event)' },
  template: `
    <div class="period-list">
      @for (t of times; track t[0]) {
        <button type="button" [attr.aria-pressed]="t[0] === time()" (click)="take(t[0])">{{ t[1] }}</button>
      }
    </div>
    <div class="period-days">
      <div class="line">
        <input #a class="field mono" [style]="'width: 112px'" aria-label="From" placeholder="from" [value]="ends()[0]" (change)="typed(a, 0)" /><span class="mut">to</span><input #b class="field mono" [style]="'width: 112px'" aria-label="To" placeholder="to" [value]="ends()[1]" (change)="typed(b, 1)" />
        <button type="button" class="sq end" aria-label="A month back" (click)="move(-1)"><v-icon name="page-before" /></button><button type="button" class="sq" aria-label="A month on" (click)="move(1)"><v-icon name="page-after" /></button>
      </div>
      <div class="period-months">
        @for (m of months(); track m.name) {
          <div role="group" [attr.aria-label]="m.name">
            <h3>{{ m.name }}</h3>
            <div class="period-grid">
              @for (d of week; track d) {
                <span class="small">{{ d }}</span>
              }
              @for (d of m.days; track d; let k = $index) {
                <button type="button" [style.grid-column-start]="k ? null : m.first" [class.in]="d >= ends()[0] && d <= ends()[1] && !!ends()[0]" [class.last]="d === ends()[0] || d === ends()[1]" [attr.aria-label]="d" [attr.data-day]="d" (click)="pick(d)" (keydown)="key($event, d)">{{ +d.slice(8) }}</button>
              }
            </div>
          </div>
        }
      </div>
      <p class="small">{{ said() }}</p>
    </div>
  `,
})
export class PeriodWindow {
  readonly value = input.required<Val>();
  readonly at = input.required<{ readonly right: number; readonly top: number }>();
  readonly chosen = output<Period | null>();
  readonly closed = output<void>();
  protected readonly times = TIMES;
  protected readonly week = ['Mo', 'Tu', 'We', 'Th', 'Fr', 'Sa', 'Su'];
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  /** The first day was clicked, the last one not yet. */
  private readonly half = signal(false);
  protected readonly ends = linkedSignal<readonly [string, string]>(() => daysOf(this.value()));
  protected readonly time = computed(() => {
    const p = this.value() as Period | null;
    return !p ? '' : p.value ? `${p.value}${p.count ? `:${p.count}` : ''}` : 'from';
  });
  private readonly month = linkedSignal(() => (daysOf(this.value())[0] || today()).slice(0, 7));
  protected readonly months = computed(() => [0, 1].map((k) => {
    const [y, m] = [Number(this.month().slice(0, 4)), Number(this.month().slice(5)) - 1 + k];
    const first = new Date(Date.UTC(y, m, 1));
    const n = new Date(Date.UTC(y, m + 1, 0)).getUTCDate();
    return { name: `${MONTHS[first.getUTCMonth()]} ${first.getUTCFullYear()}`, first: ((first.getUTCDay() + 6) % 7) + 1, days: Array.from({ length: n }, (_, d) => text(first.getTime() + d * DAY)) };
  }));
  protected readonly said = computed(() => {
    const [a, b] = this.ends();
    if (this.half()) return 'Now the last day.';
    return `${a && b ? `${plural(Math.round((at(b) - at(a)) / DAY) + 1, 'day')}. ` : ''}"Last 30 days" moves on with the date, "From .. to" stays.`;
  });
  constructor() {
    afterNextRender(() => {
      const box = this.host.getBoundingClientRect();
      if (box.bottom > innerHeight - 8) this.host.style.top = `${Math.max(8, innerHeight - box.height - 8)}px`;
      if (box.left < 8) this.host.style.right = '8px';
      this.host.querySelector<HTMLElement>('[aria-pressed=true]')?.focus();
    });
  }
  protected take(t: string): void {
    const [value, n] = t.split(':');
    if (t === 'from') return this.host.querySelector('input')!.focus();
    this.chosen.emit(t ? { value: value!, ...(n ? { count: Number(n) } : {}) } : null);
    this.closed.emit();
  }
  protected pick(d: string): void {
    const [a] = this.ends();
    if (!this.half()) {
      this.half.set(true);
      return this.ends.set([d, d]);
    }
    this.half.set(false);
    this.chosen.emit(d < a ? { from: d, to: a } : { from: a, to: d });
  }
  protected typed(box: HTMLInputElement, k: 0 | 1): void {
    const s = dayOf(box.value);
    if (!s && box.value.trim()) return void (box.value = this.ends()[k]);
    let [from, to] = k ? [this.ends()[0], s] : [s, this.ends()[1]];
    if (from && to && from > to) [from, to] = [to, from];
    this.chosen.emit(from || to ? { ...(from ? { from } : {}), ...(to ? { to } : {}) } : null);
  }
  protected move(n: number): void {
    this.month.update((m) => text(Date.UTC(Number(m.slice(0, 4)), Number(m.slice(5)) - 1 + n, 1)).slice(0, 7));
  }
  protected key(e: KeyboardEvent, d: string): void {
    const n = { ArrowLeft: -1, ArrowRight: 1, ArrowUp: -7, ArrowDown: 7 }[e.key];
    if (!n) return;
    e.preventDefault();
    const to = text(at(d) + n * DAY);
    const there = (): HTMLElement | null => this.host.querySelector(`[data-day="${to}"]`);
    if (!there()) this.move(Math.sign(n));
    setTimeout(() => there()?.focus());
  }
  protected outside(e: Event): void {
    if (!this.host.contains(e.target as Node)) this.closed.emit();
  }
}
