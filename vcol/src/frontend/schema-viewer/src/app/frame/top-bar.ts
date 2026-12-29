import { Component, computed, inject, signal, viewChild } from '@angular/core';
import { Prefs, Theme } from '../state/prefs';
import { dropTable } from '../data/ddl';
import { plural } from '../data/format';
import { TableTab, Workspace } from '../state/workspace';
import { messageOf } from '../wire/connection';
import { Icon } from '../ui/icon';
import { LATER, Menu, MenuItem } from '../ui/menu';
import { Search } from './search';

interface Title {
  readonly name: string;
  readonly items: readonly MenuItem[];
  readonly line?: boolean;
}

@Component({
  selector: 'v-top-bar',
  imports: [Icon, Menu, Search],
  host: { class: 'top-bar', role: 'banner', '(keydown.escape)': 'shut()', '(document:pointerdown)': 'outside($event)' },
  template: `
    <button type="button" class="plain" title="Menu" aria-label="Menu" [attr.aria-expanded]="row()" [class.on]="row()" (click)="toggleRow()">
      <v-icon name="menu" />
    </button>
    <button type="button" class="plain" title="Home" aria-label="Home" (click)="work.home()"><v-icon name="home" /></button>

    @if (row()) {
      <nav class="menu-row anchor" role="menubar" aria-label="Main menu">
        @for (t of titles(); track t.name) {
          @if (t.line) {
            <span class="bar-line"></span>
          }
          <span class="menu-place">
            <button
              type="button"
              role="menuitem"
              aria-haspopup="menu"
              class="menu-title"
              [attr.aria-expanded]="opened() === t.name"
              [class.on]="opened() === t.name"
              [disabled]="!t.items.length"
              [title]="t.items.length ? '' : later"
              (click)="opened.set(opened() === t.name ? null : t.name)"
              (pointerenter)="opened() && t.items.length && opened.set(t.name)"
            >
              {{ t.name }}
            </button>
            @if (opened() === t.name) {
              <v-menu [items]="t.items" (closed)="shut()" />
            }
          </span>
        }
      </nav>
    } @else {
      <div class="file-choice anchor">
        <button type="button" class="file-name" aria-haspopup="menu" [attr.aria-expanded]="opened() === 'file'" (click)="opened.set(opened() ? null : 'file')">
          <span>{{ work.files.active()?.name ?? 'No file' }}</span>
          <v-icon name="fold" />
        </button>
        @if (opened() === 'file') {
          <v-menu [items]="fileItems()" (closed)="opened.set(null)" />
        }
      </div>
    }

    <v-search />

    <div class="toggles" role="group" aria-label="Panels">
      <button type="button" title="List (Ctrl+B)" aria-label="List" [attr.aria-pressed]="prefs.side()" (click)="prefs.side.set(!prefs.side())">
        <v-icon name="pane-left" />
      </button>
      <button type="button" [title]="'Results: ' + later" aria-label="Results" disabled><v-icon name="pane-bottom" /></button>
      <button type="button" title="Value" aria-label="Value" [attr.aria-pressed]="work.valueOpen()" (click)="work.valueOpen.set(!work.valueOpen())">
        <v-icon name="pane-right" />
      </button>
      <span class="bar-line"></span>
      <button type="button" title="Hide all panels" aria-label="Hide all panels" (click)="hideAll()"><v-icon name="pane-none" /></button>
    </div>
    <button type="button" class="boxed theme" [title]="themeWord()" [attr.aria-label]="themeWord()" (click)="prefs.turn()">
      <v-icon [name]="prefs.dark() ? 'sun' : 'moon'" />
    </button>
  `,
})
export class TopBar {
  protected readonly work = inject(Workspace);
  protected readonly prefs = inject(Prefs);
  protected readonly later = LATER;
  protected readonly shown = signal(false);
  protected readonly row = computed(() => this.shown() || this.prefs.pinMenu());
  protected readonly opened = signal<string | null>(null);
  protected readonly themeWord = computed(() => (this.prefs.dark() ? 'Switch to light' : 'Switch to dark'));
  private readonly search = viewChild.required(Search);
  private before = { side: true, value: false };

  protected readonly fileItems = computed<MenuItem[]>(() => {
    const now = this.work.files.active();
    return [
      ...this.work.files.open().map((f): MenuItem => ({
        label: f.name,
        ...(f === now ? { icon: 'check' as const } : {}),
        run: () => this.work.files.active.set(f),
      })),
      { label: 'Open', icon: 'open', note: 'Ctrl+O', line: this.work.files.open().length > 0, run: () => this.work.area.set('files') },
      { label: 'New file', icon: 'plus', run: () => this.work.area.set('new-file') },
      ...(now ? [{ label: 'Close file', run: () => this.work.closeFile(now) }] : []),
    ];
  });

