import { Component, ElementRef, effect, inject, input, untracked } from '@angular/core';
import { show, whole } from '../data/format';
import { NOTHING, parseCell } from '../data/input';
import { actionOf } from '../state/keys';
import { Prefs } from '../state/prefs';
import { TableTab, Workspace } from '../state/workspace';
import { messageOf } from '../wire/connection';
import { GridView } from './grid-view';

let numbers = 0;

/** The rows of a table tab: joins its rows and signals to the drawing. */
@Component({
  selector: 'v-grid',
  template: '',
  host: { class: 'grid', '[attr.aria-readonly]': 'tab().edits.table() !== null', '[attr.aria-label]': '"Rows of " + tab().name', '[attr.aria-busy]': 'tab().rows.busy()' },
})
export class Grid {
  readonly tab = input.required<TableTab>();
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly work = inject(Workspace);
  private readonly prefs = inject(Prefs);
  private view: GridView | null = null;

  constructor() {
    // another tab: another drawing. The page of a tab keeps its rows, so this costs one picture
    effect((over) => {
      const t = this.tab();
      let editing: string | null = null; // the row that is changed: others may come and go above it
      const view = new GridView(
        this.host,
        {
          cell: (row, column) => {
            const c = t.rows.columns()[column];
            if (!c) return undefined;
            const e = t.edits.at(row, c.name);
            const mark = e?.bad ? ' refused' : e?.mark === 'changed' ? ' edited' : '';
            if (e?.value) {
              // the grid shows only the size of stored bytes, but never a new value of them
              const s = show(e.value.value, e.value.type, c);
              return { text: s.text, look: s.look + mark };
            }
            if (t.edits.isNew(row)) return { text: c.input?.locked ? '' : (c.input?.start ?? (c.input?.need ? '' : 'null')), look: `null${mark}` };
            const v = t.rows.cell(row, column);
            if (v === undefined) return undefined;
            const s = show(v, t.rows.typeAt(row, column), c);
            return mark ? { text: s.text, look: s.look + mark } : s;
          },
          mark: (row) => {
            const mark = t.edits.markOf(row);
            return mark === 'bad' && t.edits.isNew(row) ? 'new bad' : mark;
          },
          begin: (row, column, typed) => {
            const c = t.rows.columns()[column];
            editing = t.edits.keyAt(row);
            if (!c || editing === null) return null;
            const no = t.edits.locked(row, c);
            const e = t.edits.at(row, c.name)?.value;
            const v = e ? e.value : t.edits.isNew(row) ? null : (t.rows.cell(row, column) ?? null);
            if (no && typed) {
              t.edits.note.set(no);
              return null;
            }
            // long texts and those with several lines have their place at the right
            const large = !typed && ((!e && !t.edits.isNew(row) && t.rows.isCut(row, column)) || (typeof v === 'string' && (v.length > 200 || /[\r\n]/.test(v))));
            if (no || large) {
              this.work.valueOpen.set(true);
              return null;
            }
            return v === null ? '' : String(v);
          },
          take: (row, column, text) => {
            const c = t.rows.columns()[column];
            const now = editing === null ? null : t.edits.rowOf(editing, row);
            if (!c || now === null) {
              t.edits.note.set('This row is not there any more. Nothing was changed.');
              return null;
            }
            try {
              t.edits.set(now, column, text === null ? NOTHING : parseCell(text, c));
              return null;
            } catch (e) {
              return messageOf(e);
            }
          },
          undo: () => t.edits.undo(),
          action: (e) => {
            const id = actionOf(this.prefs.keys(), e, 'table') ?? actionOf(this.prefs.keys(), e, 'app');
            return id === 'undo' || id === 'cell' || id === 'save' ? id : null;
          },
          typing: (p) => t.edits.typing.set(p),
          say: (p) => t.edits.note.set(p),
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
      t.edits.look();
      const n = t.rows.total();
      this.view?.setRows(n === null ? 0 : n + t.edits.added().length);
      this.view?.soon();
      // with no rows known yet nothing is drawn, so nothing would ask for the first ones
      if (t.rows.total() === null) untracked(() => t.rows.want(0, 1));
    });
    effect(() => this.view?.setChosen(this.tab().chosen()));
    effect(() => {
      const to = this.tab().jump();
      if (!to || !this.view) return;
      this.view.show(to.row, to.column);
      this.host.focus({ preventScroll: true });
      untracked(() => this.tab().jump.set(null));
    });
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
