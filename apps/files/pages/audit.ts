import { Component, computed, effect, inject, input, linkedSignal, resource, signal } from '@angular/core';
import { count, plural, said } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { chooseFile } from '../../../packages/common/ui/files';
import { Col, List } from '../../../packages/common/ui/list';
import { Choice, Kv, Pick, Seg, Tick } from '../../../packages/common/ui/parts';
import { nameOf } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';

interface Line {
  readonly at: number;
  readonly who: string;
  readonly what: string;
  readonly path: string;
  readonly result: 'done' | 'refused' | 'error';
  readonly missing?: string;
}
const CHOSEN = signal<Line | null>(null);
@Component({
  selector: 'x-audit',
  imports: [Seg, Pick, List],
  template: `
    <div class="view-main" [style]="'padding-top: 14px'">
      <div class="head"><h1>Audit trail</h1><span class="mut">who did what, and what was refused</span></div>
      @if (all.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (all.value()?.on === false) {
        <div class="note plain"><b>No trail is written.</b><span>It is a file of its own, beside the file system. It begins when Vcol is started with VCOL_AUDIT=FILE; what goes into it is chosen at the right.</span></div>
      } @else {
        <div class="line" [style]="'flex: none; margin-bottom: 16px'"><v-seg name="Which" [of]="[[false, 'All'], [true, 'Refused']]" [width]="90" [(value)]="no" /><v-pick name="Who" [of]="people()" [(value)]="who" /><input #f class="field" [style]="'width: 200px'" type="search" placeholder="all files" [value]="text()" (input)="text.set(f.value)" /></div>
        <v-list [style]="'flex: 1'" name="Lines" [height]="40" [rows]="lines()" [cols]="cols" [icon]="icon" [iconLook]="look" [(chosen)]="chosen" [none]="all.isLoading() ? 'Reading ..' : 'No line.'" />
      }
    </div>
    <div class="foot"><span class="said">The trail is a file of its own, beside the file system</span><button type="button" class="btn" [disabled]="!lines().length" (click)="save()">Save the list ..</button></div>
  `,
})
export class Audit {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  protected readonly no = signal(false);
  protected readonly who = signal('');
  protected readonly text = signal('');
  protected readonly chosen = signal<ReadonlySet<Line>>(new Set());
  protected readonly all = resource({ params: () => this.u().fs()?.facts(), loader: () => this.u().fs()!.ask<{ on: boolean; lines: readonly Line[] }>({ do: 'trail', most: 10_000 }) });
  protected readonly people = computed(() => [['', 'everybody'] as const, ...[...new Set((this.all.value()?.lines ?? []).map((l) => l.who))].sort().map((w) => [w, w] as const)]);
  protected readonly lines = computed(() => {
    const t = this.text().toLowerCase();
    return (this.all.hasValue() ? this.all.value().lines : []).filter((l) => (!this.no() || l.result !== 'done') && (!this.who() || l.who === this.who()) && (!t || l.path.toLowerCase().includes(t)));
  });
  protected readonly icon = (l: Line) => (l.result === 'done' ? ('tick' as const) : ('cross' as const));
  protected readonly look = (l: Line): string => (l.result === 'done' ? 'grn' : 'amb');
  protected readonly cols: readonly Col<Line>[] = [
    { title: 'When', width: 180, text: (l) => said(l.at), order: (a, b) => a.at - b.at },
    { title: 'Who', width: 100, text: (l) => l.who },
    { title: 'What', width: 160, text: (l) => l.what },
    { title: 'File', text: (l) => l.path.replace(/^\//, '').replaceAll('/', ' / ') },
    { title: 'Result', width: 110, look: 'mut', text: (l) => l.result },
  ];
  constructor() {
    effect(() => CHOSEN.set([...this.chosen()][0] ?? null));
    effect(() => this.u().status.set(`${plural(this.lines().length, 'line')} shown`));
  }
  protected async save(): Promise<void> {
    const to = await chooseFile(this.shell, { title: 'Save the list', want: 'new', first: 'audit.csv', end: '.csv', button: 'Save' });
    if (!to) return;
    const q = (s: string): string => (/[",\n]/.test(s) ? `"${s.replaceAll('"', '""')}"` : s);
    const text = ['when,who,what,file,result', ...this.lines().map((l) => [new Date(l.at).toISOString(), l.who, l.what, l.path, l.result].map(q).join(','))].join('\n');
    if ((await this.shell.try(() => this.u().link.use('file', to, { do: 'write' }, { data: new TextEncoder().encode(text + '\n') }).then(() => true))) !== undefined) this.shell.say(`${count(this.lines().length)} lines are in ${nameOf(to.path)}`);
  }
}
@Component({
  selector: 'x-audit-side',
  imports: [Tick, Choice, Kv],
  template: `
    <section class="part"><h3>These things</h3><v-tick [value]="has('change')" [off]="!u().changes()" (valueChange)="turn('change', $event)">changes</v-tick><v-tick [value]="has('read')" [off]="!u().changes()" (valueChange)="turn('read', $event)">reading</v-tick><v-tick [value]="has('look')" [off]="!u().changes()" (valueChange)="turn('look', $event)">looking at names</v-tick><p class="small">Refused ones are always written, too.</p></section>
    <section class="part"><h3>If the trail cannot be written</h3><v-choice name="If it cannot be written" [of]="[[false, 'go on without it'], [true, 'refuse the access']]" [value]="has('must')" (valueChange)="turn('must', $event)" /><p class="small">For places where every access must be proved.</p></section>
    @if (line(); as l) {
      <section class="part"><h3>The chosen line</h3><v-kv [of]="[['Who', l.who], ['Wanted', l.what], ['Missing', l.missing || '-']]" /><button type="button" class="link" (click)="u().why(l.path, l.who)">Why?</button></section>
    }
  `,
})
export class AuditSide {
  readonly u = input.required<ExplorerUse>();
  protected readonly line = CHOSEN;
  private readonly log = resource({ params: () => this.u().fs()?.facts(), loader: () => this.u().fs()!.ask<{ readonly what: readonly string[] }>({ do: 'log' }) });
  private readonly on = linkedSignal(() => this.log.value()?.what ?? []);
  protected has(w: string): boolean {
    return this.on().includes(w);
  }
  protected turn(w: string, on: boolean): void {
    if (!this.u().changes() || on === this.has(w)) return;
    this.on.update((l) => (on ? [...l, w] : l.filter((x) => x !== w)));
    void this.u().does({ do: 'log', what: this.on() }, 'It holds from now on');
  }
}
