import { Component, computed, inject, input, signal } from '@angular/core';
import { count, plural } from '../data/format';
import { Conflict, Refused, textOf } from '../state/edits';
import { Prefs } from '../state/prefs';
import { TableTab, Workspace } from '../state/workspace';
import { Connection } from '../wire/connection';
import { Dialog } from '../ui/dialog';

/** What does not fit, below the rows. */
@Component({
  selector: 'v-refused',
  host: { class: 'refused-list', role: 'region', 'aria-label': 'Values that do not fit' },
  template: `
    <h2 role="alert">{{ title() }}</h2>
    <ul>
      @for (r of tab().edits.refused(); track $index) {
        <li>
          <b>{{ rowWord(r) }}</b>
          <span class="table-name">{{ r.column }}</span>
          <span class="refused-words">{{ r.words }}@if (r.said) {<small>Vcol says: {{ r.said }}</small>}</span>
          @if (r.edit; as e) {
            <button type="button" class="link" (click)="show(r)">Show</button>
            <button type="button" class="link" (click)="tab().edits.revert(e)">Undo this change</button>
          }
        </li>
      }
    </ul>
    <p>All changes are saved together or not at all. Correct {{ tab().edits.refused().length === 1 ? 'this one' : 'these' }} and save again.</p>
  `,
})
export class RefusedList {
  readonly tab = input.required<TableTab>();
  protected readonly title = computed(() => {
    const n = this.tab().edits.refused().length;
    return `${plural(n, 'value')} ${n === 1 ? 'does' : 'do'} not fit, nothing was saved`;
  });

  private at(r: Refused): number | null {
    return r.edit && this.tab().edits.rowOf(r.edit.id, r.edit.row);
  }

  protected rowWord(r: Refused): string {
    this.tab().rows.drawn();
    const at = this.at(r);
    return at === null ? '' : r.edit?.kind === 'new' ? 'New row' : `Row ${count(at + 1)}`;
  }

  protected show(r: Refused): void {
    const row = this.at(r);
    if (row === null) {
      this.tab().edits.note.set('This row is not among those that are loaded. Take out the filter or the order to find it.');
      return;
    }
    const place = { row, column: Math.max(0, this.tab().rows.columns().findIndex((c) => c.name === r.column)) };
    this.tab().chosen.set(place);
    this.tab().jump.set(place);
  }
}

