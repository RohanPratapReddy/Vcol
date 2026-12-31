import { Component, computed, effect, inject, input, linkedSignal, resource, signal, viewChild } from '@angular/core';
import { asText, copyText, moment, plural, said, size, sum } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { ask } from '../../../packages/common/ui/ask';
import { Col, List } from '../../../packages/common/ui/list';
import { TwoTexts } from '../../../packages/common/ver/two-texts';
import { nameOf } from '../../../packages/common/wire/link';
import type { ExplorerUse } from '../explorer';
import { Older, outside } from '../model';
import { Care } from './care';

/** Which state is chosen: the page and the right pane both show it. */
const PICKED = { path: signal(''), no: signal(0) };

/** The states that a file had before. */
@Component({
  selector: 'x-older',
  imports: [List],
  template: `
    <div class="body">
      <div class="head"><h1>Older states</h1><span class="mut">of {{ shown() }}</span></div>
      <v-list [whole]="true" name="States" [height]="40" [rows]="all.value() ?? []" [cols]="cols()" [chosen]="chosen()" (chosenChange)="pick($event)" [none]="all.isLoading() ? 'Reading ..' : 'It has none. One is kept whenever the file is saved.'" (opened)="$event.no && u().two(path(), $event.no)" />
      <p class="small gap">Unchanged parts are kept once.</p>
    </div>
    <div class="foot"><span class="said">{{ one()?.no ? 'State ' + one()!.no + ' is chosen' : '' }}</span>
      @if (one()?.no) {
        <button type="button" class="btn" [disabled]="!u().changes()" (click)="forget(one()!)">Forget it ..</button><button type="button" class="btn main" (click)="u().two(path(), one()!.no)">Compare with now</button>
      }
    </div>
  `,
})
export class OlderStates {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  readonly path = input.required<string>();
  protected readonly shown = computed(() => outside(this.path()).replaceAll('/', ' / '));
  /** The first one stands for the file as it is now. */
  protected readonly all = resource({
    params: () => ({ path: this.path(), f: this.u().fs()?.facts() }),
    loader: async ({ params: p }) => {
      const fs = this.u().fs()!;
      const [l, e] = await Promise.all([fs.ask<readonly Older[]>({ do: 'versions', path: p.path }), fs.ask<{ size: number; mtime_ms: number; owner: number }>({ do: 'stat', path: p.path })]);
      return [{ no: 0, size: e.size, by: 0, mtime_ms: e.mtime_ms, saved_ms: e.mtime_ms }, ...[...l].sort((a, b) => b.no - a.no)];
    },
  });
  protected readonly chosen = computed(() => new Set((this.all.value() ?? []).filter((v) => v.no && v.no === PICKED.no() && this.path() === PICKED.path())));
  protected readonly one = computed(() => [...this.chosen()][0] ?? null);
  protected readonly cols = computed<readonly Col<Older>[]>(() => [
    { title: 'State', width: 90, text: (v) => (v.no ? String(v.no) : 'now') },
    { title: 'When', width: 180, text: (v) => said(v.saved_ms) },
    { title: 'By', width: 120, look: 'mut', text: (v) => this.u().fs()!.called(v.by) },
    { title: 'Size', width: 110, right: true, look: 'num', text: (v) => size(v.size) },
    { title: 'Compared with the one before', look: 'mut', text: (v) => {
      const l = this.all.value()!;
      const b = l[l.indexOf(v) + 1];
      return !b ? 'the first that is kept' : b.size === v.size ? 'the same size' : `${size(Math.abs(v.size - b.size))} ${v.size > b.size ? 'more' : 'less'}`;
    } },
  ]);
  constructor() {
    effect(() => {
      if (this.all.hasValue()) this.u().status.set(`${nameOf(this.path())} has ${plural(this.all.value()!.length - 1, 'older state')}`);
    });
  }
  protected pick(s: ReadonlySet<Older>): void {
    PICKED.path.set(this.path());
    PICKED.no.set([...s][0]?.no ?? 0);
  }
  protected async forget(v: Older): Promise<void> {
    if ((await ask(this.shell, `Forget state ${v.no} of ${nameOf(this.path())}?`, ['It cannot be brought back. All other states stay.'], [['Keep it'], ['Forget it', true]])) !== 1) return;
    await this.u().does({ do: 'version_drop', path: this.path(), no: v.no }, `State ${v.no} is gone`);
  }
}

