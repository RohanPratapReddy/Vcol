import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { count, moment, plural, said } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import type { Page } from '../../../packages/common/frame/use';
import { ask } from '../../../packages/common/ui/ask';
import { Col, List } from '../../../packages/common/ui/list';
import { Kv, Tick } from '../../../packages/common/ui/parts';
import { Place, nameOf } from '../../../packages/common/wire/link';
import type { VersionUse } from '../version';

interface OldState {
  readonly table: string;
  readonly database: string;
  /** Number of the change that replaced it. */
  readonly version: number;
  readonly time: number;
  readonly values: number;
  readonly rows: number;
}
const chosen = signal<OldState | null>(null);
const list = signal<readonly OldState[]>([]);
const keeps = signal(true);
const days = signal(30);

/** Values that changes have replaced and that still lie in the file itself. */
@Component({
  selector: 'v-inside',
  imports: [List],
  template: `
    <div class="body">
      <div class="head"><h1>Older states of {{ name() }}</h1><span class="mut">kept inside the file itself</span></div>
      <v-list [whole]="true" name="Older states" [height]="42" [rows]="all.value() ?? []" [cols]="cols" [icon]="icon" [chosen]="picked()" (chosenChange)="pick($event)" [none]="all.isLoading() ? 'Reading ..' : 'There is none.'" />
      @if (all.error(); as e) {
        <p class="amb gap">{{ e.message }}</p>
      }
      <p class="small gap">For small mistakes: they come by themselves with every change.</p>
    </div>
    <div class="foot"><span class="said">{{ picked().size ? '1 state chosen' : '' }}</span><button type="button" class="btn" (click)="undo()">Undo the last change</button>
      @if (one(); as s) {
        <button type="button" class="btn main" (click)="go(s)">Go back to before {{ said(s.time) }} ..</button>
      }
    </div>
  `,
})
export class Inside {
  private readonly shell = inject(Shell);
  readonly u = input.required<VersionUse>();
  readonly at = input.required<Place>();
  protected readonly said = said;
  protected readonly name = computed(() => nameOf(this.at().path));
  protected readonly all = resource({ params: () => this.at(), loader: ({ params: at }) => this.u().link.use<readonly OldState[]>('versions', at, { do: 'inside' }) });
  protected readonly one = computed(() => ((this.all.hasValue() ? this.all.value() : []).includes(chosen()!) ? chosen() : null));
  protected readonly picked = computed<ReadonlySet<OldState>>(() => new Set(this.one() ? [this.one()!] : []));
  protected readonly icon = () => 'clock' as const;
  protected readonly cols: readonly Col<OldState>[] = [
    { title: 'When', width: 220, text: (s) => said(s.time) },
    { title: 'What a change replaced', text: (s) => [s.values ? plural(s.values, 'value') : '', s.rows ? `${plural(s.rows, 'row')} that ${s.rows === 1 ? 'was' : 'were'} deleted` : ''].filter(Boolean).join(', ') || 'nothing' },
    { title: 'Table', width: 180, look: 'mut', text: (s) => (s.database ? `${s.database}.${s.table}` : s.table) },
  ];
  constructor() {
    effect(() => {
      if (!this.all.hasValue()) return;
      list.set(this.all.value());
      this.u().status.set(`${plural(this.all.value().length, 'older state')} ${this.all.value().length === 1 ? 'is' : 'are'} in the file`);
    });
  }
  protected pick(s: ReadonlySet<OldState>): void {
    chosen.set([...s][0] ?? null);
  }
  protected async undo(): Promise<void> {
    if ((await ask(this.shell, 'Undo the last change?', [`The last change of ${this.name()} is taken back, as long as its old values are still there.`], [['Cancel'], ['Undo it', true]])) !== 1) return;
    if ((await this.shell.try(() => this.u().link.use('versions', this.at(), { do: 'inside_undo' }).then(() => true))) === undefined) return;
    this.all.reload();
    this.shell.say('The last change is taken back');
  }
  protected async go(s: OldState): Promise<void> {
    if ((await ask(this.shell, `Go back to before ${moment(s.time)}?`, [`The table ${s.table} becomes what it was then.`, keeps() ? `What is there now is kept for ${days()} days.` : 'What is there now is lost.'], [['Cancel'], ['Go back', true]])) !== 1) return;
    if ((await this.shell.try(() => this.u().link.use('versions', this.at(), { do: 'inside_restore', table: s.table, database: s.database, version: s.version, ...(keeps() ? { keep_days: days() } : {}) }).then(() => true))) === undefined) return;
    this.all.reload();
    this.shell.say(`${s.table} is as it was`);
  }
}
@Component({
  selector: 'v-inside-side',
  imports: [Kv, Tick],
  template: `
    @if (one(); as s) {
      <section class="part"><h3>What would come back</h3><v-kv [of]="[['Changes undone', '' + undone().length], ['Values', count(values())], ['Rows', count(rows())]]" /></section>
    }
    <section class="part"><h3>Keep</h3><v-tick [(value)]="keeps">what is replaced now, too</v-tick><label class="line"><span [style]="'flex: 1'">For, in days</span><input #d class="field" [style]="'width: 100px'" type="number" min="1" [value]="days()" (input)="days.set(+d.value || 30)" /></label></section>
    <section class="part"><h3>Need more?</h3><p class="small">Versions with names lie beside the file. With them you can compare months, try something out, or keep a state for good.</p><button type="button" class="link" (click)="u().openFile(at())">Begin with versions ..</button></section>
  `,
})
export class InsideSide {
  readonly u = input.required<VersionUse>();
  readonly page = input.required<Page>();
  protected readonly count = count;
  protected readonly keeps = keeps;
  protected readonly days = days;
  protected readonly one = chosen;
  protected readonly at = computed(() => this.page().inputs['at'] as Place);
  /** All changes of this table since then. */
  protected readonly undone = computed(() => list().filter((s) => s.table === chosen()?.table && s.database === chosen()?.database && s.version >= chosen()!.version));
  protected readonly values = computed(() => this.undone().reduce((a, s) => a + s.values, 0));
  protected readonly rows = computed(() => this.undone().reduce((a, s) => a + s.rows, 0));
}
