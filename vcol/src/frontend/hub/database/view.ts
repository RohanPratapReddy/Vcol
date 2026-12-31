import { Component, computed, inject, input } from '@angular/core';
import { count, moment, plural, size } from '../../common/data';
import { Shell } from '../../common/frame/shell';
import { Icon } from '../../common/ui/icon';
import { Kv, Rows } from '../../common/ui/parts';
import { nameOf } from '../../common/wire/link';
import type { RowOf } from '../../common/ui/parts';
import { cellText } from './cell';
import { ApprovalPage } from '../../schema-viewer/src/app/views/approval-page';
import { ClusterPage } from '../../schema-viewer/src/app/views/cluster-page';
import { CodePage } from '../../schema-viewer/src/app/views/code-page';
import { ExportPage } from '../../schema-viewer/src/app/views/export-page';
import { FilesPage } from '../../schema-viewer/src/app/views/files-page';
import { HistoryPage } from '../../schema-viewer/src/app/views/history-page';
import { ImportPage } from '../../schema-viewer/src/app/views/import-page';
import { NewFile } from '../../schema-viewer/src/app/views/new-file';
import { NewTable } from '../../schema-viewer/src/app/views/new-table';
import { OverviewPage } from '../../schema-viewer/src/app/views/overview-page';
import { Panes } from '../../schema-viewer/src/app/views/panes';
import { PeoplePage } from '../../schema-viewer/src/app/views/people-page';
import { LiveList, QueryDock, QueryPage } from '../../schema-viewer/src/app/views/query-page';
import { ServerPage } from '../../schema-viewer/src/app/views/server-page';
import { SettingsPage } from '../../schema-viewer/src/app/views/settings-page';
import { ShortcutsPage } from '../../schema-viewer/src/app/views/shortcuts-page';
import { UsersPage } from '../../schema-viewer/src/app/views/users-page';
import { Bottom } from '../../schema-viewer/src/app/ui/bottom';
import { RunBar } from '../../schema-viewer/src/app/frame/run-bar';
import { Queries } from '../../schema-viewer/src/app/state/queries';
import { Area, Tab, TableTab, Workspace } from '../../schema-viewer/src/app/state/workspace';
import { CodeTab } from '../../schema-viewer/src/app/state/code-tab';
import { FolderWindow } from '../../schema-viewer/src/app/views/folder';
import { LoginWindow } from '../../schema-viewer/src/app/views/login';
import { PersonWindow } from '../../schema-viewer/src/app/views/person';
import { CallingWindow, RenameProgram } from '../../schema-viewer/src/app/views/program-windows';
import { QuestionWindow } from '../../schema-viewer/src/app/views/question';
import { RenameWindow } from '../../schema-viewer/src/app/views/rename';
import { PasswordWindow } from '../../schema-viewer/src/app/views/server-page';
import { ClusterWindows } from '../../schema-viewer/src/app/views/cluster-page';
import { TurnOnWindow } from '../../schema-viewer/src/app/views/turn-on';
import { AccountWindow } from '../../schema-viewer/src/app/views/account';
import { LayoutWindow } from '../../schema-viewer/src/app/views/layout-window';
import type { DatabaseUse } from './use';

@Component({
  selector: 'h-db-bar',
  imports: [RunBar],
  host: { class: 'db' },
  template: `<v-run-bar />`,
})
export class Bar {}

/** The windows of the database app: they stand over whatever is shown. */
@Component({
  selector: 'h-db-windows',
  imports: [AccountWindow, CallingWindow, ClusterWindows, FolderWindow, LayoutWindow, LoginWindow, PasswordWindow, PersonWindow, QuestionWindow, RenameProgram, RenameWindow, TurnOnWindow],
  host: { class: 'db' },
  template: `<v-question /><v-rename /><v-rename-program /><v-calling /><v-folder /><v-password /><v-login /><v-layout-window /><v-person /><v-cluster-window /><v-turn-on /><v-account />`,
})
export class DatabaseWindows {}

