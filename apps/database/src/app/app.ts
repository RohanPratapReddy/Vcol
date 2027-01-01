import { Component, DestroyRef, computed, effect, inject, signal, viewChild } from '@angular/core';
import { RunBar } from './frame/run-bar';
import { SidePane } from './frame/side-pane';
import { StatusBar } from './frame/status-bar';
import { TabBar } from './frame/tab-bar';
import { TopBar } from './frame/top-bar';
import { plural } from './data/format';
import { Autosave } from './state/autosave';
import { Prefs, SIDE } from './state/prefs';
import { ActionId, actionOf } from './state/keys';
import { Rights } from './state/rights';
import { Area, TableTab, Workspace } from './state/workspace';
import { FilesPage } from './views/files-page';
import { HistoryPage } from './views/history-page';
import { FolderWindow } from './views/folder';
import { ExportPage } from './views/export-page';
import { ImportPage } from './views/import-page';
import { JobsPage } from './views/jobs-page';
import { NewFile } from './views/new-file';
import { OverviewPage } from './views/overview-page';
import { NewTable } from './views/new-table';
import { QuestionWindow } from './views/question';
import { RenameWindow } from './views/rename';
import { PasswordWindow, ServerPage } from './views/server-page';
import { StartPage } from './views/start-page';
import { Panes } from './views/panes';
import { DropPlaces } from './views/drop-places';
import { Everything } from './views/everything';
import { FileDrop } from './views/file-drop';
import { LayoutWindow } from './views/layout-window';
import { NoticesPane } from './views/notices';
import { ApprovalPage } from './views/approval-page';
import { CodePage } from './views/code-page';
import { CallingWindow, RenameProgram } from './views/program-windows';
import { ClusterPage, ClusterWindows } from './views/cluster-page';
import { Looking } from './views/looking';
import { LoginWindow } from './views/login';
import { PersonWindow } from './views/person';
import { SettingsPage } from './views/settings-page';
import { ShortcutsPage } from './views/shortcuts-page';
import { UsersPage } from './views/users-page';
import { LiveList, QueryDock, QueryPage } from './views/query-page';
import { Bottom } from './ui/bottom';
import { Code } from './state/code';
import { Exports } from './state/exports';
import { Imports } from './state/imports';
import { AccountWindow } from './views/account';
import { PeoplePage } from './views/people-page';
import { SignIn } from './views/sign-in';
import { TurnOnWindow } from './views/turn-on';
import { Desk } from './state/desk';
import { Unlock } from './views/unlock';
import { Jobs } from './state/jobs';
import { Last } from './state/last';
import { Moving } from './state/moving';
import { Queries } from './state/queries';
import { Servers } from './state/servers';
import { Connection } from './wire/connection';
import { SERVER } from './wire/messages';

/** Pages that need the whole width. */
const WHOLE: ReadonlySet<Area> = new Set<Area>(['approval', 'overview', 'users', 'settings', 'shortcuts', 'people']);

