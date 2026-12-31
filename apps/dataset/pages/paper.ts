import { Component, computed, input, resource, signal } from '@angular/core';
import { LendSide } from '../../../packages/common/frame/lend';
import { moment } from '../../../packages/common/data';
import { Seg, Tick } from '../../../packages/common/ui/parts';
import { Block, Drawing, unitOf } from '../model';
import { place, shown } from '../values';
import { BlockView } from './block';
import type { PageDraft } from './page';

/** The page as it goes to paper: always light, buttons left out, choices as a line of text. */
@Component({
  selector: 'd-paper',
  host: { class: 'sheet', '[style.flex]': '1' },
  imports: [LendSide, BlockView, Seg, Tick],
  template: `
    <div class="view-main" [style]="'flex-direction: row'">
      <div class="body printed" [style]="'flex: 1; background: var(--bar)'">
        <article class="paperpage" data-theme="light" [class.greys]="grey()" [style.max-width.px]="wide()">
          @for (p of pages(); track p.title) {
            <h1>{{ p.title }}</h1><p class="mut">{{ p.about }}</p>
            @if (choices() && p.said) {
              <p>{{ p.said }}</p>
            }
            <div class="blocks">
              @for (b of p.blocks; track b.id) {
                <div class="dblock" [style.grid-column]="'span ' + b.width"><d-block [v]="p.v" [b]="b" /></div>
              }
            </div>
          }
          @if (from()) {
            <h2 class="gap">Where the numbers come from</h2>
            @for (l of sources(); track $index) {
              <p>{{ l }}</p>
            }
          }
          @if (tables()) {
            @for (t of asTables.value() ?? []; track t.title) {
              <h2 class="gap">{{ t.title }}</h2>
              <table class="plain"><thead><tr>@for (h of t.head; track $index) {<th>{{ h }}</th>}</tr></thead><tbody>@for (r of t.rows; track $index) {<tr>@for (c of r; track $index; let k = $index) {<td [class.num]="k">{{ c }}</td>}</tr>}</tbody></table>
            }
          }
          @if (file()) {
            <p class="mut gap">{{ v().d.name }}, {{ now }}</p>
          }
        </article>
        <p class="mut gap unprinted">A block is never cut between two sheets. Choices stand as a line of text, buttons are left out.</p>
      </div>
      <ng-template vSide="Paper">
        <section class="part"><h3>Size</h3><v-seg name="Size" [width]="80" [of]="[['A4', 'A4'], ['A3', 'A3'], ['letter', 'Letter']]" [(value)]="size" /></section>
        <section class="part"><h3>Direction</h3><v-seg name="Direction" [width]="110" [of]="[['portrait', 'upright'], ['landscape', 'across']]" [(value)]="way" /></section>
        <section class="part"><h3>What to print</h3><v-seg name="What to print" [width]="86" [of]="whats()" [(value)]="what" /></section>
        <section class="part"><h3>Also</h3><v-tick [(value)]="choices">Choices, as a line of text</v-tick><v-tick [(value)]="from">Where the numbers come from</v-tick><v-tick [(value)]="tables">Charts as tables, too</v-tick><v-tick [(value)]="file">File and day</v-tick></section>
        <section class="part"><h3>Colours</h3><v-seg name="Colours" [width]="110" [of]="[[false, 'as on screen'], [true, 'grey']]" [(value)]="grey" /></section>
        <section class="part"><p class="small">Paper is always light. A PDF is made by the browser: choose "Save as PDF" there. Size and direction are proposed to the window of the printer, which counts in the end.</p></section>
      </ng-template>
    </div>
    <div class="foot"><span class="said">Print: {{ size() }}</span><button type="button" class="btn" (click)="v().paper.set(false)">Cancel</button><button type="button" class="btn main" (click)="print()">Print</button></div>
  `,
})
export class Paper {
  readonly v = input.required<PageDraft>();
  protected readonly now = moment(Date.now());
  protected readonly size = signal<'A4' | 'A3' | 'letter'>('A4');
  protected readonly way = signal<'portrait' | 'landscape'>('portrait');
  protected readonly what = signal<'page' | 'block'>('page');
  protected readonly choices = signal(true);
  protected readonly from = signal(true);
  protected readonly tables = signal(false);
  protected readonly file = signal(true);
  protected readonly grey = signal(false);
  protected readonly wide = computed(() => ({ A4: [794, 1123], A3: [1123, 1587], letter: [816, 1056] })[this.size()][this.way() === 'portrait' ? 0 : 1]!);
  protected readonly whats = computed(() => [['page', 'this page'], ...(this.v().block() ? [['block', 'one block']] : [])] as unknown as (readonly ['page' | 'block', string])[]);
  private readonly blocks = computed<readonly Block[]>(() => (this.what() === 'block' && this.v().block() ? [{ ...this.v().block()!, width: 12 }] : this.v().blocks()));
  protected readonly pages = computed(() => {
    const v = this.v();
    return [{ v, title: v.title(), about: v.text().about ?? '', blocks: this.blocks(), said: v.choices().map((c) => `${c.title ?? c.column[1]}: ${v.wordOf(c)}`).join('. ') }];
  });
  protected readonly sources = computed(() => {
    const v = this.v();
    const used = new Set(JSON.stringify(this.blocks()).match(/"summary":\d+/g)?.map((x) => Number(x.slice(10))) ?? []);
    return [...v.d.summaries().filter((s) => used.has(s.number)).map((s) => `${v.d.title(s)}: ${s.text.formula.replace(/^=/, '')}, rows of ${s.text.table}.`), ...[...new Set(this.blocks().flatMap((b) => (b.table ? [b.table] : [])))].map((t) => `Table ${t}: ${v.d.table(t)?.rows ?? 0} rows.`)];
  });
  protected readonly asTables = resource({
    params: () => (this.tables() ? this.blocks().filter((b) => b.kind === 'chart') : undefined),
    loader: ({ params, abortSignal }) => Promise.all(params.map(async (b) => {
      const v = this.v();
      const d = (await v.run<Drawing>(b, { stop: abortSignal })).answer;
      const unit = v.unitFor(b) ?? unitOf(b.chart?.x);
      return { title: v.titleOf(b), head: ['', ...(d.series ?? []).map((s) => place(s.name))], rows: (d.x?.values ?? []).map((x, k) => [place(x, unit), ...(d.series ?? []).map((s) => shown(s.values[k], 'number', { places: 2 }))]) };
    })),
  });
  protected print(): void {
    // the page may not bring styles of its own: a constructed sheet is allowed, an inline one is not
    const s = new CSSStyleSheet();
    s.replaceSync(`@page { size: ${this.size()} ${this.way()}; margin: 14mm; }`);
    document.adoptedStyleSheets = [...document.adoptedStyleSheets, s];
    addEventListener('afterprint', () => (document.adoptedStyleSheets = document.adoptedStyleSheets.filter((x) => x !== s)), { once: true });
    window.print();
  }
}
