import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { count, ending, plural, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Icon } from '../../../packages/common/ui/icon';
import type { IconName } from '../../../packages/common/ui/icons';
import { Choice, Pick, Tick } from '../../../packages/common/ui/parts';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import type { DatasetUse } from '../spreadsheet';

type Want = '' | 'whole' | 'pages' | 'data' | 'paper' | 'programs';
const WAYS: readonly { readonly want: Want; readonly word: string; readonly lines: readonly string[]; readonly icon: IconName }[] = [
  { want: 'whole', word: 'The whole dataset', lines: ['data, pages, sheets', 'one file NAME.pkg.vcol'], icon: 'box' }, { want: 'pages', word: 'Only the pages', lines: ['with just the rows and columns they need', 'a new, smaller file'], icon: 'page' }, { want: 'data', word: 'Only the data', lines: ['the file as it is', 'the pages are missing'], icon: 'table' },
  { want: 'paper', word: 'A picture or paper', lines: ['PDF, SVG', 'no data in it'], icon: 'pic' }, { want: 'programs', word: 'For other programs', lines: ['spreadsheet, CSV, Parquet', 'values only'], icon: 'export-as' },
];
/** What a new, smaller file would hold, and why. */
interface PartOf {
  readonly columns: readonly { readonly table: string; readonly name: string; readonly goes: 'yes' | 'sums' | 'no'; readonly why: string }[];
  readonly rows: number;
  readonly of: number;
  readonly left_out: readonly { readonly page: number; readonly block: string; readonly why: string }[];
}
interface ConfigFile {
  readonly name: string;
  readonly kind: string;
  readonly bytes: number;
}

