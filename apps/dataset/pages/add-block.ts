import { Component, computed, input } from '@angular/core';
import { LendSide } from '../../../packages/common/frame/lend';
import { Icon } from '../../../packages/common/ui/icon';
import type { IconName } from '../../../packages/common/ui/icons';
import { Block, Dataset } from '../model';
import type { PageDraft } from './page';

/** Its number until it stands on the page. */
export const NEW = 99999;
/** Columns that may hold pictures: whatever is neither a number, a date nor text. */
export const pictures = (d: Dataset): readonly (readonly [string, string])[] => d.tables().flatMap((t) => t.columns.filter((c) => c.type === 'any' || c.type === 'object').map((c) => [t.name, c.name] as const));
/** What a new block of this kind begins with. */
export function firstOf(d: Dataset, kind: string): Block {
  const s = d.summaries()[0];
  const t = d.table(s?.text.table ?? '') ?? d.tables()[0];
  const y = s ? { summary: s.number } : { do: 'count' };
  const date = t?.columns.find((c) => c.type.startsWith('date'));
  const text = d.known(t?.name ?? '').find((c) => c.type === 'text');
  const x = date ? { column: date.name, unit: 'month' } : (text?.name ?? t?.columns[0]?.name ?? '');
  const base = { id: NEW, width: 6, kind };
  switch (kind) {
    case 'number':
      return { ...base, width: 4, summary: s?.number ?? 0 };
    case 'chart':
      return { ...base, width: 12, table: t?.name ?? '', chart: { kind: date ? 'line' : 'bar', x, y } };
    case 'cross':
      return { ...base, width: 12, table: t?.name ?? '', down: [text?.name ?? t?.columns[0]?.name ?? ''], across: date ? [{ column: date.name, unit: 'quarter' }] : [], values: [y], totals: true };
    case 'sheet':
      return { ...base, width: 12, sheet: d.sheets()[0]?.number ?? 0, count: 10 };
    case 'input':
      return { ...base, width: 4, input: d.inputs()[0]?.number ?? 0 };
    case 'calculation':
      return { ...base, lines: s ? [{ name: s.name, title: d.title(s), summary: s.number, ...(s.text.look ? { look: s.text.look } : {}) }] : [] };
    case 'whatif':
      return { ...base, rows: { input: d.inputs()[0]?.number ?? 0, from: 0, to: 0.2, step: 0.05 }, of: s?.number ?? 0 };
    case 'picture':
      return { ...base, table: pictures(d)[0]?.[0] ?? '', column: pictures(d)[0]?.[1] ?? '', row: {} };
    case 'text':
      return { ...base, width: 12, text: '' };
    default:
      return { ...base, width: 12 };
  }
}
const KINDS: readonly (readonly [string, readonly (readonly [string, string, string, IconName])[]])[] = [
  ['Numbers and charts', [['number', 'Number', 'one summary, with the change since before', 'sigma'], ['chart', 'Chart', '16 forms', 'chart'], ['sheet', 'Table', 'a sheet, or some columns', 'rowsv'], ['cross', 'Pivot table', 'rows by columns, with totals', 'grid']]],
  ['For the reader', [['choice', 'Choice', 'city, period, range, search', 'filter'], ['input', 'Input', 'a value to try out', 'input'], ['calculation', 'Calculation', 'named lines that build on each other', 'lines'], ['whatif', 'What if', 'one result for each value of an input', 'half']]],
  ['Around them', [['text', 'Text', 'headings, lists, numbers in a sentence', 'text'], ['picture', 'Picture', 'one from a column with pictures', 'pic'], ['line', 'Line', 'a thin line across the page', 'more']]],
];
@Component({
  selector: 'd-add-block',
  imports: [LendSide, Icon],
  host: { class: 'sheet', '[style.flex]': '1' },
  template: `
    <ng-template vSide="" />
    <div class="body">
      <div class="head"><h1>Add a block</h1><span class="mut">Choose what it is, its settings come next.</span></div>
      <div class="three">
        @for (g of kinds; track g[0]) {
          <div><h2>{{ g[0] }}</h2>
            @for (k of g[1]; track k[0]) {
              <button type="button" class="box pad gap" [style]="'display: flex; gap: 14px; width: 100%'" [disabled]="!!missing(k[0])" (click)="take(k[0])"><v-icon [name]="k[3]" /><span><b>{{ k[1] }}</b><br /><span class="mut">{{ missing(k[0]) || k[2] }}</span></span></button>
            }
          </div>
        }
      </div>
      @if (have().length) {
        <h2 class="gap">Or a copy of a block you have</h2>
        @for (h of have(); track $index) {
          <button type="button" class="stepline" (click)="v().put(h.b)"><v-icon name="copy" /><span class="cut">{{ h.title }}</span><span class="mut">{{ h.b.kind === 'cross' ? 'pivot table' : (h.b.chart?.kind ?? h.b.kind) }}, {{ h.page }}</span></button>
        }
      }
      <p class="mut gap">One line of the page is 12 columns wide, a block takes 3, 4, 6, 8 or 12.</p>
    </div>
    <div class="foot"><span class="said">{{ v().title() }}: choose a block</span><button type="button" class="btn" (click)="v().adding.set(false)">Cancel</button></div>
  `,
})
export class AddBlock {
  readonly v = input.required<PageDraft>();
  protected readonly kinds = KINDS;
  protected missing(k: string): string {
    const d = this.v().d;
    if (k === 'number' || k === 'calculation') return d.summaries().length ? '' : 'make a summary first';
    if (k === 'sheet') return d.sheets().length ? '' : 'save a sheet first';
    if (k === 'input') return d.inputs().length ? '' : 'make an input first, at the left';
    if (k === 'whatif') return d.inputs().length && d.summaries().length ? '' : 'needs an input and a summary';
    if (k === 'picture') return pictures(d).length ? '' : 'no table has a column with pictures';
    return d.tables().length || k === 'text' || k === 'line' ? '' : 'there is no table';
  }
  protected readonly have = computed(() => this.v().d.pages().flatMap((p) => p.text.rows.flat().filter((b) => ['chart', 'cross', 'sheet', 'number'].includes(b.kind)).map((b) => {
    const { id: _, ...rest } = b;
    return { b: { ...rest, without: [] }, title: this.v().titleOf(b), page: this.v().d.title(p) };
  })).slice(0, 30));
  protected take(kind: string): void {
    const v = this.v();
    if (kind === 'choice') {
      v.adding.set(false);
      void import('./page-sides').then((m) => v.u.shell.window(m.ChoiceEditor, { v, first: null }));
    } else if (kind === 'line') v.put({ ...firstOf(v.d, kind), id: -1 });
    else {
      v.adding.set(false);
      v.edits.set(firstOf(v.d, kind));
    }
  }
}
