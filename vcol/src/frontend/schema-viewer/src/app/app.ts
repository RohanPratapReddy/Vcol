import { Component, DestroyRef, computed, effect, inject, signal, viewChild } from '@angular/core';
import { RunBar } from './frame/run-bar';
import { SidePane } from './frame/side-pane';
import { StatusBar } from './frame/status-bar';
import { TabBar } from './frame/tab-bar';
import { TopBar } from './frame/top-bar';
import { plural } from './data/format';
import { Prefs, SIDE } from './state/prefs';
import { Tab, TableTab, Workspace } from './state/workspace';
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
import { TablePage } from './views/table-page';
import { ApprovalPage } from './views/approval-page';
import { CodePage } from './views/code-page';
import { CallingWindow, RenameProgram } from './views/program-windows';
import { LiveList, QueryDock, QueryPage } from './views/query-page';
import { Bottom } from './ui/bottom';
import { Code } from './state/code';
import { Exports } from './state/exports';
import { Imports } from './state/imports';
import { Jobs } from './state/jobs';
import { Queries } from './state/queries';
import { Servers } from './state/servers';
import { Connection } from './wire/connection';
import { SERVER } from './wire/messages';

@Component({
  selector: 'v-app',
  imports: [ApprovalPage, Bottom, CallingWindow, CodePage, LiveList, QueryDock, QueryPage, RenameProgram, RunBar, SidePane, StatusBar, TabBar, TopBar, ExportPage, FilesPage, FolderWindow, HistoryPage, ImportPage, JobsPage, NewFile, NewTable, OverviewPage, QuestionWindow, RenameWindow, ServerPage, PasswordWindow, StartPage, TablePage],
  host: { class: 'app', '(document:keydown)': 'key($event)', '(window:beforeunload)': 'leaving($event)' },
  template: `
    <v-top-bar />
    <v-run-bar />
    <div class="middle">
      @if (prefs.side() && work.area() !== 'approval' && work.area() !== 'overview') {
        <v-side-pane [style.width.px]="prefs.width()" />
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
          (keydown.arrowLeft)="prefs.resize(prefs.width() - 16)"
          (keydown.arrowRight)="prefs.resize(prefs.width() + 16)"
        ></div>
      }
      <main class="work">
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
            <h1>This page has no connection</h1>
            <p>The address of the app works once and for 30 seconds, and only in the tab that opened it.</p>
            <p>Start <code>vcol app</code> again: it opens a new page.</p>
          </div>
        } @else if (work.area() === 'files') {
          <v-files-page />
        } @else if (work.area() === 'server') {
          <v-server-page />
        } @else if (work.area() === 'new-file') {
          <v-new-file />
        } @else if (work.area() === 'approval' && work.files.active()) {
          <v-approval />
        } @else if (work.area() === 'overview' && work.files.active()) {
          <v-overview />
        } @else if (work.area() === 'history' && work.files.active(); as f) {
          <v-history-page [file]="f" />
        } @else if (work.area() === 'jobs') {
          <v-jobs-page />
        } @else if (work.area() === 'import' && work.files.active()) {
          <v-import-page />
        } @else if (work.area() === 'export' && work.files.active()) {
          <v-export-page />
        } @else if (work.area() === 'new-table' && work.files.active()) {
          <v-new-table />
        } @else {
          @if (work.files.open().length) {
            <h1 class="unseen">{{ heading() }}</h1>
          }
          <v-tab-bar />
          @if (work.tab(); as t) {
            <v-table-page [tab]="t" />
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
  `,
})
export class App {
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  protected readonly prefs = inject(Prefs);
  protected readonly code = inject(Code);
  protected readonly queries = inject(Queries);
  private readonly jobs = inject(Jobs);
  protected readonly servers = inject(Servers);
  protected readonly S = SERVER;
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
  private readonly top = viewChild.required(TopBar);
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
    return `${next} What you see may be out of date. When vcol app has ended, start it again.`;
  });

  constructor() {
    // they know what to do with jobs that began in another page
    inject(Imports);
    inject(Exports);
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
    if (this.work.unsaved().length || this.jobs.bound()) e.preventDefault(); // the browser asks
  }

  /** The keys of the programs: true when it was one of them. */
  private runKey(e: KeyboardEvent): boolean {
    const c = this.code;
    if (!c.tab()) return false;
    const ctrl = e.ctrlKey || e.metaKey;
    const name = `${ctrl ? 'Ctrl+' : ''}${e.altKey ? 'Alt+' : ''}${e.shiftKey ? 'Shift+' : ''}${e.key}`;
    switch (name) {
      case 'Ctrl+Shift+Enter': void c.run('all'); return true;
      case 'Alt+Enter': void c.run('selected'); return true;
      case 'Ctrl+Enter': void c.run('next'); return true;
      case 'F9': void c.run('debug'); return true;
      case 'Ctrl+F9': c.toggleBreak(); return true;
      case 'F11': c.step('into'); return true;
      case 'F10': c.step('over'); return true;
      case 'Shift+F11': c.step('out'); return true;
      case 'Ctrl+F10': c.toHere(); return true;
      case 'F8': c.step('go'); return true;
      case 'Shift+F8': void c.runner.stop(); return true;
      default: return false;
    }
  }

  protected key(e: KeyboardEvent): void {
    if (this.runKey(e)) {
      e.preventDefault();
      return;
    }
    if (!(e.ctrlKey || e.metaKey) || e.shiftKey || e.altKey) return;
    switch (e.key.toLowerCase()) {
      case 'k':
        this.top().focusSearch();
        break;
      case 'o':
        this.work.area.set('files');
        break;
      case 's':
        if (this.work.area() === 'work') {
          const t = this.code.tab();
          if (t) void this.code.save(t);
          else void this.work.tab()?.edits.save();
        }
        break;
      case 'b':
        this.prefs.side.set(!this.prefs.side());
        break;
      default:
        return;
    }
    e.preventDefault();
  }

  protected drag(e: PointerEvent): void {
    if (e.button) return;
    e.preventDefault();
    const bar = e.currentTarget as HTMLElement;
    const from = e.clientX - this.prefs.width();
    bar.setPointerCapture(e.pointerId);
    const move = (m: PointerEvent): void => this.prefs.resize(m.clientX - from);
    const up = (): void => {
      bar.removeEventListener('pointermove', move);
      bar.removeEventListener('lostpointercapture', up);
    };
    bar.addEventListener('pointermove', move);
    bar.addEventListener('lostpointercapture', up);
  }
}
