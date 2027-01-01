import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { count, day, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { iconOf } from '../ui/icon-of';
import { Col, List as Rows } from '../ui/list';
import { Path, Pick } from '../ui/parts';
import { nameOf } from '../wire/link';
import { Cell, FileOf, columnName, shown, tableName } from './family';
import type { VersionsPlace } from './place';

const PAGE = 200;
/** An older version: only to be read. Rows of a table, or the files that were in it. */
@Component({
  selector: 'v-ver-open',
  imports: [Rows, Path, Pick],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="view-main" [style]="'padding-top: 14px'">
      <div class="note plain" [style]="'flex: none; margin-bottom: 16px'"><b>The {{ f.kind }} as it was on {{ day(v()?.time ?? 0) }}. It can only be read.</b><span>The {{ f.kind }} of today is not changed by this.</span></div>
      @if (f.files) {
        <v-path [style]="'margin-bottom: 14px'" [of]="path()" (went)="up($event)" />
        <v-list [style]="'flex: 1'" name="Files" [rows]="items()" [cols]="fileCols" [icon]="icon" [(chosen)]="chosen" [none]="files.isLoading() ? 'Reading ..' : 'This folder is empty.'" (opened)="go($event)" />
      } @else {
        <div class="line" [style]="'flex: none; margin-bottom: 14px'"><v-pick name="Table" [of]="names()" [(value)]="t" /><span class="mut">{{ table() ? rowsSaid() : '' }}</span></div>
        <v-list [style]="'flex: 1'" name="Rows" [height]="36" [rows]="page.value()?.rows ?? []" [cols]="cols()" [none]="page.isLoading() ? 'Reading ..' : 'No rows.'" />
      }
      @if (problem()) {
        <p class="amb">{{ problem() }}</p>
      }
    </div>
    <div class="foot"><span class="said">{{ foot() }}</span>
      @if (!f.files) {
        <button type="button" class="btn" [disabled]="!start()" (click)="start.set(start() - 200)">Before</button>
        <button type="button" class="btn" [disabled]="start() + 200 >= (table()?.rows ?? 0)" (click)="start.set(start() + 200)">Next</button>
        <button type="button" class="btn" (click)="f.newTrial(v()!)">Trial copy from here ..</button>
      } @else if (one(); as i) {
        <button type="button" class="btn" [disabled]="i.kind === 'folder'" (click)="f.save(version(), i.path)">Save it ..</button>
      }
      <button type="button" class="btn" (click)="f.export(v()!)">Save as a file ..</button>
      <button type="button" class="btn" (click)="f.compareWith(version())">Compare with now</button>
      <button type="button" class="btn main" (click)="f.bring(v()!)">Go back to this {{ f.word }} ..</button>
    </div>
  `,
})
export class OlderOpen {
  readonly f = input.required<VersionsPlace>();
  readonly version = input.required<number>();
  protected readonly v = computed(() => this.f().find(this.version()));
  protected readonly day = day;
  // tables
  private readonly all = resource({ params: () => (this.f().files ? undefined : this.version()), loader: ({ params: v }) => this.f().tables(v) });
  protected readonly names = computed(() => (this.all.value() ?? []).map((t) => [tableName(t), tableName(t)] as const));
  protected readonly t = linkedSignal(() => this.names()[0]?.[0] ?? '');
  protected readonly table = computed(() => this.all.value()?.find((t) => tableName(t) === this.t()));
  protected readonly start = linkedSignal({ source: () => this.t(), computation: () => 0 });
  protected readonly page = resource({
    params: () => (this.table()?.rows ? { t: this.table()!, start: this.start(), v: this.version() } : undefined),
    loader: ({ params: p }) => this.f().rows(p.v, p.t.table, { database: p.t.database, start: p.start, count: PAGE }),
  });
  protected readonly cols = computed<readonly Col<readonly Cell[]>[]>(() => {
    const p = this.page.value();
    return (p?.columns ?? this.table()?.columns.map(columnName) ?? []).map((title, k) => {
      const num = typeof p?.rows[0]?.[k] === 'number';
      return { title, right: num, look: num ? 'num' : '', text: (r) => shown(r[k]) };
    });
  });
  protected readonly rowsSaid = computed(() => `${plural(this.table()!.rows, 'row')}, ${plural(this.table()!.columns.length, 'column')}`);
  // files
  protected readonly files = resource({ params: () => (this.f().files ? this.version() : undefined), loader: ({ params: v }) => this.f().names(v) });
  protected readonly folder = signal('');
  protected readonly chosen = signal<ReadonlySet<FileOf>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  private readonly root = computed(() => (this.f().sort === 'fs' ? '/' : ''));
  protected readonly path = computed(() => [`${this.f().name}, ${this.f().called(this.version())}`, ...this.folder().split('/').filter(Boolean)]);
  protected readonly items = computed(() => {
    const out = new Map<string, FileOf>();
    const above = this.folder() ? `${this.folder()}/` : this.root();
    for (const e of this.files.value() ?? []) {
      if (!e.path.startsWith(above) || e.path === above) continue;
      const rest = e.path.slice(above.length);
      const cut = rest.indexOf('/');
      const path = cut < 0 ? e.path : above + rest.slice(0, cut);
      const was = out.get(path);
      if (cut < 0) out.set(path, was ? { ...e, size: was.size } : e);
      else out.set(path, { ...(was ?? { path, kind: 'folder', size: 0 }), size: (was?.size ?? 0) + (e.kind === 'folder' ? 0 : e.size) });
    }
    return [...out.values()].sort((a, b) => Number(b.kind === 'folder') - Number(a.kind === 'folder') || a.path.localeCompare(b.path, 'en', { numeric: true }));
  });
  protected readonly icon = (e: FileOf) => (e.kind === 'folder' ? ('folder' as const) : iconOf(e.path));
  protected readonly fileCols: readonly Col<FileOf>[] = [
    { title: 'Name', grow: 2, text: (e) => nameOf(e.path) },
    { title: 'Size', width: 120, right: true, look: 'num', text: (e) => size(e.size) },
    { title: 'Changed', width: 160, look: 'mut', text: (e) => day(e.mtime_ms ?? 0) },
  ];
  protected readonly problem = computed(() => (this.all.error() ?? this.page.error() ?? this.files.error())?.message ?? '');
  protected readonly foot = computed(() => {
    if (this.f().files) return plural(this.items().length, 'entry', 'entries');
    const n = this.page.value()?.rows.length ?? 0;
    return n ? `Rows ${count(this.start() + 1)} to ${count(this.start() + n)} of ${count(this.table()!.rows)}` : '';
  });
  constructor() {
    const shell = inject(Shell);
    effect(() => {
      if (shell.now()?.inputs['version'] === this.version()) this.f().use.status.set(`${this.f().called(this.version())}, only for reading`);
    });
  }
  protected up(k: number): void {
    const parts = this.folder().split('/').filter(Boolean).slice(0, k);
    this.folder.set(parts.length ? (this.root() ? '/' : '') + parts.join('/') : '');
  }
  protected go(e: FileOf): void {
    if (e.kind === 'folder') this.folder.set(e.path);
    else this.f().view(this.version(), e);
  }
}
