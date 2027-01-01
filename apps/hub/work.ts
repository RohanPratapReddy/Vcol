import { Component, Injector, computed, input, signal } from '@angular/core';
import { clock, moment, percent } from '../../packages/common/data';
import { Shell } from '../../packages/common/frame/shell';
import { LeftGroup, Page, Side, Tool, Use } from '../../packages/common/frame/use';
import { Icon } from '../../packages/common/ui/icon';
import type { IconName } from '../../packages/common/ui/icons';
import { Col, List } from '../../packages/common/ui/list';
import { Kv, Meter } from '../../packages/common/ui/parts';
import { Jobs } from '../database/src/app/state/jobs';
import { Joint, USES, signOf } from './joint';

type Sort = 'runs' | 'waits' | 'asks' | 'done';
/** A job of any use, also of the database app, which keeps its own. */
export interface Work {
  readonly key: string;
  readonly use: string;
  readonly name: string;
  readonly sort: Sort;
  readonly at: number;
  readonly part: number;
  readonly all: number;
  readonly says: string;
  readonly good: boolean;
  readonly stop?: () => void;
  readonly show?: () => void;
}
const WORDS: Readonly<Record<Sort, string>> = { runs: 'Running', waits: 'Waiting', asks: 'Needs an answer', done: 'Done today' };
const useWord = (id: string): string => USES.find((u) => u[0] === id)?.[1] ?? 'All files';

export class JobsUse extends Use {
  override readonly computer = false;
  readonly id = 'jobs';
  readonly word = 'Jobs';
  readonly icon = 'jobs' as const;
  private readonly shell: Shell;
  private readonly mine: Jobs;
  private readonly joint: Joint;
  readonly sort = signal<Sort | null>(null);
  readonly one = signal('');
  constructor(injector: Injector) {
    super(injector);
    this.shell = injector.get(Shell);
    this.mine = injector.get(Jobs);
    this.joint = injector.get(Joint);
  }
  readonly all = computed<readonly Work[]>(() => [
    ...this.shell.jobs().map((j): Work => ({ key: `s${j.no}`, use: j.use, name: j.name, sort: j.state === 'runs' ? 'runs' : 'done', at: j.at, part: j.done, all: j.total, says: j.state === 'runs' ? this.rest(j.at, j.done, j.total) : j.state === 'done' ? 'done' : j.state === 'stopped' ? 'stopped, nothing half done stays' : j.text, good: j.state === 'done' || j.state === 'runs', stop: j.stop, show: j.show })),
    ...this.mine.all().map((j): Work => {
      const s = j.state();
      const f = s === 'failed' && !j.seen();
      return { key: `d${j.id}`, use: 'database', name: j.note.name, sort: s === 'waiting' ? 'waits' : s === 'running' ? 'runs' : f ? 'asks' : 'done', at: 0, part: j.done(), all: j.total(), says: j.over() ? j.said() : j.detail(), good: s !== 'failed' && s !== 'stopped', stop: () => j.halt(), show: () => { j.seen.set(true); this.shell.use.set(this.joint.database); this.joint.database.work.area.set('import'); } };
    }),
  ]);
  private rest(at: number, done: number, total: number): string {
    const s = (Date.now() - at) / 1000;
    if (!done || !total || s < 3) return '';
    const n = Math.round((s * (total - done)) / done);
    return n < 90 ? `${n} seconds left` : `${Math.round(n / 60)} minutes left`;
  }
  readonly open = computed(() => this.all().filter((j) => j.sort !== 'done'));
  override readonly title = computed(() => 'Vcol');
  override readonly panes = computed(() => ['Jobs']);
  override readonly foot = computed(() => 'all uses together');
  override readonly count = computed(() => `${this.open().length} open`);
  override readonly chosen = computed(() => this.sort() ?? 'runs');
  readonly shown = computed(() => {
    const s = this.sort();
    return s && s !== 'done' ? this.open().filter((j) => j.sort === s) : this.open();
  });
  readonly over = computed(() => this.all().filter((j) => j.sort === 'done'));
  readonly now = computed(() => this.all().find((j) => j.key === this.one()) ?? this.shown()[0] ?? null);
  override readonly left = computed<readonly LeftGroup[]>(() => {
    const icons = { runs: 'jobs', waits: 'clock', done: 'tick', asks: 'warn' } as const;
    return [{ title: 'Jobs', rows: (['runs', 'waits', 'done', 'asks'] as const).map((s) => ({ key: s, icon: icons[s], name: WORDS[s], right: String(this.all().filter((j) => j.sort === s).length || ''), run: () => this.sort.set(s) })) }];
  });
  override readonly tools = computed<readonly (Tool | '|')[]>(() => [{ icon: 'open', word: 'Open ..', run: () => void this.joint.choose() }]);
  override readonly side = computed<readonly Side[]>(() => (this.now() ? [{ title: this.now()!.name, view: JobSide, inputs: { u: this } }] : []));
  home(): void {
    this.shell.open(new Page(this, 'jobs', 'Jobs', JobsPage, { u: this }));
  }
  openFile(): Promise<boolean> {
    return Promise.resolve(false);
  }
}

