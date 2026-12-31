import { Component, ElementRef, afterNextRender, computed, inject, input, linkedSignal } from '@angular/core';
import type { Kind } from '../data/schema';
import { SortKey, canSort, sortWords } from '../data/sql';
import { TableTab, Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';

/** Only the view is sorted, never the table. */
@Component({
  selector: 'v-sort-panel',
  imports: [Icon],
  host: { class: 'panel sort-panel', role: 'dialog', 'aria-label': 'Sort', '(keydown.escape)': 'leave()' },
  template: `
    <div class="panel-head"><h2>Sort</h2></div>
    @for (s of keys(); track $index; let k = $index) {
      <div class="sort-key" (dragover)="over($event, k)" (drop)="$event.preventDefault()">
        <button
          type="button"
          class="plain small sort-move"
          draggable="true"
          title="Drag, or use the arrow keys"
          [attr.aria-label]="'Move ' + s.column + ', now ' + (k + 1) + ' of ' + keys().length"
          (dragstart)="begin($event, k)"
          (dragend)="dragged = -1"
          (keydown.arrowUp)="move($event, k, k - 1)"
          (keydown.arrowDown)="move($event, k, k + 1)"
        >
          <v-icon name="move" />
        </button>
        <b>{{ k + 1 }}</b>
        <select #column class="field code" aria-label="Column" (change)="set(k, { column: column.value })">
          @for (c of choices(s.column); track c.name) {
            <option [value]="c.name" [selected]="c.name === s.column">{{ c.name }}</option>
          }
        </select>
        <select #order class="field" aria-label="Order" (change)="set(k, { down: order.value === 'down' })">
          <option value="up" [selected]="!s.down">{{ wordsOf(s)[0] }}</option>
          <option value="down" [selected]="s.down">{{ wordsOf(s)[1] }}</option>
        </select>
        <button type="button" class="plain small" title="Remove" aria-label="Remove this column" (click)="remove(k)"><v-icon name="close" /></button>
      </div>
    }
    <div class="panel-more"><button type="button" class="button" [disabled]="!free().length" (click)="add()">Add column</button></div>
    <div class="panel-foot">
      <p>Only this view. The table stays as it is.</p>
      <button type="button" class="button" (click)="work.choose(tab(), tab().rows.filter(), [])">Clear</button>
      <button type="button" class="button main" (click)="work.choose(tab(), tab().rows.filter(), keys())">Apply</button>
    </div>
  `,
})
export class SortPanel {
  readonly tab = input.required<TableTab>();
  protected readonly work = inject(Workspace);
  protected dragged = -1;
  private readonly columns = computed(() => this.tab().rows.columns().filter((c) => canSort(c.kind)));
  protected readonly keys = linkedSignal<readonly SortKey[]>(() => {
    const now = this.tab().rows.sort();
    const first = this.columns()[0];
    return now.length || !first ? now : [{ column: first.name, down: false }];
  });
  protected readonly free = computed(() => {
    const used = new Set(this.keys().map((s) => s.column));
    return this.columns().filter((c) => !used.has(c.name));
  });

  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly before = document.activeElement as HTMLElement | null;

  constructor() {
    afterNextRender(() => this.host.querySelector<HTMLElement>('select')?.focus());
  }

  protected leave(): void {
    this.work.panel.set(null);
    this.before?.focus();
  }

  protected choices(mine: string) {
    return this.columns().filter((c) => c.name === mine || this.free().includes(c));
  }

  protected wordsOf(s: SortKey): readonly [string, string] {
    const kind: Kind = this.columns().find((c) => c.name === s.column)?.kind ?? 'other';
    return sortWords(kind);
  }

  protected set(at: number, more: Partial<SortKey>): void {
    this.keys.update((all) => all.map((s, k) => (k === at ? { ...s, ...more } : s)));
  }

  protected add(): void {
    const c = this.free()[0];
    if (c) this.keys.update((all) => [...all, { column: c.name, down: false }]);
  }

  protected remove(at: number): void {
    this.keys.update((all) => all.filter((_, k) => k !== at));
  }

  protected begin(e: DragEvent, at: number): void {
    this.dragged = at;
    e.dataTransfer?.setData('text/plain', this.keys()[at]?.column ?? '');
  }

  protected over(e: DragEvent, at: number): void {
    if (this.dragged < 0) return;
    e.preventDefault();
    if (at === this.dragged) return;
    this.shift(this.dragged, at);
    this.dragged = at;
  }

  protected move(e: Event, from: number, to: number): void {
    e.preventDefault();
    this.shift(from, to);
    this.host.querySelectorAll<HTMLElement>('.sort-move')[to]?.focus(); // the focus goes along with its column
  }

  private shift(from: number, to: number): void {
    if (to < 0 || to >= this.keys().length) return;
    this.keys.update((all) => {
      const next = [...all];
      next.splice(to, 0, ...next.splice(from, 1));
      return next;
    });
  }
}