/** Somebody else was faster. */
@Component({
  selector: 'v-conflict',
  imports: [Dialog],
  template: `
    <v-dialog [title]="title()" (closed)="tab().edits.conflicts.set([])">
      <p>It happened after you had seen the values. Nothing is saved yet.</p>
      <div class="conflicts">
        @for (c of tab().edits.conflicts(); track c.edit.id) {
          @if (tab().edits.conflicts().length > 1) {
            <h3>Row {{ c.edit.row + 1 }}</h3>
          }
          @if (c.gone) {
            <p>The row is not there any more, or cannot be found with its old values. Your change to it is dropped.</p>
          } @else if (c.edit.kind === 'gone') {
            <p>You wanted to delete it. This is what it says now:</p>
            <table>
              <thead><tr><th>Column</th><th>Before</th><th>Now</th></tr></thead>
              <tbody>
                @for (x of c.columns; track x.name) {
                  <tr><td>{{ x.name }}</td><td class="code">{{ text(x.before) }}</td><td class="code">{{ text(x.theirs) }}</td></tr>
                }
              </tbody>
            </table>
            <label class="radio"><input type="radio" [name]="c.edit.id" checked (change)="pick(c, '', true)" />Keep the row</label>
            <label class="radio"><input type="radio" [name]="c.edit.id" (change)="pick(c, '', false)" />Delete it</label>
          } @else {
            <table>
              <thead><tr><th>Column</th><th>Before</th><th>You</th><th>The other</th></tr></thead>
              <tbody>
                @for (x of c.columns; track x.name) {
                  <tr>
                    <td>{{ x.name }}</td>
                    <td class="code">{{ text(x.before) }}</td>
                    <td><label class="choice code"><input type="radio" [name]="c.edit.id + x.name" checked (change)="pick(c, x.name, false)" />{{ text(x.mine) }}</label></td>
                    <td><label class="choice code"><input type="radio" [name]="c.edit.id + x.name" (change)="pick(c, x.name, true)" />{{ text(x.theirs) }}</label></td>
                  </tr>
                }
              </tbody>
            </table>
          }
        }
      </div>
      <p>Only what both have changed is asked here. Other changes of the other person stay in any case.</p>
      @if (others(); as n) {
        <p class="mid">{{ n }} of yours without a conflict {{ n.startsWith('1 ') ? 'is' : 'are' }} saved with it.</p>
      }
      <div class="dialog-foot">
        <button type="button" class="button" (click)="tab().edits.conflicts.set([])">Not now</button>
        <button type="button" class="button" (click)="tab().edits.resolve(never, false)">Take theirs</button>
        <button type="button" class="button main" (click)="tab().edits.resolve(mine, true)">Save my choice</button>
      </div>
    </v-dialog>
  `,
})
export class ConflictWindow {
  readonly tab = input.required<TableTab>();
  protected readonly text = (p: Parameters<typeof textOf>[0]): string => {
    const s = textOf(p);
    return s.length > 60 ? `${s.slice(0, 60)}…` : s;
  };
  private readonly theirs = new Set<string>();
  protected readonly never = (): boolean => false;
  protected readonly mine = (c: Conflict, column: string): boolean =>
    c.edit.kind === 'gone' ? this.theirs.has(`${c.edit.id}\n delete`) : !this.theirs.has(`${c.edit.id}\n${column}`);

  protected readonly title = computed(() => {
    const all = this.tab().edits.conflicts();
    return all.length === 1 ? `Row ${count(all[0]!.edit.row + 1)} was changed by somebody else` : `${plural(all.length, 'row')} were changed by somebody else`;
  });
  protected readonly others = computed(() => {
    const n = this.tab().edits.count() - this.tab().edits.conflicts().length;
    return n > 0 ? plural(n, 'other change') : '';
  });

  protected pick(c: Conflict, column: string, theirs: boolean): void {
    // a row to be deleted stays unless somebody says so again
    const key = column ? `${c.edit.id}\n${column}` : `${c.edit.id}\n delete`;
    if (column ? theirs : !theirs) this.theirs.add(key);
    else this.theirs.delete(key);
  }
}

/** The right end of the line below the rows. */
@Component({
  selector: 'v-save-bar',
  host: { class: 'save-bar' },
  template: `
    @let e = tab().edits;
    @if (e.typing(); as p) {
      <span class="bad-text" role="alert">{{ p }}</span>
    } @else if (e.saving()) {
      <span>Saving</span>
    } @else if (e.count()) {
      <span [class]="e.refused().length ? 'bad-text' : 'warn-text'">{{ words() }}</span>
    } @else if (e.justSaved()) {
      <span role="status">Saved</span>
    }
    @if (e.count()) {
      <button type="button" class="button" [disabled]="e.saving() || !!e.unsure().length" (click)="e.discard()">Discard</button>
      <button type="button" class="button main" [title]="prefs.key('save')" [disabled]="e.saving() || !work.files.up(tab().file)" (click)="e.save()">Save {{ changes() }}</button>
    }
  `,
})
export class SaveBar {
  readonly tab = input.required<TableTab>();
  protected readonly link = inject(Connection);
  protected readonly prefs = inject(Prefs);
  protected readonly work = inject(Workspace);
  protected readonly changes = computed(() => plural(this.tab().edits.count(), 'change'));
  protected readonly words = computed(() => {
    const e = this.tab().edits;
    if (!this.work.files.up(this.tab().file)) return `${this.changes()} ${e.count() === 1 ? 'waits' : 'wait'} for the connection`;
    return e.refused().length ? `${this.changes()} not saved, ${count(e.refused().length)} refused` : e.words();
  });
}
