import { Component, computed, inject, signal } from '@angular/core';
import { dropColumn, dropRule } from '../data/ddl';
import { plural } from '../data/format';
import { RuleLine, ruleLines } from '../data/schema';
import { Code, How } from '../state/code';
import { Exports } from '../state/exports';
import { Imports } from '../state/imports';
import type { ActionId } from '../state/keys';
import { Prefs } from '../state/prefs';
import { Queries } from '../state/queries';
import { TableTab, Workspace } from '../state/workspace';
import { Connection } from '../wire/connection';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';
import { LATER, Menu, MenuItem } from '../ui/menu';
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
  imports: [Icon, FilterPanel, Menu, SortPanel],
  host: { class: 'run-bar', role: 'toolbar', 'aria-label': 'Commands' },
  template: `
    <button type="button" class="boxed" [title]="'Open (' + prefs.key('open') + ')'" aria-label="Open" (click)="work.area.set('files')"><v-icon name="open" /></button>
    <button type="button" class="boxed" [title]="'Save (' + prefs.key('save') + ')'" aria-label="Save" [disabled]="!canSave()" (click)="save()"><v-icon name="save" /></button>
    <button type="button" class="boxed" [title]="'Save as: ' + later" aria-label="Save as" disabled><v-icon name="save-as" /></button>
    <button type="button" class="boxed" [title]="'Export (' + prefs.key('export') + '), same place and format as last time'" aria-label="Export" [disabled]="!work.files.up(work.files.active())" (click)="exports.again()"><v-icon name="export" /></button>
    <button type="button" class="boxed" [title]="'Export as (' + prefs.key('export-as') + ')'" aria-label="Export as" [disabled]="!work.files.up(work.files.active())" (click)="exports.open()"><v-icon name="export-as" /></button>
    @if (code.tab()) {
      <span class="bar-line"></span>
      <div class="anchor split">
        <button type="button" class="boxed mode" [class.real]="code.real()" [title]="code.real() ? 'Real run: what changes is saved' : 'Test run: nothing is saved'" aria-haspopup="menu" [attr.aria-expanded]="modes()" (click)="modes.set(!modes())">
          @if (code.real()) {
            <span class="mode-word">Real run</span>
          } @else {
            <v-icon name="test-run" /><span class="unseen">Test run</span>
          }
          <v-icon name="fold" />
        </button>
        @if (modes()) {
          <v-menu [items]="modeItems()" (closed)="modes.set(false)" />
        }
      </div>
      <span class="bar-line"></span>
      @for (b of runs; track b.how) {
        <button type="button" class="boxed" [title]="tip(b)" [attr.aria-label]="b.name" [attr.aria-disabled]="code.refusal(b.how) ? true : null" (click)="code.run(b.how)"><v-icon [name]="b.icon" /></button>
      }
      @if (code.runner.going()) {
        <span class="bar-line"></span>
        @for (b of steps; track b.name) {
          <button type="button" class="boxed" [title]="b.name + ' (' + prefs.key(b.key) + ')'" [attr.aria-label]="b.name" [disabled]="!code.runner.paused()" (click)="b.run()"><v-icon [name]="b.icon" /></button>
        }
        <span class="bar-line"></span>
        @if (code.runner.paused()) {
          <button type="button" class="boxed strong" [title]="'Continue (' + prefs.key('go') + ')'" aria-label="Continue" (click)="code.step('go')"><v-icon name="continue" /></button>
        } @else {
          <button type="button" class="boxed" title="Pause" aria-label="Pause" (click)="code.runner.hold()"><v-icon name="pause" /></button>
        }
        <button type="button" class="boxed" [title]="'Stop (' + prefs.key('stop') + ')'" aria-label="Stop" (click)="code.runner.stop()"><v-icon name="stop" /></button>
      }
      @if (code.runner.now()) {
        <button type="button" class="boxed" title="Reset: forget this run" aria-label="Reset" (click)="code.runner.reset()"><v-icon name="reset" /></button>
      }
    } @else if (work.area() === 'work') {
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
      <button type="button" class="boxed" title="Import" aria-label="Import" [disabled]="!work.files.up(work.files.active())" (click)="imports.open(into())"><v-icon name="import" /></button>
      <button type="button" class="boxed" title="Query" aria-label="Query" [disabled]="!work.files.active()" (click)="query()"><v-icon name="query" /></button>
    }
  `,
})
export class RunBar {
  protected readonly work = inject(Workspace);
  protected readonly prefs = inject(Prefs);
  protected readonly link = inject(Connection);
  protected readonly later = LATER;
  protected readonly imports = inject(Imports);
  protected readonly exports = inject(Exports);
  /** What can be added and taken away on the page that is shown. */
  protected readonly build = computed<readonly (Later & { run?: (() => void) | undefined })[]>(() => {
    const t = this.work.tab();
    const no = !t || t.gone() || !!t.edits.table() || !this.work.files.up(t.file);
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
  protected readonly code = inject(Code);
  private readonly queries = inject(Queries);
  protected readonly modes = signal(false);
  protected readonly runs: readonly (Later & { how: How; key: ActionId })[] = [
    { icon: 'run-all', name: 'Run all', how: 'all', key: 'all' },
    { icon: 'run-selected', name: 'Run selected', how: 'selected', key: 'marked' },
    { icon: 'run-next', name: 'Run next', how: 'next', key: 'next' },
    { icon: 'debug', name: 'Debug', how: 'debug', key: 'debug' },
  ];
  protected readonly steps: readonly (Later & { key: ActionId; run: () => void })[] = [
    { icon: 'into', name: 'Into', key: 'into', run: () => this.code.step('into') },
    { icon: 'over', name: 'Over', key: 'over', run: () => this.code.step('over') },
    { icon: 'out', name: 'Out', key: 'out', run: () => this.code.step('out') },
    { icon: 'to-here', name: 'To here', key: 'here', run: () => this.code.toHere() },
  ];
  protected readonly modeItems = computed<readonly MenuItem[]>(() => [
    { label: 'Test run', note: 'not saved', ...(this.code.real() ? {} : { icon: 'check' as const }), run: () => this.code.real.set(false) },
    { label: 'Real run', note: 'saved', ...(this.code.real() ? { icon: 'check' as const } : {}), run: () => this.code.real.set(true) },
  ]);

  protected tip(b: Later & { how: How; key: ActionId }): string {
    const no = this.code.refusal(b.how);
    return `${b.name} (${this.prefs.key(b.key)})${no ? `: ${no}` : ''}`;
  }

  protected readonly canSave = computed(() => (this.work.area() === 'work' ? !!this.code.tab()?.dirty() || !!this.work.tab()?.edits.count() : false));

  protected save(): void {
    const t = this.code.tab();
    if (t) void this.code.save(t);
    else void this.work.tab()?.edits.save();
  }

  /** Below the table that is open, else as a tab of its own. */
  protected query(): void {
    const f = this.work.files.active();
    if (this.work.tab()) this.queries.dock(this.work.tab()!.file);
    else if (f) this.queries.open(f);
  }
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

  /** The table that is open, when rows can go into it. */
  protected into(): string {
    const t = this.work.tab();
    return t && !t.isView && !t.gone() && !t.info()?.read_only ? t.name : '';
  }

  protected toggle(p: 'filter' | 'sort'): void {
    this.work.panel.set(this.work.panel() === p ? null : p);
  }
}
