import { Component, DestroyRef, ElementRef, afterNextRender, booleanAttribute, computed, inject, input, linkedSignal, model, output, signal, viewChild } from '@angular/core';
import { Icon } from './icon';
import type { IconName } from './icons';

export interface Order {
  readonly by: string;
  readonly up: boolean;
}
export interface Col<T> {
  readonly title: string;
  readonly text: (row: T, k: number) => string;
  /** Pixels; without it the column takes what is left, `grow` parts of it. */
  readonly width?: number;
  readonly grow?: number;
  readonly right?: boolean;
  /** Never narrower than `width`. */
  readonly firm?: boolean;
  /** Left out when there is no room for all: the highest number first. */
  readonly spare?: number;
  readonly look?: string | ((row: T) => string);
  /** Rows can be put in the order of this column. */
  readonly order?: (a: T, b: T) => number;
}

/**
 * A list with columns. Only the rows that can be seen are in the page, so it may have a million. Arrows, Home, End, Shift and Ctrl work as in
 * any list; Enter opens, Space looks into a row.
 */
@Component({
  selector: 'v-list',
  imports: [Icon],
  host: { class: 'list', '[class.whole]': 'whole()' },
  template: `
    @if (!bare()) {
      <div class="list-head" role="row">
        @if (icon()) {
          <span class="sign"></span>
        }
        @for (c of fits(); track $index; let first = $first) {
          <span class="c" role="columnheader" [class.first]="first" [class.right]="c.right" [class.grows]="!c.width" [style.flex]="flex(c)" [attr.aria-sort]="c.order && sort()?.by === c.title ? (sort()!.up ? 'ascending' : 'descending') : null">
            @if (c.order) {
              <button type="button" (click)="turn(c.title)">{{ c.title }}{{ sort()?.by === c.title ? (sort()!.up ? ' ↑' : ' ↓') : '' }}</button>
            } @else {
              {{ c.title }}
            }
          </span>
        }
      </div>
    }
    <div #body class="list-body" role="grid" tabindex="0" [attr.aria-rowcount]="ordered().length" [attr.aria-label]="name()" [attr.aria-activedescendant]="at() < 0 ? null : id + at()" (scroll)="moved()" (keydown)="key($event)" (focus)="at() < 0 && ordered().length && at.set(0)">
      @if (!ordered().length) {
        <div class="list-none">{{ none() }}</div>
      }
      <div [style.height.px]="from() * height()"></div>
      @for (r of seen(); track $index) {
        @let k = from() + $index;
        <div class="list-row" role="row" [id]="id + k" [style.height.px]="height()" [class.at]="k === at() && picks()" [attr.aria-selected]="chosen().has(r)" (click)="click($event, k)" (dblclick)="opened.emit(r)" [attr.draggable]="drags() || null" (dragstart)="drag($event, k)" (contextmenu)="context($event, k)">
          @if (icon(); as f) {
            <span class="sign"><v-icon [name]="f(r)" [class]="iconLook()?.(r) ?? ''" /></span>
          }
          @for (c of fits(); track $index; let first = $first) {
            <span class="c {{ look(c, r) }}" role="gridcell" [class.first]="first" [class.right]="c.right" [class.grows]="!c.width" [style.flex]="flex(c)" [title]="c.text(r, k)">{{ c.text(r, k) }}</span>
          }
        </div>
      }
      <div [style.height.px]="(ordered().length - from() - seen().length) * height()"></div>
    </div>
  `,
})
export class List<T> {
  private static no = 0;
  protected readonly id = `l${++List.no}-`;
  readonly name = input('');
  readonly rows = input.required<readonly T[]>();
  readonly cols = input.required<readonly Col<T>[]>();
  readonly icon = input<((row: T) => IconName) | null>(null);
  readonly iconLook = input<((row: T) => string) | null>(null);
  readonly height = input(38);
  readonly none = input('Nothing here.');
  /** All rows stand in the page, which scrolls as a whole. For short lists. */
  readonly whole = input(false, { transform: booleanAttribute });
  readonly bare = input(false, { transform: booleanAttribute });
  /** Several can be chosen. */
  readonly many = input(false, { transform: booleanAttribute });
  readonly picks = input(true);
  readonly chosen = model<ReadonlySet<T>>(new Set());
  readonly opened = output<T>();
  readonly looked = output<T>();
  readonly menu = output<{ readonly event: MouseEvent; readonly row: T }>();
  /** The chosen rows can be drawn to another place of the window. */
  readonly drags = input(false, { transform: booleanAttribute });
  readonly dragged = output<DragEvent>();
  /** Keys the list does not know. */
  readonly keyed = output<KeyboardEvent>();
  /** The order it begins with, by the title of a column. */
  readonly start = input<Order | null>(null);
  readonly sort = linkedSignal<Order | null>(() => this.start());
  readonly at = linkedSignal({ source: () => this.rows(), computation: () => -1 });
  private anchor = 0;
  private readonly top = signal(0);
  private readonly tall = signal(800);
  private readonly wide = signal(0);
  protected readonly fits = computed(() => {
    const w = this.wide();
    let all = this.cols();
    const need = (): number => all.reduce((n, c) => n + (c.width ?? 170), this.icon() ? 50 : 20);
    while (w && need() > w) {
      const last = Math.max(...all.map((c) => c.spare ?? 0));
      if (!last) break;
      all = all.filter((c) => c.spare !== last);
    }
    return all;
  });
  private readonly body = viewChild.required<ElementRef<HTMLElement>>('body');
  protected readonly ordered = computed(() => {
    const s = this.sort();
    const f = s && this.cols().find((c) => c.title === s.by)?.order;
    return f ? [...this.rows()].sort((a, b) => (s.up ? f(a, b) : f(b, a))) : this.rows();
  });
  protected readonly from = computed(() => (this.whole() ? 0 : Math.max(0, Math.min(Math.floor(this.top() / this.height()) - 5, this.ordered().length - 1))));
  protected readonly seen = computed(() => (this.whole() ? this.ordered() : this.ordered().slice(this.from(), this.from() + Math.ceil(this.tall() / this.height()) + 12)));

