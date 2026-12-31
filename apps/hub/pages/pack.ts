import { Component, WritableSignal, computed, effect, inject, input, linkedSignal, resource, signal, untracked } from '@angular/core';
import { count, plural, size } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Page } from '../../../packages/common/frame/use';
import type { Side } from '../../../packages/common/frame/use';
import { ask, askText } from '../../../packages/common/ui/ask';
import { chooseFiles } from '../../../packages/common/ui/files';
import { Icon } from '../../../packages/common/ui/icon';
import { Tick } from '../../../packages/common/ui/parts';
import { Link, Place, nameOf, under } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';
import { USES, signOf } from '../joint';
import type { UseId, What } from '../state';

/** Something of one of the uses that goes into an archive. */
export interface Thing {
  readonly at: Place;
  readonly use: UseId;
  readonly what: string;
  readonly from: string;
  /** Only this table of it, or it as it was. */
  readonly table?: string;
  readonly version?: number;
}
interface Row extends Thing {
  readonly as: string;
  readonly bytes: number;
}
const FOLDERS: Readonly<Record<string, string>> = { database: 'data', dataset: 'data', archive: 'archives', fs: 'files' };

@Component({
  selector: 'h-pack',
  imports: [Icon, Tick],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Put into {{ name() }}</h1><span class="mut">from every use, not only files</span></div>
      <table class="plain" [style]="'width: 100%'">
        <thead><tr><th>What</th><th>From</th><th>As</th><th class="end">Size</th><th></th></tr></thead>
        <tbody>
          @for (r of rows(); track $index) {
            <tr><td><span class="line"><v-icon [name]="sign(r.use)" /><b>{{ r.what }}</b></span></td><td class="mut">{{ from(r) }}</td><td><button type="button" class="link" [attr.aria-label]="'Another name for ' + r.what" (click)="rename(r)">{{ r.as.replaceAll('/', ' / ') }}</button></td><td class="num mono end">{{ r.bytes ? size(r.bytes) : '' }}</td><td><button type="button" class="sq" [attr.aria-label]="'Leave ' + r.what + ' out'" (click)="drop(r)"><v-icon name="cross" /></button></td></tr>
          }
        </tbody>
      </table>
      <section class="block gap"><h2>Afterwards</h2>
        <div class="ticks">
          <v-tick [(value)]="keepOld">keep the packing of today first</v-tick>
          <v-tick [(value)]="test">test the whole archive</v-tick>
        </div>
      </section>
    </div>
    <div class="foot"><span class="said">Nothing is taken away from where it is now</span><button type="button" class="btn" [disabled]="busy()" (click)="more()">Add more ..</button><button type="button" class="btn" [disabled]="busy()" (click)="close()">Cancel</button><button type="button" class="btn main" [disabled]="busy() || !rows().length" (click)="go()">Put {{ plural(rows().length, 'thing') }} in</button></div>
  `,
})
export class PackPage {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<HomeUse>();
  readonly into = input.required<Place>();
  readonly things = input.required<readonly Thing[]>();
  readonly side = input.required<WritableSignal<Side | null>>();
  protected readonly plural = plural;
  protected readonly size = size;
  protected readonly sign = signOf;
  protected readonly name = computed(() => nameOf(this.into().path));
  protected readonly keepOld = signal(true);
  protected readonly test = signal(true);
  protected readonly busy = signal(false);
  protected readonly rows = linkedSignal<readonly Row[]>(() => this.things().map((t) => untracked(() => this.row(t))));
  /** Folders that only some may read lose that in an archive. */
  readonly closed = resource({
    params: () => this.rows().filter((r) => r.from === 'fs' || r.from === 'database').map((r) => r.at),
    loader: async ({ params }) => {
      const out: { readonly name: string; readonly who: string }[] = [];
      for (const at of params) {
        const r = await this.u().hub.ask<{ rights: readonly { where: string; may: string; many: boolean }[] }>({ do: 'about' }, at).catch(() => null);
        if (r?.rights.length) out.push({ name: nameOf(at.path), who: r.rights.map((x) => x.where).slice(0, 3).join(', ') });
      }
      return out;
    },
  });
  constructor() {
    effect(() => {
      const s = this.side();
      untracked(() => s.set({ title: 'Rights', view: PackSide, inputs: { p: this } }));
    });
    effect(() => this.u().status.set(`${plural(this.rows().length, 'thing')} from ${plural(new Set(this.rows().map((r) => r.use)).size, 'use')}`));
  }
  private row(t: Thing): Row {
    const f = this.u().hub.of(t.at);
    return { ...t, as: under(FOLDERS[f?.what as What] ?? 'files', nameOf(t.at.path)), bytes: f?.size ?? 0 };
  }
  protected from(r: Row): string {
    return `${USES.find((x) => x[0] === r.use)?.[1] ?? 'File'} ${r.what === nameOf(r.at.path) ? this.u().hub.placeWords(r.at) : nameOf(r.at.path)}`;
  }
  protected async rename(r: Row): Promise<void> {
    const as = await askText(this.shell, { title: `Its name in ${this.name()}`, word: 'Folder and name', value: r.as, button: 'Take it' });
    if (as) this.rows.update((all) => all.map((x) => (x === r ? { ...x, as: as.replace(/^\/+/, '') } : x)));
  }
  protected drop(r: Row): void {
    this.rows.update((all) => all.filter((x) => x !== r));
  }
  protected async more(): Promise<void> {
    const files = await chooseFiles(this.shell, { title: 'What else?', many: true, button: 'Add it' });
    this.rows.update((all) => [...all, ...files.map((at) => this.row({ at, use: this.u().joint.own(this.u().hub.of(at)) ?? 'archive', what: nameOf(at.path), from: this.u().hub.of(at)?.what ?? 'file' }))]);
  }
  protected close(): void {
    void this.shell.close(this.thisPage, true);
  }
  protected async go(): Promise<void> {
    const at = this.into();
    const rows = this.rows();
    if (new Set(rows.map((r) => r.as)).size < rows.length) return this.shell.say('Two of them would have the same name in the archive');
    this.busy.set(true);
    try {
      const have = await this.shell.try(() => this.link.use<readonly { name: string; content: number }[]>('archive', at, { do: 'list', depth: 0, most: 200_000 }));
      if (!have) return;
      const old = new Map(have.map((e) => [e.name, e.content]));
      const twice = rows.filter((r) => old.has(r.as));
      if (twice.length && (await ask(this.shell, `${plural(twice.length, 'name')} ${twice.length === 1 ? 'is' : 'are'} in the archive already`, [twice.slice(0, 5).map((r) => r.as).join('\n'), this.keepOld() ? 'What is there now stays in the packing of today.' : 'What is there now is gone afterwards.'], [['Cancel'], ['Put them in its place', true]])) !== 1) return;
      const ok = await this.shell.try(() => this.shell.job('home', `Put ${plural(rows.length, 'thing')} into ${this.name()}`, async (stop, on) => {
        if (this.keepOld()) await this.link.use('versions', at, { do: 'commit', note: 'Before new things came in', author: this.link.me()?.name ?? '' }, { stop });
        for (const [k, r] of rows.entries()) {
          on(k, rows.length);
          await this.link.use('archive', at, { do: 'put', name: r.as, only_if: old.get(r.as) ?? 0, ...(r.table ? { table: r.table } : {}), ...(r.version ? { version: r.version } : {}) }, { to: r.at, stop });
        }
        if (this.test()) await this.link.use('archive', at, { do: 'test' }, { stop, on: (p) => on(p.done, p.total) });
        return true;
      }));
      void this.u().hub.look();
      if (!ok) return;
      this.shell.say(`${count(rows.length)} put into ${this.name()}${this.test() ? ', and all of it is whole' : ''}`);
      this.close();
      await this.u().joint.openIn('archive', at);
    } finally {
      this.busy.set(false);
    }
  }
}
@Component({
  selector: 'h-pack-side',
  imports: [Icon],
  template: `
    <section class="part"><p class="small">An archive has no people of its own. Whoever has the file can read all that is in it.</p>
      @for (c of p().closed.value() ?? []; track c.name) {
        <div class="line gap"><v-icon name="warn" class="amb" /><b>{{ c.name }}: {{ c.who }} have rights there</b></div>
        <p class="small">In the archive everybody could read it.</p>
      }
    </section>
    <section class="part"><h3>Smaller</h3><p class="small">.vcol files are packed already and stay as they are.</p></section>
  `,
})
class PackSide {
  readonly p = input.required<PackPage>();
}
