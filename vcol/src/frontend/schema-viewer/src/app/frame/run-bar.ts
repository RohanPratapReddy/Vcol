import { Component, computed, inject } from '@angular/core';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';
import { LATER } from '../ui/menu';
import { FilterPanel } from '../views/filter-panel';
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
    @for (b of file; track b.name) {
      <button type="button" class="boxed" [title]="b.name + ': ' + later" [attr.aria-label]="b.name" disabled><v-icon [name]="b.icon" /></button>
    }
    @if (work.area() === 'work') {
      <span class="bar-line"></span>
      <button type="button" class="boxed" title="Refresh" aria-label="Refresh" [disabled]="!work.files.active()" (click)="work.refresh()"><v-icon name="refresh" /></button>
      @for (b of rows; track b.name) {
        <button type="button" class="boxed" [title]="b.name + ': ' + later" [attr.aria-label]="b.name" disabled><v-icon [name]="b.icon" /></button>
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
  protected readonly later = LATER;
  protected readonly file: readonly Later[] = [
    { icon: 'save', name: 'Save' },
    { icon: 'save-as', name: 'Save as' },
    { icon: 'export', name: 'Export' },
    { icon: 'export-as', name: 'Export as' },
  ];
  protected readonly rows: readonly Later[] = [
    { icon: 'add-row', name: 'Add row' },
    { icon: 'delete-row', name: 'Delete row' },
  ];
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

  protected toggle(p: 'filter' | 'sort'): void {
    this.work.panel.set(this.work.panel() === p ? null : p);
  }
}
