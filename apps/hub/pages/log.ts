import { Component, computed, inject, input, resource, signal } from '@angular/core';
import { count, moment, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { ask } from '../../../packages/common/ui/ask';
import type { IconName } from '../../../packages/common/ui/icons';
import { Col, List } from '../../../packages/common/ui/list';
import { Seg } from '../../../packages/common/ui/parts';
import { Place, nameOf } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';

interface State {
  readonly on: boolean;
  readonly exists: boolean;
  readonly records?: number;
}
interface Line {
  readonly number: number;
  readonly time: number;
  readonly level: 'info' | 'warning' | 'error';
  readonly event: string;
  readonly call: string;
  readonly error?: string;
  readonly ms?: number;
  readonly rows?: number;
}
interface Lines {
  readonly records: readonly Line[];
  readonly whole: boolean;
}
type Level = 'info' | 'warning';
const FEW = 8, MORE = 1000;
const EVENT: Readonly<Record<string, string>> = { opened: 'Opened', read: 'Read', saved: 'Saved', slow: 'Slow', folded: 'Tidied', command: 'Command ran', imported: 'Imported', exported: 'Exported', repaired: 'Repaired', done: 'Done', refused: 'Refused', failed: 'Failed' };
const HOW: Readonly<Record<Line['level'], IconName>> = { info: 'check', warning: 'warn', error: 'warn' };

/** What was done with one file and how that went: off until somebody switches it on (task `filelog`). */
@Component({
  selector: 'h-log',
  imports: [List, Seg],
  host: { '[style.display]': "'block'" },
  template: `
    <section class="block">
      <h2>What was done with it</h2>
      @if (state.error()) {
        <p class="mut">It has no log that can be read here.</p>
      } @else if (state.hasValue()) {
        @if (state.value(); as s) {
          @if (s.exists) {
            <v-seg name="Which lines" [of]="levels" [(value)]="level" [width]="150" />
            @if (lines.error()) {
              <p class="mut gap">Only who has all rights on the file sees what others did.</p>
            } @else {
              <v-list class="gap" [style]="'display: block'" name="What was done with it" [whole]="true" [height]="36" [picks]="false" [cols]="cols" [rows]="rows()" [icon]="icon" [iconLook]="look" [none]="lines.isLoading() ? 'Looking ..' : level() === 'info' ? 'Nothing yet. A line is written a few seconds after something was done.' : 'No problems.'" />
            }
            @if (lines.hasValue() && !lines.value().whole) {
              <p class="small gap">The log is damaged: only what stands before the damage is shown.</p>
            }
          }
          <p class="small gap">{{ s.on ? 'The log is on.' : s.exists ? 'The log is off. What is in it stays.' : 'The log is off: nothing is written down.' }} It holds what was done, when, and how it went, for 30 days: never values or texts of commands.</p>
          <p class="gap">
            <button type="button" class="btn" [disabled]="busy()" (click)="turn(!s.on)">{{ s.on ? 'Switch off' : 'Switch on' }}</button>&ngsp;
            @if (s.exists) {
              @if (more() || all().length > few) {
                <button type="button" class="btn" (click)="more.set(!more())">{{ more() ? 'Show fewer' : 'Show more' }}</button>&ngsp;
              }
              <button type="button" class="btn" [disabled]="busy()" (click)="state.reload(); lines.reload()">Look again</button>&ngsp;
              <button type="button" class="btn" [disabled]="busy()" (click)="discard()">Delete the log ..</button>
            }
          </p>
        }
      }
    </section>
  `,
})
export class FileLog {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  readonly at = input.required<Place>();
  protected readonly few = FEW;
  protected readonly levels: readonly (readonly [Level, string])[] = [['info', 'All'], ['warning', 'Only problems']];
  protected readonly level = signal<Level>('info');
  protected readonly more = signal(false);
  protected readonly busy = signal(false);
  protected readonly state = resource({ params: () => this.at(), loader: ({ params: at, abortSignal }) => this.u().link.use<State>('filelog', at, { do: 'state' }, { stop: abortSignal }) });
  protected readonly lines = resource({
    params: () => (this.state.hasValue() && this.state.value().exists ? { at: this.at(), level: this.level(), limit: this.more() ? MORE : FEW + 1 } : undefined),
    loader: ({ params: p, abortSignal }) => this.u().link.use<Lines>('filelog', p.at, { do: 'list', level: p.level, limit: p.limit }, { stop: abortSignal }),
  });
  protected readonly all = computed(() => (this.lines.hasValue() ? this.lines.value().records : []));
  protected readonly rows = computed(() => (this.more() ? this.all() : this.all().slice(0, FEW)));
  protected readonly icon = (l: Line): IconName => HOW[l.level];
  protected readonly look = (l: Line): string => (l.level === 'info' ? '' : 'amb');
  protected readonly cols: readonly Col<Line>[] = [
    { title: 'What', text: (l) => EVENT[l.event] ?? l.event, grow: 1 },
    { title: 'How it went', text: (l) => l.error ?? (l.rows ? plural(l.rows, 'row') : 'fine'), grow: 1.2 },
    { title: 'By', text: (l) => l.call, grow: 1, look: 'mut mono' },
    { title: 'Took', text: (l) => (l.ms === undefined ? '' : l.ms < 1 ? 'under 1 ms' : `${count(l.ms)} ms`), width: 110, right: true, look: 'num mono' },
    { title: 'When', text: (l) => moment(l.time), width: 150, look: 'mut' },
  ];

  protected async turn(on: boolean): Promise<void> {
    if (await this.tell(on ? 'on' : 'off')) this.u().status.set(`The log of ${nameOf(this.at().path)} is ${on ? 'on' : 'off'}`);
  }
  protected async discard(): Promise<void> {
    const name = nameOf(this.at().path);
    if ((await ask(this.shell, `Delete the log of ${name}?`, ['All its lines are gone for good, and it is switched off. The file itself stays as it is.'], [['Keep it'], ['Delete the log', true]])) !== 1) return;
    if (await this.tell('discard')) this.u().status.set(`The log of ${name} is deleted`);
  }
  private async tell(what: 'on' | 'off' | 'discard'): Promise<boolean> {
    this.busy.set(true);
    const ok = await this.shell.try(() => this.u().link.use('filelog', this.at(), { do: what }).then(() => true));
    this.busy.set(false);
    if (ok) this.state.reload();
    return !!ok;
  }
}
