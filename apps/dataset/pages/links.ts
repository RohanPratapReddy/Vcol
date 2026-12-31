import { Component, computed, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { LendSide } from '../../../packages/common/frame/lend';
import { count, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { Kv, Pick } from '../../../packages/common/ui/parts';
import { Dataset, Far, Obj, Table } from '../model';
import { Grid, GridCol } from '../grid';
import { Rows } from '../rows';
import type { DatasetUse } from '../spreadsheet';
import { SIGN } from '../values';

/** How two columns fit: counted by the engine, nothing is guessed. */
export interface Fit {
  readonly rows: number;
  readonly alone: number;
  readonly there: number;
  readonly without: number;
  readonly twice: number;
}
export async function fitOf(d: Dataset, from: Far, to: Far, stop?: AbortSignal): Promise<Fit> {
  const n = (table: string, steps: readonly unknown[]): Promise<number> => d.rowsOf(table, steps, { start: 0, count: 1, total: true, stop }).then((g) => g.total ?? 0);
  const full = (c: string): object => ({ do: 'filter', where: { column: c, is: 'not_blank' } });
  const [rows, there, met, one] = await Promise.all([
    n(from[0], [full(from[1])]),
    n(to[0], [full(to[1])]),
    n(to[0], [full(to[1]), { do: 'unique', columns: [to[1]] }, { do: 'lookup', table: from[0], on: [[to[1], from[1]]], take: [], kind: 'inner', first: true }]),
    n(to[0], [full(to[1]), { do: 'unique', columns: [to[1]] }]),
  ]);
  const found = await n(from[0], [full(from[1]), { do: 'lookup', table: to[0], on: [[from[1], to[1]]], take: [], kind: 'inner', first: true }]);
  return { rows, alone: rows - found, there, without: one - met, twice: there - one };
}
/** Links that are likely: same name, same kind, and one side says it only once. */
export function proposals(d: Dataset): readonly (readonly [Far, Far])[] {
  const has = new Set(d.links().map((l) => JSON.stringify([l.text.from, l.text.to])));
  const out: (readonly [Far, Far])[] = [];
  const small = [...d.tables()].sort((a, b) => a.rows - b.rows);
  for (const to of small) {
    const key = d.key(to.name)[0] ?? to.columns[0]?.name;
    const c = to.columns.find((x) => x.name === key);
    if (!c || c.name === 'id') continue;
    for (const from of d.tables()) if (from !== to && from.columns.some((x) => x.name === c.name && x.type === c.type)) {
      const p = [[from.name, c.name], [to.name, c.name]] as const;
      const back = JSON.stringify([p[1], p[0]]);
      if (!has.has(JSON.stringify(p)) && !has.has(back) && !out.some((x) => JSON.stringify(x) === back)) out.push(p);
    }
  }
  return out;
}
const nounOf = (table: string): string => (table.endsWith('s') ? table.slice(0, -1) : table);

@Component({
  selector: 'd-links',
  imports: [Icon],
  template: `
    @let d = u().d()!;
    <div class="body">
      <div class="head"><h1>Links</h1><span class="mut">Which rows of two tables belong together.</span><span class="end"><button type="button" class="btn" (click)="u().newLink()">New link</button></span></div>
      <svg class="linkmap" [attr.viewBox]="'0 0 860 ' + high()" width="100%" [attr.height]="high()" role="img" aria-label="The tables and their links">
        @for (l of lines(); track l.key) {
          <path [attr.d]="l.d" fill="none" [attr.stroke]="l.number === u().linked() ? 'var(--blu)' : 'var(--field)'" [attr.stroke-width]="l.number === u().linked() ? 2.5 : 1.5" [attr.stroke-dasharray]="l.number ? null : '5 4'" (click)="l.number && u().linked.set(l.number)" />
        }
        @for (b of boxes(); track b.t.name) {
          <g [attr.transform]="'translate(' + b.x + ',' + b.y + ')'">
            <rect width="300" [attr.height]="b.h" rx="8" fill="var(--surf)" stroke="var(--line)" />
            <text x="14" y="22" class="teal" font-weight="700" fill="var(--teal)">{{ b.t.name }}</text><text x="286" y="22" text-anchor="end" fill="var(--mut)">{{ count(b.t.rows) }}</text>
            @for (c of b.t.columns; track c.name; let k = $index) {
              <g class="linkcol" (pointerdown)="start($event, b.t.name, c.name)" (pointerup)="end(b.t.name, c.name)"><rect x="1" [attr.y]="36 + k * 26" width="298" height="26" [attr.fill]="held()?.[0] === b.t.name && held()?.[1] === c.name ? 'var(--cho)' : 'transparent'" /><text x="14" [attr.y]="54 + k * 26" fill="var(--ink)">{{ c.name }}</text><text x="286" [attr.y]="54 + k * 26" text-anchor="end" fill="var(--mut)">{{ sign[c.type] }}</text></g>
            }
          </g>
        }
      </svg>
      <h2 class="gap">In words</h2>
      @for (l of d.links(); track l.number) {
        <button type="button" class="line" (click)="u().linked.set(l.number)"><v-icon name="link" /><span><b class="teal">{{ l.text.from[0] }}</b>.{{ l.text.from[1] }} <span class="mut">belongs to</span>&ngsp;<b class="teal">{{ l.text.to[0] }}</b>.{{ l.text.to[1] }}</span><span class="mut">{{ l.text.about }}</span></button>
      }
      @for (p of offers(); track $index) {
        <div class="line"><v-icon name="link" /><span><b class="teal">{{ p[0][0] }}</b>.{{ p[0][1] }} <span class="mut">could belong to</span>&ngsp;<b class="teal">{{ p[1][0] }}</b>.{{ p[1][1] }}</span><span class="mut">Same name, same type.</span><button type="button" class="link" (click)="u().newLink(p[0], p[1])">Take it</button><button type="button" class="link" (click)="no(p)">No</button></div>
      }
      <p class="mut gap">A line can also be drawn from column to column with the mouse.</p>
    </div>
    <div class="foot"><span class="said">{{ plural(d.tables().length, 'table') }}, {{ plural(d.links().length, 'link') }}, {{ plural(offers().length, 'proposal') }}</span></div>
  `,
})
export class Links {
  readonly u = input.required<DatasetUse>();
  protected readonly count = count;
  protected readonly plural = plural;
  protected readonly sign = SIGN;
  private readonly refused = signal<ReadonlySet<string>>(new Set());
  protected readonly offers = computed(() => proposals(this.u().d()!).filter((p) => !this.refused().has(JSON.stringify(p))));
  protected no(p: readonly [Far, Far]): void {
    this.refused.update((s) => new Set(s).add(JSON.stringify(p)));
  }
  protected readonly boxes = computed(() => {
    const d = this.u().d()!;
    const from = new Set(d.links().map((l) => l.text.from[0]));
    // the many at the left, the one at the right
    const y = [10, 10];
    return d.tables().map((t: Table) => {
      const side = from.has(t.name) || (!d.links().some((l) => l.text.to[0] === t.name) && y[0]! <= y[1]!) ? 0 : 1;
      const b = { t, x: side ? 540 : 10, y: y[side]!, h: 42 + t.columns.length * 26 };
      y[side]! += b.h + 24;
      return b;
    });
  });
  protected readonly high = computed(() => Math.max(120, ...this.boxes().map((b) => b.y + b.h + 10)));
  private spot(table: string, column: string): { x: number; y: number } {
    const b = this.boxes().find((x) => x.t.name === table);
    const k = b?.t.columns.findIndex((c) => c.name === column) ?? 0;
    return b ? { x: b.x, y: b.y + 49 + Math.max(0, k) * 26 } : { x: 0, y: 0 };
  }
  protected readonly lines = computed(() => [...this.u().d()!.links().map((l) => ({ number: l.number, from: l.text.from, to: l.text.to })), ...this.offers().map(([from, to]) => ({ number: 0, from, to }))].map((l) => {
    const [a, b] = [this.spot(...l.from), this.spot(...l.to)];
    const same = a.x === b.x;
    const [x1, x2] = same ? [a.x + 300, b.x + 300] : a.x < b.x ? [a.x + 300, b.x] : [a.x, b.x + 300];
    const bend = same ? 60 : (x2 - x1) / 2;
    return { ...l, key: JSON.stringify([l.from, l.to]), d: `M${x1},${a.y}C${x1 + bend},${a.y} ${same ? x2 + bend : x2 - bend},${b.y} ${x2},${b.y}` };
  }));
  protected readonly held = signal<Far | null>(null);
  protected start(e: PointerEvent, table: string, column: string): void {
    (e.target as Element).releasePointerCapture?.(e.pointerId);
    this.held.set([table, column]);
    addEventListener('pointerup', () => setTimeout(() => this.held.set(null)), { once: true });
  }
  protected end(table: string, column: string): void {
    const from = this.held();
    if (from && from[0] !== table) this.u().newLink(from, [table, column]);
  }
}

@Component({
  selector: 'd-link-side',
  imports: [Kv],
  template: `
    @if (one(); as l) {
      <section class="part"><v-kv [of]="[[l.text.from.join('.'), 'many'], [l.text.to.join('.'), 'one']]" /></section>
      <section class="part">
        <h3>Checked just now</h3>
        @if (fit.value(); as f) {
          <v-kv [of]="[['Rows of ' + l.text.from[0], count(f.rows)], ['without a partner', count(f.alone), f.alone ? 'amb' : ''], ['Rows of ' + l.text.to[0], count(f.there)], ['without one', count(f.without)], ['Found twice', count(f.twice), f.twice ? 'amb' : '']]" />
        } @else if (fit.error()) {
          <p class="amb">It cannot be checked.</p>
        } @else {
          <p class="mut">Counting ..</p>
        }
      </section>
      <section class="part"><p class="small">{{ u().d()!.facts()?.database ? 'In a database the link can be a rule: rows without a partner are refused then.' : 'Not checked by the file: a new row may name something that does not exist.' }}</p></section>
      <section class="part"><h3>What it gives</h3><p class="mut">Every row of {{ l.text.from[0] }} knows the columns of its {{ l.text.to[0] }}. The number of rows stays.</p></section>
      <section class="part"><button type="button" class="btn" (click)="u().remove(l)">Delete</button><button type="button" class="btn" (click)="u().rename(l)">Rename</button></section>
    }
  `,
})
export class LinkSide {
  readonly u = input.required<DatasetUse>();
  protected readonly count = count;
  protected readonly one = computed<Obj<'link'> | null>(() => this.u().d()!.object('link', this.u().linked()));
  protected readonly fit = resource({ params: () => this.one() ?? undefined, loader: ({ params: l, abortSignal }) => fitOf(this.u().d()!, l.text.from, l.text.to, abortSignal) });
}

@Component({
  selector: 'd-new-link',
  imports: [LendSide, Pick, Grid, Kv],
  template: `
    <div class="view-main" [style]="'flex-direction: row'">
      <div class="sheet" [style]="'flex: 1; min-width: 0'">
        <div class="part">
          <div class="head"><h1>New link</h1><span class="mut">Works without a mouse.</span></div>
          <div class="line"><span [style]="'width: 90px'">Each row of</span><v-pick name="Table" [of]="tables()" [value]="a()[0]" (valueChange)="a.set([$event, columns($event)[0]?.[0] ?? ''])" /><span>column</span><v-pick name="Column" [of]="columns(a()[0])" [value]="a()[1]" (valueChange)="a.set([a()[0], $event])" /></div>
          <div class="line"><span [style]="'width: 90px'">belongs to</span><v-pick name="Belongs to" [of]="tables()" [value]="b()[0]" (valueChange)="b.set([$event, columns($event)[0]?.[0] ?? ''])" /><span>column</span><v-pick name="Its column" [of]="columns(b()[0])" [value]="b()[1]" (valueChange)="b.set([b()[0], $event])" /></div>
          <div class="line"><span [style]="'width: 90px'">Name</span><input #n class="field" [style]="'width: 320px'" aria-label="Name" [value]="name()" (input)="name.set(n.value)" /></div>
          <p class="gap"><span class="mut">Reads as</span>&ngsp;<b>{{ reads() }}</b></p>
          <h2 class="gap">First rows with it</h2>
        </div>
        <d-grid name="First rows" [menus]="false" [rows]="rows" [cols]="cols()" />
      </div>
      <ng-template vSide="Check">
        <section class="part">
          @if (fit.value(); as f) {
            <v-kv [of]="[['Rows of ' + a()[0], count(f.rows)], ['found in ' + b()[0], count(f.rows - f.alone)], ['Found twice in ' + b()[0], count(f.twice), f.twice ? 'amb' : '']]" />
            @if (f.twice) {
              <p class="note">A value stands more than once in {{ b()[0] }}. Sums would count rows twice, so this link cannot be saved. Perhaps it goes the other way round.</p>
              <button type="button" class="btn gap" (click)="turn()">Turn it round</button>
            } @else {
              <p class="grn half">This link is safe</p>
              @if (f.alone) {
                <p class="note">{{ plural(f.alone, 'row') }} of {{ a()[0] }} {{ f.alone === 1 ? 'finds' : 'find' }} nothing in {{ b()[0] }}. Perhaps other columns belong together.</p>
              }
            }
          } @else if (!ready()) {
            <p class="mut">Choose two tables and their columns.</p>
          } @else {
            <p class="mut">{{ fit.error() ? 'These two columns cannot be compared.' : 'Counting ..' }}</p>
          }
        </section>
      </ng-template>
    </div>
    <div class="foot"><span class="said">{{ fit.value() ? plural(rows.total(), 'row') + ' stay ' + plural(rows.total(), 'row') : '' }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!fit.value() || fit.value()!.twice > 0" (click)="save()">Save link</button></div>
  `,
})
export class NewLink {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  readonly u = input.required<DatasetUse>();
  readonly from = input<Far | null>(null);
  readonly to = input<Far | null>(null);
  private readonly shell = inject(Shell);
  protected readonly count = count;
  protected readonly plural = plural;
  private made: Rows | null = null;
  protected get rows(): Rows {
    return (this.made ??= new Rows(this.u().d()!));
  }
  private at(k: number): Far {
    const t = this.u().d()!.tables()[k];
    return [t?.name ?? '', t?.columns[0]?.name ?? ''];
  }
  /** Two tables with a column of the same name, best the key of the second one. */
  private readonly pair = computed<readonly [Far, Far]>(() => {
    const d = this.u().d()!;
    const all = d.tables().flatMap((x) => d.tables().filter((y) => y !== x).flatMap((y) => x.columns.filter((c) => y.columns.some((z) => z.name === c.name)).map((c) => [x.name, y.name, c.name] as const)));
    const best = all.find(([x, y, c]) => d.key(y).includes(c) && !d.key(x).includes(c)) ?? all[0];
    return best ? [[best[0], best[2]], [best[1], best[2]]] : [this.at(0), this.at(1)];
  });
  protected readonly a = linkedSignal<Far>(() => this.from() ?? this.pair()[0]);
  protected readonly b = linkedSignal<Far>(() => this.to() ?? this.pair()[1]);
  protected readonly name = linkedSignal(() => `${this.b()[1]} of the ${nounOf(this.a()[0])}`);
  protected readonly ready = computed(() => !!this.a()[1] && !!this.b()[1] && this.a()[0] !== this.b()[0]);
  protected readonly reads = computed(() => (this.ready() ? `Each ${nounOf(this.a()[0])} has one ${nounOf(this.b()[0])}. One ${nounOf(this.b()[0])} may have many ${this.a()[0]}.` : ''));
  protected readonly tables = computed(() => this.u().d()!.tables().map((t) => [t.name, t.name] as const));
  protected columns(table: string): readonly (readonly [string, string])[] {
    return (this.u().d()!.table(table)?.columns ?? []).map((c) => [c.name, c.name] as const);
  }
  protected readonly fit = resource({
    params: () => (this.ready() ? { a: this.a(), b: this.b() } : undefined),
    loader: async ({ params: p, abortSignal }) => {
      const d = this.u().d()!;
      const f = await fitOf(d, p.a, p.b, abortSignal);
      const own = new Set(d.table(p.a[0])!.columns.map((c) => c.name));
      const take = d.table(p.b[0])!.columns.map((c) => c.name).filter((c) => c !== p.b[1] && !own.has(c));
      await this.rows.set(p.a[0], take.length ? [{ do: 'lookup', table: p.b[0], on: [[p.a[1], p.b[1]]], take, first: true }] : []);
      return f;
    },
  });
  protected readonly cols = computed<readonly GridCol[]>(() => {
    const own = new Set(this.u().d()!.table(this.a()[0])?.columns.map((c) => c.name));
    return this.rows.columns().map((c) => ({ ...c, look: this.u().d()!.look(this.a()[0], c.name), note: own.has(c.name) ? '' : `from ${this.b()[0]}` }));
  });
  protected turn(): void {
    const a = this.a();
    this.a.set(this.b());
    this.b.set(a);
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
  protected async save(): Promise<void> {
    const n = await this.u().keep([{ number: 0, kind: 'link', name: this.name().trim() || 'link', text: { from: this.a(), to: this.b(), about: this.reads() } }], 'The link is saved');
    if (!n) return;
    this.close();
    this.u().links(n[0]);
  }
}
