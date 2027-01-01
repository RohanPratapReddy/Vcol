import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../frame/use';
import { LendSide } from '../frame/lend';
import { count, day, percent, plural } from '../data';
import { Shell } from '../frame/shell';
import { textOf } from '../notes/notes';
import { ask } from '../ui/ask';
import { Icon } from '../ui/icon';
import { Col, List as Rows } from '../ui/list';
import { Choice, Kv, Pick, RowOf, Rows as Ways, Tick } from '../ui/parts';
import { Win } from '../ui/win';
import { Cell, Clash, NOW, Taken, Trial, columnName, shown, tableName } from './family';
import type { VersionsPlace } from './place';

/** Copies to try something in; the original stays as it is. */
@Component({
  selector: 'v-ver-trials',
  imports: [Rows, Icon],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="body">
      <div class="head"><h1>Trial copies</h1><span class="mut">try something with all the data, the original stays as it is</span></div>
      <v-list [whole]="true" name="Trial copies" [height]="46" [rows]="f.copies()" [cols]="cols" [icon]="icon" [(chosen)]="chosen" none="There is none." (opened)="f.openTrial($event.name)" />
      <p class="small gap">A copy takes hardly any room: only what is changed in it is written.</p>
      <h2 [style]="'margin: 28px 0 10px'">Good for</h2>
      @for (g of good; track g) {
        <div class="line"><v-icon name="tick" class="grn" /><span>{{ g }}</span></div>
      }
      <div class="note plain"><b>For datasets and databases</b><span>Folders and files are better tried in a copy of the file: "Save as a file" of any version makes one.</span></div>
    </div>
    <div class="foot"><span class="said">{{ one() ? '1 trial copy chosen' : '' }}</span><button type="button" class="btn" [class.main]="!one()" (click)="f.newTrial()">New trial copy ..</button>
      @if (one(); as t) {
        <button type="button" class="btn main" (click)="f.show('numbers', t.name, { trial: t.name })">Compare with the original</button>
      }
    </div>
  `,
})
export class Trials {
  readonly f = input.required<VersionsPlace>();
  protected readonly chosen = signal<ReadonlySet<Trial>>(new Set());
  protected readonly one = computed(() => this.f().copies().find((t) => t.name === this.f().trial()) ?? null);
  protected readonly icon = () => 'trial' as const;
  protected readonly good = ['new prices, and what they do to the revenue', 'cleaning a table before everybody gets it', 'an import that you do not trust yet', 'a new column, a new rule'];
  protected readonly cols: readonly Col<Trial>[] = [
    { title: 'Name', text: (t) => t.name },
    { title: 'What for', look: 'mut', text: (t) => textOf(this.f().notes?.find('branch', String(t.index)), 'title') },
    { title: 'Of', width: 150, look: 'mut', text: () => this.f().name },
    { title: 'Begun from', width: 230, text: (t) => (t.stands === null ? '' : `${this.f().called(t.stands)}, ${day(t.made)}`) },
    { title: 'Versions in it', width: 130, right: true, look: 'num', text: (t) => count(t.forward) },
    { title: '', width: 130, look: 'mut', text: (t) => (t.closed ? 'finished' : '') },
  ];
  constructor() {
    effect(() => {
      const c = [...this.chosen()][0];
      if (c) this.f().trial.set(c.name);
    });
    effect(() => this.f().use.status.set(plural(this.f().copies().length, 'trial copy', 'trial copies')));
  }
}

@Component({
  selector: 'v-ver-new-trial',
  imports: [Win, Choice, Pick, Tick],
  template: `
    <v-win [title]="'New trial copy of ' + f().name" [width]="580" (closed)="shell.shut()">
      <h3>What do you want to try?</h3>
      <input #n class="field" [style]="'width: 100%; margin: 8px 0 20px'" autofocus aria-label="Name" [value]="name()" (input)="name.set(n.value)" (keydown.enter)="go()" />
      <h3 [style]="'margin-bottom: 6px'">Begin with</h3>
      <v-choice name="Begin with" [of]="[[false, 'the data of now'], [true, 'an earlier version']]" [(value)]="older" />
      @if (older()) {
        <v-pick name="Version" [of]="versions()" [(value)]="at" />
      }
      <v-tick class="gap" [(value)]="open">open it at once</v-tick>
      @if (f().sort === 'database') {
        <p class="small gap">Programs in the database do not run for the trial copy, so no mail goes out by mistake.</p>
      }
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Cancel</button><button type="button" class="btn main" [disabled]="!name().trim()" (click)="go()">Make the copy</button></ng-container>
    </v-win>
  `,
})
export class NewTrial {
  protected readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly from = input(NOW);
  protected readonly name = signal('');
  protected readonly open = signal(true);
  protected readonly older = linkedSignal(() => this.from() !== NOW);
  protected readonly at = linkedSignal(() => this.from() || (this.f().newest()?.version ?? 1));
  protected readonly versions = computed(() => this.f().list().map((v) => [v.version, `${this.f().called(v.version)}, ${day(v.time)}`] as const));
  protected go(): void {
    const name = this.name().trim();
    if (!name) return;
    if (this.f().trials().some((t) => t.name === name)) return this.shell.say(`${name} is there already`);
    this.shell.shut({ name, from: this.older() ? this.at() : NOW, open: this.open() });
  }
}

/** To which version a copy goes back. */
@Component({
  selector: 'v-ver-set-back',
  imports: [Win, Pick],
  template: `
    <v-win [title]="'Set ' + name() + ' back'" [width]="560" (closed)="shell.shut()">
      <h3>It stands again at</h3>
      <v-pick name="Version" [of]="versions()" [(value)]="at" />
      <p class="gap">What came after it leaves {{ name() }}, and so do changes that are not kept yet. This cannot be undone here.</p>
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Leave it</button><button type="button" class="btn main" [disabled]="!versions().length" (click)="shell.shut(at())">Set it back</button></ng-container>
    </v-win>
  `,
})
export class SetBack {
  protected readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly name = input.required<string>();
  protected readonly versions = computed(() => this.f().list().map((v) => [v.version, `${this.f().called(v.version)}, ${day(v.time)}`] as const));
  protected readonly at = linkedSignal(() => this.versions()[0]?.[0] ?? 0);
}

interface Pair {
  readonly name: string;
  readonly a: number;
  readonly b: number;
}
/** What the trial does to the numbers. */
@Component({
  selector: 'v-ver-numbers',
  imports: [LendSide, Rows, Pick, Tick, Ways],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="body">
      <div class="head"><h1>{{ trial() }} and the original</h1><span class="mut">what the trial does to the numbers</span></div>
      @if (facts.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      }
      <v-list [whole]="true" name="Numbers" [height]="40" [rows]="numbers()" [cols]="cols" [picks]="false" [none]="facts.isLoading() ? 'Counting ..' : 'No column has numbers.'" />
      @if (groups.value()?.length && by()) {
        <h2 [style]="'margin: 28px 0 14px'">{{ sumOf() }} for each {{ by() }}</h2>
        @for (g of bars(); track g.name) {
          <div [style]="'display: grid; grid-template-columns: 110px minmax(0, 1fr) 90px; align-items: center; margin-bottom: 14px'"><b class="cut">{{ g.name }}</b><div><div [style]="'height: 14px; border-radius: 0 3px 3px 0; background: var(--field)'" [style.width.%]="g.wa"></div><div [style]="'height: 14px; margin-top: 3px; border-radius: 0 3px 3px 0; background: var(--s1)'" [style.width.%]="g.wb"></div></div><div class="num" [style]="'padding-left: 10px; font-size: 12px; line-height: 17px'"><div class="mut">{{ show(g.a) }}</div><div>{{ show(g.b) }}</div></div></div>
        }
        <div class="line"><span [style]="'width: 12px; height: 12px; border-radius: 2px; background: var(--field)'"></span><span class="mut">original</span><span [style]="'width: 12px; height: 12px; border-radius: 2px; background: var(--s1)'"></span><span class="mut">trial copy</span></div>
      }
      <h2 [style]="'margin: 28px 0 10px'">What was changed for it</h2>
      @if (what().length) {
        <v-rows [of]="what()" />
      } @else if (!all.isLoading()) {
        <p class="mut">Nothing yet that is kept as a version of it.</p>
      }
      <ng-template vSide="Numbers to compare">
        <section class="part"><h3>Table</h3><v-pick name="Table" [of]="tables()" [(value)]="t" /><div class="gap"></div>
          @for (n of columns(); track n) {
            <v-tick [value]="!off().has(n)" (valueChange)="turn(n)">{{ n }}</v-tick>
          }
        </section>
        <section class="part"><h3>For each</h3><v-pick name="For each" [of]="texts()" [(value)]="by" /></section>
        <section class="part"><h3>Since it was begun</h3><p class="small">{{ it()?.backward ? 'The original has ' + it()!.backward + ' newer.' : 'The original has nothing newer.' }}</p>
          @if (it()?.backward) {
            <button type="button" class="link" (click)="f.pull(trial())">Bring the trial up to date ..</button>
          }
        </section>
      </ng-template>
    </div>
    <div class="foot"><span class="said">Compared as both are now</span><button type="button" class="btn" (click)="f.openTrial(trial())">Open the trial copy</button><button type="button" class="btn main" (click)="f.show('over', 'Take over', { trial: trial() })">Take it over ..</button></div>
  `,
})
export class TrialNumbers {
  readonly f = input.required<VersionsPlace>();
  readonly trial = input.required<string>();
  protected readonly show = shown;
  protected readonly it = computed(() => this.f().trials().find((t) => t.name === this.trial()));
  private readonly ends = computed(() => {
    const main = this.f().trials().find((t) => t.name === this.f().main());
    return this.it() && main ? { a: main.newest, b: this.it()!.newest } : undefined;
  });
  private readonly all = resource({ params: () => this.ends(), loader: ({ params: p }) => Promise.all([this.f().tables(p.b), this.f().compare(p.a, p.b)]) });
  protected readonly tables = computed(() => (this.all.value()?.[0] ?? []).map((t) => [tableName(t), tableName(t)] as const));
  protected readonly t = linkedSignal(() => {
    const first = this.all.value()?.[1].details?.tables[0];
    return first ? tableName(first) : (this.tables()[0]?.[0] ?? '');
  });
  private readonly table = computed(() => this.all.value()?.[0].find((t) => tableName(t) === this.t()));
  protected readonly facts = resource({
    params: () => (this.table() && this.ends() ? { ...this.ends()!, t: this.table()! } : undefined),
    loader: ({ params: p }) => Promise.all([this.f().facts(p.a, p.t.table, p.t.database), this.f().facts(p.b, p.t.table, p.t.database)]),
  });
  protected readonly off = signal<ReadonlySet<string>>(new Set());
  protected readonly columns = computed(() => (this.facts.value()?.[1] ?? []).filter((c) => c.sum !== null && !/(^|_)id$/i.test(c.name)).map((c) => c.name));
  protected readonly texts = computed(() => [['', 'nothing'] as const, ...(this.facts.value()?.[1] ?? []).filter((c) => c.sum === null && (c.different ?? 1e9) <= 30).map((c) => [c.name, c.name] as const)]);
  protected readonly by = linkedSignal(() => this.texts()[1]?.[0] ?? '');
  protected readonly sumOf = computed(() => this.columns().find((c) => !this.off().has(c)) ?? '');
  protected readonly numbers = computed<readonly Pair[]>(() => {
    const [a, b] = this.facts.value() ?? [[], []];
    return b.length ? [{ name: 'Rows', a: a[0]?.rows ?? 0, b: b[0]!.rows }, ...this.columns().filter((c) => !this.off().has(c)).map((name) => ({ name: `Sum of ${name}`, a: a.find((c) => c.name === name)?.sum ?? 0, b: b.find((c) => c.name === name)!.sum! }))] : [];
  });
  protected readonly cols: readonly Col<Pair>[] = [
    { title: '', text: (p) => p.name },
    { title: 'Original', width: 140, right: true, look: 'mut num', text: (p) => shown(p.a) },
    { title: 'Trial copy', width: 140, right: true, look: 'num', text: (p) => shown(p.b) },
    { title: 'Difference', width: 140, right: true, look: 'num', text: (p) => (p.b > p.a ? '+' : '') + shown(p.b - p.a) },
    { title: '', width: 130, look: 'mut', text: (p) => (p.a === p.b ? 'the same' : p.a ? `${percent(Math.abs(p.b - p.a), Math.abs(p.a))} ${p.b > p.a ? 'more' : 'less'}` : '') },
  ];
  protected readonly groups = resource({
    params: () => (this.table() && this.ends() && this.by() && this.sumOf() ? { ...this.ends()!, t: this.table()!, by: this.by(), sum: this.sumOf() } : undefined),
    loader: async ({ params: p }): Promise<readonly Pair[]> => {
      const one = (version: number) => this.f().ask<readonly { key: Cell; sum: number }[]>({ do: 'groups', version, table: p.t.table, database: p.t.database, by: p.by, sum: p.sum });
      const [a, b] = await Promise.all([one(p.a), one(p.b)]);
      return [...new Set([...a, ...b].map((g) => shown(g.key)))].map((name) => ({ name, a: a.find((g) => shown(g.key) === name)?.sum ?? 0, b: b.find((g) => shown(g.key) === name)?.sum ?? 0 }));
    },
  });
  protected readonly bars = computed(() => {
    const g = [...(this.groups.value() ?? [])].sort((x, y) => y.b - x.b).slice(0, 12);
    const top = Math.max(1e-9, ...g.flatMap((x) => [Math.abs(x.a), Math.abs(x.b)]));
    return g.map((x) => ({ ...x, wa: (100 * Math.abs(x.a)) / top, wb: (100 * Math.abs(x.b)) / top }));
  });
  protected readonly what = computed<readonly RowOf[]>(() => (this.all.value()?.[1].details?.tables ?? []).map((t) => ({ icon: 'edit', name: tableName(t), value: `${plural(t.cells, 'value')} changed, ${plural(t.rows_in, 'row')} new, ${count(t.rows_out)} gone`, go: true, run: () => this.f().compareWith(this.ends()!.a, this.ends()!.b, t.table) })));
  protected turn(n: string): void {
    this.off.update((s) => {
      const o = new Set(s);
      if (!o.delete(n)) o.add(n);
      return o;
    });
  }
}