@Component({
  selector: 'x-older-side',
  template: `
    @if (one(); as v) {
      <section class="part"><h3>{{ moment(v.saved_ms) }}</h3>
        @if (text.value(); as t) {
          <div class="box pale small lines" [style]="'overflow: hidden; height: 150px; margin-bottom: 12px; padding: 12px 14px'">{{ t }}</div>
        }
        <button type="button" class="btn main" [disabled]="!u().changes()" (click)="newest(v)">Make it the newest</button><p class="small gap">The state of today is not lost: it becomes an older one.</p>
      </section>
    } @else {
      <section class="part"><p class="small">{{ list.value()?.length ? plural(list.value()!.length, 'older state') + ', ' + size(bytes()) : 'It has no older states.' }}</p><button type="button" class="link" (click)="u().olderOf(path())">Show them</button></section>
    }
    <section class="part"><h3>How many are kept</h3><p>{{ u().fs()!.facts()!.most }} of each file</p><button type="button" class="link" (click)="u().page('care', 'Care', care)">Change ..</button></section>
  `,
})
export class OlderSide {
  readonly u = input.required<ExplorerUse>();
  readonly path = input.required<string>();
  protected readonly plural = plural;
  protected readonly size = size;
  protected readonly moment = moment;
  protected readonly care = Care;
  protected readonly list = resource({ params: () => ({ p: this.path(), f: this.u().fs()?.facts() }), loader: ({ params: x }) => this.u().fs()!.ask<readonly Older[]>({ do: 'versions', path: x.p }) });
  protected readonly bytes = computed(() => sum((this.list.value() ?? []).map((v) => v.size)));
  protected readonly one = computed(() => (PICKED.path() === this.path() ? this.list.value()?.find((v) => v.no === PICKED.no()) : undefined));
  protected readonly text = resource({
    params: () => this.one(),
    loader: async ({ params: v, abortSignal }) => {
      const fs = this.u().fs()!;
      const b = await fs.link.useBytes('fs', fs.place, { do: 'version_read', path: this.path(), no: v.no, start: 0, count: 600 }, { stop: abortSignal });
      return b.includes(0) ? 'No text.' : asText(b);
    },
  });
  protected newest(v: Older): void {
    void this.u().does({ do: 'version_restore', path: this.path(), no: v.no }, `State ${v.no} is the newest now`);
  }
}

@Component({
  selector: 'x-two',
  imports: [TwoTexts],
  template: `
    <div class="view-main" [style]="'padding-top: 14px'">
      <div class="head"><h1>State {{ no() }} and now</h1><span class="mut">of {{ shown() }}</span></div>
      @if (both.error(); as e) {
        <p class="amb">{{ e.message }}</p>
      } @else if (both.value(); as b) {
        <v-two-texts [style]="'flex: 1; min-height: 0'" [a]="b[0]" [b]="b[1]" [nameA]="'State ' + no()" nameB="Now" (places)="places.set($event)" />
      } @else {
        <p class="wait">Reading ..</p>
      }
    </div>
    <div class="foot"><span class="said">{{ places() ? 'Place ' + (at() + 1) + ' of ' + places() : 'Nothing is different' }}</span>
      @if (texts(); as t) {
        <button type="button" class="btn" [disabled]="t.at() < 1" (click)="t.go(-1)">Place before</button><button type="button" class="btn" [disabled]="t.at() >= t.count() - 1" (click)="t.go(1)">Next place</button><button type="button" class="btn" [disabled]="!t.count()" (click)="line(t)">Copy a line</button>
      }
      <button type="button" class="btn main" [disabled]="!u().changes()" (click)="newest()">Make state {{ no() }} the newest</button></div>
  `,
})
export class TwoStates {
  private readonly shell = inject(Shell);
  readonly u = input.required<ExplorerUse>();
  readonly path = input.required<string>();
  readonly no = input.required<number>();
  protected readonly places = linkedSignal({ source: () => this.no(), computation: () => 0 });
  protected readonly shown = computed(() => outside(this.path()).replaceAll('/', ' / '));
  protected readonly both = resource({
    params: () => ({ path: this.path(), no: this.no(), f: this.u().fs()?.facts() }),
    loader: async ({ params: p }) => {
      const fs = this.u().fs()!;
      const [a, b] = await Promise.all([fs.link.useBytes('fs', fs.place, { do: 'version_read', path: p.path, no: p.no }), fs.link.useBytes('fs', fs.place, { do: 'read', path: p.path })]);
      if (a.length + b.length > 20e6) throw new Error('They are too large to stand beside each other.');
      if (a.includes(0) || b.includes(0)) throw new Error('They are no texts. Save the older one outside and open both as bytes.');
      return [asText(a), asText(b)] as const;
    },
  });
  constructor() {
    effect(() => this.u().status.set(`State ${this.no()} and now: ${plural(this.places(), 'place')} ${this.places() === 1 ? 'is' : 'are'} different`));
  }
  protected readonly texts = viewChild(TwoTexts);
  protected readonly at = computed(() => this.texts()?.at() ?? 0);
  protected line(t: TwoTexts): void {
    void copyText(t.here().flatMap((p) => p.a ?? []).join('\n')).then(() => this.shell.say('The older lines are copied'));
  }
  protected async newest(): Promise<void> {
    await this.u().does({ do: 'version_restore', path: this.path(), no: this.no() }, `State ${this.no()} is the newest now`);
  }
}
