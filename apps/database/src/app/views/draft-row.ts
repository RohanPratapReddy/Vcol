import { Component, input, output } from '@angular/core';
import { Draft, LinkTarget, RULE_WORDS, RuleKind, TYPES, isWhole } from '../data/ddl';

/** One column that is being made or changed: fields in the cells of a grid of its parent. */
@Component({
  selector: 'v-draft-row',
  host: { class: 'draft-row' },
  template: `
    @let d = draft();
    <input #name class="field code" type="text" aria-label="Name" spellcheck="false" autocomplete="off" [value]="d.name" (input)="set({ name: name.value })" />
    <select #type class="field code" aria-label="Type" (change)="set({ type: type.value })">
      @for (t of types(); track t) {
        <option [value]="t" [selected]="t === d.type">{{ t }}</option>
      }
    </select>
    @if (keys()) {
      <input #key type="checkbox" aria-label="Key" [checked]="d.key" (change)="set(key.checked ? { key: true, empty: false } : { key: false })" />
    }
    <input #empty type="checkbox" aria-label="May be empty" [checked]="d.empty && !d.key" [disabled]="d.key" (change)="set({ empty: empty.checked })" />
    <span class="draft-start">
      <input #start class="field" type="text" aria-label="Default" autocomplete="off" [attr.list]="canNext() ? 'next-number' : null" [value]="d.start" (input)="set({ start: start.value })" />
    </span>
    @if (rules()) {
      <span class="draft-rule">
        <select #rule class="field" aria-label="Rule" (change)="setRule(rule.value)">
          @for (r of words; track r[0]) {
            <option [value]="r[0]" [selected]="r[0] === d.rule">{{ r[1] }}</option>
          }
        </select>
        @if (d.rule === 'link') {
          <select #target class="field" aria-label="Table it belongs to" (change)="set({ value: target.value })">
            <option value="" [selected]="!d.value"></option>
            @for (t of targets(); track $index) {
              <option [value]="json(t)" [selected]="json(t) === d.value">{{ t.table }}, {{ t.column }}</option>
            }
          </select>
        } @else if (d.rule !== '' && d.rule !== 'unique') {
          <input #value class="field" type="text" aria-label="Value of the rule" [placeholder]="d.rule === 'in' ? 'open, paid, sent' : ''" [value]="d.value" (input)="set({ value: value.value })" />
        }
      </span>
    }
  `,
})
export class DraftRow {
  readonly draft = input.required<Draft>();
  readonly targets = input<readonly LinkTarget[]>([]);
  readonly keys = input(true);
  readonly rules = input(true);
  /** Only what is different: two quick changes must not take back each other. */
  readonly changed = output<Partial<Draft>>();
  protected readonly words = RULE_WORDS;
  protected readonly json = JSON.stringify;
  protected readonly types = (): readonly string[] => ((TYPES as readonly string[]).includes(this.draft().type) ? TYPES : [this.draft().type, ...TYPES]);
  protected readonly canNext = (): boolean => this.keys() && this.draft().key && isWhole(this.draft().type);

  protected set(more: Partial<Draft>): void {
    this.changed.emit(more);
  }

  protected setRule(rule: string): void {
    this.set({ rule: rule as RuleKind, value: '' });
  }
}
