import { Component, computed, inject } from '@angular/core';
import { dropColumn, dropRule } from '../data/ddl';
import { plural } from '../data/format';
import { RuleLine, ruleLines } from '../data/schema';
import { TableTab, Workspace } from '../state/workspace';
import { Connection } from '../wire/connection';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';
import { LATER } from '../ui/menu';
import { FilterPanel } from '../views/filter-panel';
import { refusal } from '../views/build-forms';
import { SortPanel } from '../views/sort-panel';

interface Later {
  readonly icon: IconName;
  readonly name: string;
}

/** The commands of what is open: symbols only, their names on hover and focus. */
@Component({
  selector: 'v-run-bar',
  imports: [Icon, FilterPanel, SortPanel],
  host: { class: 'run-bar', role: 'toolbar', 'aria-label': 'Commands' },
  template: `
    <button type="button" class="boxed" title="Open (Ctrl+O)" aria-label="Open" (click)="work.area.set('files')"><v-icon name="open" /></button>
    <button type="button" class="boxed" title="Save (Ctrl+S)" aria-label="Save" [disabled]="work.area() !== 'work' || !work.tab()?.edits?.count()" (click)="work.tab()?.edits?.save()"><v-icon name="save" /></button>
    @for (b of file; track b.name) {
      <button type="button" class="boxed" [title]="b.name + ': ' + later" [attr.aria-label]="b.name" disabled><v-icon [name]="b.icon" /></button>
    }
    @if (work.area() === 'work') {
      <span class="bar-line"></span>
      <button type="button" class="boxed" title="Refresh" aria-label="Refresh" [disabled]="!work.files.active()" (click)="work.refresh()"><v-icon name="refresh" /></button>
      @for (b of build(); track b.name) {
        <button type="button" class="boxed" [title]="b.name" [attr.aria-label]="b.name" [disabled]="!b.run" (click)="b.run?.()"><v-icon [name]="b.icon" /></button>
      }
      <span class="bar-line"></span>
      <div class="anchor">
        <button
          type="button"
          class="boxed"
          [title]="filtered() ? 'Filter (on)' : 'Filter'"
          aria-label="Filter"
          aria-haspopup="dialog"
          [attr.aria-expanded]="work.panel() === 'filter'"
          [class.on]="work.panel() === 'filter'"
          [class.used]="filtered()"
          [disabled]="!tab()"
          (click)="toggle('filter')"
        >
          <v-icon name="filter" />
        </button>
        @if (tab(); as t) {
          @if (work.panel() === 'filter') {
            <v-filter-panel [tab]="t" />
          }
        }
      </div>
      <div class="anchor">
        <button
          type="button"
          class="boxed"
          [title]="sorted() ? 'Sort (on)' : 'Sort'"
          aria-label="Sort"
          aria-haspopup="dialog"
          [attr.aria-expanded]="work.panel() === 'sort'"
          [class.on]="work.panel() === 'sort'"
          [class.used]="sorted()"
          [disabled]="!tab()"
          (click)="toggle('sort')"
        >
          <v-icon name="sort" />
        </button>
        @if (tab(); as t) {
          @if (work.panel() === 'sort') {
            <v-sort-panel [tab]="t" />
          }
        }
      </div>
      @for (b of last; track b.name) {
        <button type="button" class="boxed" [title]="b.name + ': ' + later" [attr.aria-label]="b.name" disabled><v-icon [name]="b.icon" /></button>
      }
    }
  `,
})
export class RunBar {
  protected readonly work = inject(Workspace);
  private readonly link = inject(Connection);
  protected readonly later = LATER;
  protected readonly file: readonly Later[] = [
    { icon: 'save-as', name: 'Save as' },
    { icon: 'export', name: 'Export' },
    { icon: 'export-as', name: 'Export as' },
  ];
  /** What can be added and taken away on the page that is shown. */
  protected readonly build = computed<readonly (Later & { run?: (() => void) | undefined })[]>(() => {
    const t = this.work.tab();
    const no = !t || t.gone() || !!t.edits.table() || !this.link.ready();
    const line = t && !no ? t.line() : -1;
    if (t?.page() === 'columns') {
      const c = t.info()?.columns[line]?.name;
      return [
        { icon: 'add-column', name: 'Add column', run: no ? undefined : () => this.work.form.set('add') },
        { icon: 'delete-column', name: 'Delete column', run: c ? () => this.dropColumn(t, c) : undefined },
        { icon: 'edit', name: 'Change column', run: c ? () => this.work.form.set('change') : undefined },
      ];
    }
    if (t?.page() === 'rules') {
      const info = t.info();
      const r = info && ruleLines(info, t.file.contents().get(t.database)?.tables ?? [])[line];
      return [
        { icon: 'add-rule', name: 'Add rule', run: no ? undefined : () => this.work.form.set('add') },
        { icon: 'delete-rule', name: 'Delete rule', run: r?.constraint ? () => this.dropRule(t, r) : undefined },
      ];
    }
    const at = t?.page() === 'rows' && !no ? t.chosen() : null;
    return [
      { icon: 'add-row', name: 'Add row', run: t?.page() === 'rows' && !no ? () => this.work.addRow(t) : undefined },
      { icon: 'delete-row', name: at && t?.edits.markOf(at.row) === 'gone' ? 'Keep row' : 'Delete row', run: at ? () => t?.edits.remove(at.row) : undefined },
    ];
  });
  protected readonly last: readonly Later[] = [
    { icon: 'import', name: 'Import' },
    { icon: 'query', name: 'Query' },
  ];
  protected readonly tab = computed(() => {
    const t = this.work.tab();
    return t && t.page() === 'rows' && !t.gone() ? t : null;
  });
  protected readonly filtered = computed(() => {
    const f = this.work.tab()?.rows.filter();
    return !!f && (f.conditions.length > 0 || !!f.text?.trim());
  });
  protected readonly sorted = computed(() => (this.work.tab()?.rows.sort().length ?? 0) > 0);

  private ask(t: TableTab, title: string, text: string, sql: string): void {
    this.work.asking.set({
      title, text, sql, yes: 'Delete',
      run: async () => {
        try {
          await this.work.build(t, [sql]);
          t.line.set(-1);
          this.work.form.set(null);
          return null;
        } catch (e) {
          return `Nothing was changed. ${refusal(e)}`;
        }
      },
    });
  }

  private dropColumn(t: TableTab, c: string): void {
    const info = t.info();
    if (info) this.ask(t, `Delete the column ${c}?`, `Its values in all ${plural(info.rows, 'row')} go with it. This cannot be undone.`, dropColumn(info, c));
  }

  private dropRule(t: TableTab, r: RuleLine): void {
    const info = t.info();
    if (info && r.constraint) this.ask(t, 'Delete this rule?', `${r.kind}, ${r.columns}: ${r.rule}. From then on every value is taken.`, dropRule(info, r.constraint));
  }

  protected toggle(p: 'filter' | 'sort'): void {
    this.work.panel.set(this.work.panel() === p ? null : p);
  }
}