@Component({
  selector: 'v-app',
  imports: [Unlock, AccountWindow, PeoplePage, SignIn, TurnOnWindow, ApprovalPage, Bottom, CallingWindow, ClusterPage, ClusterWindows, CodePage, LiveList, LoginWindow, Looking, PersonWindow, SettingsPage, ShortcutsPage, UsersPage, QueryDock, QueryPage, RenameProgram, RunBar, SidePane, StatusBar, TabBar, TopBar, ExportPage, FilesPage, FolderWindow, HistoryPage, ImportPage, JobsPage, NewFile, NewTable, OverviewPage, QuestionWindow, RenameWindow, ServerPage, PasswordWindow, StartPage, Panes, DropPlaces, Everything, FileDrop, LayoutWindow, NoticesPane],
  host: { class: 'app', '(document:keydown)': 'key($event)', '(window:beforeunload)': 'leaving($event)' },
  template: `
    @if (desk.locked()) {
      @defer (on immediate) {
        <v-unlock />
      }
    } @else if (link.covered()) {
      @defer (on immediate) {
        <v-sign-in />
      } @error {
        <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
      }
    } @else {
    <v-top-bar (everything)="everything.set(true)" />
    <section class="bare" aria-label="Commands">
      <v-run-bar />
    </section>
    <div class="middle" [class.list-right]="prefs.at() === 'right'">
      @if (moving.now()?.what === 'list') {
        <v-drop-places />
      }
      @if (prefs.side() && !WHOLE.has(work.area())) {
        <v-side-pane [style.width.px]="prefs.width()" />
        <section class="bare" aria-label="Width of the list">
          <div
            class="splitter"
            role="separator"
            aria-orientation="vertical"
            aria-label="Width of the list"
            tabindex="0"
            [attr.aria-valuenow]="prefs.width()"
            [attr.aria-valuemin]="side.least"
            [attr.aria-valuemax]="side.most"
            (pointerdown)="drag($event)"
            (dblclick)="prefs.resize(side.first)"
            (keydown.arrowLeft)="prefs.resize(prefs.width() - 16 * toward())"
            (keydown.arrowRight)="prefs.resize(prefs.width() + 16 * toward())"
          ></div>
        </section>
      }
      <main class="work">
        @if (moving.now()?.what === 'table') {
          <v-drop-places />
        }
        @if (link.state() === 'lost') {
          <div class="notice" role="alert">
            <p><b>No connection to the service.</b> {{ waiting() }}</p>
            <button type="button" class="button" (click)="link.retry()">Try now</button>
          </div>
        }
        @if (cut(); as s) {
          <div class="notice" role="alert">
            <p><b>No connection to {{ s.name }}.</b> {{ cutWords() }}</p>
            @if (s.state === S.LOST) {
              <button type="button" class="button" (click)="servers.connect(s)">Try now</button>
              <button type="button" class="button" (click)="servers.leave(s)">Disconnect</button>
            } @else if (s.state !== S.COMES) {
              <button type="button" class="button" (click)="servers.connect(s)">{{ s.state === S.LOCKED ? 'Password' : 'Connect' }}</button>
            }
          </div>
        }
        @if (work.note(); as n) {
          <div class="notice" role="alert">
            <p>{{ n }}</p>
            <button type="button" class="button" (click)="work.note.set(null)">Close</button>
          </div>
        }
        @if (link.state() === 'refused') {
          <div class="message">
            @if (desk.on) {
              <h1>Vcol could not begin</h1>
              <p>Close it and start it again.</p>
            } @else {
              <h1>This page has no connection</h1>
              <p>The address of the app works once and for 30 seconds, and only in the tab that opened it.</p>
              <p>Start <code>vcol app</code> again: it opens a new page.</p>
            }
          </div>
        } @else if (work.area() === 'files') {
          <v-files-page />
        } @else if (work.area() === 'looking') {
          @defer (on immediate) {
            <v-looking />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'server') {
          <v-server-page />
        } @else if (work.area() === 'new-file') {
          <v-new-file />
        } @else if (work.area() === 'approval' && work.files.active()) {
          <v-approval />
        } @else if (work.area() === 'overview' && work.files.active()) {
          <v-overview />
        } @else if (work.area() === 'history' && work.files.active(); as f) {
          @defer (on immediate) {
            <v-history-page [file]="f" />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'settings') {
          @defer (on immediate) {
            <v-settings-page />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'people') {
          @defer (on immediate) {
            <v-people-page />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'shortcuts') {
          @defer (on immediate) {
            <v-shortcuts-page />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'users' && work.files.active(); as f) {
          @defer (on immediate) {
            <v-users-page [file]="f" />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'cluster' && work.files.active(); as f) {
          @defer (on immediate) {
            <v-cluster-page [file]="f" />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'jobs') {
          <v-jobs-page />
        } @else if (work.area() === 'import' && work.files.active()) {
          @defer (on immediate) {
            <v-import-page />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'export' && work.files.active()) {
          @defer (on immediate) {
            <v-export-page />
          } @error {
            <div class="message"><p>This page could not be loaded: there is no connection to the service.</p></div>
          }
        } @else if (work.area() === 'new-table' && work.files.active()) {
          <v-new-table />
        } @else {
          @if (work.files.open().length) {
            <h1 class="unseen">{{ heading() }}</h1>
          }
          <v-tab-bar />
          @if (work.tab(); as t) {
            <v-panes [tab]="t" />
            @if (queries.docked().length) {
              <v-bottom name="the query" [first]="360"><v-query-dock /></v-bottom>
            }
          } @else if (work.code(); as t) {
            @if (t.kind === 'query') {
              <div class="query-and-live">
                <v-query-page [tab]="t" />
                @if (queries.liveOnes().length) {
                  <v-live-list />
                }
              </div>
            } @else {
              <v-code-page [tab]="t" />
            }
          } @else if (work.files.open().length) {
            <div class="empty-work">
              <p>Choose a table in the list. {{ filesWord() }} open.</p>
              <button type="button" class="button" (click)="work.area.set('new-table')">New table</button>
              <div class="watermark" aria-hidden="true"></div>
            </div>
          } @else {
            <v-start-page />
          }
        }
      </main>
    </div>
    <v-status-bar />
    <v-question />
    <v-rename />
    <v-rename-program />
    <v-calling />
    <v-folder />
    <v-password />
    <v-login />
    @if (everything() && top(); as bar) {
      <v-everything [titles]="bar.titles()" (closed)="everything.set(false)" />
    }
    @defer (on idle) {
      <v-layout-window />
      <v-file-drop />
      <v-notices />
      <v-person />
      <v-cluster-window />
      <v-turn-on />
      <v-account />
    }
    }
  `,
})
export class App {
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  protected readonly prefs = inject(Prefs);
  protected readonly code = inject(Code);
  protected readonly queries = inject(Queries);
  private readonly jobs = inject(Jobs);
  protected readonly desk = inject(Desk);
  private readonly exports = inject(Exports);
  private readonly rights = inject(Rights);
  protected readonly servers = inject(Servers);
  protected readonly S = SERVER;
  protected readonly WHOLE = WHOLE;
  /** The server of what is shown, when there is no connection to it. */
  protected readonly cut = computed(() => {
    const f = this.work.area() === 'work' ? (this.work.now()?.file ?? this.work.files.active()) : this.work.files.active();
    if (!f?.far || !this.link.ready() || this.work.area() === 'server' || this.work.area() === 'files') return null;
    const s = this.servers.of(f.folder);
    return s && s.state !== SERVER.READY ? s : null;
  });
  protected readonly cutWords = computed(() => {
    const s = this.cut();
    if (!s) return '';
    const t = this.work.tab();
    const n = t?.edits.count() ?? 0;
    const kept = n ? ` Your ${plural(n, 'change')} ${n === 1 ? 'is' : 'are'} kept here.` : '';
    const wait = Math.ceil((s.retryAt - this.now()) / 1000);
    const next = s.state === SERVER.COMES ? 'Connecting.' : s.state !== SERVER.LOST ? s.text : `Trying again${wait > 0 ? ` in ${plural(wait, 'second')}` : ''}, attempt ${s.attempt}.`;
    return `${next}${t ? ' You see the rows as they were.' : ''}${kept}`;
  });
  protected readonly side = SIDE;
  protected readonly top = viewChild(TopBar);
  protected readonly moving = inject(Moving);
  /** The search over everything is open. */
  protected readonly everything = signal(false);
  /** 1: the list is at the left and grows to the right. */
  protected readonly toward = (): number => (this.prefs.at() === 'right' ? -1 : 1);
  private readonly own = inject(Desk).on || matchMedia('(display-mode: standalone), (display-mode: minimal-ui)').matches;
  private readonly now = signal(Date.now());
  /** The page as a heading, for screen readers. */
  protected readonly heading = computed(() => {
    const t = this.work.now();
    return t ? (t instanceof TableTab ? t.name : t.name()) : 'Tables and programs';
  });
  protected readonly filesWord = computed(() => {
    const n = this.work.files.open().length;
    return `${plural(n, 'file')} ${n === 1 ? 'is' : 'are'}`;
  });
  protected readonly waiting = computed(() => {
    const s = Math.ceil((this.link.retryAt() - this.now()) / 1000);
    const next = s > 0 ? `Trying again in ${plural(s, 'second')}, attempt ${this.link.attempt()}.` : `Trying again, attempt ${this.link.attempt()}.`;
    return `${next} What you see may be out of date.${this.desk.on ? '' : ' When vcol app has ended, start it again.'}`;
  });

