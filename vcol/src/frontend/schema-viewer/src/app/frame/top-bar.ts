import { Component, computed, inject, signal, viewChild } from '@angular/core';
import { Prefs, Theme } from '../state/prefs';
import { dropTable } from '../data/ddl';
import { KINDS } from '../data/code';
import { plural } from '../data/format';
import { Code, How } from '../state/code';
import { Exports } from '../state/exports';
import { Imports } from '../state/imports';
import { Queries } from '../state/queries';
import { Servers, savesThere } from '../state/servers';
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
      <button type="button" [title]="bottom().word" [attr.aria-label]="bottom().word" [attr.aria-pressed]="bottom().open" [disabled]="!bottom().turn" (click)="bottom().turn?.()"><v-icon name="pane-bottom" /></button>
      <button type="button" [title]="right().word" [attr.aria-label]="right().word" [attr.aria-pressed]="right().state()" (click)="right().state.set(!right().state())">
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
  private readonly code = inject(Code);
  private readonly queries = inject(Queries);
  private readonly imports = inject(Imports);
  private readonly exports = inject(Exports);
  private readonly servers = inject(Servers);
  protected readonly later = LATER;
  protected readonly shown = signal(false);
  protected readonly row = computed(() => this.shown() || this.prefs.pinMenu());
  protected readonly opened = signal<string | null>(null);
  protected readonly themeWord = computed(() => (this.prefs.dark() ? 'Switch to light' : 'Switch to dark'));
  private readonly search = viewChild.required(Search);
  private before = { side: true, value: false, results: false, details: false };

  /** What the lower part and the right part are depends on what is open. */
  protected readonly bottom = computed<{ word: string; open: boolean; turn?: () => void }>(() => {
    const t = this.work.area() === 'work' ? this.work.now() : null;
    if (t instanceof TableTab) {
      const open = this.queries.docked().length > 0;
      return { word: 'Query', open, turn: () => (open ? this.queries.docked().forEach((q) => this.queries.close(q)) : this.queries.dock(t.file)) };
    }
    if (t && t.kind !== 'query') return { word: 'Results', open: this.work.resultsOpen(), turn: () => this.work.resultsOpen.set(!this.work.resultsOpen()) };
    return { word: 'Results', open: false };
  });
  protected readonly right = computed(() => (this.work.code() && this.work.area() === 'work' ? { word: 'Details', state: this.work.detailsOpen } : { word: 'Value', state: this.work.valueOpen }));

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
    const code = this.code.tab();
    const item = (label: string, on: boolean, run: () => void, more: Partial<MenuItem> = {}): MenuItem => ({ label, ...more, ...(on ? { run } : {}) });
    const newFile = { label: 'New file', run: () => this.work.area.set('new-file') };
    const theme = (label: string, t: Theme): MenuItem => ({
      label,
      ...(this.prefs.theme() === t ? { icon: 'check' as const } : {}),
      run: () => this.prefs.theme.set(t),
    });
    return [
      { name: 'File', items: [newFile, open, item('Save', some || !!code?.dirty(), () => (code ? void this.code.save(code) : void e?.save()), { note: 'Ctrl+S' }), item('Import', !!now, () => this.imports.open()), item('Export', !!now, () => this.exports.open()), { label: 'Jobs', run: () => this.work.area.set('jobs') }, { label: 'Close file', line: true, ...(now ? { run: () => this.work.closeFile(now) } : {}) }] },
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
      { name: 'Run', items: this.runItems() },
      { name: 'Overview', items: [item('Show', !!now, () => this.work.area.set('overview')), item('What is approved', !!now, () => this.work.area.set('approval'))], line: true },
      {
        name: 'Databases',
        items: [
          { label: 'Show', run: () => this.showDatabases() },
          { ...open, line: true },
          newFile,
          { label: 'Add server', run: () => this.work.addServer() },
          item('New table', !!now, () => this.work.area.set('new-table'), { line: true }),
          item('Import', !!now, () => this.imports.open()),
          item('Export', !!now, () => this.exports.open()),
          item('Back up', !!now, () => now && this.exports.backUp(now)),
          ...(now && savesThere(this.servers.of(now.folder)) ? [item(`Back up on ${now.folderName}`, true, () => this.exports.backUp(now, true))] : []),
          item('Run commands', !!now, () => now && this.code.openCommands(now), { line: true }),
          item('History', !!now, () => this.work.area.set('history')),
        ],
      },
      {
        name: 'Programs',
        items: [
          item('Show', !!now, () => this.showPrograms()),
          ...KINDS.map((k, n) => item(`New ${k}`, !!now && !this.work.files.fixed(now) && now.programs()?.approved !== false, () => now && this.code.newProgram(now, k), { line: !n })),
          item('Commands', !!now, () => now && this.code.openCommands(now), { line: true }),
          item('Overview', !!now, () => this.work.area.set('overview')),
        ],
      },
      { name: 'Approval', items: now ? [{ label: now.programs()?.approved === false ? 'Look at the programs and approve' : 'Show what is approved', run: () => this.work.area.set('approval') }] : [] },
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

  private runItems(): MenuItem[] {
    const c = this.code;
    const f = this.work.files.active();
    const run = (label: string, how: How, note: string): MenuItem => ({ label, note, ...(c.refusal(how) ? {} : { run: () => void c.run(how) }) });
    const step = (label: string, note: string, go: () => void, more: Partial<MenuItem> = {}): MenuItem => ({ label, note, ...more, ...(c.runner.paused() ? { run: go } : {}) });
    return [
      run('Run all', 'all', 'Ctrl+Shift+Enter'),
      run('Run selected', 'selected', 'Alt+Enter'),
      run('Run next', 'next', 'Ctrl+Enter'),
      run('Debug', 'debug', 'F9'),
      step('Into', 'F11', () => c.step('into'), { line: true }),
      step('Over', 'F10', () => c.step('over')),
      step('Out', 'Shift+F11', () => c.step('out')),
      step('To here', 'Ctrl+F10', () => c.toHere()),
      step('Continue', 'F8', () => c.step('go'), { line: true }),
      { label: 'Pause', ...(c.runner.now()?.state === 'running' ? { run: () => void c.runner.hold() } : {}) },
      { label: 'Stop', note: 'Shift+F8', ...(c.runner.going() ? { run: () => void c.runner.stop() } : {}) },
      { label: 'Reset', ...(c.runner.now() ? { run: () => void c.runner.reset() } : {}) },
      { label: 'Breakpoint in this line', note: 'Ctrl+F9', line: true, ...(c.tab() ? { run: () => c.toggleBreak() } : {}) },
      { label: 'New query', line: true, ...(f ? { run: () => void this.queries.open(f) } : {}) },
    ];
  }

  private showPrograms(): void {
    this.prefs.side.set(true);
    this.work.side.set('programs');
    this.work.home();
  }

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
    this.work.side.set('databases');
    this.work.home();
  }

  /** Hides all, and the next click brings back those that were open. */
  protected hideAll(): void {
    const now = { side: this.prefs.side(), value: this.work.valueOpen(), results: this.work.resultsOpen(), details: this.work.detailsOpen() };
    if (now.side || now.value || now.results || now.details) {
      this.before = now;
      this.prefs.side.set(false);
      this.work.valueOpen.set(false);
      this.work.resultsOpen.set(false);
      this.work.detailsOpen.set(false);
    } else {
      this.prefs.side.set(this.before.side);
      this.work.valueOpen.set(this.before.value);
      this.work.resultsOpen.set(this.before.results);
      this.work.detailsOpen.set(this.before.details);
    }
  }
}
