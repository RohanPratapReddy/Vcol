import { Component, computed, inject, input, resource, signal } from '@angular/core';
import { percent, plural, said, size, sum } from '../../../packages/common/data';
import { ComputerPlaces } from '../../../packages/common/pc/places';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { Col, List } from '../../../packages/common/ui/list';
import { Kv, Meter } from '../../../packages/common/ui/parts';
import { nameOf } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';
import { USES } from '../joint';
import { Went, WORD, What, changedWords } from '../state';

const NEEDS = [
  ['database', 'db', 'Tables that change every day', 'orders, customers, stock', 'Database'],
  ['dataset', 'chart', 'A list or a spreadsheet', 'to clean, count and draw', 'Dataset'],
  ['versions', 'clock', 'A file of Vcol I must not lose', 'keep it as it is now, and compare later', 'Versions'],
  ['archive', 'box', 'A folder I want to put away', 'small, whole, still readable', 'Archive'],
  ['explorer', 'drive', 'Documents of several people', 'with folders, people and rights', 'Files'],
  ['terminal', 'term', 'I know the commands', 'all of them, with help for each', 'Terminal'],
] as const;

@Component({
  selector: 'h-start',
  imports: [ComputerPlaces, Icon, List],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @let h = u().hub;
    @if (!h.looked()) {
      <div class="wait">Looking into your places ..</div>
    } @else if (!h.vcol().length && !h.went().length) {
      <div class="body">
        <div [style]="'width: 864px; max-width: 100%; margin: 26px auto 0'">
          <div [style]="'text-align: center'"><h1>What do you have?</h1><p class="mut gap">Choose what fits best. You can use all of them for the same files later.</p></div>
          <div class="two gap" [style]="'gap: 14px 16px; margin-top: 30px'">
            @for (n of needs; track n[0]) {
              <button type="button" class="big-choice" (click)="begin(n[0])"><v-icon [name]="n[1]" class="ink" /><b>{{ n[2] }}</b><span class="blu strong">{{ n[4] }}</span><span class="mut">{{ n[3] }}</span></button>
            }
          </div>
          <v-computer-places [style]="'display: block; margin-top: 30px'" [use]="u()" />
          <div class="line gap" [style]="'justify-content: center; margin-top: 28px'">
            <button type="button" class="btn main" (click)="u().joint.choose()">Open a file</button>
            <button type="button" class="btn" (click)="example()">Look at an example</button>
            <button type="button" class="btn" (click)="u().addServer()">Add a server ..</button>
          </div>
          <p class="mut gap" [style]="'text-align: center'">{{ u().browser ? 'The files stay on the server.' : 'Vcol sends nothing to the internet.' }}</p>
        </div>
      </div>
      <div class="foot"><span class="said">Or drop anything into this window</span></div>
    } @else {
      <div class="body">
        <div class="head"><h1>Start</h1><span class="mut">all your .vcol files, whatever is in them</span></div>
        @if (went().length) {
          <section class="block"><h2>Go on where you were</h2>
            <v-list name="Go on where you were" [cols]="cols" [rows]="went()" [icon]="icon" [height]="40" [whole]="true" (opened)="go($event)" (chosenChange)="one.set([...$event][0] ?? null)" />
          </section>
        }
        <v-computer-places [use]="u()" />
        <section class="block"><h2>Begin something new</h2>
          <div class="three" [style]="'gap: 12px'">
            @for (x of uses(); track x[0]) {
              <button type="button" class="big-choice" (click)="begin(x[0])"><v-icon [name]="x[2]" class="ink" /><b>{{ x[0] === 'explorer' ? 'File system' : x[1] }}</b><span></span><span class="mut">{{ x[3] }}</span></button>
            }
          </div>
        </section>
      </div>
      <div class="foot"><span class="said">Or drop a file or a folder anywhere in this window</span><button type="button" class="btn" (click)="u().joint.choose()">Open ..</button>
        @if (went()[0]; as w) {
          <button type="button" class="btn main" (click)="go(one() ?? w)">Go on with {{ (one() ?? w).at ? name((one() ?? w).at!.path) : 'the terminal' }}</button>
        }
      </div>
    }
  `,
})
export class StartPage {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  protected readonly needs = NEEDS;
  protected readonly name = nameOf;
  protected readonly one = signal<Went | null>(null);
  protected readonly uses = computed(() => USES.filter((x) => !this.u().hub.settings().hidden.includes(x[0])));
  protected readonly went = computed(() => this.u().hub.went().slice(0, 6));
  protected readonly icon = (w: Went) => USES.find((x) => x[0] === w.use)?.[2] ?? 'doc';
  protected readonly cols: readonly Col<Went>[] = [
    { title: '', text: (w) => (w.at ? nameOf(w.at.path) : 'Terminal'), width: 200 },
    { title: 'What it is', text: (w) => (w.use === 'versions' ? 'versions' : (WORD[w.what as What] ?? '')), width: 130, look: 'mut' },
    { title: 'Where you were', text: (w) => w.where },
    { title: '', text: (w) => said(w.time), width: 140, look: 'mut' },
  ];
  protected go(w: Went): void {
    if (w.at) void this.u().joint.openIn(w.use, w.at);
    else this.u().joint.term.home();
  }
  protected begin(id: (typeof USES)[number][0]): void {
    const j = this.u().joint;
    if (id === 'terminal') j.term.another();
    else if (id === 'archive') this.at(j.archive, () => j.archive.pack());
    else if (id === 'explorer') this.at(j.explorer, () => j.explorer.make());
    else if (id === 'dataset') this.at(j.dataset, () => j.dataset.import());
    else if (id === 'versions') this.at(j.versions, () => void j.versions.choose('Which file shall be kept?'));
    else this.at(j.database, () => j.database.work.area.set('new-file'));
  }
  private at(use: HomeUse['joint']['work'], run: () => void): void {
    this.shell.use.set(use);
    run();
  }
  /** The service makes a small file with tables to look at; it lies where the person wants it. */
  protected async example(): Promise<void> {
    const at = await this.shell.try(() => this.u().hub.ask<{ folder: number; path: string }>({ do: 'example' }));
    if (!at) return;
    void this.u().hub.look();
    await this.u().joint.open(at);
  }
}

@Component({
  selector: 'h-now',
  imports: [Icon, Kv, Meter],
  template: `
    @let h = u().hub;
    @let jobs = running();
    <section class="part">
      <h3>{{ jobs.length ? (jobs.length === 1 ? 'One job is running' : jobs.length + ' jobs are running') : 'No job is running' }}</h3>
      @for (j of jobs; track j.no) {
        <div class="line"><span class="cut">{{ j.name }}</span><b class="end">{{ share(j.done, j.total) }}</b></div>
        <v-meter [name]="j.name" [part]="j.done" [all]="j.total" />
      }
    </section>
    <section class="part">
      <h3>Not kept yet</h3>
      @for (f of h.open().slice(0, 4); track f.path) {
        <div class="cut">{{ name(f.path) }}, {{ changed(f) }}</div>
      } @empty {
        <p class="mut">Everything is kept.</p>
      }
      @if (h.open().length) {
        <button type="button" class="link" (click)="h.open().length === 1 ? u().compare(h.open()[0]!) : u().together(h.open())">Look and keep ..</button>
      }
    </section>
    <section class="part">
      <h3>Whole?</h3>
      @if (last.value(); as l) {
        <button type="button" class="line" (click)="u().checks()"><v-icon [name]="l.damaged ? 'warn' : 'tick'" [class]="l.damaged ? 'amb' : 'grn'" /><span>{{ l.damaged ? l.damaged + ' of ' + plural(l.files, 'file') + (l.damaged === 1 ? ' is damaged' : ' are damaged') : 'All were whole ' + said(l.time) }}</span></button>
      } @else {
        <button type="button" class="link" (click)="u().checks()">Not looked at yet. Check them ..</button>
      }
    </section>
    <section class="part"><h3>Room</h3><v-kv [of]="room()" /></section>
  `,
})
export class NowSide {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  protected readonly plural = plural;
  protected readonly said = said;
  protected readonly name = nameOf;
  protected readonly changed = changedWords;
  protected readonly share = percent;
  protected readonly running = computed(() => this.shell.jobs().filter((j) => j.state === 'runs').slice(0, 3));
  protected readonly last = resource({ loader: () => this.u().hub.ask<{ time: number; files: number; damaged: number } | null>({ do: 'checked' }).catch(() => null) });
  protected readonly room = computed(() => {
    const words = { database: 'Databases', dataset: 'Datasets', archive: 'Archives', fs: 'File systems' } as const;
    const h = this.u().hub;
    return [...h.bytes().map(([w, n]) => [words[w], size(n)] as const), ['Versions of all', size(sum(h.files().map((f) => f.older ?? 0)))] as const];
  });
}
