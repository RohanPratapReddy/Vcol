import { Component, computed, inject, output, signal, viewChild } from '@angular/core';
import { Prefs, SIZES, Theme } from '../state/prefs';
import type { ActionId } from '../state/keys';
import { Cluster } from '../state/cluster';
import { Rights } from '../state/rights';
import { FileSettings } from '../state/file-settings';
import { dropTable } from '../data/ddl';
import { KINDS } from '../data/code';
import { plural } from '../data/format';
import { Code, How } from '../state/code';
import { Exports } from '../state/exports';
import { Imports } from '../state/imports';
import { Layouts } from '../state/layouts';
import { Queries } from '../state/queries';
import { Servers, savesThere } from '../state/servers';
import { TableTab, Workspace } from '../state/workspace';
import { Connection, messageOf } from '../wire/connection';
import { Icon } from '../ui/icon';
import { LATER, Menu, MenuItem } from '../ui/menu';
import { Search } from './search';

export interface Title {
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
      <button type="button" [title]="'List (' + prefs.key('list') + ')'" aria-label="List" [attr.aria-pressed]="prefs.side()" (click)="prefs.side.set(!prefs.side())">
        <v-icon name="pane-left" />
      </button>
      <button type="button" [title]="bottom().word" [attr.aria-label]="bottom().word" [attr.aria-pressed]="bottom().open" [disabled]="!bottom().turn" (click)="bottom().turn?.()"><v-icon name="pane-bottom" /></button>
      <button type="button" [title]="right().word" [attr.aria-label]="right().word" [attr.aria-pressed]="right().state()" (click)="right().state.set(!right().state())">
        <v-icon name="pane-right" />
      </button>
      <span class="bar-line"></span>
      <button type="button" title="Hide all panels" aria-label="Hide all panels" (click)="hideAll()"><v-icon name="pane-none" /></button>
      <span class="anchor">
        <button type="button" class="narrow-toggle" [title]="'Layouts (' + prefs.key('layouts') + ')'" aria-label="Layouts" aria-haspopup="menu" [attr.aria-expanded]="opened() === 'layouts'" (click)="showLayouts()"><v-icon name="fold" /></button>
        @if (opened() === 'layouts') {
          <v-menu class="to-left" [items]="layoutItems()" (closed)="opened.set(null)" />
        }
      </span>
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
  private readonly rights = inject(Rights);
  private readonly cluster = inject(Cluster);
  private readonly settings = inject(FileSettings);
  private readonly layouts = inject(Layouts);
  private readonly link = inject(Connection);
  /** Somebody asks for the search over everything. */
  readonly everything = output<void>();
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
      { label: 'Open', icon: 'open', note: this.prefs.key('open'), line: this.work.files.open().length > 0, run: () => this.work.pick() },
      { label: 'New file', icon: 'plus', run: () => this.work.area.set('new-file') },
      ...(now ? [{ label: 'Close file', run: () => this.work.closeFile(now) }] : []),
    ];
  });

  readonly titles = computed<Title[]>(() => {
    const now = this.work.files.active();
    const k = (id: ActionId): { note: string } => ({ note: this.prefs.key(id) });
    const open = { label: 'Open file', ...k('open'), run: () => this.work.pick() };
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
      { name: 'File', items: [newFile, open, item('Save', some || !!code?.dirty(), () => (code ? void this.code.save(code) : void e?.save()), k('save')), item('Import', !!now, () => this.imports.open()), item('Export', !!now, () => this.exports.open(), k('export-as')), { label: 'Jobs', run: () => this.work.area.set('jobs') }, { label: 'Close file', line: true, ...(now ? { run: () => this.work.closeFile(now) } : {}) }] },
      {
        name: 'Edit',
        items: [
          item('Undo', !!e?.canUndo(), () => e?.undo(), k('undo')),
          item('Discard all changes', some, () => e?.discard()),
          item('Add row', may, () => t && this.work.addRow(t), { line: true }),
          item('Delete row', !!at, () => at && e?.remove(at.row)),
          item('Rename table', may, () => t && this.work.renaming.set(t), { line: true }),
          item('Delete table', may, () => t && this.dropTable(t)),
        ],
      },
      { name: 'Run', items: this.runItems() },
      { name: 'Overview', items: [item('Show', !!now, () => this.work.area.set('overview'), k('overview')), item('What is approved', !!now, () => this.work.area.set('approval'), k('approval'))], line: true },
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
          item('Show', !!now, () => this.showPrograms(), k('programs')),
          ...KINDS.map((k, n) => item(`New ${k}`, !!now && !this.work.files.fixed(now) && now.programs()?.approved !== false, () => now && this.code.newProgram(now, k), { line: !n })),
          item('Commands', !!now, () => now && this.code.openCommands(now), { line: true }),
          item('Overview', !!now, () => this.work.area.set('overview')),
        ],
      },
      { name: 'Approval', items: now ? [{ label: now.programs()?.approved === false ? 'Look at the programs and approve' : 'Show what is approved', run: () => this.work.area.set('approval') }] : [] },
      { name: 'Users', items: this.userItems() },
      { name: 'Cluster', items: this.clusterItems() },
      {
        name: 'Settings',
        items: [
          { label: 'Show', ...k('settings'), run: () => this.work.area.set('settings') },
          { label: 'Shortcuts', run: () => this.work.area.set('shortcuts') },
          ...this.settings.menu(),
          { ...theme('Light', 'light'), line: true },
          theme('Dark', 'dark'),
          theme('Like the system', 'system'),
          { label: 'Larger text', line: true, ...(this.prefs.size() === 'largest' ? {} : { run: () => this.prefs.size.set(SIZES[SIZES.indexOf(this.prefs.size()) + 1]!) }) },
          { label: 'Smaller text', ...(this.prefs.size() === 'small' ? {} : { run: () => this.prefs.size.set(SIZES[SIZES.indexOf(this.prefs.size()) - 1]!) }) },
          { label: 'Pin menu', line: true, ...(this.prefs.pinMenu() ? { icon: 'check' as const } : {}), run: () => this.prefs.pinMenu.set(!this.prefs.pinMenu()) },
          { label: 'Search everything', ...k('commands'), line: true, run: () => this.everything.emit() },
          item('Two tables side by side', this.work.tables().length > 0, () => this.work.turnBeside(), { ...k('beside'), ...(this.work.pair() ? { icon: 'check' as const } : {}) }),
          ...this.layouts.all().map((l): MenuItem => ({ label: `Layout: ${l.name}`, run: () => this.layouts.use(l) })),
          { label: 'Save this layout', run: () => this.layouts.naming.set(true) },
          { label: 'Reset layout', run: () => this.layouts.standard() },
        ],
      },
      { name: 'Help', items: [] },
    ];
  });

  protected readonly layoutItems = computed<MenuItem[]>(() => {
    const now = this.layouts.now();
    const all = this.layouts.all();
    return [
      ...all.map((l): MenuItem => ({ label: l.name, ...(l.name === now ? { icon: 'check' as const } : {}), run: () => this.layouts.use(l) })),
      { label: 'Save this layout', icon: 'save', line: all.length > 0, run: () => this.layouts.naming.set(true) },
      { label: 'Two tables side by side', note: this.prefs.key('beside'), ...(this.work.pair() ? { icon: 'check' as const } : {}), ...(this.work.tables().length ? { run: () => this.work.turnBeside() } : {}) },
      { label: 'List at the right', ...(this.prefs.at() === 'right' ? { icon: 'check' as const } : {}), run: () => this.prefs.at.set(this.prefs.at() === 'right' ? 'left' : 'right') },
      { label: 'Back to standard', line: true, run: () => this.layouts.standard() },
    ];
  });

  showLayouts(): void {
    this.opened.set(this.opened() === 'layouts' ? null : 'layouts');
  }

  private userItems(): MenuItem[] {
    const f = this.work.files.active();
    const r = this.rights;
    if (!f) return this.appItems(false);
    const may = this.work.files.up(f) && !f.locked();
    const item = (label: string, on: boolean, run: () => void, more: Partial<MenuItem> = {}): MenuItem => ({ label, ...more, ...(on ? { run } : {}) });
    const show = (by: 'person' | 'object'): void => (r.by.set(by), this.work.area.set('users'));
    const person = this.work.area() === 'users' && r.by() === 'person' ? (r.of(f)?.persons.find((p) => p.name === r.who() && !p.role) ?? null) : null;
    return [
      item('Show', may, () => this.work.area.set('users'), { note: this.prefs.key('users') }),
      item('By person', may, () => show('person'), r.by() === 'person' ? { icon: 'check' } : {}),
      item('By object', may, () => show('object'), r.by() === 'object' ? { icon: 'check' } : {}),
      item('New user', may && !this.work.files.fixed(f), () => r.window.set({ file: f, what: 'user', person: null }), { line: true }),
      item('New role', may && !this.work.files.fixed(f), () => r.window.set({ file: f, what: 'role', person: null })),
      item(person ? `Password of ${person.name}` : 'Password', !!person, () => person && r.window.set({ file: f, what: 'password', person })),
      item(f.login() ? 'Log out' : 'Log in', this.work.files.up(f) && f.whose()?.mode === 'passwords', () => r.entering.set(f), { line: true }),
      ...this.appItems(true),
    ];
  }

  /** Of the service, when it has users of its own. */
  private appItems(line: boolean): MenuItem[] {
    const me = this.link.me();
    if (!me) return [];
    return [
      { label: `Your account: ${me.name}`, line, run: () => this.link.account.set(true) },
      ...(me.manage ? [{ label: 'Users of this app', run: () => this.work.area.set('people') }] : []),
      { label: 'Sign out of this app', run: () => this.work.signOut() },
    ];
  }

  private clusterItems(): MenuItem[] {
    const f = this.work.files.active();
    if (!f) return [];
    const c = this.cluster;
    const map = c.of(f)?.map;
    const may = this.work.files.up(f) && !f.locked() && !this.work.files.fixed(f) && !c.busy() && !(map?.mode === 'files' && f.far);
    const on = !!map && map.mode !== 'off';
    const item = (label: string, able: boolean, run: () => void, more: Partial<MenuItem> = {}): MenuItem => ({ label, ...more, ...(able ? { run } : {}) });
    const open = (what: 'files' | 'net' | 'add' | 'move' | 'failover'): (() => void) => () => (this.work.area.set('cluster'), c.window.set({ file: f, what, node: null }));
    return [
      item('Show', this.work.files.up(f) && !f.locked(), () => this.work.area.set('cluster'), { note: this.prefs.key('cluster') }),
      item('Turn on over the network', may && !!map && !on, open('net'), { line: true }),
      item('Turn on with several files', may && !!map && !on && !f.far, open('files')),
      item('Add node', may && on, open('add'), { line: true }),
      item('Move slots', may && on && map.nodes.length > 1, open('move')),
      item('Failover', may && on, open('failover')),
    ];
  }

  private runItems(): MenuItem[] {
    const c = this.code;
    const f = this.work.files.active();
    const run = (label: string, how: How, key: ActionId): MenuItem => ({ label, note: this.prefs.key(key), ...(c.refusal(how) ? {} : { run: () => void c.run(how) }) });
    const step = (label: string, key: ActionId, go: () => void, more: Partial<MenuItem> = {}): MenuItem => ({ label, note: this.prefs.key(key), ...more, ...(c.runner.paused() ? { run: go } : {}) });
    return [
      run('Run all', 'all', 'all'),
      run('Run selected', 'selected', 'marked'),
      run('Run next', 'next', 'next'),
      run('Debug', 'debug', 'debug'),
      step('Into', 'into', () => c.step('into'), { line: true }),
      step('Over', 'over', () => c.step('over')),
      step('Out', 'out', () => c.step('out')),
      step('To here', 'here', () => c.toHere()),
      step('Continue', 'go', () => c.step('go'), { line: true }),
      { label: 'Pause', ...(c.runner.now()?.state === 'running' ? { run: () => void c.runner.hold() } : {}) },
      { label: 'Stop', note: this.prefs.key('stop'), ...(c.runner.going() ? { run: () => void c.runner.stop() } : {}) },
      { label: 'Reset', ...(c.runner.now() ? { run: () => void c.runner.reset() } : {}) },
      { label: 'Breakpoint in this line', note: this.prefs.key('break'), line: true, ...(c.tab() ? { run: () => c.toggleBreak() } : {}) },
      { label: 'New query', line: true, ...(f ? { run: () => void this.queries.open(f) } : {}) },
    ];
  }

  showPrograms(): void {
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
