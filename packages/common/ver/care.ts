import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { Page } from '../frame/use';
import { LendSide } from '../frame/lend';
import { count, day, percent, plural, said, size, sum } from '../data';
import { Note } from '../notes/notes';
import { NoteLost } from '../notes/part';
import { Shell } from '../frame/shell';
import { askText } from '../ui/ask';
import { Icon } from '../ui/icon';
import { Col, List as Rows } from '../ui/list';
import { Meter, Pick, RowOf, Rows as Ways } from '../ui/parts';
import { Taken, Version, columnName, tableName } from './family';
import type { VersionsPlace } from './place';

/** What cleaning never takes. */
@Component({
  selector: 'v-ver-good',
  imports: [Rows],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Kept for good</h1><span class="mut">cleaning never takes these</span></div>
      <v-list [whole]="true" name="Kept for good" [height]="42" [rows]="all()" [cols]="cols" [icon]="icon" [(chosen)]="chosen" none="None is. Choose one in the list and take &quot;Keep for good&quot;." (opened)="f().openOld($event)" />
      <p class="small gap">The data in a {{ f().word }} never changes. Only its name for programs and this mark can.</p>
    </div>
    <div class="foot"><span class="said">{{ one() ? '1 ' + f().word + ' chosen' : '' }}</span>
      @if (one(); as v) {
        <button type="button" class="btn" (click)="f().forGood(v, false)">No longer for good</button><button type="button" class="btn main" (click)="f().openOld(v)">Open it</button>
      }
    </div>
  `,
})
export class Good {
  readonly f = input.required<VersionsPlace>();
  protected readonly all = computed(() => this.f().list().filter((v) => v.keep));
  protected readonly chosen = signal<ReadonlySet<Version>>(new Set());
  protected readonly one = computed(() => [...this.chosen()].find((v) => this.all().includes(v)) ?? null);
  protected readonly icon = () => 'lock' as const;
  protected readonly cols: readonly Col<Version>[] = [
    { title: 'Name', text: (v) => this.f().called(v.version) },
    { title: 'Name for programs', look: 'mut', text: (v) => this.f().label(v) },
    { title: 'Data of', width: 130, text: (v) => day(v.time) },
    { title: 'Kept by', width: 110, look: 'mut', text: (v) => v.author },
  ];
  constructor() {
    effect(() => {
      this.f().chosen.set(this.one());
      this.f().use.status.set(`${plural(this.all().length, this.f().word)} ${this.all().length === 1 ? 'is' : 'are'} kept for good`);
    });
  }
}

/** The newest versions become one. */
@Component({
  selector: 'v-ver-join',
  imports: [Rows],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Join small versions</h1><span class="mut">the single ones become one version, nothing in the data changes</span></div>
      <v-list [whole]="true" name="Versions" [height]="40" [rows]="f().list()" [cols]="cols()" [icon]="icon" [iconLook]="look" [chosen]="joined()" (chosenChange)="until($event)" />
      <h3 [style]="'margin: 24px 0 8px'">Name of the joined one</h3>
      <div class="line"><input #n class="field" [style]="'width: 320px'" aria-label="Name" [value]="name()" (input)="name.set(n.value)" /><span class="mut">{{ span() }}</span></div>
    </div>
    <div class="foot"><span class="said">Always the newest ones, up to a version you choose</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="joined().size < 2 || !name().trim() || busy() || !!f().status()?.changed" (click)="go()">Join {{ joined().size }} into 1</button></div>
  `,
})
export class Join {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly name = signal('');
  protected readonly busy = signal(false);
  /** One that is kept for good, and all before it, stay. */
  private readonly most = computed(() => {
    const at = this.f().list().findIndex((v) => v.keep || v.parent === null);
    return at < 0 ? this.f().count() : at;
  });
  protected readonly n = linkedSignal(() => this.most());
  protected readonly joined = computed<ReadonlySet<Version>>(() => new Set(this.f().list().slice(0, this.n())));
  protected readonly icon = (v: Version) => (this.joined().has(v) ? ('tick' as const) : v.keep ? ('lock' as const) : ('keepit' as const));
  protected readonly look = (v: Version): string => (this.joined().has(v) ? 'blu' : '');
  protected readonly span = computed(() => {
    const l = [...this.joined()];
    return l.length ? `${day(l.at(-1)!.time)} to ${day(l[0]!.time)}, ${plural(l[0]!.rows, 'row')}` : '';
  });
  protected readonly cols = computed<readonly Col<Version>[]>(() => {
    const j = this.joined();
    return [
      { title: 'Version', text: (v) => this.f().called(v.version) },
      { title: 'Kept on', width: 130, look: 'mut', text: (v) => day(v.time) },
      { title: 'Rows', width: 110, right: true, look: 'num', text: (v) => count(v.rows) },
      { title: 'Then', width: 230, text: (v) => (j.has(v) ? 'joined' : v.keep ? 'stays, kept for good' : 'stays') },
    ];
  });
  constructor() {
    effect(() => this.f().use.status.set(this.f().status()?.changed ? 'Keep the changes of now first' : `${this.joined().size} versions become 1`));
  }
  protected until(s: ReadonlySet<Version>): void {
    const v = [...s][0];
    if (v) this.n.set(Math.min(this.most(), this.f().list().indexOf(v) + 1));
  }
  protected async go(): Promise<void> {
    const f = this.f();
    this.busy.set(true);
    const r = await this.shell.try(() => f.ask<Taken>({ do: 'squash', version: [...this.joined()].at(-1)!.version, note: this.name().trim(), author: f.me() }));
    this.busy.set(false);
    if (!r) return;
    await f.again();
    this.shell.say(`They are one version now: ${this.name().trim()}`);
    this.close();
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}

/** First a look at what would go. */
@Component({
  selector: 'v-ver-clean',
  imports: [LendSide, Icon, Pick],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Clean</h1><span class="mut">a look first: this would go</span></div>
      @if (plan.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (plan.value(); as p) {
        @if (p.versions) {
          <div class="line"><v-icon name="trash" /><span class="half">{{ versions(p.versions) }}</span><span class="mut">thrown away or joined, and in no list any more</span><span class="num">{{ size(p.details?.bytes ?? 0) }}</span></div>
        } @else {
          <p class="mut">Nothing. There is nothing that nobody needs.</p>
        }
      } @else {
        <p class="wait">Looking ..</p>
      }
      <h2 [style]="'margin: 28px 0 10px'">This stays</h2>
      @for (s of stays; track s) {
        <div class="line"><v-icon name="tick" class="grn" /><span>{{ s }}</span></div>
      }
      <ng-template vSide="What is cleaned">
        <section class="part"><h3>Never younger than</h3><v-pick name="Days" [of]="[[0, 'any age'], [7, '7 days'], [30, '30 days'], [90, '90 days'], [365, 'a year']]" [(value)]="days" /></section>
        @if (!f().files) {
          <section class="part"><h3>Data that has to be gone</h3><p class="small">If the law or a person asks for it, rows can be taken out of every version.</p><button type="button" class="link" (click)="f().show('purge', 'Take data out')">Take data out ..</button></section>
        }
      </ng-template>
    </div>
    <div class="foot"><span class="said">{{ plan.value()?.versions ? versions(plan.value()!.versions) + ', ' + size(plan.value()!.details?.bytes ?? 0) + '. They cannot be brought back' : 'Nothing is deleted yet' }}</span><button type="button" class="btn" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="!plan.value()?.versions || busy()" (click)="go()">Clean</button></div>
  `,
})
export class Clean {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly days = signal(30);
  protected readonly busy = signal(false);
  protected readonly size = size;
  protected readonly versions = (n: number): string => plural(n, this.f().word);
  protected readonly stays = ['every version you see in a list', 'every version that is kept for good', 'every trial copy, and what it began from', 'changes that are not kept yet'];
  protected readonly plan = resource({ params: () => ({ days: this.days(), f: this.f() }), loader: ({ params: p }) => p.f.ask<Taken>({ do: 'clean', days: p.days, dry: true }) });
  constructor() {
    effect(() => this.f().use.status.set('Nothing is deleted yet'));
  }
  protected async go(): Promise<void> {
    this.busy.set(true);
    const r = await this.shell.try(() => this.f().ask<Taken>({ do: 'clean', days: this.days() }));
    this.busy.set(false);
    if (!r) return;
    await this.f().again();
    this.shell.say(`${size(r.details?.bytes ?? 0)} are free again`);
    this.close();
  }
  protected close(): void {
    void this.shell.close(this.thisPage);
  }
}

/** Is everything whole, and what does it take? */
@Component({
  selector: 'v-ver-room',
  imports: [Ways, Meter, Icon, NoteLost],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let f = this.f();
    <div class="body">
      <div class="head"><h1>Room and checks</h1><span class="mut">is everything whole, and what does it take?</span></div>
      <table class="plain">
        <thead><tr><th>Name</th><th [style]="'text-align: right'">Room</th><th [style]="'text-align: right'">As full copies</th><th [style]="'width: 200px'">Of a full copy</th><th>Checked</th></tr></thead>
        <tbody><tr><td>{{ f.name }}</td><td class="num" [style]="'text-align: right'">{{ size(f.room()) }}</td><td class="mut" [style]="'text-align: right'">{{ size(full()) }}</td><td><v-meter name="Of a full copy" [part]="f.room()" [all]="full()" /></td><td>{{ checked() }}</td></tr></tbody>
      </table>
      @if (bad().length) {
        <div class="note"><b>{{ bad().length }} {{ bad().length === 1 ? 'thing is' : 'things are' }} not whole.</b><span>The file on the disk was changed or broke. This is not repaired by itself.</span></div>
        @for (b of bad(); track $index) {
          <div class="line"><v-icon name="warn" class="amb" /><span class="half">{{ f.called(b.version) }}</span><span class="mut">{{ b.text }}</span></div>
        }
      }
      <div [style]="'margin-top: 24px'"><v-rows [of]="ways()" [key]="240" /></div>
      <v-note-lost [notes]="f.notes" [may]="true" [there]="there" />
    </div>
    <div class="foot"><span class="said">{{ at() ? 'Checked ' + said(at()) : '' }}</span></div>
  `,
})
export class Room {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  /** The service looks for trial copies under another name than it gives them. */
  protected readonly there = (n: Note): boolean => n.kind === 'branch' && this.f().trials().some((t) => String(t.index) === n.name);
  protected readonly size = size;
  protected readonly said = said;
  protected readonly full = computed(() => sum(this.f().list().map((v) => v.bytes)));
  protected readonly at = signal(0);
  protected readonly bad = signal<readonly { readonly version: number; readonly text: string }[]>([]);
  protected readonly checked = computed(() => (!this.at() ? 'not yet' : this.bad().length ? `${this.bad().length} damaged` : 'today, whole'));
  protected readonly ways = computed<readonly RowOf[]>(() => [
    { icon: 'check', name: 'Check all versions', value: 'every byte, every row, and whether all belong together', go: true, run: () => this.check() },
    { icon: 'box', name: 'Join small versions', value: 'many single days or weeks become one', go: true, run: this.f().files ? null : () => this.f().show('join', 'Join') },
    { icon: 'care', name: 'Clean', value: 'what was thrown away or joined', go: true, run: () => this.f().show('clean', 'Clean') },
    ...(this.f().files ? [] : [{ icon: 'cross', name: 'Take data out of every version', value: 'when it has to be gone', go: true, run: () => this.f().show('purge', 'Take data out') } as const]),
  ]);
  constructor() {
    effect(() => this.f().use.status.set(!this.at() ? `${plural(this.f().count(), this.f().word)} in ${size(this.f().room())}, ${percent(this.f().room(), this.full())} of full copies` : this.bad().length ? `${this.bad().length} not whole` : `All ${count(this.f().count())} ${this.f().word}s are whole`));
  }
  private async check(): Promise<void> {
    const r = await this.shell.try(() => this.shell.job(this.f().use.id, `Check the versions of ${this.f().name}`, (stop) => this.f().ask<{ bad: number; details: readonly { version: number; text: string }[] | null }>({ do: 'verify' }, { stop })));
    if (!r) return;
    this.bad.set(r.details ?? []);
    this.at.set(Date.now());
  }
}

const OPS = [['=', 'is'], ['!=', 'is not'], ['<', 'is less than'], ['>', 'is more than'], ['^=', 'begins with'], ['null', 'is empty']] as const;
/** Rows leave every version, by law or on request. */
@Component({
  selector: 'v-ver-purge',
  imports: [Pick, Rows],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Take data out of every version</h1><span class="mut">for data that has to be gone, by law or on request</span></div>
      <div class="line"><span>From</span><v-pick name="Table" [of]="tables()" [(value)]="t" /><span>all rows where</span><v-pick name="Column" [of]="columns()" [(value)]="c" /><v-pick name="How" [of]="ops" [(value)]="op" />
        @if (op() !== 'null') {
          <input #v class="field mono" [style]="'width: 160px'" aria-label="Value" [value]="value()" (input)="value.set(v.value)" />
        }
        <button type="button" class="btn" [disabled]="!c() || (op() !== 'null' && !value()) || busy()" (click)="look()">Count</button></div>
      <div class="gap"><v-list [whole]="true" name="Versions" [height]="40" [rows]="f().list()" [cols]="cols()" [picks]="false" /></div>
    </div>
    <div class="foot"><span class="said">{{ found() ? rows(total()) + ' in ' + hit() + ' versions' : 'Nothing is changed by counting' }}</span><button type="button" class="btn main" [disabled]="!total() || busy()" (click)="go()">Take out ..</button></div>
  `,
})
export class Purge {
  private readonly shell = inject(Shell);
  readonly f = input.required<VersionsPlace>();
  protected readonly ops = OPS;
  protected readonly op = signal<string>('=');
  protected readonly value = signal('');
  protected readonly busy = signal(false);
  private readonly all = resource({ params: () => this.f().newest()?.version, loader: ({ params: v }) => this.f().tables(v) });
  protected readonly tables = computed(() => (this.all.value() ?? []).map((t) => [tableName(t), tableName(t)] as const));
  protected readonly t = linkedSignal(() => this.tables()[0]?.[0] ?? '');
  private readonly table = computed(() => this.all.value()?.find((t) => tableName(t) === this.t()));
  protected readonly columns = computed(() => (this.table()?.columns ?? []).map((c) => [columnName(c), columnName(c)] as const));
  protected readonly c = linkedSignal(() => this.columns()[0]?.[0] ?? '');
  /** Counted for exactly this question; another one has to be counted anew. */
  protected readonly found = linkedSignal<string, ReadonlyMap<number, number> | null>({ source: () => [this.t(), this.c(), this.op(), this.value()].join('\n'), computation: () => null });
  protected readonly total = computed(() => Math.max(0, ...(this.found()?.values() ?? [])));
  protected readonly hit = computed(() => [...(this.found()?.values() ?? [])].filter(Boolean).length);
  protected readonly rows = (n: number): string => plural(n, 'row');
  protected readonly cols = computed<readonly Col<Version>[]>(() => {
    const m = this.found();
    return [
      { title: 'Version', text: (v) => this.f().called(v.version) },
      { title: 'Kept on', width: 130, look: 'mut', text: (v) => day(v.time) },
      { title: 'Rows that go', width: 130, right: true, look: 'num', text: (v) => (m ? count(m.get(v.version) ?? 0) : '') },
      { title: '', width: 160, look: 'mut', text: (v) => (v.keep ? 'kept for good' : '') },
    ];
  });
  private where(): readonly (readonly string[])[] {
    return [this.op() === 'null' ? [this.c(), 'null'] : [this.c(), this.op(), this.value()]];
  }
  protected async look(): Promise<void> {
    this.busy.set(true);
    const r = await this.shell.try(() => this.f().ask<readonly { version: number; rows: number }[]>({ do: 'count', table: this.table()!.table, database: this.table()!.database, where: this.where() }));
    this.busy.set(false);
    if (r) this.found.set(new Map(r.map((x) => [x.version, x.rows])));
  }
  protected async go(): Promise<void> {
    const n = `${this.f().count()} versions`;
    const said = await askText(this.shell, { title: `Take ${this.rows(this.total())} out of ${n}?`, word: `Write "${n}" to go on`, note: 'Every version is written anew without them, also those that are kept for good. Names stay. A note says that it was done.\n\nCopies elsewhere still have the rows: backups, saved files and other computers have to be cleaned, too.', button: 'Take them out' });
    if (said === undefined) return;
    if (said !== n) return this.shell.say('Nothing was done: the words were others');
    this.busy.set(true);
    const r = await this.shell.try(() => this.f().ask<Taken>({ do: 'purge', table: this.table()!.table, database: this.table()!.database, where: this.where() }));
    this.busy.set(false);
    if (!r) return;
    await this.f().again();
    this.found.set(null);
    this.shell.say(`${this.rows(r.details?.rows ?? 0)} left ${plural(r.versions, 'version')}`);
  }
  constructor() {
    effect(() => this.f().use.status.set('This cannot be undone'));
  }
}