@Component({
  selector: 'h-jobs',
  imports: [Icon, List, Meter],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Jobs</h1><span class="mut">long work of all uses, also of the terminal</span></div>
      @for (j of u().shown(); track j.key) {
        <div class="box pad line" [class.pale]="j === u().now()" [style]="'margin-bottom: 10px; gap: 14px'" (click)="u().one.set(j.key)">
          <v-icon [name]="sign(j.use)" class="ink" />
          <div [style]="'flex: 1; min-width: 0'"><b class="cut">{{ j.name }}</b><br /><span class="small">{{ word(j.use) }}</span></div>
          <div [style]="'width: 300px'"><v-meter [name]="j.name" [part]="j.part" [all]="j.all || 1" /><span class="small">{{ j.says }}</span></div>
          <b [style]="'width: 90px'" [class.amb]="j.sort === 'asks'">{{ j.sort === 'asks' ? 'asks' : j.sort === 'waits' ? 'waits' : j.all ? share(j.part, j.all) : 'runs' }}</b>
          @if (j.sort === 'asks') {
            <button type="button" class="btn" (click)="j.show?.()">Look ..</button>
          } @else {
            <button type="button" class="btn" (click)="j.stop?.()">Stop</button>
          }
        </div>
      } @empty {
        <p class="mut">No job is open.</p>
      }
      <section class="block gap"><h2>Done today</h2>
        <v-list name="Done today" [whole]="true" [height]="38" [cols]="cols" [rows]="u().over()" [icon]="icon" [iconLook]="look" [picks]="false" none="Nothing yet." (chosenChange)="u().one.set([...$event][0]?.key ?? '')" (opened)="$event.show?.()" />
      </section>
    </div>
    <div class="foot"><span class="said">Jobs go on when you change to another use</span></div>
  `,
})
export class JobsPage {
  readonly u = input.required<JobsUse>();
  protected readonly sign = signOf;
  protected readonly word = useWord;
  protected readonly share = percent;
  protected readonly icon = (j: Work): IconName => (j.good ? 'tick' : 'warn');
  protected readonly look = (j: Work): string => (j.good ? 'grn' : 'amb');
  protected readonly cols: readonly Col<Work>[] = [
    { title: '', text: (j) => j.name, grow: 1.4 },
    { title: 'Use', text: (j) => useWord(j.use), width: 120, look: 'mut' },
    { title: 'Result', text: (j) => j.says, grow: 1 },
    { title: 'When', text: (j) => (j.at ? clock(j.at) : ''), width: 100, look: 'mut' },
  ];
}
@Component({
  selector: 'h-job-side',
  imports: [Kv],
  template: `
    @let j = u().now();
    @if (j) {
      <section class="part"><v-kv [of]="facts()" /></section>
      <section class="part"><h3>If you close Vcol</h3><p class="small">You are asked: wait for it, or stop it. Nothing half done stays behind either way.</p></section>
    }
  `,
})
class JobSide {
  readonly u = input.required<JobsUse>();
  protected readonly facts = computed(() => {
    const j = this.u().now()!;
    return [...(j.at ? [['Begun', moment(j.at)] as const] : []), ['Use', useWord(j.use)] as const, ...(j.all ? [['Done', percent(j.part, j.all)] as const] : []), ...(j.says ? [['Now', j.says] as const] : [])];
  });
}
