import { Component, computed, effect, input, resource, signal } from '@angular/core';
import { count, plural } from '../../../packages/common/data';
import { Col, List } from '../../../packages/common/ui/list';
import type { SheetOf, Table } from '../model';
import type { DatasetUse } from '../spreadsheet';
import { fitOf } from './links';

interface Lookup {
  readonly t: Table;
  readonly finds: string;
  readonly gives: string;
  readonly used: readonly string[];
}
const WAYS: readonly { readonly title: string; readonly note: string; readonly look: string; readonly found: string; readonly rows: readonly (readonly [string, string])[]; readonly formula: string }[] = [
  { title: 'Exactly', note: 'for names, numbers of shops, codes', look: '3', found: 'Lyon', rows: [['1', 'Oslo'], ['2', 'Berlin'], ['3', 'Lyon'], ['4', 'Porto']], formula: 'XLOOKUP([shop], shops[shop], shops[city])' },
  { title: 'From .. on', note: 'for steps: prices, points, ages', look: '4.45', found: 'middle', rows: [['1.00', 'cheap'], ['3.00', 'middle'], ['7.00', 'dear']], formula: 'XLOOKUP([price], bands[from], bands[band], "", -1)' },
  { title: 'Up to', note: 'for limits: weight and postage', look: '4.45', found: 'small box', rows: [['2.00', 'letter'], ['5.00', 'small box'], ['20.00', 'box']], formula: 'XLOOKUP([kg], post[up_to], post[as], "", 1)' },
  { title: 'With signs for "anything"', note: 'for parts of a word: * and ?', look: 'Ber*', found: '2', rows: [['Oslo', '1'], ['Berlin', '2'], ['Lyon', '3']], formula: 'XLOOKUP("Ber*", shops[city], shops[shop], "", 2)' },
];
/** Small tables in which others look something up. They are ordinary tables: only their use makes them so. */
@Component({
  selector: 'd-lookups',
  imports: [List],
  template: `
    @let d = u().d()!;
    <div class="body">
      <div class="head"><h1>Lookup tables</h1><span class="mut">Small tables in which others look something up.</span><span class="end"><button type="button" class="btn" (click)="u().paste('')">New lookup table</button></span></div>
      <v-list name="Lookup tables" whole [rows]="all()" [cols]="cols" [(chosen)]="chosen" (opened)="u().table($event.t.name)" none="No table is looked into yet. A link, a step &quot;Look up&quot; or XLOOKUP in a formula makes one." />
      @if (one(); as x) {
        <h2 class="gap">Where {{ x.t.name }} is used</h2>
        @for (l of x.used; track l) {
          <p>{{ l }}</p>
        }
        @for (f of fits.value() ?? []; track $index) {
          <p [class]="f.alone || f.twice ? 'amb' : 'grn'">{{ f.from }}: {{ f.alone ? count(f.alone) + ' of ' + plural(f.rows, 'row') + ' find nothing' : 'every value is found' }}{{ f.twice ? ', ' + count(f.twice) + ' stand there twice' : '' }}</p>
        }
        <p class="mut gap">Change a cell there, and every sheet and chart that uses it follows at once.</p>
      }
      <h2 class="gap">How a value is found <span class="mut">the same four ways for the step, the formula and the link</span></h2>
      <div class="two">
        @for (w of ways; track w.title) {
          <section class="box pad"><h3>{{ w.title }}</h3><p class="mut">{{ w.note }}</p>
            <div class="two gap"><p>{{ w.look }} <span class="mut">gives</span>&ngsp;<b>{{ w.found }}</b></p><table class="plain">@for (r of w.rows; track $index) {<tr [style.background]="r[1] === w.found ? 'var(--cho)' : null"><td>{{ r[0] }}</td><td>{{ r[1] }}</td></tr>}</table></div>
            <p class="mono text gap">{{ w.formula }}</p>
          </section>
        }
      </div>
      <p class="mut gap">Capital letters do not count. A space too many at the end does, and the check says so. The numbers here are examples.</p>
    </div>
    <div class="foot"><span class="said">{{ all().length }} of the {{ plural(d.tables().length, 'table') }}</span><button type="button" class="btn" (click)="u().import()">Import a list</button><button type="button" class="btn main" [disabled]="!one()" (click)="u().table(one()!.t.name)">Open it</button></div>
  `,
})
export class Lookups {
  readonly u = input.required<DatasetUse>();
  protected readonly count = count;
  protected readonly plural = plural;
  protected readonly ways = WAYS;
  protected readonly chosen = signal<ReadonlySet<Lookup>>(new Set());
  protected readonly one = computed(() => [...this.chosen()].map((c) => this.all().find((x) => x.t.name === c.t.name)).find((x) => x) ?? this.all()[0] ?? null);
  protected readonly all = computed<readonly Lookup[]>(() => {
    const d = this.u().d()!;
    return d.tables().flatMap((t) => {
      const links = d.links().filter((l) => l.text.to[0] === t.name);
      const used: string[] = links.map((l) => `link ${l.text.from[0]}.${l.text.from[1]}`);
      const keys = new Set(links.map((l) => l.text.to[1]));
      const gives = new Set<string>();
      const steps = (name: string, s: SheetOf['steps']): void => {
        for (const x of s ?? []) if (x.do === 'lookup' && x['table'] === t.name) {
          used.push(name);
          for (const [, far] of (x['on'] as [string, string][] | undefined) ?? []) keys.add(far);
          for (const c of (x['take'] as string[] | undefined) ?? []) gives.add(c);
        } else if (typeof x['formula'] === 'string') {
          const m = new RegExp(`LOOKUP\\([^,]+,\\s*${t.name}\\[([^\\]]+)\\]\\s*,\\s*${t.name}\\[([^\\]]+)\\]`, 'iu').exec(x['formula']);
          if (m) (used.push(name), keys.add(m[1]!), gives.add(m[2]!));
        }
      };
      for (const s of d.sheets()) steps(`sheet "${d.title(s)}"`, s.text.steps);
      for (const p of d.pages()) for (const b of p.text.rows.flat()) steps(`page "${d.title(p)}"`, b.steps);
      return used.length ? [{ t, finds: [...keys].join(' and '), gives: [...(gives.size ? gives : t.columns.map((c) => c.name).filter((c) => !keys.has(c)))].join(', '), used: [...new Set(used)] }] : [];
    });
  });
  protected readonly cols: readonly Col<Lookup>[] = [{ title: 'Table', text: (x) => x.t.name, look: 'teal' }, { title: 'Finds by', text: (x) => x.finds }, { title: 'Gives', text: (x) => x.gives, look: 'mut' }, { title: 'Rows', text: (x) => count(x.t.rows), look: 'num', right: true, width: 90 }, { title: 'Used by', text: (x) => x.used.join(', '), look: 'mut', grow: 2 }];
  protected readonly fits = resource({
    params: () => this.one()?.t.name,
    loader: ({ params: t, abortSignal }) => Promise.all(this.u().d()!.links().filter((l) => l.text.to[0] === t).map(async (l) => ({ from: `${l.text.from[0]}.${l.text.from[1]}`, ...(await fitOf(this.u().d()!, l.text.from, l.text.to, abortSignal)) }))),
  });
  constructor() {
    effect(() => this.u().status.set(plural(this.all().length, 'lookup table')));
  }
}
