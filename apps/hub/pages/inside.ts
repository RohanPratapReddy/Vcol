import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { count, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Col, List } from '../../../packages/common/ui/list';
import { Path, Seg } from '../../../packages/common/ui/parts';
import { Link, Place, nameOf } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';

interface Facts {
  readonly tables: readonly { readonly name: string; readonly rows: number; readonly columns: readonly { readonly name: string; readonly type: string }[] }[];
}
type Row = readonly (string | number | boolean | null)[];
const STEP = 200;

/** A .vcol file that lies in an archive or a file system: only this one is unpacked, into memory. */
@Component({
  selector: 'h-inside',
  imports: [List, Path, Seg],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body" [style]="'display: flex; flex-direction: column'">
      <v-path [of]="path()" (went)="back()" />
      <div class="note plain"><b>This file lies inside {{ holder() }}. You can look, but not change it here.</b><span>Only this one file was unpacked, into memory. Nothing is left on the disk.</span></div>
      @if (tables().length > 1) {
        <v-seg class="gap" name="Table" [of]="tables()" [(value)]="table" [width]="110" />
      }
      @if (facts.isLoading()) {
        <div class="wait">Unpacking ..</div>
      } @else {
        <v-list class="gap" [style]="'flex: 1'" name="Rows" [height]="40" [cols]="cols()" [rows]="rows.value() ?? []" [picks]="false" none="There are no rows." />
      }
    </div>
    <div class="foot"><span class="said">{{ said() }}</span>
      <button type="button" class="btn" [disabled]="!start()" (click)="start.set(start() - step)">Before</button><button type="button" class="btn" [disabled]="start() + step >= total()" (click)="start.set(start() + step)">Next</button>
      <button type="button" class="btn" (click)="back()">Back to the {{ archive() ? 'archive' : 'files' }}</button><button type="button" class="btn" (click)="compare()">Compare with ..</button><button type="button" class="btn main" (click)="save()">Save outside ..</button></div>
  `,
})
export class InsidePage {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<HomeUse>();
  readonly at = input.required<Place>();
  readonly inside = input.required<string>();
  protected readonly step = STEP;
  protected readonly holder = computed(() => nameOf(this.at().path));
  protected readonly archive = computed(() => this.u().hub.of(this.at())?.what !== 'fs');
  protected readonly path = computed(() => [this.holder(), ...this.inside().split('/')]);
  protected readonly facts = resource({ params: () => ({ at: this.at(), inside: this.inside() }), loader: ({ params: p, abortSignal: stop }) => this.shell.try(() => this.link.use<Facts>('pages', p.at, { do: 'facts', inside: p.inside }, { stop })) });
  protected readonly tables = computed(() => (this.facts.value()?.tables ?? []).map((t) => [t.name, t.name] as const));
  protected readonly table = signal('');
  protected readonly start = signal(0);
  private readonly now = computed(() => this.facts.value()?.tables.find((t) => t.name === this.table()) ?? this.facts.value()?.tables[0]);
  protected readonly total = computed(() => this.now()?.rows ?? 0);
  protected readonly rows = resource({
    params: () => (this.now() ? { table: this.now()!.name, start: this.start() } : undefined),
    loader: async ({ params: p, abortSignal: stop }) => (await this.shell.try(() => this.link.use<{ rows: readonly Row[] }>('pages', this.at(), { do: 'rows', inside: this.inside(), table: p.table, start: p.start, count: STEP }, { stop })))?.rows ?? [],
  });
  protected readonly cols = computed<readonly Col<Row>[]>(() => (this.now()?.columns ?? []).slice(0, 40).map((c, k) => {
    const n = /^(u?int|float|double|decimal|number)/i.test(c.type);
    return { title: c.name, text: (r: Row) => (r[k] === null || r[k] === undefined ? '' : typeof r[k] === 'number' ? count(r[k] as number) : String(r[k])), right: n, look: n ? 'num mono' : '' };
  }));
  protected readonly said = computed(() => (this.total() ? `Rows ${count(this.start() + 1)} to ${count(Math.min(this.total(), this.start() + STEP))} of ${count(this.total())}` : ''));
  constructor() {
    effect(() => {
      this.table();
      this.start.set(0);
    });
    effect(() => this.u().status.set(this.archive() ? 'Opened inside the archive' : 'Opened inside the file system'));
  }
  protected back(): void {
    void this.u().joint.openIn(this.archive() ? 'archive' : 'explorer', this.at());
  }
  protected async save(): Promise<Place | null> {
    const to = await chooseFile(this.shell, { title: 'Save outside', want: 'new', first: nameOf(this.inside()), button: 'Save here' });
    if (!to || !(await this.out(to))) return null;
    this.shell.say(`${nameOf(to.path)} is saved`, 'Open', () => void this.u().joint.open(to));
    void this.u().hub.look();
    return to;
  }
  private out(to: Place): Promise<true | undefined> {
    return this.shell.try(() => this.shell.job('home', `Take ${nameOf(this.inside())} out`, (stop, on) => this.link.use('file', this.at(), { do: 'out', inside: this.inside() }, { to, stop, on: (p) => on(p.done, p.total) }).then(() => true as const)));
  }
  protected async compare(): Promise<void> {
    const other = await chooseFile(this.shell, { title: 'Compare with which file?', end: '.vcol', button: 'Compare' });
    if (!other) return;
    const r = await this.shell.try(() => this.link.use<{ same: boolean; rows?: number; values?: number }>('file', this.at(), { do: 'same', inside: this.inside() }, { to: other }));
    if (r) this.shell.say(r.same ? `${nameOf(other.path)} has the same bytes` : `They differ${r.rows || r.values ? `: ${plural(r.rows ?? 0, 'row')}, ${plural(r.values ?? 0, 'value')}` : ''}`);
  }
}