  protected readonly titles = computed<Title[]>(() => {
    const now = this.work.files.active();
    const open = { label: 'Open file', note: 'Ctrl+O', run: () => this.work.area.set('files') };
    const t = this.work.tab();
    const e = t && this.work.area() === 'work' && !t.gone() ? t.edits : null;
    const may = !!t && !!e && !e.table();
    const at = may && t.page() === 'rows' ? t.chosen() : null;
    const some = !!e?.count();
    const item = (label: string, on: boolean, run: () => void, more: Partial<MenuItem> = {}): MenuItem => ({ label, ...more, ...(on ? { run } : {}) });
    const newFile = { label: 'New file', run: () => this.work.area.set('new-file') };
    const theme = (label: string, t: Theme): MenuItem => ({
      label,
      ...(this.prefs.theme() === t ? { icon: 'check' as const } : {}),
      run: () => this.prefs.theme.set(t),
    });
    return [
      { name: 'File', items: [newFile, open, item('Save', some, () => void e?.save(), { note: 'Ctrl+S' }), { label: 'Import' }, { label: 'Export' }, { label: 'Close file', line: true, ...(now ? { run: () => this.work.closeFile(now) } : {}) }] },
      {
        name: 'Edit',
        items: [
          item('Undo', !!e?.canUndo(), () => e?.undo(), { note: 'Ctrl+Z' }),
          item('Discard all changes', some, () => e?.discard()),
          item('Add row', may, () => t && this.work.addRow(t), { line: true }),
          item('Delete row', !!at, () => at && e?.remove(at.row)),
          item('Rename table', may, () => t && this.work.renaming.set(t), { line: true }),
          item('Delete table', may, () => t && this.dropTable(t)),
        ],
      },
      { name: 'Run', items: [] },
      { name: 'Overview', items: [], line: true },
      {
        name: 'Databases',
        items: [
          { label: 'Show', run: () => this.showDatabases() },
          { ...open, line: true },
          newFile,
          { label: 'Add server' },
          item('New table', !!now, () => this.work.area.set('new-table'), { line: true }),
          { label: 'Import' },
          { label: 'Export' },
          { label: 'Run commands', line: true },
          { label: 'History' },
        ],
      },
      { name: 'Programs', items: [] },
      { name: 'Approval', items: [] },
      { name: 'Users', items: [] },
      { name: 'Cluster', items: [] },
      {
        name: 'Settings',
        items: [
          theme('Light', 'light'),
          theme('Dark', 'dark'),
          theme('Like the system', 'system'),
          { label: 'Pin menu', line: true, ...(this.prefs.pinMenu() ? { icon: 'check' as const } : {}), run: () => this.prefs.pinMenu.set(!this.prefs.pinMenu()) },
          { label: 'Reset layout', run: () => this.prefs.reset() },
        ],
      },
      { name: 'Help', items: [] },
    ];
  });

  private dropTable(t: TableTab): void {
    const sql = dropTable(t.name);
    this.work.asking.set({
      title: `Delete the table ${t.name}?`,
      text: `It goes with ${plural(t.info()?.rows ?? 0, 'row')} and all its rules. This cannot be undone.`,
      sql,
      yes: 'Delete',
      run: async () => {
        try {
          await this.work.build(t, [sql]);
          this.work.drop(t);
          return null;
        } catch (e) {
          return `Nothing was deleted: ${messageOf(e)}`;
        }
      },
    });
  }

  focusSearch(): void {
    this.search().focus();
  }

  protected toggleRow(): void {
    this.opened.set(null);
    if (this.prefs.pinMenu()) this.prefs.pinMenu.set(false);
    else this.shown.set(!this.shown());
  }

  protected shut(): void {
    this.opened.set(null);
    this.shown.set(false);
  }

  protected outside(e: Event): void {
    if (this.shown() && !(e.target as Element).closest('.top-bar')) this.shut();
  }

  private showDatabases(): void {
    this.prefs.side.set(true);
    this.work.home();
  }

  /** Hides all, and the next click brings back those that were open. */
  protected hideAll(): void {
    const now = { side: this.prefs.side(), value: this.work.valueOpen() };
    if (now.side || now.value) {
      this.before = now;
      this.prefs.side.set(false);
      this.work.valueOpen.set(false);
    } else {
      this.prefs.side.set(this.before.side);
      this.work.valueOpen.set(this.before.value);
    }
  }
}