/** Passing on: first what is given, then what goes along, then the file. */
@Component({
  selector: 'd-share',
  imports: [Icon, Tick, Choice, Pick],
  template: `
    @let d = u().d()!;
    <div class="body">
      @switch (way()) {
        @case ('') {
          <div class="head"><h1>Pass on {{ d.name }}</h1><span class="mut">What do you want to give?</span></div>
          <div class="three">
            @for (w of ways; track w.want) {
              <button type="button" class="box pad" [style]="'text-align: left'" (click)="go(w.want)"><v-icon [name]="w.icon" /><h2>{{ w.word }}</h2>@for (l of w.lines; track l) {<p class="mut">{{ l }}</p>}</button>
            }
          </div>
          <div class="note gap"><b>This file holds all {{ count(d.rows()) }} rows, also those that no page shows.</b><span>Who gets it can read every one of them. "Only the pages" leaves out what nobody needs.</span></div>
          <h2 class="gap">What is in the file</h2>
          <table class="plain"><thead><tr><th>Part</th><th>What</th><th [style]="'text-align: right'">Size</th></tr></thead><tbody>
            <tr><td>tables</td><td class="mut">{{ tablesWord() }}</td><td class="num" [style]="'text-align: right'">{{ size(d.facts()?.bytes ?? 0) }}</td></tr>
            @for (f of beside(); track f.name) {
              <tr><td>{{ f.word }}</td><td class="mut">{{ f.what }}</td><td class="num" [style]="'text-align: right'">{{ size(f.bytes) }}</td></tr>
            }
          </tbody></table>
        }
        @case ('whole') {
          <div class="head"><h1>Make a package</h1><span class="mut">One file that holds the data and all that belongs to them.</span></div>
          <div class="line"><span>Name</span><input #n class="field" aria-label="Name" [value]="name()" (input)="name.set(n.value)" /><span class="mut">.pkg.vcol</span></div>
          <div class="two gap">
            <section><h2>What goes along</h2>
              <v-tick [value]="true" off [note]="size(d.facts()?.bytes ?? 0)">Data: {{ tablesWord() }}</v-tick><v-tick [value]="true" off [note]="bytes('pages')">Pages, sheets, summaries</v-tick>
              <v-tick [(value)]="versions" [note]="bytes('versions') + ', with values that were deleted since'">Old versions</v-tick><v-tick [(value)]="history" [note]="bytes('history') + ', with names, computers and times'">History</v-tick>
              <v-tick [value]="false" off note="made anew when needed">Lookup files</v-tick><v-tick [value]="false" off note="is always emptied first">Log of changes not yet written</v-tick>
              <v-tick [(value)]="logs" note="what was done, by whom, when">Audit trail and other logs</v-tick><v-tick [(value)]="crashes" note="only for asking for help">Crash reports</v-tick>
              <h2 class="gap">In parts</h2>
              <div class="line"><v-tick [(value)]="cut">Cut into parts of</v-tick><v-pick name="Size of the parts" [of]="[[10, '10 MB'], [25, '25 MB, for mail'], [100, '100 MB'], [1000, '1 GB'], [4000, '4 GB, for older disks']]" [(value)]="part" /></div>
              <p class="mut">Parts are called {{ name() }}-1-of-n.pkg.vcol. All are needed to unpack.</p>
            </section>
            <section><h2>Who gets this file can see</h2>
              <p>every row, with all its columns</p>
              @if (versions()) {
                <p class="amb">values that were changed or deleted</p><button type="button" class="link" (click)="versions.set(false)">Leave old versions out</button>
              }
              @if (history()) {
                <p class="amb">who changed what, on which computer, when</p>
              }
              <p>formulas of the pages</p>
              <h2 class="gap">Protect it</h2>
              <v-tick [(value)]="repair" note="small damage on the way can be mended">Room for repairs, 5 %</v-tick>
              <p class="mut">A password: protect the data file first ("Protect" in the Archive window). A protected file stays protected in the package.</p>
            </section>
          </div>
        }
        @case ('pages') {
          <div class="head"><h1>Pass on only the pages</h1><span class="mut">A new file with just the rows and columns that are needed.</span></div>
          <div class="two">
            <section><h2>Which pages</h2>
              @for (o of give(); track o.number) {
                <v-tick [value]="taken().has(o.number)" (valueChange)="turn(o.number, $event)">{{ d.title(o) }}</v-tick>
              }
            </section>
            <section><h2>How much of the data</h2><v-choice name="How much of the data" [of]="[['sums', 'Already summed up', 'choices work, &quot;Show the rows&quot; does not'], ['rows', 'The rows, without columns nobody needs', 'everything works, single rows can be read']]" [(value)]="how" /></section>
          </div>
          <h2 class="gap">What the new file holds</h2>
          @if (needs.value(); as p) {
            <table class="plain"><thead><tr><th>Column</th><th>In the new file</th><th>Why</th></tr></thead><tbody>
              @for (c of p.columns; track $index) {
                <tr><td>{{ c.name }} <span class="mut">{{ c.table }}</span></td><td [class]="c.goes === 'no' ? 'mut' : c.goes === 'sums' ? 'amb' : 'grn'">{{ c.goes === 'yes' ? 'yes' : c.goes === 'sums' ? 'only in sums' : 'no' }}</td><td class="mut">{{ c.why }}</td></tr>
              }
            </tbody></table>
            <p class="gap">{{ count(p.rows) }} lines instead of {{ count(p.of) }} rows.</p>
            @for (l of p.left_out; track $index) {
              <div class="note gap"><b>"{{ l.block }}" is left out of the new page.</b><span>{{ l.why }}</span></div>
            }
          } @else if (needs.error(); as e) {
            <div class="note">{{ e.message }}</div>
          } @else if (taken().size) {
            <p class="wait">Looking what the pages need ..</p>
          } @else {
            <p class="mut">Choose at least one page.</p>
          }
        }
        @case ('programs') {
          <div class="head"><h1>For other programs</h1><span class="mut">Values only: formulas, pages and links stay here.</span></div>
          <div class="line"><span [style]="'width: 90px'">What</span><v-pick name="What" [of]="things()" [value]="thing()" (valueChange)="thing.set($any($event))" /></div>
          <h3 class="gap">Kind</h3><v-choice name="Kind" [of]="[['xlsx', 'Spreadsheet', '.xlsx; colours by rules go along'], ['csv', 'CSV', 'text, one line for each row'], ['parquet', 'Parquet', 'columns with their types'], ['jsonl', 'JSON lines', 'one object in each line']]" [(value)]="kind" />
          @if (kind() === 'xlsx' && rows() > 1048575) {
            <div class="note gap">A sheet of a spreadsheet holds 1,048,576 lines. These are {{ count(rows()) }} rows: take CSV or Parquet, or filter first.</div>
          }
        }
      }
    </div>
    <div class="foot"><span class="said">{{ said() }}</span>
      @if (way() === '') {
        <button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" (click)="go('whole')">Next: the package</button>
      } @else {
        <button type="button" class="btn" (click)="go('')">Back</button><button type="button" class="btn main" [disabled]="!ready()" (click)="make()">{{ way() === 'whole' ? 'Make the package' : way() === 'pages' ? 'Make the file' : 'Export' }}</button>
      }
    </div>
  `,
})
export class Share {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  readonly u = input.required<DatasetUse>();
  readonly want = input<Want>('');
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  protected readonly ways = WAYS;
  protected readonly count = count;
  protected readonly size = size;
  protected readonly way = linkedSignal<Want>(() => this.want());
  protected readonly tablesWord = computed(() => this.u().d()!.tables().map((t) => `${t.name} ${plural(t.rows, 'row')}`).join(', '));
  private readonly config = resource({ params: () => this.u().d()!.place, loader: ({ params }) => this.link.use<{ readonly files?: readonly (ConfigFile & { readonly of?: string })[] }>('config', params, { do: 'list' }).catch(() => ({ files: [] })) });
  private readonly mine = computed(() => (this.config.value()?.files ?? []).filter((f) => f.of === this.u().d()!.name));
  protected readonly beside = computed(() => {
    const d = this.u().d()!;
    return this.mine().map((f) => ({ name: f.name, bytes: f.bytes, word: ({ pages: 'pages and sheets', programs: 'programs and rights', versions: 'old versions', history: 'history' } as Readonly<Record<string, string>>)[f.kind] ?? f.kind, what: f.kind === 'pages' ? `${plural(d.pages().length, 'page')}, ${plural(d.sheets().length, 'sheet')}, ${plural(d.summaries().length, 'summary', 'summaries')}, ${plural(d.inputs().length, 'input')}` : f.kind === 'versions' ? 'with values deleted since' : f.kind === 'history' ? 'names, computers, times' : '' }));
  });
  protected bytes(kind: string): string {
    return size(this.mine().filter((f) => f.kind === kind).reduce((a, f) => a + f.bytes, 0));
  }
  // the package
  protected readonly name = linkedSignal(() => this.u().d()!.name.replace(/\.vcol$/, ''));
  protected readonly versions = signal(false);
  protected readonly history = signal(false);
  protected readonly logs = signal(false);
  protected readonly crashes = signal(false);
  protected readonly repair = signal(true);
  protected readonly cut = signal(false);
  protected readonly part = signal(25);
  // the pages
  protected readonly give = computed(() => [...this.u().d()!.pages(), ...this.u().d()!.sheets()]);
  protected readonly taken = linkedSignal<ReadonlySet<number>>(() => new Set(this.u().d()!.pages().slice(0, 1).map((p) => p.number)));
  protected readonly how = signal<'sums' | 'rows'>('sums');
  protected readonly needs = resource({
    params: () => (this.way() === 'pages' && this.taken().size ? { objects: [...this.taken()], how: this.how() } : undefined),
    loader: ({ params: p, abortSignal }) => this.u().d()!.ask<PartOf>({ do: 'part', ...p, dry: true }, { stop: abortSignal }),
  });
  protected turn(n: number, on: boolean): void {
    this.taken.update((s) => {
      const x = new Set(s);
      if (on) x.add(n);
      else x.delete(n);
      return x;
    });
  }
  // other programs
  protected readonly things = computed(() => [...this.u().d()!.tables().map((t) => [`t:${t.name}`, `table ${t.name}`] as const), ...this.u().d()!.sheets().map((s) => [`s:${s.number}`, `sheet ${this.u().d()!.title(s)}`] as const)]);
  protected readonly thing = linkedSignal(() => this.things()[0]?.[0] ?? '');
  protected readonly kind = signal<'xlsx' | 'csv' | 'parquet' | 'jsonl'>('xlsx');
  protected readonly rows = computed(() => (this.thing().startsWith('t:') ? (this.u().d()!.table(this.thing().slice(2))?.rows ?? 0) : 0));
  protected readonly ready = computed(() => (this.way() === 'whole' ? !!this.name().trim() : this.way() === 'pages' ? this.needs.hasValue() : !!this.thing() && !(this.kind() === 'xlsx' && this.rows() > 1048575)));
  protected readonly said = computed(() => ({ '': 'Share: nothing is made yet', whole: `${this.name()}.pkg.vcol, nothing is made yet`, pages: `a new file; ${this.u().d()!.name} stays as it is`, data: '', paper: '', programs: 'nothing is made yet' })[this.way()]);
  constructor() {
    effect(() => this.u().status.set(this.said()));
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
  protected async go(w: Want): Promise<void> {
    const u = this.u();
    if (w === 'paper') {
      const o = u.d()!.pages()[0];
      if (!o) return this.shell.say('There is no page yet');
      u.show(o);
      const v = u.draft();
      if (v && 'paper' in v) v.paper.set(true);
      return;
    }
    if (w === 'data') {
      const to = await this.ask(`${this.name()}-data.vcol`, '.vcol');
      if (to && (await u.job(`Copy ${u.d()!.name}`, (stop, on) => u.d()!.ask({ do: 'copy' }, { to, stop, on: (p) => on(p.done, p.total) }).then(() => true)))) this.shell.say(`${nameOf(to.path)} is made`);
      return;
    }
    this.way.set(w);
  }
  private ask(first: string, end: string): Promise<Place | undefined> {
    return chooseFile(this.shell, { title: 'Where should it be?', want: 'new', first, end, button: 'Make it' });
  }
  protected async make(): Promise<void> {
    const u = this.u();
    const d = u.d()!;
    if (this.way() === 'whole') {
      const to = await this.ask(`${this.name().trim()}.pkg.vcol`, '.pkg.vcol');
      if (!to) return;
      const logs = this.logs() ? (this.crashes() ? 'all' : true) : false;
      const r = await u.job(`Package ${nameOf(to.path)}`, (stop, on) => this.link.use<{ written: readonly string[]; bytes: number }>('package', d.place, { do: 'pack', versions: this.versions(), history: this.history(), ...(logs ? { logs } : {}), ...(this.repair() ? { repair: 5 } : {}), ...(this.cut() ? { part: this.part() * 1e6 } : {}) }, { to, stop, on: (p) => on(p.done, p.total) }));
      if (!r) return;
      this.close();
      this.shell.say(`${r.written.length > 1 ? plural(r.written.length, 'part') : nameOf(to.path)} made, ${size(r.bytes)}`);
    } else if (this.way() === 'pages') {
      const to = await this.ask(`${this.name()}-pages.vcol`, '.vcol');
      if (!to) return;
      if (await u.job(`Make ${nameOf(to.path)}`, (stop, on) => d.ask({ do: 'part', objects: [...this.taken()], how: this.how() }, { to, stop, on: (p) => on(p.done, p.total) }).then(() => true))) {
        this.close();
        this.shell.say(`${nameOf(to.path)} is made`);
      }
    } else {
      const [k, rest] = [this.thing()[0], this.thing().slice(2)];
      const s = k === 's' ? d.object('sheet', Number(rest)) : null;
      const what = s ? { table: s.text.table, steps: d.whole(s.text.steps ?? []), formats: s.text.formats ?? [], parameters: d.parameters() } : { table: rest };
      const to = await this.ask(`${s ? d.title(s) : rest}.${this.kind()}`, `.${this.kind()}`);
      if (!to || ending(to.path) !== this.kind()) return;
      const r = await u.job(`Export ${nameOf(to.path)}`, (stop, on) => d.ask<{ rows: number }>({ do: 'out', kind: this.kind(), ...what }, { to, stop, on: (p) => on(p.done, p.total) }));
      if (r) this.shell.say(`${plural(r.rows, 'row')} are in ${nameOf(to.path)}`);
    }
  }
}
