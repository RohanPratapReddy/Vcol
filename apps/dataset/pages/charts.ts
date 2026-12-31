import { Component, computed, inject, input, signal, untracked } from '@angular/core';
import { plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Pick, Seg } from '../../../packages/common/ui/parts';
import { Block, Obj } from '../model';
import type { DatasetUse } from '../spreadsheet';
import { BlockView } from './block';
import { ChartFrom } from './chart-from';
import { formWord } from './new-block';
import { PageDraft } from './page';

/** Every chart and pivot table of the file, drawn small, with the page it stands on. */
@Component({
  selector: 'd-charts',
  imports: [BlockView, Seg, Pick],
  template: `
    @let d = u().d()!;
    <div class="body">
      <div class="head"><h1>Charts</h1><span class="mut">everything drawn from {{ d.name }}</span><span class="end"><button type="button" class="btn" (click)="fresh()">New chart</button></span></div>
      <div class="line"><input #q class="field" type="search" placeholder="Find a chart" aria-label="Find a chart" [value]="text()" (input)="text.set(q.value)" /><v-seg name="Which" [width]="100" [of]="[['all', 'all'], ['chart', 'charts'], ['cross', 'pivot tables']]" [(value)]="kind" /><span class="end mut">Sort by</span><v-pick name="Sort by" [of]="[['page', 'page'], ['title', 'title']]" [(value)]="by" /></div>
      <div class="three gap">
        @for (x of shown(); track x.key) {
          <section class="box pad" tabindex="0" (dblclick)="large(x)" (keydown.enter)="large(x)" (keydown.e)="edit(x)" (keydown.p)="copy(x)">
            <p class="mut">{{ x.word }}, page {{ d.title(x.page) }}</p>
            <div [style]="'max-height: 260px; overflow: hidden'"><d-block [v]="x.v" [b]="x.b" /></div>
            <div class="line gap"><button type="button" class="link" (click)="large(x)">Open the page</button><button type="button" class="link" (click)="edit(x)">Change</button><button type="button" class="link" (click)="copy(x)">Put it on a page</button></div>
          </section>
        } @empty {
          <p class="mut">No chart yet.</p>
        }
      </div>
      <p class="small gap">Enter: open it. E: change it. P: put a copy on a page.</p>
    </div>
    <div class="foot"><span class="said">{{ plural(all().length, 'chart') }}</span></div>
  `,
})
export class Charts {
  readonly u = input.required<DatasetUse>();
  private readonly shell = inject(Shell);
  protected readonly plural = plural;
  protected readonly text = signal('');
  protected readonly kind = signal<'all' | 'chart' | 'cross'>('all');
  protected readonly by = signal<'page' | 'title'>('page');
  protected readonly all = computed(() => this.u().d()!.pages().flatMap((page) => {
    const v = untracked(() => new PageDraft(this.u(), this.u().d()!, page));
    return v.blocks().filter((b) => b.kind === 'chart' || b.kind === 'cross').map((b) => ({ key: `${page.number}.${b.id}`, page, v, b, title: v.titleOf(b), word: b.kind === 'cross' ? 'pivot table' : formWord(b.chart?.kind ?? '') }));
  }));
  protected readonly shown = computed(() => {
    const q = this.text().trim().toLowerCase();
    const l = this.all().filter((x) => (this.kind() === 'all' || x.b.kind === this.kind()) && `${x.title} ${x.word}`.toLowerCase().includes(q));
    return this.by() === 'title' ? l.sort((a, b) => a.title.localeCompare(b.title)) : l;
  });
  private open(x: { readonly page: Obj<'page'> }): PageDraft | null {
    this.u().show(x.page);
    const v = this.u().draft();
    return v instanceof PageDraft ? v : null;
  }
  protected large(x: { readonly page: Obj<'page'>; readonly b: Block }): void {
    const v = this.open(x);
    if (x.b.kind === 'chart') v?.large.set(x.b.id);
  }
  protected edit(x: { readonly page: Obj<'page'>; readonly b: Block }): void {
    const v = this.open(x);
    this.u().make();
    v?.selected.set(x.b.id);
    v?.edits.set(x.b);
  }
  protected copy(x: { readonly b: Block }): void {
    const { id: _, without: _w, ...b } = x.b;
    void this.u().toPage(b);
  }
  protected fresh(): void {
    const t = this.u().d()!.tables()[0];
    if (t) void this.shell.window(ChartFrom, { u: this.u(), table: t.name, steps: [], columns: [] });
  }
}
