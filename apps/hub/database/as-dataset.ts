import { Component, computed, effect, inject, input, resource, signal, untracked } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { clock, day } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Choice, Pick, Tick } from '../../../packages/common/ui/parts';
import { Icon } from '../../../packages/common/ui/icon';
import { Link, nameOf } from '../../../packages/common/wire/link';
import { TableInfo, gridColumns } from '../../database/src/app/data/schema';
import type { OpenFile } from '../../database/src/app/state/files';
import type { Block, SummaryOf } from '../../dataset/model';
import type { DatabaseUse } from './use';

type How = 'stay' | 'today' | 'earlier';
interface Line {
  readonly name: string;
  readonly kind: string;
  readonly becomes: string;
  readonly number: boolean;
  readonly date: boolean;
  /** Where its values lead. */
  readonly to: string;
}
const title = (s: string): string => (s ? s[0]!.toUpperCase() + s.slice(1).replaceAll('_', ' ') : s);
/** A name inside a formula of blocks. */
const inBlocks = (s: string): string => `[${s.replaceAll(']', ']]')}]`;

/** A table of a database becomes a dataset: with sheets, pages and charts. */
@Component({
  selector: 'h-as-dataset',
  imports: [Choice, Icon, Pick, Tick],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let t = table();
    <div [style]="'display: flex; flex: 1; min-height: 0'">
      <div class="body">
        <div class="head"><h1>{{ t.name }} goes on as a dataset</h1><span class="mut">for sheets, pages and charts</span></div>
        <section class="block"><h2>How</h2><v-choice name="How" [of]="ways()" [(value)]="how" />
          @if (how() === 'earlier') {
            <v-pick class="gap" name="Version" [of]="versions()" [(value)]="version" />
          }
        </section>
        <section class="block"><h2>What comes along</h2>
          <table class="plain" [style]="'width: 100%'">
            <thead><tr><th></th><th>Column</th><th>Kind</th><th>In the dataset</th></tr></thead>
            <tbody>
              @for (l of lines(); track l.name) {
                <tr><td>
                  @if (how() === 'stay') {
                    <v-icon name="tick" class="grn" />
                  } @else {
                    <input type="checkbox" [attr.aria-label]="l.name" [checked]="!out().has(l.name)" (change)="turn(l.name)" />
                  }
                </td><td><b>{{ l.name }}</b></td><td class="mut">{{ l.kind }}</td><td>{{ out().has(l.name) && how() !== 'stay' ? 'stays here' : l.becomes }}</td></tr>
              }
            </tbody>
          </table>
        </section>
        @if (how() === 'stay') {
          <div class="note plain"><b>Rights stay those of the database</b><span>Who may not read {{ t.name }} does not see its numbers on a page either.</span></div>
        } @else {
          <div class="note"><b>A copy has no rights of its own</b><span>Whoever has the file can read all that is in it.</span></div>
        }
      </div>
      <aside class="right" [style]="'width: 300px; flex: none'" aria-label="Proposed at once">
        <div class="right-head"><span>Proposed at once</span></div>
        <div class="right-body">
          <section class="part"><h3>Pages</h3><v-tick [(value)]="page" [note]="proposal()">Overview of {{ t.name }}</v-tick></section>
          <section class="part"><h3>Summaries</h3>
            @for (s of summaries(); track s.title) {
              <v-tick [value]="!no().has(s.title!)" (valueChange)="turnSum(s.title!)">{{ s.title }}: {{ s.about }}</v-tick>
            }
          </section>
          <section class="part"><h3>Where it is kept</h3><p class="small">{{ how() === 'stay' ? 'In Config.vcol beside ' + file().name + '. The database file is not touched.' : 'In a file of its own. You are asked where.' }}</p></section>
        </div>
      </aside>
    </div>
    <div class="foot"><span class="said">{{ t.name }} itself is not changed</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="busy() || !some()" (click)="go()">Open as a dataset</button></div>
  `,
})
export class AsDataset {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<DatabaseUse>();
  readonly file = input.required<OpenFile>();
  readonly table = input.required<TableInfo>();
  readonly database = input.required<string>();
  protected readonly how = signal<How>('stay');
  protected readonly version = signal(0);
  protected readonly out = signal<ReadonlySet<string>>(new Set());
  protected readonly no = signal<ReadonlySet<string>>(new Set());
  protected readonly page = signal(true);
  protected readonly busy = signal(false);
  private readonly older = resource({ params: () => this.file(), loader: ({ params: f }) => this.link.use<readonly { version: number; time: number; note: string }[]>('versions', { folder: f.folder, path: f.path }, { do: 'list' }).catch(() => []) });
  protected readonly versions = computed(() => (this.older.value() ?? []).map((v) => [v.version, `${v.version}, ${day(v.time)} ${clock(v.time)}${v.note ? `, ${v.note}` : ''}`] as const));
  protected readonly ways = computed(() => [
    ['stay', 'Stay with the database', `sheets and pages look at ${this.table().name} as it is; new rows appear by themselves`] as const,
    ['today', 'A copy of today', 'a file of its own, later rows do not come in'] as const,
    ...(this.versions().length ? [['earlier', 'A copy of an earlier version', 'the numbers stay as they were kept'] as const] : []),
  ]);
  protected readonly lines = computed<readonly Line[]>(() => {
    const t = this.table();
    const all = this.file().contents().get(this.database())?.tables ?? [];
    return gridColumns(t).map((c) => {
      const f = t.rules?.foreign?.find((x) => x.columns.length === 1 && x.columns[0] === c.name);
      const to = f ? (all.find((x) => x.number === f.table || x.name === f.table)?.name ?? '') : '';
      return { name: c.name, kind: c.kind === 'whole' ? 'number' : c.kind, becomes: to ? (this.how() === 'stay' ? `${to}, through the link` : `${c.name}; ${to} stays in the database`) : c.name, number: (c.kind === 'whole' || c.kind === 'number') && !c.key && !to, date: c.kind === 'date', to };
    });
  });
  protected readonly some = computed(() => this.how() === 'stay' || this.lines().some((l) => !this.out().has(l.name)));
  private readonly taken = computed(() => (this.how() === 'stay' ? this.lines() : this.lines().filter((l) => !this.out().has(l.name))));
  protected readonly summaries = computed<readonly SummaryOf[]>(() => {
    const t = this.table().name;
    return [...this.taken().filter((l) => l.number).slice(0, 2).map((l) => ({ title: title(l.name), about: `sum of ${l.name}`, table: t, formula: `=SUM(${inBlocks(l.name)})` })), { title: title(t), about: 'number of rows', table: t, formula: `=COUNTA(${inBlocks(this.table().rules?.key?.[0] ?? this.table().columns[0]!.name)})` }];
  });
  private readonly parts = computed(() => {
    const l = this.taken();
    const date = l.find((x) => x.date);
    const group = l.find((x) => x.kind === 'text');
    return { date, group };
  });
  protected readonly proposal = computed(() => {
    const p = this.parts();
    const n = this.summaries()[0]?.title?.toLowerCase() ?? '';
    return [p.date ? `${n} by month` : '', p.group ? `by ${p.group.name}` : '', 'the rows'].filter(Boolean).join(', ');
  });
  constructor() {
    effect(() => {
      const v = this.versions()[0];
      untracked(() => v && !this.version() && this.version.set(v[0]));
    });
    effect(() => this.u().status.set(this.busy() ? 'Copying ..' : 'Nothing is written yet'));
  }
  protected turn(name: string): void {
    this.out.update((s) => flip(s, name));
  }
  protected turnSum(name: string): void {
    this.no.update((s) => flip(s, name));
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
  protected async go(): Promise<void> {
    const f = this.file();
    let at = { folder: f.folder, path: f.path };
    this.busy.set(true);
    try {
      if (this.how() !== 'stay') {
        const to = await chooseFile(this.shell, { title: 'Keep the copy as', want: 'new', first: `${this.table().name}-${new Date().getFullYear()}.vcol`, end: '.vcol', button: 'Keep it here' });
        if (!to) return;
        const q = { do: 'copy', table: this.table().name, database: this.database(), columns: this.taken().map((l) => l.name), ...(this.how() === 'earlier' ? { version: this.version() } : {}) };
        const r = await this.shell.try(() => this.shell.job('database', `Copy ${this.table().name} to ${nameOf(to.path)}`, (stop, on) => this.link.use<{ rows: number }>('pages', at, q, { to, stop, on: (p) => on(p.done, p.total) })));
        if (!r) return;
        at = to;
        void this.u().joint.hub.look();
      }
      if (!(await this.u().joint.openIn('dataset', at))) return;
      await this.shell.try(() => this.propose());
    } finally {
      this.busy.set(false);
    }
  }
  /** Summaries first, since the page names them by their numbers. What is there under the same name is left alone. */
  private async propose(): Promise<void> {
    const u = this.u().joint.dataset;
    const d = u.d();
    if (!d) return;
    const want = this.summaries().filter((s) => !this.no().has(s.title!));
    const have = new Map(d.summaries().map((s) => [s.name, s.number]));
    const fresh = want.filter((s) => !have.has(s.title!));
    if (fresh.length) (await d.save(fresh.map((s) => ({ number: 0, kind: 'summary' as const, name: s.title!, text: { title: s.title, table: s.table, formula: s.formula } })))).forEach((n, k) => have.set(fresh[k]!.title!, n));
    const name = `Overview of ${this.table().name}`;
    if (!this.page() || d.pages().some((p) => p.name === name)) return void u.table(this.table().name);
    const table = this.table().name;
    const sums = want.map((s) => have.get(s.title!)!);
    const first = sums[0];
    const y = first === undefined ? { do: 'count' } : { summary: first };
    const { date, group } = this.parts();
    const [sheet] = await d.save([{ number: 0, kind: 'sheet', name: `Rows of ${table}`, text: { title: `Rows of ${table}`, table } }]);
    let id = 0;
    const charts: Block[] = [
      ...(date ? [{ id: 0, kind: 'chart', width: group ? 6 : 12, table, chart: { kind: 'line', x: { column: date.name, unit: 'month' }, y } }] : []),
      ...(group ? [{ id: 0, kind: 'chart', width: date ? 6 : 12, table, chart: { kind: 'bar', x: group.name, y, limit: 10 } }] : []),
    ];
    const rows: Block[][] = [
      sums.map((summary) => ({ id: 0, kind: 'number', summary, width: 4 })),
      charts,
      [{ id: 0, kind: 'sheet', sheet, width: 12, count: 10 }],
    ].filter((r) => r.length).map((r) => r.map((b) => ({ ...b, id: ++id })));
    const [n] = await d.save([{ number: 0, kind: 'page', name, text: { title: name, rows } }]);
    const o = n ? d.object('page', n) : null;
    if (o) u.show(o);
  }
}
const flip = (s: ReadonlySet<string>, name: string): ReadonlySet<string> => {
  const n = new Set(s);
  if (!n.delete(name)) n.add(name);
  return n;
};