  constructor() {
    // they know what to do with jobs that began in another page
    inject(Imports);
    inject(Autosave); // it looks after what waits in all tables
    inject(Last);
    // a window of its own is known by its title. A tab keeps the plain one: titles of tabs go into the history of the browser
    effect(() => {
      const f = this.work.files.active();
      const t = this.work.area() === 'work' ? this.work.now() : null;
      document.title = this.own && f ? `${t ? `${this.heading()} - ` : ''}${f.name} - Vcol` : 'Vcol';
    });
    this.desk.start();
    this.desk.why = () => (this.unsafe() ? 'There are changes that are not saved, or jobs that need this window. Closing drops them.' : this.jobs.going().length ? 'A job is still running. Closing stops it, and nothing half done stays behind.' : null);
    this.link.start();
    this.work.showSide = () => this.prefs.side.set(true);
    effect(() => {
      this.link.retryAt();
      this.cut();
      this.now.set(Date.now());
    });
    const clock = setInterval(() => {
      if (this.link.state() === 'lost' || this.cut()) this.now.set(Date.now());
    }, 500);
    inject(DestroyRef).onDestroy(() => clearInterval(clock));
  }

  protected leaving(e: Event): void {
    if (this.link.going) return; // it was asked already
    if (!this.desk.on && this.unsafe()) e.preventDefault(); // the browser asks
  }

