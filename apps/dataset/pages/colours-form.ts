import { Component, computed, input, model, signal } from '@angular/core';
import { Icon } from '../../../packages/common/ui/icon';
import { Pick, Seg, Tick } from '../../../packages/common/ui/parts';
import { Column, Cond, Dataset, Format, Step } from '../model';
import { RuleForm } from './cond';

/** What a spreadsheet gets when the rows go there: it knows no names of tones. */
const FILL: Readonly<Record<string, string>> = { grnbg: '#DDF3E4', ambbg: '#FBEBC8', redbg: '#FADCD9', cho: '#E8EAED' };
const TONES = [['grnbg', 'green'], ['ambbg', 'yellow'], ['redbg', 'red'], ['cho', 'grey']] as const;
type Leaf = Extract<Cond, { readonly column: string }>;

/** Colours by a rule, as a scale, as a bar, or with a word. A word always stands beside a colour. */
@Component({
  selector: 'd-colours',
  imports: [Seg, Pick, Tick, RuleForm, Icon],
  template: `
    <v-seg name="Kind of colours" [width]="60" [of]="[['rule', 'Rule'], ['scale', 'Scale'], ['bar', 'Bar']]" [(value)]="kind" />
    <h3 class="gap">Column</h3><v-pick name="Column" [of]="names()" [value]="column()" (valueChange)="picked.set($event)" />
    @switch (kind()) {
      @case ('rule') {
        @for (f of rules(); track $index; let k = $index) {
          <h3 class="gap">Rule {{ k + 1 }}</h3>
          <d-rule [d]="d()" [table]="table()" [steps]="steps()" [columns]="columns()" [rule]="$any(f.where)" (ruleChange)="put(f, { where: $event })" (gone)="drop(f)" />
          <div class="line"><v-pick name="Colour" [of]="tones" [value]="$any(f.style?.['tone'] ?? 'ambbg')" (valueChange)="style(f, { tone: $event, fill: fill[$event]! })" /><input #w class="field" aria-label="Word beside the cell" placeholder="word" [value]="$any(f.style?.['word'] ?? '')" (change)="style(f, { word: w.value })" /></div>
          <v-tick class="gap" [value]="!f.columns?.length" (valueChange)="put(f, { columns: $event ? undefined : [leaf(f).column] })">the whole row</v-tick>
        }
        <button type="button" class="link gap" (click)="add()"><v-icon name="add" /> Add a rule</button>
        <p class="small gap">The word is shown beside the cell and read aloud, so colour is never the only sign. The first rule that fits counts.</p>
      }
      @case ('scale') {
        <v-tick class="gap" [value]="!!one('scale')" (valueChange)="turn('scale', $event)" note="one tone, light to dark">More and less</v-tick>
        <p class="small">Numbers stay readable.</p>
      }
      @case ('bar') {
        <v-tick class="gap" [value]="!!one('bar')" (valueChange)="turn('bar', $event)" note="the longest bar is the largest number">A bar behind each number</v-tick>
      }
    }
  `,
})
export class ColoursForm {
  readonly d = input.required<Dataset>();
  readonly table = input.required<string>();
  readonly steps = input<readonly Step[]>([]);
  readonly columns = input.required<readonly Column[]>();
  readonly formats = model.required<readonly Format[]>();
  protected readonly tones = TONES;
  protected readonly fill = FILL;
  protected readonly kind = signal<'rule' | 'scale' | 'bar'>('rule');
  protected readonly picked = signal('');
  protected readonly column = computed(() => this.picked() || (this.columns().find((c) => c.type === 'number') ?? this.columns()[0])?.name || '');
  protected readonly names = computed(() => this.columns().filter((c) => this.kind() === 'rule' || c.type === 'number').map((c) => [c.name, c.name] as const));
  protected readonly rules = computed(() => this.formats().filter((f) => f.kind === 'rule'));
  protected leaf(f: Format): Leaf {
    return f.where as Leaf;
  }
  protected one(kind: string): Format | undefined {
    return this.formats().find((f) => f.kind === kind && f.columns?.[0] === this.column());
  }
  protected turn(kind: 'scale' | 'bar', on: boolean): void {
    const rest = this.formats().filter((f) => f !== this.one('scale') && f !== this.one('bar'));
    this.formats.set(on ? [...rest, { kind, columns: [this.column()] }] : rest);
  }
  protected put(f: Format, o: Partial<Format>): void {
    this.formats.update((l) => l.map((x) => (x === f ? (JSON.parse(JSON.stringify({ ...x, ...o })) as Format) : x)));
  }
  protected style(f: Format, o: Readonly<Record<string, string>>): void {
    this.put(f, { style: { ...(f.style ?? {}), ...o } });
  }
  protected drop(f: Format): void {
    this.formats.update((l) => l.filter((x) => x !== f));
  }
  protected add(): void {
    const number = this.columns().find((c) => c.name === this.column())?.type === 'number';
    this.formats.update((l) => [...l, { kind: 'rule', columns: [this.column()], where: number ? { column: this.column(), is: 'at_least', value: 0 } : { column: this.column(), is: 'in', values: [] }, style: { tone: 'ambbg', fill: FILL['ambbg']!, word: '' } }]);
  }
}