/** The trial goes into the original: counted first, then decided, then done. */
@Component({
  selector: 'v-ver-over',
  imports: [LendSide, Rows, Choice, Icon, Kv, Ways],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    @if (done(); as d) {
      <div class="center"><span class="ring"><v-icon name="tick" class="grn" /></span><h1>{{ trial() || 'It' }} is in {{ into() }}</h1><p>{{ d.forward ? 'Nothing had to be decided.' : 'All rules hold.' }}</p>
        <div class="wide"><v-rows [of]="next()" [key]="230" /></div></div>
      <div class="foot"><span class="said">Your data of before is still there as a version</span><button type="button" class="btn main" (click)="f.all()">All versions</button></div>
    } @else if (waits()) {
      <div class="body">
        <div class="head"><h1>{{ clashes().length }} to decide</h1><span class="mut">they were changed in the original and in the trial copy</span></div>
        <v-list [whole]="true" name="To decide" [height]="44" [rows]="clashes()" [cols]="cols" [icon]="icon" [iconLook]="look" [(chosen)]="chosen" />
        @if (one(); as c) {
          <h2 [style]="'margin: 28px 0 12px'">Which is right{{ c.row === null ? '' : ' for row ' + c.row }}?</h2>
          <div class="three">
            @for (s of sides(c); track s[0]) {
              <button type="button" class="box pad" [style]="'text-align: left'" [class.now]="s[2] !== '' && c.take === s[2]" [disabled]="s[2] === ''" (click)="s[2] && take(c, s[2])"><div class="mut">{{ s[0] }}</div><div class="mono cut" [style]="'margin-top: 6px; font-size: 20px; line-height: 28px; font-weight: 700'">{{ s[1] || 'nothing' }}</div></button>
            }
          </div>
          @if (c.kind === 'cell') {
            <div class="line gap"><b>It becomes</b><input #v class="field mono" [style]="'width: 160px'" aria-label="Value" [value]="text(c)" /><button type="button" class="btn main" (click)="value(c, v.value)">Keep this one</button><span class="mut">take one from above with a click, or write another</span></div>
          }
          @if (row.value(); as r) {
            <h3 [style]="'margin: 28px 0 8px'">The row</h3><v-kv [wide]="true" [of]="r" />
          }
        }
        <h3 [style]="'margin: 28px 0 4px'">All that are left</h3>
        <button type="button" class="link" (click)="rest('ours')">take those of the original</button> &nbsp; <button type="button" class="link" (click)="rest('theirs')">take those of the trial copy</button>
        <p class="small">What is decided already stays.</p>
      </div>
      <div class="foot"><span class="said">{{ open() ? open() + ' not decided yet' : 'All are decided' }}</span><button type="button" class="btn" (click)="stop()">Give it up ..</button><button type="button" class="btn main" [disabled]="!!open() || busy()" (click)="finish()">Finish</button></div>
    } @else {
      <div class="body">
        <div class="head"><h1>Take {{ trial() }} over into {{ into() }}</h1><span class="mut">counted only, nothing is changed yet</span></div>
        @if (plan.error(); as e) {
          <p class="amb">{{ e.message }}</p>
        } @else if (plan.value(); as p) {
            @if (p.same) {
              <p class="mut">Nothing. The trial copy has no version of its own yet.</p>
            } @else {
            <table class="plain"><thead><tr><th>Table</th><th [style]="'text-align: right'">Comes in</th><th [style]="'text-align: right'">For you to decide</th></tr></thead>
              <tbody>
                @for (t of p.tables; track t.name) {
                  <tr><td>{{ t.name }}</td><td class="num" [style]="'text-align: right'">{{ count(t.in) }}</td><td class="num" [style]="'text-align: right'">{{ count(t.ask) }}</td></tr>
                }
              </tbody></table>
            }
          @if (p.conflicts) {
            <div class="note plain"><b>{{ p.conflicts }} {{ p.conflicts === 1 ? 'was' : 'were' }} changed in both</b><span>You decide them one by one after you begin. Until all is decided the original stays as it is.</span></div>
          }
        } @else {
          <p class="wait">Counting ..</p>
        }
        <h2 [style]="'margin: 28px 0 10px'">What stays</h2>
        @for (s of stays; track s) {
          <div class="line"><v-icon name="tick" class="grn" /><span>{{ s }}</span></div>
        }
        <ng-template vSide="If both changed a value">
          <section class="part"><v-choice name="If both changed a value" [of]="[['ask', 'I decide each one'], ['ours', 'always the original'], ['theirs', 'always the trial copy']]" [(value)]="prefer" /></section>
          <section class="part"><h3>Name of the new version</h3><input #n class="field" aria-label="Name" [value]="name()" (input)="name.set(n.value)" /></section>
          <section class="part"><h3>Keep it</h3><v-choice name="How long" [of]="[[false, 'until it is cleaned away'], [true, 'for good']]" [(value)]="good" /></section>
        </ng-template>
      </div>
      <div class="foot"><span class="said">Rules and links are tested at the end</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="busy() || !plan.value() || plan.value()!.same" (click)="begin()">Begin</button></div>
    }
  `,
})
export class TakeOver {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  readonly trial = input('');
  /** Decisions wait in this branch; without it: in the first one. */
  readonly branch = input('');
  protected readonly into = computed(() => (this.branch() && this.branch() !== this.f().main() ? this.branch() : this.f().name));
  private readonly to = computed(() => this.branch() || this.f().main());
  protected readonly prefer = signal<'ask' | 'ours' | 'theirs'>('ask');
  protected readonly name = linkedSignal(() => this.trial());
  protected readonly good = signal(false);
  protected readonly busy = signal(false);
  protected readonly waits = linkedSignal(() => !this.trial());
  protected readonly done = signal<Taken | null>(null);
  protected readonly clashes = signal<readonly Clash[]>([]);
  protected readonly chosen = signal<ReadonlySet<Clash>>(new Set());
  protected readonly one = computed(() => [...this.chosen()].find((c) => this.clashes().includes(c)) ?? this.clashes().find((c) => c.take === null) ?? this.clashes()[0] ?? null);
  protected readonly open = computed(() => this.clashes().filter((c) => c.take === null).length);
  protected readonly count = count;
  protected readonly stays = ['all that is new in the original since the trial was begun', 'the trial copy itself, until you throw it away', 'the original of now, as a version'];
  protected readonly plan = resource({
    params: () => (this.trial() && !this.waits() ? { t: this.trial(), prefer: this.prefer() } : undefined),
    loader: async ({ params: p }) => {
      const f = this.f();
      const it = f.trials().find((x) => x.name === p.t);
      const [r, d] = await Promise.all([f.ask<Taken>({ do: 'merge', version: p.t, into: f.main(), dry: true, prefer: p.prefer }), it?.stands != null ? f.compare(it.stands, it.newest) : null]);
      const ask = (r.details as { conflicts?: readonly Clash[] } | undefined)?.conflicts ?? [];
      const tables = (d?.details?.tables ?? []).map((t) => ({ name: tableName(t), in: t.cells + t.rows_in + t.rows_out, ask: ask.filter((c) => c.table === t.table && c.database === (t.database ?? '')).length }));
      return { conflicts: r.conflicts, tables, same: it?.stands != null && it.stands === it.newest };
    },
  });
  protected readonly row = resource({
    params: () => (this.one()?.row != null ? { c: this.one()!, v: this.f().trials().find((t) => t.name === this.to())?.newest } : undefined),
    loader: async ({ params: p }) => {
      if (!p.v) return null;
      const r = await this.f().rows(p.v, p.c.table, { database: p.c.database, rows: [p.c.row!] });
      return r.columns.map((c, k) => [c, c === p.c.column ? '?' : shown(r.rows[0]?.[k])] as const);
    },
  });
  protected readonly icon = (c: Clash) => (c.take === null ? ('warn' as const) : ('tick' as const));
  protected readonly look = (c: Clash): string => (c.take === null ? 'amb' : 'grn');
  protected readonly cols: readonly Col<Clash>[] = [
    { title: 'Where', text: (c) => `${tableName(c)}${c.row === null ? '' : `, row ${c.row}`}` },
    { title: 'What', width: 150, look: 'mut', text: (c) => c.column ?? { cell: 'a value', row: 'a row', key: 'the same key', column: 'a column', table: 'a table', name: 'a name', rule: 'a rule' }[c.kind] ?? c.kind },
    { title: 'Decided', width: 260, text: (c) => (c.take === null ? 'not yet' : c.take === 'ours' ? `${shown(c.ours)}, the original` : c.take === 'theirs' ? `${shown(c.theirs)}, the trial copy` : `${c.take.value}, own value`) },
  ];
  protected readonly next = computed<readonly RowOf[]>(() => {
    const v = this.done()?.version;
    return [
      ...(v ? [{ icon: 'edit', name: 'See what changed', value: '', go: true, run: () => this.f().find(v) && this.f().whatChanged(this.f().find(v)!) } as const] : []),
      ...(this.trial() ? ([{ icon: 'trial', name: 'Go on in the trial copy', value: 'it is as before', go: true, run: () => this.f().openTrial(this.trial()) }, { icon: 'trash', name: 'Throw the trial copy away', value: 'everything of it is in the original', go: true, run: () => this.f().dropTrial(this.trial()) }] as const) : []),
    ];
  });
  constructor() {
    effect(() => {
      if (this.waits() && !this.done()) void this.load();
    });
    effect(() => this.f().use.status.set(this.done() ? `${this.trial() || 'It'} is now in ${this.into()}` : this.waits() ? `${this.clashes().length - this.open()} of ${this.clashes().length} decided` : 'Counted only, nothing is changed yet'));
  }
  protected sides(c: Clash): readonly (readonly [string, string, '' | 'ours' | 'theirs'])[] {
    return [['Before both', shown(c.before), ''], ['In the original', shown(c.ours), 'ours'], ['In the trial copy', shown(c.theirs), 'theirs']];
  }
  protected text(c: Clash): string {
    return c.take && typeof c.take === 'object' ? c.take.value : shown(c.take === 'theirs' ? c.theirs : c.ours);
  }
  private async load(): Promise<void> {
    const r = await this.shell.try(() => this.f().ask<{ conflicts: readonly Clash[] }>({ do: 'conflicts', branch: this.to() }));
    if (!r) return;
    const at = this.one()?.n;
    this.clashes.set(r.conflicts);
    const next = r.conflicts.find((c) => c.take === null) ?? r.conflicts.find((c) => c.n === at);
    this.chosen.set(new Set(next ? [next] : []));
  }
  protected async begin(): Promise<void> {
    const f = this.f();
    if (f.status()?.changed && (await ask(this.shell, 'Keep the original as it is now first?', ['It has changes that are not kept yet. They have to be a version before something is taken over.'], [['Cancel'], ['Keep it and go on', true]])) !== 1) return;
    this.busy.set(true);
    const r = await this.shell.try(async () => {
      if (f.status()?.changed) await f.ask({ do: 'commit', note: `Before ${this.trial()} was taken over`, author: f.me() });
      // what lies in the trial copy and is no version of it yet comes along
      await f.ask({ do: 'commit', branch: this.trial(), note: this.trial(), author: f.me() });
      return f.ask<Taken>({ do: 'merge', version: this.trial(), into: f.main(), prefer: this.prefer(), note: this.name().trim() || this.trial(), author: f.me() });
    });
    this.busy.set(false);
    if (!r) return;
    if (r.waits) this.waits.set(true);
    else await this.ended(r);
  }
  private async resolve(q: Readonly<Record<string, unknown>>): Promise<void> {
    if ((await this.shell.try(() => this.f().ask({ do: 'resolve', branch: this.to(), ...q }))) !== undefined) await this.load();
  }
  protected take(c: Clash, take: 'ours' | 'theirs'): void {
    void this.resolve({ n: c.n, take });
  }
  protected value(c: Clash, value: string): void {
    void this.resolve(value === shown(c.ours) ? { n: c.n, take: 'ours' } : value === shown(c.theirs) ? { n: c.n, take: 'theirs' } : { n: c.n, value });
  }
  protected async rest(take: 'ours' | 'theirs'): Promise<void> {
    await this.shell.try(async () => {
      for (const c of this.clashes()) if (c.take === null) await this.f().ask({ do: 'resolve', branch: this.to(), n: c.n, take });
    });
    await this.load();
  }
  protected async finish(): Promise<void> {
    this.busy.set(true);
    const r = await this.shell.try(() => this.f().ask<Taken>({ do: 'finish', branch: this.to() }));
    this.busy.set(false);
    if (r) await this.ended(r);
  }
  private async ended(r: Taken): Promise<void> {
    if (this.good() && r.version !== null) await this.shell.try(() => this.f().ask({ do: 'keep', version: r.version, on: true }));
    await this.f().again();
    this.done.set(r);
  }
  protected async stop(): Promise<void> {
    if ((await ask(this.shell, 'Give it up?', ['Then the original is as it was before. What you decided here is gone, the trial copy stays.'], [['Go on deciding', true], ['Give it up']])) !== 1) return;
    if ((await this.shell.try(() => this.f().ask({ do: 'stop', branch: this.to() }).then(() => true))) === undefined) return;
    await this.f().again();
    this.close();
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}