/** One page of the database app. Only the one that is looked at is drawn: the app has one place for what is shown. */
@Component({
  selector: 'h-db-page',
  imports: [Icon, Rows, ApprovalPage, Bottom, ClusterPage, CodePage, ExportPage, FilesPage, HistoryPage, ImportPage, LiveList, NewFile, NewTable, OverviewPage, Panes, PeoplePage, QueryDock, QueryPage, ServerPage, SettingsPage, ShortcutsPage, UsersPage],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @if (shown() && nothing()) {
      <div class="center">
        <span class="ring"><v-icon name="db" /></span>
        <h1>No database is open</h1>
        <p>Tables, queries and programs in one file. You can look at everything before you change something.</p>
        <div class="line"><button type="button" class="btn main" (click)="u().choose()">Open a database</button><button type="button" class="btn" (click)="work.area.set('new-file')">New database</button></div>
        @if (known().length) {
          <div class="wide"><h2 [style]="'margin-bottom: 8px'">Last changed</h2><v-rows [of]="known()" [key]="170" /></div>
        }
      </div>
    } @else if (shown()) {
      @let f = work.files.active();
      <div class="db" [style]="'display: flex; flex: 1; min-height: 0'"><div class="work">
        @if (work.note(); as n) {
          <div class="notice" role="alert"><p>{{ n }}</p><button type="button" class="button" (click)="work.note.set(null)">Close</button></div>
        }
        @if (table(); as t) {
          <v-panes [tab]="t" />
          @if (queries.docked().length) {
            <v-bottom name="the query" [first]="360"><v-query-dock /></v-bottom>
          }
        } @else if (code(); as t) {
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
        } @else {
          @switch (area()) {
            @case ('files') { <v-files-page /> }
            @case ('server') { <v-server-page /> }
            @case ('new-file') { <v-new-file /> }
            @case ('settings') { <v-settings-page /> }
            @case ('shortcuts') { <v-shortcuts-page /> }
            @case ('people') { <v-people-page /> }
            @default {
              @if (f) {
                @switch (area()) {
                  @case ('approval') { <v-approval /> }
                  @case ('overview') { <v-overview /> }
                  @case ('history') { <v-history-page [file]="f" /> }
                  @case ('users') { <v-users-page [file]="f" /> }
                  @case ('cluster') { <v-cluster-page [file]="f" /> }
                  @case ('import') { <v-import-page /> }
                  @case ('export') { <v-export-page /> }
                  @case ('new-table') { <v-new-table /> }
                  @default {
                    <div class="empty-work"><p>Choose a table in the list.</p><button type="button" class="button" (click)="work.area.set('new-table')">New table</button></div>
                  }
                }
              }
            }
          }
        }
      </div></div>
      @if (table(); as t) {
        <div class="foot"><span class="said">table in {{ t.file.name }}</span><button type="button" class="btn" (click)="query(t)">Query ..</button><button type="button" class="btn main" (click)="u().joint.home.goOn($event)">Go on with it in ..</button></div>
      } @else if (code()?.kind === 'query') {
        <div class="foot"><span class="said">The answer can go on in the other uses</span><button type="button" class="btn" [disabled]="!code()!.text().trim()" (click)="keep(code()!)">Save the query ..</button><button type="button" class="btn main" [disabled]="!code()!.text().trim()" (click)="u().joint.home.answer(code()!.file, code()!.database(), code()!.text())">Keep the answer as a dataset ..</button></div>
      }
    }
  `,
})
export class DatabasePage {
  private readonly shell = inject(Shell);
  readonly u = input.required<DatabaseUse>();
  readonly tab = input<Tab | null>(null);
  readonly area = input<Area>('work');
  protected readonly work = inject(Workspace);
  protected readonly queries = inject(Queries);
  protected readonly shown = computed(() => {
    const p = this.shell.now();
    return !!p && p.use === this.u() && (this.tab() ? p.inputs['tab'] === this.tab() : !p.inputs['tab'] && p.inputs['area'] === this.area());
  });
  protected readonly nothing = computed(() => !this.tab() && this.area() === 'work' && !this.work.files.active());
  protected readonly known = computed<readonly RowOf[]>(() => this.u().joint.hub.files().filter((f) => f.what === 'database').sort((a, b) => b.mtime - a.mtime).slice(0, 6).map((f) => ({ icon: 'db', name: nameOf(f.path), value: moment(f.mtime), note: size(f.size), go: true, run: () => void this.u().joint.open(f) })));
  protected readonly table = computed(() => {
    const t = this.tab();
    return t instanceof TableTab ? t : null;
  });
  protected readonly code = computed(() => {
    const t = this.tab();
    return t instanceof CodeTab ? t : null;
  });
  protected query(t: TableTab): void {
    this.queries.open(t.file, `select * from ${/^[a-z_][a-z0-9_]*$/.test(t.name) ? t.name : `"${t.name.replace(/"/g, '""')}"`} limit 100`);
  }
  protected keep(t: CodeTab): void {
    this.u().code.newProgram(t.file, 'script', t.text());
  }
}

/** The row that is chosen, and what it points to. */
@Component({
  selector: 'h-db-row',
  imports: [Kv],
  template: `
    @if (values().length) {
      <section class="part"><v-kv [of]="values()" /></section>
    } @else {
      <section class="part"><p class="mut">Choose a row to see it here.</p></section>
    }
    @if (points().length) {
      <section class="part"><h3>Points to</h3>
        @for (p of points(); track $index) {
          <button type="button" class="link" (click)="p.run()">{{ p.word }}</button>
        }
      </section>
    }
  `,
})
export class RowSide {
  readonly u = input.required<DatabaseUse>();
  readonly t = input.required<TableTab>();
  protected readonly values = computed<readonly (readonly [string, string])[]>(() => {
    const t = this.t();
    const at = t.chosen();
    if (!at) return [];
    t.rows.drawn();
    t.edits.look();
    return t.rows.columns().slice(0, 40).map((c, k) => {
      const e = t.edits.at(at.row, c.name);
      return [c.name, cellText(e ? (e.value?.value ?? null) : t.rows.cell(at.row, k), t.rows.typeAt(at.row, k))] as const;
    });
  });
  protected readonly points = computed(() => {
    const t = this.t();
    const at = t.chosen();
    const info = t.info();
    const tables = t.file.contents().get(t.database)?.tables ?? [];
    if (!at || !info) return [];
    t.rows.drawn();
    const value = (name: string): string => {
      const k = t.rows.columns().findIndex((c) => c.name === name);
      return k < 0 ? '' : cellText(t.rows.cell(at.row, k), t.rows.typeAt(at.row, k));
    };
    const out = (info.rules?.foreign ?? []).flatMap((f) => {
      const to = tables.find((x) => (typeof f.table === 'number' ? x.number === f.table : x.name === f.table));
      return to && f.columns.length === 1 ? [{ word: `${to.name}, ${value(f.columns[0]!)}`, run: () => this.go(to.name, f.to?.[0] ?? to.rules?.key?.[0] ?? '', value(f.columns[0]!)) }] : [];
    });
    const key = info.rules?.key?.length === 1 ? info.rules.key[0]! : '';
    const back = key ? tables.flatMap((x) => (x.rules?.foreign ?? []).filter((f) => f.columns.length === 1 && (f.table === info.number || f.table === info.name)).map((f) => ({ word: `${x.name}, its ${plural(2, 'row').replace(/^\S+ /, '')}`, run: () => this.go(x.name, f.columns[0]!, value(key)) }))) : [];
    return [...out, ...back];
  });
  private go(table: string, column: string, value: string): void {
    const t = this.t();
    this.u().queries.open(t.file, `select * from ${q(table)} where ${q(column)} = ${/^-?\d+(\.\d+)?$/.test(value) ? value : `'${value.replace(/'/g, "''")}'`}`);
  }
  protected readonly count = count;
}
const q = (n: string): string => (/^[a-z_][a-z0-9_]*$/.test(n) ? n : `"${n.replace(/"/g, '""')}"`);
