import { Component, ElementRef, computed, effect, inject, input, signal } from '@angular/core';
import { count, size, whole } from '../data/format';
import { NOTHING, parseCell } from '../data/input';
import { TableTab, Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { VcolError, messageOf } from '../wire/connection';
import { Cell, Param, T, ValueType } from '../wire/messages';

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
        @if (draft() !== null) {
          <textarea #area class="field code" rows="14" aria-label="New value" spellcheck="false" [value]="draft()" (input)="draft.set(area.value); wrong.set(null)" (keydown)="editKey($event)"></textarea>
          @if (wrong(); as w) {
            <p class="bad-text" role="alert">{{ w }}</p>
          }
          <p>Nothing is saved before "Save".</p>
          <button type="button" class="button main" (click)="take()">Take</button>
          <button type="button" class="button" (click)="draft.set(null)">Cancel</button>
        } @else if (g.value === null) {
          <p>null: there is no value</p>
        } @else {
          <pre class="code" tabindex="0">{{ shown() }}</pre>
          @if (text().length > shown().length) {
            <p>{{ rest() }}</p>
          }
          <button type="button" class="button" (click)="copy()">{{ copied() ? 'Copied' : 'Copy' }}</button>
        }
        @if (draft() === null) {
          @if (locked(); as no) {
            <p>{{ no }}</p>
          } @else {
            <button type="button" class="button" (click)="begin()">Change</button>
            @if (g.value !== null) {
              <button type="button" class="button" (click)="none()">Set to null</button>
            }
          }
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
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  protected readonly got = signal<{ value: Cell; type: ValueType } | null>(null);
  protected readonly problem = signal<string | null>(null);
  protected readonly copied = signal(false);
  /** What is being written; null: only looked at. */
  protected readonly draft = signal<string | null>(null);
  protected readonly wrong = signal<string | null>(null);
  private key: string | null = null;
  private from = '';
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

  protected readonly locked = computed(() => {
    const at = this.tab().chosen();
    const c = this.column();
    if (!at || !c) return null;
    this.tab().edits.look();
    const no = this.tab().edits.locked(at.row, c);
    return no ?? (this.text().length > MOST ? 'This value is too long to be changed here.' : null);
  });

  constructor() {
    effect((over) => {
      const t = this.tab();
      const at = t.chosen();
      t.rows.drawn(); // the rows may be new ones
      t.edits.look();
      this.copied.set(false);
      if (!at || t.rows.busy()) return;
      const stop = new AbortController();
      // while somebody runs through the cells with the arrow keys, nothing is loaded
      const timer = setTimeout(() => {
        t.edits.value(at.row, at.column, stop.signal).then(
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
      this.draft.set(null);
    });
  }

  protected begin(): void {
    const at = this.tab().chosen();
    if (!at) return;
    this.key = this.tab().edits.keyAt(at.row);
    this.from = this.text();
    this.wrong.set(null);
    this.draft.set(this.from);
    setTimeout(() => this.host.querySelector('textarea')?.focus());
  }

  protected take(): void {
    const typed = this.draft();
    const c = this.column();
    if (typed === null || !c) return;
    // the field turns the ends of lines of other systems into its own
    const text = this.from.includes('\r\n') ? typed.replace(/\r?\n/g, '\r\n') : typed;
    if (text === this.from && this.got()?.value !== null) {
      this.draft.set(null);
      return;
    }
    try {
      this.put(parseCell(text, c));
    } catch (e) {
      this.wrong.set(messageOf(e));
    }
  }

  protected none(): void {
    const at = this.tab().chosen();
    this.key = at && this.tab().edits.keyAt(at.row);
    this.put(NOTHING);
  }

  private put(value: Param): void {
    const at = this.tab().chosen();
    const row = at && this.key !== null ? this.tab().edits.rowOf(this.key, at.row) : null;
    if (!at || row === null) this.tab().edits.note.set('This row is not there any more. Nothing was changed.');
    else this.tab().edits.set(row, at.column, value);
    this.draft.set(null);
  }

  protected editKey(e: KeyboardEvent): void {
    if (e.key === 'Escape') {
      e.stopPropagation();
      this.draft.set(null);
    } else if (e.key === 'Enter' && (e.ctrlKey || e.metaKey)) {
      e.preventDefault();
      this.take();
    }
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
