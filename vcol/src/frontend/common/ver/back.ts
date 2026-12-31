import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../frame/use';
import { LendSide } from '../frame/lend';
import { ask } from '../ui/ask';
import { count, day, moment, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { iconOf } from '../ui/icon-of';
import { Icon } from '../ui/icon';
import { Col, List as Rows } from '../ui/list';
import { Choice, Kv, Pick } from '../ui/parts';
import { aboveOf, nameOf, under } from '../wire/link';
import { Cell, FileChange, FileOf, NOW, Version, filesBetween, shown, tableName } from './family';
import type { VersionsPlace } from './place';

/** One table, some of its rows, or one folder comes back from an older version. */
@Component({
  selector: 'v-ver-back',
  imports: [LendSide, Pick, Choice, Rows, Kv, Icon],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="body">
      <div class="head"><h1>{{ f.sort === 'fs' ? 'Bring a folder back' : 'Bring back from an earlier version' }}</h1><span class="mut">{{ f.sort === 'fs' ? 'from an earlier state' : 'one table, or only some of its rows' }}</span></div>
      @if (f.sort === 'fs') {
        <div class="line"><span>Folder</span><v-pick name="Folder" [of]="folders()" [(value)]="folder" /><span>as it was on</span><v-pick name="State" [of]="versions()" [(value)]="v" /></div>
        <div class="gap"><v-list [whole]="true" name="Files" [height]="42" [rows]="changes()" [cols]="fileCols()" [icon]="icon" [iconLook]="look" [none]="files.isLoading() ? 'Comparing ..' : 'Nothing is different.'" /></div>
        <h2 [style]="'margin: 28px 0 10px'">What was changed since then</h2>
        <v-choice name="What was changed since then" [of]="[['stays', 'stays as it is now', 'only what is missing comes back'], ['back', 'becomes as it was', 'the file of now becomes an older state of itself'], ['both', 'both', 'the old one gets the date in its name']]" [(value)]="how" />
      } @else {
        <div class="line"><span>From</span><v-pick name="Version" [of]="versions()" [(value)]="v" /><span>table</span><v-pick name="Table" [of]="tables()" [(value)]="t" /></div>
        <h2 [style]="'margin: 28px 0 10px'">What comes back</h2>
        <v-choice name="What comes back" [of]="ways()" [(value)]="how" />
        <h2 [style]="'margin: 28px 0 10px'">The first of them</h2>
        <v-list [whole]="true" name="Rows" [rows]="plan.value()?.rows ?? []" [cols]="rowCols()" [picks]="false" [none]="plan.isLoading() ? 'Counting ..' : 'No row is gone.'" />
      }
      @if (problem()) {
        <p class="amb gap">{{ problem() }}</p>
      }
      <ng-template [vSide]="f.sort === 'fs' ? 'Rights' : 'Will it fit?'">
        @if (f.sort === 'fs') {
          <section class="part"><h3>Of what comes back</h3><v-choice name="Rights" [of]="[[false, 'as in the folder now'], [true, 'as they were then']]" [(value)]="rights" /></section>
          <section class="part"><h3>May you do this?</h3><p class="small">It is tested for every file. What you may not write is left out, and named.</p></section>
        } @else if (plan.value(); as p) {
          <section class="part">
            @for (c of p.tests; track c.text) {
              <div class="line"><v-icon [name]="c.ok ? 'tick' : 'warn'" [class]="c.ok ? 'grn' : 'amb'" /><span>{{ c.text }}</span></div>
            }
          </section>
          <section class="part"><h3>Afterwards</h3><v-kv [of]="[['Rows now', count(p.now)], ['Rows then', count(p.then)]]" /></section>
          <section class="part"><h3>Programs</h3><p class="small">Programs that wait for new rows do not run for rows that come back.</p></section>
        }
      </ng-template>
    </div>
    <div class="foot"><span class="said">What is there now is kept first, as a {{ f.word }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!number() || busy() || !fits()" (click)="go()">{{ word() }}</button></div>
  `,
})
export class Back {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly version = input.required<number>();
  readonly what = input('');
  protected readonly v = linkedSignal(() => this.version());
  protected readonly how = signal<string>('stays');
  protected readonly rights = signal(false);
  protected readonly busy = signal(false);
  protected readonly count = count;
  protected readonly versions = computed(() => this.f().list().map((v) => [v.version, `${this.f().called(v.version)}, ${day(v.time)}`] as const));
  // a folder
  protected readonly files = resource({
    params: () => (this.f().sort === 'fs' ? this.v() : undefined),
    loader: async ({ params: v }) => {
      const [was, now] = await Promise.all([this.f().names(v), this.f().names(NOW)]);
      return { was, all: filesBetween(now, was) };
    },
  });
  protected readonly folder = linkedSignal(() => this.what() || '/');
  protected readonly folders = computed(() => ['/', ...(this.files.value()?.was ?? []).filter((e) => e.kind === 'folder' && e.path !== '/').map((e) => e.path)].map((p) => [p, p === '/' ? 'all of it' : p.slice(1)] as const));
  protected readonly changes = computed(() => (this.files.value()?.all ?? []).filter((c) => c.what !== 'rights' && (this.folder() === '/' || c.path.startsWith(`${this.folder()}/`))));
  protected readonly icon = (c: FileChange) => (c.what === 'new' ? ('plus' as const) : iconOf(c.path));
  protected readonly look = (c: FileChange): string => (c.what === 'new' ? 'grn' : '');
  protected readonly fileCols = computed<readonly Col<FileChange>[]>(() => {
    const how = this.how();
    return [
      { title: 'File', grow: 2, text: (c) => nameOf(c.path) },
      { title: 'Then', width: 100, right: true, look: 'mut num', text: (c) => (c.now ? size(c.now.size) : '') },
      { title: 'Now', width: 100, right: true, look: 'num', text: (c) => (c.was ? size(c.was.size) : '') },
      { title: 'What happens', grow: 2, text: (c) => (c.what === 'new' ? 'comes back' : c.what === 'gone' ? 'is newer, stays' : how === 'back' ? 'becomes as it was' : how === 'both' ? 'both, the old one with its date' : 'stays as it is now') },
    ];
  });
  // a table
  private readonly all = resource({ params: () => (this.f().files ? undefined : this.v()), loader: ({ params: v }) => this.f().tables(v) });
  protected readonly tables = computed(() => (this.all.value() ?? []).map((t) => [tableName(t), tableName(t)] as const));
  protected readonly t = linkedSignal<string>(() => this.tables().find((t) => t[0] === this.what())?.[0] ?? this.tables()[0]?.[0] ?? '');
  private readonly table = computed(() => this.all.value()?.find((t) => tableName(t) === this.t()));
  private readonly beside = computed(() => `${this.table()?.table}_${day(this.f().find(this.v())?.time ?? 0).replaceAll('-', '_')}`);
  protected readonly plan = resource({
    params: () => (this.table() ? { v: this.v(), t: this.table()!, how: this.how() } : undefined),
    loader: ({ params: p }) => this.f().ask<{ missing: number; changed: number; now: number; then: number; columns: readonly string[]; rows: readonly (readonly Cell[])[]; tests: readonly { ok: boolean; text: string }[] }>({ do: 'bring_table', version: p.v, table: p.t.table, database: p.t.database, how: p.how, dry: true }),
  });
  protected readonly ways = computed(() => {
    const p = this.plan.value();
    return [['stays', 'Only rows that are gone', `${count(p?.missing ?? 0)} rows. What was changed since then stays as it is now.`], ['back', 'The whole table', `${count(p?.changed ?? 0)} newer changes in ${this.t()} would be lost.`], ['beside', 'As a second table beside it', `${this.beside()}, to look first.`]] as const;
  });
  protected readonly rowCols = computed<readonly Col<readonly Cell[]>[]>(() => (this.plan.value()?.columns ?? []).slice(0, 8).map((title, k) => ({ title, text: (r) => shown(r[k]) })));
  protected readonly fits = computed(() => this.f().files || (this.plan.value()?.tests.every((t) => t.ok) ?? false));
  protected readonly number = computed(() => {
    if (this.f().files) return this.changes().filter((c) => c.what === 'new' || (c.what === 'changed' && this.how() !== 'stays')).length;
    return this.how() === 'stays' ? (this.plan.value()?.missing ?? 0) : 1;
  });
  protected readonly word = computed(() => (this.f().files ? `Bring ${plural(this.number(), 'file')} back` : this.how() === 'stays' ? `Bring ${plural(this.number(), 'row')} back` : this.how() === 'beside' ? 'Put it beside' : 'Bring the table back'));
  protected readonly problem = computed(() => (this.files.error() ?? this.all.error() ?? this.plan.error())?.message ?? '');
  constructor() {
    effect(() => this.f().use.status.set(this.f().files ? `${this.folder()} as it was on ${day(this.f().find(this.v())?.time ?? 0)}` : `${this.t()}, ${plural(this.plan.value()?.missing ?? 0, 'row')} can come back`));
  }
  protected async go(): Promise<void> {
    const f = this.f();
    this.busy.set(true);
    const base = { version: this.v(), how: this.how(), was: `Before something came back from ${f.called(this.v())}`, author: f.me() };
    const r = await this.shell.try(() => (f.files ? f.ask<{ done: number; notes: readonly { path: string; error: string }[] }>({ do: 'bring_files', folder: this.folder(), rights: this.rights(), ...base }) : f.ask<{ done: number; notes?: readonly { path: string; error: string }[] }>({ do: 'bring_table', table: this.table()!.table, database: this.table()!.database, to: this.beside(), ...base })));
    this.busy.set(false);
    if (!r) return;
    await f.again();
    const back = `${plural(r.done, f.files ? 'file' : 'row')} came back`;
    this.close();
    // a note can also be about a file that is back, only without its old rights: each one says itself what it is
    const n = r.notes ?? [];
    if (n.length) void ask(this.shell, back, [`${plural(n.length, 'note')}:`, ...n.slice(0, 12).map((x) => `${x.path}: ${x.error}`), ...(n.length > 12 ? [`and ${n.length - 12} more`] : [])], [['Close', true]]);
    else this.shell.say(back);
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}

interface Form {
  readonly v: Version;
  readonly file: FileOf;
  readonly since: string;
}
/** All forms that one file had. */
@Component({
  selector: 'v-ver-file',
  imports: [LendSide, Rows, Choice, Kv],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="body">
      <div class="head"><h1>{{ name(path()) }}</h1><span class="mut">{{ above() ? 'in the folder ' + above() : '' }}</span></div>
      <v-list [whole]="true" name="Its forms" [height]="42" [rows]="forms.value() ?? []" [cols]="cols()" [icon]="icon" [(chosen)]="chosen" [none]="forms.isLoading() ? 'Looking ..' : 'It was in none.'" (opened)="f.view($event.v.version, $event.file)" />
      <h2 [style]="'margin: 28px 0 10px'">Where to</h2>
      <v-choice name="Where to" [of]="ways()" [(value)]="where" />
      @if (one(); as o) {
        <ng-template [vSide]="'As it was in ' + f.called(o.v.version)">
          <section class="part"><v-kv [of]="[['Size', size(o.file.size)], ['Changed on', moment(o.file.mtime_ms ?? 0)]]" /></section>
          <section class="part"><p class="small">It is checked while it is read.</p></section>
        </ng-template>
      }
    </div>
    <div class="foot"><span class="said">Only this one file is unpacked</span>
      @if (one(); as o) {
        <button type="button" class="btn" (click)="f.view(o.v.version, o.file)">Look at it</button>
        <button type="button" class="btn main" [disabled]="busy()" (click)="save(o)">Save it</button>
      }
    </div>
  `,
})
export class FileBefore {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly path = input.required<string>();
  protected readonly where = signal<'out' | 'beside' | 'place'>('out');
  protected readonly busy = signal(false);
  protected readonly chosen = signal<ReadonlySet<Form>>(new Set());
  protected readonly one = computed(() => [...this.chosen()][0] ?? this.forms.value()?.[0] ?? null);
  protected readonly name = nameOf;
  protected readonly size = size;
  protected readonly moment = moment;
  protected readonly above = computed(() => aboveOf(this.path()).replace(/^\//, ''));
  protected readonly icon = (r: Form) => iconOf(r.file.path);
  protected readonly forms = resource({
    params: () => ({ list: this.f().list(), path: this.path() }),
    loader: async ({ params: p }) => {
      const out: Form[] = [];
      let was: FileOf | null = null;
      for (const v of [...p.list].reverse()) {
        const file = (await this.f().names(v.version)).find((x) => x.path === p.path) ?? null;
        if (file) out.unshift({ v, file, since: !was ? 'first' : filesBetween([was], [file]).some((c) => c.what === 'changed') ? (this.f().sort === 'archive' ? 'replaced' : 'changed') : 'the same' });
        was = file;
      }
      return out;
    },
  });
  protected readonly cols = computed<readonly Col<Form>[]>(() => [
    { title: this.f().sort === 'archive' ? 'In the packing' : 'In the state', text: (r) => this.f().called(r.v.version) },
    { title: 'Kept on', width: 120, look: 'mut', text: (r) => day(r.v.time) },
    { title: 'Size', width: 100, right: true, look: 'num', text: (r) => size(r.file.size) },
    { title: 'File changed on', width: 150, text: (r) => day(r.file.mtime_ms ?? 0) },
    { title: 'Since the one before', width: 170, look: 'mut', text: (r) => r.since },
  ]);
  private readonly dated = computed(() => nameOf(this.path()).replace(/(\.[^./]*)?$/, (e) => ` of ${day(this.one()?.v.time ?? 0)}${e}`));
  protected readonly ways = computed(() => {
    const it = this.f().sort === 'archive' ? 'the archive' : 'the file system';
    return [['out', `Save outside ${it}`, this.dated()], ['beside', `Into ${it}, beside the one of now`, under(this.above(), this.dated())], ['place', `Into ${it}, in place of the one of now`, 'what is there now is kept first']] as const;
  });
  protected async save(o: Form): Promise<void> {
    const f = this.f();
    if (this.where() === 'out') return void (await f.save(o.v.version, o.file.path, this.dated()));
    this.busy.set(true);
    const to = this.where() === 'place' ? this.path() : under(aboveOf(this.path()), this.dated());
    const ok = await this.shell.try(() => f.ask({ do: 'bring_file', version: o.v.version, path: o.file.path, to, ...(this.where() === 'place' ? { was: `Before ${nameOf(this.path())} came back` } : {}), author: f.me() }).then(() => true));
    this.busy.set(false);
    if (!ok) return;
    await f.again();
    this.shell.say(`${nameOf(to)} is in ${f.name}`);
  }
}
