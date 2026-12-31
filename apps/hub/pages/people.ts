import { Component, WritableSignal, computed, effect, inject, input, linkedSignal, resource, signal, untracked } from '@angular/core';
import { byName, moment, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { Side } from '../../../packages/common/frame/use';
import { ask } from '../../../packages/common/ui/ask';
import { Col, List } from '../../../packages/common/ui/list';
import { Kv, Pick, Seg } from '../../../packages/common/ui/parts';
import { Place, nameOf } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';
import { SIGN, What } from '../state';

/** What one person may do in one file (`places people`). */
export interface May extends Place {
  readonly what: What;
  readonly who: string;
  /** Its name in this file, and its groups. */
  readonly known: string;
  readonly may: string;
  readonly rules: number;
  readonly last?: number;
  readonly stopped?: boolean;
  readonly parts: readonly (readonly [string, string])[];
}
interface All {
  readonly people: readonly string[];
  readonly files: readonly May[];
  /** Somebody said that names in different files are the same person. */
  readonly same: readonly { readonly who: string; readonly time: number }[];
}

@Component({
  selector: 'h-people',
  imports: [List, Pick, Seg],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>People and rights</h1><span class="mut">each file has its own people; here you see them together</span></div>
      <div class="line">
        @if (by() === 'file') {
          <span>Person</span><v-pick [style]="'width: 180px'" name="Person" [of]="names()" [(value)]="who" />
        }
        <v-seg name="Order" [of]="[['file', 'By file'], ['person', 'By person']]" [(value)]="by" [width]="100" />
      </div>
      @if (all.isLoading()) {
        <div class="wait">Asking each file ..</div>
      } @else {
        <v-list class="gap" name="Rights" [whole]="true" [height]="44" [cols]="cols()" [rows]="rows()" [icon]="icon" none="Nobody has a right of their own here." (chosenChange)="one.set([...$event][0] ?? null)" (opened)="open($event)" />
      }
      <p class="small gap">Datasets and archives have no people of their own. Encrypting one closes it for all without the password.</p>
      @if (by() === 'file' && known().length > 1) {
        <div class="note plain"><b>Is it the same person?</b><span>The names in two files are not connected. {{ said() }}</span>
          @if (!isSame()) {
            <button type="button" class="link" (click)="same()">Yes, these are all {{ who() }}</button>
          }
        </div>
      }
    </div>
    <div class="foot"><span class="said">Changing is done in the use the file belongs to</span><button type="button" class="btn" [disabled]="one()?.what !== 'fs'" (click)="why()">Why may {{ who() || 'somebody' }} ..?</button><button type="button" class="btn main" [disabled]="!one()" (click)="open(one()!)">{{ one() ? 'Open the users of ' + name(one()!.path) : 'Open the users' }}</button></div>
  `,
})
export class PeoplePage {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  readonly side = input.required<WritableSignal<Side | null>>();
  protected readonly name = nameOf;
  protected readonly by = signal<'file' | 'person'>('file');
  protected readonly all = resource({ loader: () => this.shell.try(() => this.u().hub.ask<All>({ do: 'people' })) });
  private readonly data = computed<All>(() => this.all.value() ?? { people: [], files: [], same: [] });
  protected readonly names = computed(() => this.data().people.map((p) => [p, p] as const));
  protected readonly who = linkedSignal(() => this.data().people[0] ?? '');
  protected readonly rows = computed(() => {
    const l = this.data().files;
    return this.by() === 'person' ? [...l].sort((a, b) => byName({ name: a.who }, { name: b.who })) : l.filter((x) => x.who === this.who() || !x.who);
  });
  protected readonly one = linkedSignal<readonly May[], May | null>({ source: this.rows, computation: (l) => l[0] ?? null });
  protected readonly known = computed(() => this.rows().filter((x) => x.who === this.who()));
  protected readonly isSame = computed(() => this.data().same.some((s) => s.who === this.who()));
  protected readonly said = computed(() => {
    const s = this.data().same.find((x) => x.who === this.who());
    return s ? `You said on ${moment(s.time).slice(0, 10)} that these ${this.known().length} are ${s.who}.` : 'They are shown together because they are called the same.';
  });
  protected readonly icon = (m: May) => (m.folder >= 1000 ? ('server' as const) : SIGN[m.what]);
  protected readonly cols = computed<readonly Col<May>[]>(() => [
    { title: this.by() === 'person' ? 'Person' : 'File', text: (m) => (this.by() === 'person' ? m.who || 'everybody' : nameOf(m.path)), width: 180 },
    this.by() === 'person' ? { title: 'File', text: (m) => nameOf(m.path), width: 170 } : { title: 'Known there as', text: (m) => m.known, width: 190 },
    { title: 'May do', text: (m) => (m.stopped ? 'stopped for a while' : m.may) },
    { title: 'Rules', text: (m) => (m.rules ? String(m.rules) : 'none'), width: 80, look: 'mut' },
  ]);
  constructor() {
    effect(() => {
      const m = this.one();
      const s = this.side();
      untracked(() => s.set(m?.who ? { title: `${m.who} in ${nameOf(m.path)}`, view: PersonSide, inputs: { p: this, m } } : null));
    });
    effect(() => this.u().status.set(this.who() ? `${this.who()} in ${plural(this.known().length, 'file')}` : 'No file here has people'));
  }
  protected async open(m: May): Promise<void> {
    const j = this.u().joint;
    if (m.what === 'database' && (await j.openIn('database', m))) j.database.work.area.set('users');
    else if (m.what === 'fs' && (await j.openIn('explorer', m))) j.explorer.showPeople();
    else if (m.what !== 'database' && m.what !== 'fs') await j.open(m);
  }
  protected async why(): Promise<void> {
    const m = this.one();
    if (m?.what === 'fs' && (await this.u().joint.openIn('explorer', m))) this.u().joint.explorer.why('/', m.who);
  }
  protected async same(): Promise<void> {
    await this.shell.try(() => this.u().hub.ask({ do: 'same', who: this.who() }));
    this.all.reload();
  }
  async stop(m: May): Promise<void> {
    if (!m.stopped && (await ask(this.shell, `Stop ${m.who} in ${nameOf(m.path)}?`, ['Their rules stay as they are, and count again when you let them go on.'], [['Stop'], ['Cancel', true]])) !== 0) return;
    const ok = await this.shell.try(() => this.u().hub.ask({ do: 'stop', who: m.who, on: !m.stopped }, { folder: m.folder, path: m.path }).then(() => true));
    if (ok) this.all.reload();
  }
}
@Component({
  selector: 'h-person-side',
  imports: [Kv],
  template: `
    @let x = m();
    <section class="part"><h3>{{ x.what === 'fs' ? 'Folders' : 'Tables' }}</h3><v-kv [of]="x.parts" /></section>
    @if (x.last) {
      <section class="part"><h3>Last here</h3><p>{{ moment(x.last) }}</p></section>
    }
    <section class="part"><h3>{{ x.stopped ? 'Stopped for a while' : 'Stop for a while' }}</h3><p class="small">Only here. In other files {{ x.who }} goes on.</p><button type="button" class="btn" (click)="p().stop(x)">{{ x.stopped ? 'Let go on in ' : 'Stop in ' }}{{ name(x.path) }}</button></section>
  `,
})
class PersonSide {
  readonly p = input.required<PeoplePage>();
  readonly m = input.required<May>();
  protected readonly moment = moment;
  protected readonly name = nameOf;
}