  private unsafe(): boolean {
    return this.work.unsaved().length > 0 || this.work.looked().unsaved > 0 || !!this.rights.open() || this.jobs.bound();
  }

  /** What a key of this place does; null: nothing now. */
  private doing(id: ActionId): (() => void) | null {
    const c = this.code;
    const w = this.work;
    const f = w.files.active();
    const go = (area: Area): (() => void) | null => (f ? (): void => w.area.set(area) : null);
    switch (id) {
      case 'all': return () => void c.run('all');
      case 'marked': return () => void c.run('selected');
      case 'next': return () => void c.run('next');
      case 'debug': return () => void c.run('debug');
      case 'break': return () => c.toggleBreak();
      case 'into': return () => c.step('into');
      case 'over': return () => c.step('over');
      case 'out': return () => c.step('out');
      case 'here': return () => c.toHere();
      case 'go': return () => c.step('go');
      case 'stop': return () => void c.runner.stop();
      case 'overview': return go('overview');
      case 'approval': return go('approval');
      case 'users': return go('users');
      case 'cluster': return go('cluster');
      case 'settings': return () => w.area.set('settings');
      case 'programs': return f ? () => this.top()?.showPrograms() : null;
      case 'find': return () => this.top()?.focusSearch();
      case 'list': return () => this.prefs.side.set(!this.prefs.side());
      case 'open': return () => w.pick();
      case 'commands': return () => this.everything.set(!this.everything());
      case 'beside': return () => (w.area.set('work'), w.turnBeside());
      case 'layouts': return () => this.top()?.showLayouts();
      case 'export': return w.files.up(f) ? () => this.exports.again() : null;
      case 'export-as': return w.files.up(f) ? () => this.exports.open() : null;
      case 'save': return () => this.save();
      default: return null; // of the table: the grid does it
    }
  }

  private save(): void {
    if (this.work.area() === 'users') {
      const f = this.work.files.active();
      if (f) void this.rights.save(f);
    }
    if (this.work.area() !== 'work') return;
    const t = this.code.tab();
    if (t) void this.code.save(t);
    else void this.work.tab()?.edits.save();
  }

  protected key(e: KeyboardEvent): void {
    if (e.defaultPrevented || this.link.covered()) return;
    const keys = this.prefs.keys();
    const id = (this.code.tab() ? actionOf(keys, e, 'code') : null) ?? actionOf(keys, e, 'app');
    if (!id) return;
    // also when it does nothing now: the browser shall not do something else
    e.preventDefault();
    this.doing(id)?.();
  }

  protected drag(e: PointerEvent): void {
    if (e.button) return;
    e.preventDefault();
    const bar = e.currentTarget as HTMLElement;
    const way = this.toward();
    const from = e.clientX - way * this.prefs.width();
    bar.setPointerCapture(e.pointerId);
    const move = (m: PointerEvent): void => this.prefs.resize(way * (m.clientX - from));
    const up = (): void => {
      bar.removeEventListener('pointermove', move);
      bar.removeEventListener('lostpointercapture', up);
    };
    bar.addEventListener('pointermove', move);
    bar.addEventListener('lostpointercapture', up);
  }
}
