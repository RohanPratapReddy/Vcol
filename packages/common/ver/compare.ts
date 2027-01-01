import { Component, type WritableSignal, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { count, day, plural, said, size, sum } from '../data';
import { Shell } from '../frame/shell';
import { ask } from '../ui/ask';
import { chooseFile } from '../ui/files';
import { Col, List as Rows } from '../ui/list';
import { Pick, RowOf, Rows as Ways, Seg } from '../ui/parts';
import { aboveOf, nameOf } from '../wire/link';
import { ColumnFacts, FileChange, NOW, Spot, TableChange, shown, sortTables, tableName } from './family';
import type { VersionsPlace } from './place';

export const SIGNS = { new: ['plus', 'grn', 'new'], changed: ['edit', 'blu', 'changed'], gone: ['cross', 'amb', 'gone'], rights: ['lock', '', 'rights'] } as const;
const MOST = 2000;

/** Two versions, or a version and now, side by side: numbers, rows or files, whatever the file is used for. */
@Component({
  selector: 'v-ver-compare',
  imports: [Rows, Pick, Seg, Ways],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="view-main" [style]="'padding-top: 14px'">
      <div class="head"><h1>{{ look() === 'rows' ? 'Changed values' : f.files ? f.called(a()) + ' and ' + f.called(b()) : 'What changed in ' + f.name }}</h1><span class="mut">{{ days() }}</span></div>
      <div class="line" [style]="'flex: none; margin-bottom: 14px'">
        <v-pick name="The older one" [of]="versions()" [(value)]="a" /><span class="mut">and</span><v-pick name="The newer one" [of]="withNow()" [(value)]="b" />
        @if (!f.files && table()) {
          <v-seg name="What to show" [of]="[['numbers', 'Numbers'], ['rows', 'Rows']]" [(value)]="look" />
        }
      </div>
      @if (problem()) {
        <p class="amb">{{ problem() }}</p>
      } @else if (f.files) {
        @if (files.value(); as all) {
          <div class="line" [style]="'flex: none; margin-bottom: 14px'">
            <v-seg name="Which files" [of]="kinds()" [width]="100" [(value)]="what" />
            <v-pick name="Folder" [of]="folders()" [(value)]="folder" />
            <input #t class="field" [style]="'width: 200px'" type="search" placeholder="Find a name" [value]="text()" (input)="text.set(t.value)" />
          </div>
          <v-list [style]="'flex: 1'" name="Files that are different" [height]="42" [rows]="shownFiles()" [cols]="fileCols" [icon]="sign" [iconLook]="look1" [(chosen)]="chosen" none="Nothing is different." (opened)="open($event)" (menu)="menu($event.event, $event.row)" />
        } @else {
          <p class="wait">Comparing ..</p>
        }
      } @else if (tables.value(); as all) {
        @if (look() === 'numbers') {
          @if (all.length > 1 || f.sort === 'database') {
            <h2 [style]="'margin-bottom: 8px'">Rows</h2>
            <div [style]="'flex: none; margin-bottom: 24px'"><v-list [whole]="true" name="Tables" [rows]="all" [cols]="tableCols" [icon]="tab" [(chosen)]="chosenTable" none="Nothing is different." /></div>
            @if (shape().length) {
              <h2 [style]="'margin-bottom: 8px'">Structure</h2>
              <div [style]="'flex: none; margin-bottom: 24px'"><v-rows [of]="shape()" /></div>
            }
          } @else if (big().length) {
            <div class="line" [style]="'flex: none; align-items: flex-start; gap: 0; margin-bottom: 20px; padding-bottom: 16px; border-bottom: 1px solid var(--line)'">
              @for (n of big(); track n[0]) {
                <div [style]="'flex: 1'"><div class="mut">{{ n[0] }}</div><div [style]="'margin: 4px 0; font-size: 20px; line-height: 28px; font-weight: 700'">{{ n[1] }}</div><div class="small">{{ n[2] }}</div></div>
              }
            </div>
          }
          @if (table()) {
            <h2 [style]="'margin-bottom: 8px'">{{ all.length > 1 ? nameOfTable(table()!) + ', column by column' : 'Column by column' }}</h2>
            <v-list [style]="'flex: 1; min-height: 160px'" name="Columns" [height]="40" [rows]="columns()" [cols]="columnCols" [picks]="false" [none]="facts.isLoading() ? 'Counting ..' : 'No column.'" />
          } @else {
            <p class="mut">Nothing is different.</p>
          }
        } @else {
          <div class="line" [style]="'flex: none; margin-bottom: 14px'">
            <v-seg name="Which rows" [of]="signs()" [width]="110" [(value)]="sign1" />
            @if (sign1() === '~') {
              <v-pick name="Column" [of]="changedColumns()" [(value)]="column" />
            }
          </div>
          <v-list [style]="'flex: 1'" name="Rows" [height]="40" [rows]="spots()" [cols]="spotCols()" [(chosen)]="chosenSpot" [none]="rows.isLoading() ? 'Reading ..' : 'None.'" (opened)="over($event)" />
        }
      } @else {
        <p class="wait">Comparing ..</p>
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span>
      @if (f.notes?.ready() && a() !== b()) {
        <button type="button" class="btn" (click)="f.keepComparison(a(), b())">Keep this comparison ..</button>
      }
      @if (f.files) {
        <button type="button" class="btn" [disabled]="!files.value()?.length" (click)="report()">Save the list ..</button>
        @if (file(); as c) {
          @if (c.was) {
            <button type="button" class="btn main" (click)="get(c)">{{ f.sort === 'fs' ? 'Bring ' + name(c.path) + ' back ..' : 'Get the older one ..' }}</button>
          } @else {
            <button type="button" class="btn main" (click)="open(c)">Look at it</button>
          }
        }
      } @else {
        <button type="button" class="btn" [disabled]="!tables.value()?.length" (click)="report()">Save as a report ..</button>
        @if (look() === 'numbers') {
          <button type="button" class="btn main" [disabled]="!table()" (click)="look.set('rows')">Show the changed values</button>
        } @else {
          <button type="button" class="btn main" [disabled]="!spot() || spot()!.sign !== '~'" (click)="over(spot()!)">This value over time</button>
        }
      }
    </div>
  `,
})
export class Compare {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly from = input.required<number>();
  readonly to = input.required<number>();
  readonly tableInput = input('', { alias: 'table' });
  protected readonly a = linkedSignal(() => this.from());
  protected readonly b = linkedSignal(() => this.to());
  protected get look(): WritableSignal<'numbers' | 'rows'> {
    return this.f().look;
  }
  protected readonly what = signal<FileChange['what'] | 'all'>('all');
  protected readonly folder = signal('');
  protected readonly text = signal('');
  protected readonly chosen = signal<ReadonlySet<FileChange>>(new Set());
  protected readonly chosenTable = signal<ReadonlySet<TableChange>>(new Set());
  protected readonly chosenSpot = signal<ReadonlySet<Spot>>(new Set());
  protected readonly sign1 = signal<Spot['sign']>('~');
  protected readonly column = signal('');
  protected readonly name = nameOf;
  protected readonly nameOfTable = tableName;
  protected readonly file = computed(() => [...this.chosen()][0] ?? null);
  protected readonly spot = computed(() => [...this.chosenSpot()][0] ?? null);
  protected readonly versions = computed(() => this.f().list().map((v) => [v.version, this.f().called(v.version)] as const));
  protected readonly withNow = computed(() => [[NOW, 'now'] as const, ...this.versions()]);
  protected readonly days = computed(() => [this.a(), this.b()].map((n) => (n === NOW ? 'now' : day(this.f().find(n)?.time ?? 0))).join(' and '));
  protected readonly files = resource({
    params: () => (this.f().files ? { a: this.a(), b: this.b() } : undefined),
    loader: ({ params: p }) => this.f().between(p.a, p.b),
  });
  protected readonly tables = resource({
    params: () => (this.f().files ? undefined : { a: this.a(), b: this.b() }),
    loader: async ({ params: p }) => sortTables((await this.f().compare(p.a, p.b)).details?.tables ?? []),
  });
  protected readonly problem = computed(() => (this.files.error() ?? this.tables.error())?.message ?? '');
  protected readonly table = computed(() => {
    const all = (this.tables.hasValue() ? this.tables.value() : undefined) ?? [];
    return [...this.chosenTable()].find((t) => all.includes(t)) ?? all.find((t) => t.table === this.tableInput()) ?? all[0] ?? null;
  });
  protected readonly facts = resource({
    params: () => (this.table() ? { t: this.table()!, a: this.a(), b: this.b() } : undefined),
    loader: async ({ params: p }) => {
      const was = p.t.was ?? p.t.table;
      const [a, b, changed] = await Promise.all([p.t.new ? [] : this.f().facts(p.a, was, p.t.database), p.t.gone ? [] : this.f().facts(p.b, p.t.table, p.t.database), this.f().ask<Readonly<Record<string, number>>>({ do: 'cells', from: p.a, ...(p.b === NOW ? { work: '' } : { to: p.b }), table: p.t.table, database: p.t.database ?? '' })]);
      return { a, b, changed };
    },
  });
  protected readonly rows = resource({
    params: () => (this.table() && this.look() === 'rows' ? { t: this.table()!, a: this.a(), b: this.b() } : undefined),
    loader: async ({ params: p }) => {
      const places = (await this.f().compare(p.a, p.b, { table: p.t.table, database: p.t.database, rows: true, most: MOST })).details?.rows?.[0]?.places ?? [];
      // what else stands in the rows whose values changed
      const need = [...new Set(places.filter((x) => x.sign === '~').map((x) => x.row))];
      const got = need.length ? await this.f().rows(p.b, p.t.table, { database: p.t.database, rows: need }) : { columns: [], rows: [] };
      return { places, columns: got.columns, by: new Map(need.map((r, k) => [r, got.rows[k] ?? []])) };
    },
  });
  protected readonly columns = computed(() => {
    const v = this.facts.value();
    if (!v) return [];
    const names = [...new Set([...v.b.map((c) => c.name), ...v.a.map((c) => c.name)])];
    return names.map((name) => ({ name, a: v.a.find((c) => c.name === name), b: v.b.find((c) => c.name === name), changed: v.changed[name] ?? 0 }));
  });
  /** The numbers that say most: rows, and the sums of all columns with numbers. */
  protected readonly big = computed<readonly (readonly [string, string, string])[]>(() => {
    const v = this.facts.value();
    const t = this.table();
    if (!v || !t) return [];
    const [a, b] = [v.a[0]?.rows ?? 0, v.b[0]?.rows ?? 0];
    const sums = this.columns().filter((c) => c.a?.sum !== null && c.b?.sum !== null && c.a && c.b && !/(^|_)id$/i.test(c.name)).slice(0, 2);
    return [['Rows', `${count(a)} to ${count(b)}`, a ? `${b >= a ? count((100 * (b - a)) / a) + ' % more' : count((100 * (a - b)) / a) + ' % fewer'}` : ''], ['New rows', count(t.rows_in), ''], ['Gone', count(t.rows_out), ''], ['Changed values', count(t.cells), `in ${plural(this.columns().filter((c) => c.changed).length, 'column')}`], ...sums.map((c) => [`Sum of ${c.name}`, `${count(c.a!.sum!)} to ${count(c.b!.sum!)}`, ''] as const)];
  });
  private readonly range = (c?: ColumnFacts): string => (!c || c.least === null ? '' : `${shown(c.least)} to ${shown(c.most)}${c.mean === null ? '' : `, mean ${shown(Math.round(c.mean * 100) / 100)}`}`);
  protected readonly columnCols: readonly Col<{ readonly name: string; readonly a?: ColumnFacts; readonly b?: ColumnFacts; readonly changed: number }>[] = [
    { title: 'Column', width: 130, text: (c) => c.name },
    { title: 'Kind', width: 90, look: 'mut', text: (c) => (c.a && c.b && c.a.type !== c.b.type ? `${c.a.type}, now ${c.b.type}` : ((c.b ?? c.a)?.type ?? '')) + (c.a ? '' : ', new') + (c.b ? '' : ', gone') },
    { title: 'Empty then', width: 96, right: true, look: 'mut num', text: (c) => (c.a ? count(c.a.empty) : '') },
    { title: 'Empty now', width: 96, right: true, look: 'num', text: (c) => (c.b ? count(c.b.empty) : '') },
    { title: 'Different then', width: 116, right: true, look: 'mut num', text: (c) => (c.a?.different == null ? '' : count(c.a.different)) },
    { title: 'Different now', width: 116, right: true, look: 'num', text: (c) => (c.b?.different == null ? '' : count(c.b.different)) },
    { title: 'Values then', look: 'mut', text: (c) => this.range(c.a) },
    { title: 'Values now', text: (c) => this.range(c.b) },
    { title: 'Changed', width: 80, right: true, look: 'num', text: (c) => (c.changed ? count(c.changed) : '') },
  ];
  protected readonly tab = () => 'tab' as const;
  private readonly after = (t: TableChange): number => (t.gone ? 0 : (this.now().get(tableName(t)) ?? 0));
  private readonly nowRows = resource({
    params: () => (this.f().files ? undefined : { b: this.b() }),
    loader: async ({ params: p }) => new Map((await this.f().tables(p.b)).map((t) => [tableName(t), t.rows])),
  });
  private readonly now = computed(() => (this.nowRows.hasValue() ? this.nowRows.value() : undefined) ?? new Map<string, number>());
  protected readonly tableCols: readonly Col<TableChange>[] = [
    { title: 'Table', text: tableName },
    { title: 'Rows then', width: 110, right: true, look: 'mut num', text: (t) => (t.new ? '' : count(this.after(t) - t.rows_in + t.rows_out)) },
    { title: 'Rows now', width: 110, right: true, look: 'num', text: (t) => (t.gone ? '' : count(this.after(t))) },
    { title: 'New', width: 90, right: true, look: 'num', text: (t) => count(t.rows_in) },
    { title: 'Changed', width: 90, right: true, look: 'num', text: (t) => count(t.cells) },
    { title: 'Gone', width: 90, right: true, look: 'num', text: (t) => count(t.rows_out) },
    { title: '', look: 'mut', text: (t) => (t.gone ? 'the table is gone' : t.new ? 'a new table' : t.rows_in || t.rows_out || t.cells ? '' : 'the same rows') },
  ];
  protected readonly shape = computed<readonly RowOf[]>(() =>
    ((this.tables.hasValue() ? this.tables.value() : undefined) ?? []).flatMap((t): RowOf[] => {
      const r = (value: string, icon: RowOf['icon'], look = ''): RowOf => ({ name: tableName(t), value, icon, look, go: true });
      return [...(t.new ? [r('new table', 'plus', 'grn')] : []), ...(t.gone ? [r('the table is gone', 'cross', 'amb')] : []), ...(t.was ? [r(`was called ${t.was}`, 'input')] : []), ...(!t.new && t.columns_in ? [r(`${plural(t.columns_in, 'column')} new`, 'plus', 'grn')] : []), ...(!t.gone && t.columns_out ? [r(`${plural(t.columns_out, 'column')} gone`, 'cross', 'amb')] : []), ...(t.rules && !t.new ? [r('rules or links changed', 'link')] : [])];
    }),
  );
  protected readonly signs = computed(() => {
    const t = this.table();
    return [['~', `Changed ${count(t?.cells ?? 0)}`], ['+', `New ${count(t?.rows_in ?? 0)}`], ['-', `Gone ${count(t?.rows_out ?? 0)}`]] as const;
  });
  protected readonly changedColumns = computed(() => [['', 'all columns'] as const, ...[...new Set((this.rows.value()?.places ?? []).flatMap((p) => (p.sign === '~' ? [p.column] : [])))].map((c) => [c, c] as const)]);
  protected readonly spots = computed(() => (this.rows.value()?.places ?? []).filter((p) => p.sign === this.sign1() && (p.sign !== '~' || !this.column() || p.column === this.column())));
  protected readonly spotCols = computed<readonly Col<Spot>[]>(() => {
    const v = this.rows.value();
    if (this.sign1() !== '~') {
      const first = v?.places.find((p) => p.sign === this.sign1());
      return (first && first.sign !== '~' ? Object.keys(first.values) : []).slice(0, 12).map((c) => ({ title: c, text: (p) => (p.sign === '~' ? '' : shown(p.values[c])) }));
    }
    const other = (v?.columns ?? []).slice(0, 4);
    const diff = (p: Spot): number => (p.sign === '~' && typeof p.before === 'number' && typeof p.after === 'number' ? p.after - p.before : 0);
    return [
      ...other.map((c, k): Col<Spot> => ({ title: c, look: 'mut', text: (p) => shown(v!.by.get(p.row)?.[k]) })),
      { title: 'Column', width: 110, text: (p) => (p.sign === '~' ? p.column : '') },
      { title: 'Then', width: 120, right: true, look: 'mut num', text: (p) => (p.sign === '~' ? shown(p.before) : '') },
      { title: 'Now', width: 120, right: true, look: 'num', text: (p) => (p.sign === '~' ? shown(p.after) : '') },
      { title: 'Difference', width: 110, right: true, look: 'num', text: (p) => (diff(p) ? (diff(p) > 0 ? '+' : '') + shown(diff(p)) : ''), order: (a, b) => diff(a) - diff(b) },
    ];
  });
  protected readonly sign = (c: FileChange) => SIGNS[c.what][0];
  protected readonly look1 = (c: FileChange): string => SIGNS[c.what][1];
  protected readonly kinds = computed(() => {
    const n = (w: FileChange['what']): number => this.files.value()?.filter((c) => c.what === w).length ?? 0;
    const fs = this.f().sort === 'fs';
    return [['all', `All ${this.files.value()?.length ?? 0}`], ['new', `New ${n('new')}`], ['changed', `${fs ? 'Changed' : 'Replaced'} ${n('changed')}`], ['gone', `${fs ? 'Deleted' : 'Taken out'} ${n('gone')}`], ...(fs ? [['rights', `Rights ${n('rights')}`] as const] : [])] as const;
  });
  protected readonly folders = computed(() => [['', 'all folders'] as const, ...[...new Set((this.files.value() ?? []).map((c) => aboveOf(c.path)))].filter(Boolean).sort().map((p) => [p, p] as const)]);
  protected readonly shownFiles = computed(() => {
    const t = this.text().toLowerCase();
    return (this.files.value() ?? []).filter((c) => (this.what() === 'all' || c.what === this.what()) && (!this.folder() || c.path.startsWith(`${this.folder()}/`)) && (!t || nameOf(c.path).toLowerCase().includes(t)));
  });
  protected readonly fileCols: readonly Col<FileChange>[] = [
    { title: 'File', grow: 2, text: (c) => nameOf(c.path), order: (a, b) => nameOf(a.path).localeCompare(nameOf(b.path)) },
    { title: 'Folder', grow: 1, look: 'mut', text: (c) => aboveOf(c.path).replaceAll('/', ' / '), order: (a, b) => a.path.localeCompare(b.path) },
    { title: 'What', width: 110, text: (c) => (this.f().sort === 'archive' && c.what === 'changed' ? 'replaced' : c.what === 'gone' ? (this.f().sort === 'archive' ? 'taken out' : 'deleted') : SIGNS[c.what][2]) },
    { title: 'Then', width: 100, right: true, look: 'mut num', text: (c) => (c.was ? size(c.was.size) : '') },
    { title: 'Now', width: 100, right: true, look: 'num', text: (c) => (c.now ? size(c.now.size) : '') },
    { title: 'File changed on', width: 140, look: 'mut', text: (c) => day((c.now ?? c.was)?.mtime_ms ?? 0) },
  ];
  protected readonly foot = computed(() => {
    if (this.f().files) return this.shownFiles().length ? `${count(this.shownFiles().length)} of ${count(this.files.value()?.length ?? 0)}` : 'Both are only read';
    if (this.look() === 'rows') return `${count(this.spots().length)} shown${(this.rows.value()?.places.length ?? 0) >= MOST ? `, only the first ${count(MOST)} of each kind are read` : ''}`;
    return 'Both are only read';
  });
  constructor() {
    effect(() => {
      const f = this.f();
      const files = f.files ? this.files.value() : null;
      const t = f.files ? null : this.tables.value();
      const n = (w: FileChange['what']): number => files!.filter((c) => c.what === w).length;
      if (files) f.use.status.set(`${plural(n('new'), 'file')} new, ${n('changed')} ${f.sort === 'fs' ? 'changed' : 'replaced'}, ${n('gone')} ${f.sort === 'fs' ? 'deleted' : 'taken out'}`);
      else if (t) f.use.status.set(`${plural(sum(t.map((x) => x.rows_in)), 'row')} new, ${count(sum(t.map((x) => x.rows_out)))} gone, ${plural(sum(t.map((x) => x.cells)), 'value')} changed`);
    });
  }
  protected open(c: FileChange): void {
    if (c.was && c.now && c.what === 'changed') this.f().two(c.path, this.a(), this.b());
    else if (c.now) this.f().view(this.b(), c.now);
    else if (c.was) this.f().view(this.a(), c.was);
  }
  protected menu(e: MouseEvent, c: FileChange): void {
    this.shell.menu(e, [
      { label: 'Compare the two', icon: 'comp', run: c.was && c.now ? () => this.f().two(c.path, this.a(), this.b()) : null, why: 'It is only in one of them' },
      { label: 'Look at the older one', icon: 'shown', run: c.was ? () => this.f().view(this.a(), c.was!) : null, why: 'It was not there' },
      { label: 'Look at the newer one', icon: 'shown', run: c.now ? () => this.f().view(this.b(), c.now!) : null, why: 'It is no longer there' },
      { label: 'All forms it had', icon: 'clock', line: true, run: () => this.f().file(c.path) },
    ]);
  }
  protected get(c: FileChange): void {
    if (this.f().sort === 'fs') this.f().back(this.a(), aboveOf(c.path) || '/');
    else this.f().file(c.path);
  }
  protected over(p: Spot): void {
    const t = this.table();
    if (p.sign === '~' && t) this.f().show('value', 'One value', { version: this.b() || this.f().newest()!.version, table: t.table, database: t.database ?? '', column: p.column, row: this.b() ? p.row : p.row_before });
  }
  protected async report(): Promise<void> {
    const f = this.f();
    const to = await chooseFile(this.shell, { title: 'Save the list', want: 'new', first: `${f.name.replace(/\.vcol$/, '')}, what changed.csv`, end: '.csv', button: 'Save' });
    if (!to) return;
    const q = (s: string | number): string => (/[",\n]/.test(String(s)) ? `"${String(s).replaceAll('"', '""')}"` : String(s));
    const lines = f.files ? [['file', 'what', 'size then', 'size now'], ...(this.files.value() ?? []).map((c) => [c.path, SIGNS[c.what][2], c.was?.size ?? '', c.now?.size ?? ''])] : [['table', 'new rows', 'changed values', 'gone rows'], ...(this.tables.value() ?? []).map((t) => [tableName(t), t.rows_in, t.cells, t.rows_out])];
    if ((await this.shell.try(() => f.link.use('file', to, { do: 'write' }, { data: new TextEncoder().encode(lines.map((l) => l.map(q).join(',')).join('\n') + '\n') }))) !== undefined) this.shell.say(`${nameOf(to.path)} is saved`);
  }
}

/** What was changed since the newest version, and is in the file already. */
@Component({
  selector: 'v-ver-unkept',
  imports: [Rows, Ways],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="body">
      <div class="head"><h1>Not kept yet</h1><span class="mut">what changed since {{ f.called(f.newest()?.version ?? 0) }}, {{ since() }}</span></div>
      @if (!f.status()?.changed) {
        <p class="mut">Nothing has changed since.</p>
      } @else if (f.files) {
        <v-list [whole]="true" name="Files" [rows]="files.value() ?? []" [cols]="fileCols" [icon]="sign" [iconLook]="look" [none]="files.isLoading() ? 'Comparing ..' : 'No file.'" />
      } @else {
        <v-rows [of]="tables()" />
      }
      <p class="small gap">They are saved in the file already. Only a {{ f.word }} of them does not exist yet.</p>
      @if (f.aside().length) {
        <h2 [style]="'margin: 28px 0 10px'">Put aside</h2>
        @for (a of f.aside(); track a.name) {
          <div class="line"><span class="half">{{ a.note || 'without a note' }}</span><span class="mut">{{ said(a.time) }}{{ a.branch === f.main() ? '' : ', from ' + a.branch }}</span><button type="button" class="link" (click)="f.bringAside(a)">Bring them back</button><button type="button" class="link amb" (click)="f.dropAside(a)">Throw away ..</button></div>
        }
      }
    </div>
    <div class="foot"><span class="said">{{ f.standing() }}</span><button type="button" class="btn" [disabled]="!f.status()?.changed" (click)="drop()">Take them all back ..</button><button type="button" class="btn" [disabled]="!f.status()?.changed || f.files" (click)="f.putAside()">Put them aside ..</button><button type="button" class="btn main" [disabled]="!f.status()?.changed" (click)="f.keepNow()">Keep now ..</button></div>
  `,
})
export class Unkept {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly since = computed(() => said(this.f().newest()?.time ?? 0));
  protected readonly said = said;
  protected readonly sign = (c: FileChange) => SIGNS[c.what][0];
  protected readonly look = (c: FileChange): string => SIGNS[c.what][1];
  protected readonly files = resource({ params: () => (this.f().files && this.f().newest() ? this.f().newest()!.version : undefined), loader: ({ params: v }) => this.f().between(v, NOW) });
  protected readonly fileCols: readonly Col<FileChange>[] = [
    { title: 'File', grow: 2, text: (c) => nameOf(c.path) },
    { title: 'Folder', look: 'mut', text: (c) => aboveOf(c.path) },
    { title: 'What', width: 110, text: (c) => SIGNS[c.what][2] },
    { title: 'Now', width: 110, right: true, look: 'num', text: (c) => (c.now ? size(c.now.size) : '') },
  ];
  protected readonly tables = computed<readonly RowOf[]>(() => (this.f().status()?.tables ?? []).map((t) => ({ icon: 'tab', name: tableName(t), value: t.gone ? 'the table is gone' : [t.new ? 'a new table' : '', t.rows_in ? `${plural(t.rows_in, 'row')} new` : '', t.cells ? `${plural(t.cells, 'value')} changed` : '', t.rows_out ? `${plural(t.rows_out, 'row')} gone` : ''].filter(Boolean).join(', ') || 'its structure', go: true, run: () => this.f().compareWith(this.f().newest()!.version, NOW, t.table) })));
  protected async drop(): Promise<void> {
    const f = this.f();
    if ((await ask(this.shell, 'Take all changes back?', [`${f.name} becomes again as in "${f.called(f.newest()!.version)}".`, 'What was changed since is gone then. Keep it first if you may need it.'], [['Leave them'], ['Take them back', true]])) !== 1) return;
    if ((await this.shell.try(() => f.ask({ do: 'discard' }))) === undefined) return;
    await f.again();
    this.shell.say('It is as it was');
  }
}