  constructor() {
    const see = new ResizeObserver(([e]) => this.wide.set(Math.round(e!.contentRect.width)));
    afterNextRender(() => see.observe(this.body().nativeElement));
    inject(DestroyRef).onDestroy(() => see.disconnect());
  }
  protected flex(c: Col<T>): string {
    return c.width ? `0 ${c.right || c.firm ? 0 : 1} ${c.width}px` : `${c.grow ?? 1} 1 0`;
  }
  protected look(c: Col<T>, r: T): string {
    return typeof c.look === 'function' ? c.look(r) : (c.look ?? '');
  }
  protected moved(): void {
    const b = this.body().nativeElement;
    this.top.set(b.scrollTop);
    this.tall.set(b.clientHeight);
  }
  protected turn(by: string): void {
    const s = this.sort();
    this.sort.set(s?.by !== by ? { by, up: true } : s.up ? { by, up: false } : null);
  }
  private pick(k: number, e: { readonly shiftKey: boolean; readonly ctrlKey: boolean; readonly metaKey: boolean }): void {
    const all = this.ordered();
    const r = all[k];
    if (r === undefined) return;
    this.at.set(k);
    if (!this.picks()) return;
    if (this.many() && e.shiftKey) this.chosen.set(new Set(all.slice(Math.min(k, this.anchor), Math.max(k, this.anchor) + 1)));
    else if (this.many() && (e.ctrlKey || e.metaKey)) {
      const s = new Set(this.chosen());
      if (!s.delete(r)) s.add(r);
      this.chosen.set(s);
      this.anchor = k;
    } else {
      this.chosen.set(new Set([r]));
      this.anchor = k;
    }
  }
  protected click(e: MouseEvent, k: number): void {
    this.pick(k, e);
  }
  protected context(e: MouseEvent, k: number): void {
    const r = this.ordered()[k]!;
    e.preventDefault();
    if (!this.chosen().has(r)) this.pick(k, { shiftKey: false, ctrlKey: false, metaKey: false });
    this.menu.emit({ event: e, row: r });
  }
  protected drag(e: DragEvent, k: number): void {
    if (!this.drags()) return;
    if (!this.chosen().has(this.ordered()[k]!)) this.pick(k, { shiftKey: false, ctrlKey: false, metaKey: false });
    this.dragged.emit(e);
  }
  focus(): void {
    this.body().nativeElement.focus();
  }
  protected key(e: KeyboardEvent): void {
    if (e.altKey) return this.keyed.emit(e); // ways of the window, not of the list
    const n = this.ordered().length;
    const page = Math.max(1, Math.floor(this.tall() / this.height()) - 1);
    const now = this.at();
    const go = { ArrowDown: now + 1, ArrowUp: now - 1, Home: 0, End: n - 1, PageDown: now + page, PageUp: now - page }[e.key];
    const r = this.ordered()[now];
    if (go !== undefined && n) {
      const k = Math.max(0, Math.min(n - 1, go));
      if (e.ctrlKey && !e.shiftKey) this.at.set(k);
      else this.pick(k, { shiftKey: e.shiftKey, ctrlKey: false, metaKey: false });
      this.show(k);
    } else if (e.key === 'Enter' && r !== undefined) this.opened.emit(r);
    else if (e.key === ' ' && r !== undefined) {
      if (e.ctrlKey) this.pick(now, e);
      else this.looked.emit(r);
    } else if (e.key === 'a' && (e.ctrlKey || e.metaKey) && this.many()) this.chosen.set(new Set(this.ordered()));
    else return this.keyed.emit(e);
    e.preventDefault();
    e.stopPropagation();
  }
  show(k: number): void {
    if (this.whole()) return void document.getElementById(this.id + k)?.scrollIntoView({ block: 'nearest' });
    const b = this.body().nativeElement;
    const h = this.height();
    if (k * h < b.scrollTop) b.scrollTop = k * h;
    else if ((k + 1) * h > b.scrollTop + b.clientHeight) b.scrollTop = (k + 1) * h - b.clientHeight;
  }
}
