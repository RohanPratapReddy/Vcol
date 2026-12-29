import { Component, ElementRef, effect, inject, input, untracked } from '@angular/core';
import { show, whole } from '../data/format';
import { TableTab, Workspace } from '../state/workspace';
import { GridView } from './grid-view';

let numbers = 0;

/** The rows of a table tab: joins its rows and signals to the drawing. */
@Component({
  selector: 'v-grid',
  template: '',
  host: { class: 'grid', '[attr.aria-label]': '"Rows of " + tab().name', '[attr.aria-busy]': 'tab().rows.busy()' },
})
export class Grid {
  readonly tab = input.required<TableTab>();
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly work = inject(Workspace);
  private view: GridView | null = null;

  constructor() {
    // another tab: another drawing. The page of a tab keeps its rows, so this costs one picture
    effect((over) => {
      const t = this.tab();
      const view = new GridView(
        this.host,
        {
          cell: (row, column) => {
            const v = t.rows.cell(row, column);
            const c = t.rows.columns()[column];
            return v === undefined || !c ? undefined : show(v, t.rows.typeAt(row, column), c);
          },
          seen: (first, n) => {
            t.range.set([first, first + n]);
            t.rows.want(first, n);
          },
          choose: (row, column) => t.chosen.set({ row, column }),
          open: (row, column) => {
            t.chosen.set({ row, column });
            this.work.valueOpen.set(true);
          },
          copy: (row, column) => void this.copy(t, row, column),
        },
        `grid-${++numbers}`,
        untracked(t.range)[0],
      );
      this.view = view;
      over(() => {
        view.end();
        this.view = null;
      });
    });
    effect(() => this.view?.setColumns(this.tab().rows.columns()));
    effect(() => {
      const t = this.tab();
      t.rows.drawn();
      this.view?.setRows(t.rows.total() ?? 0);
      this.view?.soon();
      // with no rows known yet nothing is drawn, so nothing would ask for the first ones
      if (t.rows.total() === null) untracked(() => t.rows.want(0, 1));
    });
    effect(() => this.view?.setChosen(this.tab().chosen()));
    // gray places appear only after a third of a second, so quick answers never flicker
    effect((over) => {
      if (!this.tab().rows.busy()) {
        this.host.classList.remove('slow');
        return;
      }
      const timer = setTimeout(() => this.host.classList.add('slow'), 333);
      over(() => clearTimeout(timer));
    });
    // another choice of rows begins at the top again
    let was: unknown = null;
    effect(() => {
      const now = [this.tab(), this.tab().rows.filter(), this.tab().rows.sort()];
      if (was && now[0] === (was as unknown[])[0]) this.view?.toTop();
      was = now;
    });
  }

  byScreen(n: number): void {
    this.view?.byScreen(n);
  }

  private async copy(t: TableTab, row: number, column: number): Promise<void> {
    try {
      const v = await t.rows.value(row, column, new AbortController().signal);
      await navigator.clipboard.writeText(whole(v.value, v.type));
    } catch {
      this.work.note.set('The value could not be copied.');
    }
  }
}
