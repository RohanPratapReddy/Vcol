import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { count, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Col, List } from '../../../packages/common/ui/list';
import { nameOf } from '../../../packages/common/wire/link';
import type { DatasetUse } from '../spreadsheet';
import { Cls, Val, shown } from '../values';

interface InCell {
  /** What lies in the cell: dataset, database, archive, package, versions, files; '' when it is no Vcol file. */
  readonly kind: string;
  readonly bytes: number;
  readonly level: number;
  readonly tables: readonly { readonly name: string; readonly rows: number; readonly columns: readonly { readonly name: string; readonly type: Cls }[] }[];
}
/** A Vcol file that lies in a cell, read only. Nothing in it can start by itself. */
@Component({
  selector: 'd-nested',
  imports: [List],
  template: `
    <div class="part line"><b>{{ table() }}</b><span class="mut">&gt;</span><span>row {{ count(row() + 1) }}</span><span class="mut">&gt;</span><b>{{ column() }}</b><span class="mut">{{ found.value()?.kind ? found.value()!.kind + ', ' + size(found.value()!.bytes) + ', read only' : '' }}</span>
      <span class="end"><button type="button" class="btn" [disabled]="!found.value()" (click)="out()">Take out</button>&ngsp;<button type="button" class="btn" [disabled]="!d.writable()" (click)="back()">Put a changed one back</button></span></div>
    @if (found.error(); as e) {
      <div class="body"><div class="note">{{ e.message }}</div></div>
    } @else if (found.value(); as f) {
      @if (!f.kind) {
        <div class="body"><div class="center"><h2>There is no Vcol file in this cell</h2><p>{{ size(f.bytes) }} of something else. "Take out" makes a file of it.</p></div></div>
      } @else {
        <div class="views" role="tablist">
          @for (t of f.tables; track t.name) {
            <button type="button" role="tab" [attr.aria-selected]="t.name === inner()" (click)="picked.set(t.name)">{{ t.name }} <span class="mut">{{ count(t.rows) }}</span></button>
          }
        </div>
        @if (!f.tables.length) {
          <div class="body"><p class="mut">It holds no tables. Take it out to look at it with the window for {{ f.kind }}.</p></div>
        } @else {
          <v-list [style]="'flex: 1; min-height: 0'" [name]="inner()" [picks]="false" [rows]="rows.value()?.rows ?? []" [cols]="cols()" none="Reading .." />
          <div class="foot"><span class="said">Rows {{ count(at() + 1) }} to {{ count(at() + (rows.value()?.rows?.length ?? 0)) }} of {{ count(total()) }}</span><button type="button" class="btn" [disabled]="!at()" (click)="at.set(at() - 200)">Before</button><button type="button" class="btn" [disabled]="at() + 200 >= total()" (click)="at.set(at() + 200)">Next</button></div>
        }
      }
    }
    <div class="foot"><span class="said">Level {{ found.value()?.level ?? 2 }} of at most 8. Who may read this cell may read everything in the file.</span><button type="button" class="btn" (click)="u().table(table())">Back to {{ table() }}</button></div>
  `,
})
export class Nested {
  readonly u = input.required<DatasetUse>();
  readonly table = input.required<string>();
  readonly column = input.required<string>();
  readonly row = input.required<number>();
  private readonly shell = inject(Shell);
  protected readonly count = count;
  protected readonly size = size;
  protected readonly at = signal(0);
  protected readonly picked = signal('');
  protected get d(): NonNullable<ReturnType<DatasetUse['d']>> {
    return this.u().d()!;
  }
  private readonly cell = computed(() => ({ table: this.table(), column: this.column(), row: this.row() }));
  protected readonly found = resource({ params: () => this.cell(), loader: ({ params: p, abortSignal }) => this.d.ask<InCell>({ do: 'cell', ...p }, { stop: abortSignal }) });
  protected readonly inner = computed(() => this.picked() || this.found.value()?.tables[0]?.name || '');
  private readonly one = computed(() => this.found.value()?.tables.find((t) => t.name === this.inner()));
  protected readonly total = computed(() => this.one()?.rows ?? 0);
  protected readonly rows = resource({
    params: () => (this.one() ? { ...this.cell(), inner: this.inner(), start: this.at() } : undefined),
    loader: ({ params: p, abortSignal }) => this.d.ask<{ readonly rows: readonly (readonly Val[])[] }>({ do: 'cell_rows', ...p, count: 200 }, { stop: abortSignal }),
  });
  protected readonly cols = computed<readonly Col<readonly Val[]>[]>(() => (this.one()?.columns ?? []).slice(0, 40).map((c, k) => ({ title: c.name, text: (r) => shown(r[k], c.type), width: 140, ...(c.type === 'number' ? { look: 'num', right: true } : {}) })));
  constructor() {
    effect(() => this.u().status.set(`Looking into row ${count(this.row() + 1)}, read only`));
  }
  protected async out(): Promise<void> {
    const to = await chooseFile(this.shell, { title: 'Take the file out', want: 'new', first: `${this.table()}-${this.row() + 1}.vcol`, button: 'Take out' });
    if (to && (await this.u().job(`Take ${nameOf(to.path)} out`, (stop, on) => this.d.ask({ do: 'cell_out', ...this.cell() }, { to, stop, on: (p) => on(p.done, p.total) }).then(() => true)))) this.shell.say(`${nameOf(to.path)} is there`);
  }
  protected async back(): Promise<void> {
    const from = await chooseFile(this.shell, { title: 'Which file goes into this cell?', end: '.vcol', button: 'Put it back' });
    if (!from || !(await this.u().job(`Put ${nameOf(from.path)} back`, (stop, on) => this.d.ask({ do: 'cell_put', ...this.cell() }, { to: from, stop, on: (p) => on(p.done, p.total) }).then(() => true)))) return;
    this.found.reload();
    this.shell.say('The cell holds the changed file now');
  }
}
