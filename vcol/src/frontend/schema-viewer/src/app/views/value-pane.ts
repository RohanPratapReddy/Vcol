import { Component, computed, effect, inject, input, signal } from '@angular/core';
import { count, size, whole } from '../data/format';
import { TableTab, Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { VcolError, messageOf } from '../wire/connection';
import { Cell, T, ValueType } from '../wire/messages';

/** More characters than this make a browser slow; the rest is there when it is copied. */
const MOST = 200_000;
const encoder = new TextEncoder();

/** The right pane: the chosen value in full. Large values are loaded only here, when they are opened. */
@Component({
  selector: 'v-value-pane',
  imports: [Icon],
  host: { class: 'value-pane', role: 'complementary', 'aria-label': 'Value' },
  template: `
    <div class="value-head">
      <h2>{{ title() }}</h2>
      <button type="button" class="plain small" title="Close" aria-label="Close" (click)="work.valueOpen.set(false)"><v-icon name="close" /></button>
    </div>
    <div class="value-body">
      @if (!tab().chosen()) {
        <p>Choose a cell to see its whole value.</p>
      } @else if (problem(); as p) {
        <p class="wrong">{{ p }}</p>
      } @else if (got(); as g) {
        <p>{{ facts() }}</p>
        @if (g.value === null) {
          <p>null: there is no value</p>
        } @else {
          <pre class="code" tabindex="0">{{ shown() }}</pre>
          @if (text().length > shown().length) {
            <p>{{ rest() }}</p>
          }
          <button type="button" class="button" (click)="copy()">{{ copied() ? 'Copied' : 'Copy' }}</button>
        }
      } @else {
        <p>Loading</p>
      }
    </div>
  `,
})
export class ValuePane {
  readonly tab = input.required<TableTab>();
  protected readonly work = inject(Workspace);
  protected readonly got = signal<{ value: Cell; type: ValueType } | null>(null);
  protected readonly problem = signal<string | null>(null);
  protected readonly copied = signal(false);
  private readonly column = computed(() => this.tab().rows.columns()[this.tab().chosen()?.column ?? -1]);
  protected readonly title = computed(() => {
    const at = this.tab().chosen();
    const c = this.column();
    return at && c ? `${c.name}, row ${count(at.row + 1)}` : 'Value';
  });
  protected readonly text = computed(() => {
    const g = this.got();
    return g ? whole(g.value, g.type) : '';
  });
  protected readonly shown = computed(() => this.text().slice(0, MOST));
  protected readonly rest = computed(() => `${count(this.text().length - MOST)} more characters; "Copy" takes them all.`);
  protected readonly facts = computed(() => {
    const g = this.got();
    const type = this.column()?.type ?? '';
    if (!g || g.value === null) return type;
    if (g.value instanceof Uint8Array) return `${type}, ${size(g.value.length)}`;
    if (typeof g.value === 'string' && (g.type === T.TEXT || g.type === T.JSON)) return `${type}, ${count(g.value.length)} characters, ${size(encoder.encode(g.value).length)}`;
    return type;
  });

  constructor() {
    effect((over) => {
      const t = this.tab();
      const at = t.chosen();
      t.rows.drawn(); // the rows may be new ones
      this.copied.set(false);
      if (!at || t.rows.busy()) return;
      const stop = new AbortController();
      // while somebody runs through the cells with the arrow keys, nothing is loaded
      const timer = setTimeout(() => {
        t.rows.value(at.row, at.column, stop.signal).then(
          (v) => {
            this.problem.set(null);
            this.got.set(v);
          },
          (e: unknown) => {
            if (!(e instanceof VcolError && e.quiet)) this.problem.set(messageOf(e));
          },
        );
      }, 80);
      over(() => {
        clearTimeout(timer);
        stop.abort();
      });
    });
    // another cell: the old value must not stand below the new name
    effect(() => {
      this.tab().chosen();
      this.got.set(null);
      this.problem.set(null);
    });
  }

  protected async copy(): Promise<void> {
    try {
      await navigator.clipboard.writeText(this.text());
      this.copied.set(true);
    } catch {
      this.work.note.set('The value could not be copied.');
    }
  }
}
