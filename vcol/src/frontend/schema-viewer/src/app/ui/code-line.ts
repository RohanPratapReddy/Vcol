import { Component, computed, input } from '@angular/core';
import { colour } from '../data/code';

/** One line of a command with its colours, for lists. */
@Component({
  selector: 'v-code',
  host: { class: 'code code-line' },
  template: `@for (p of parts(); track $index) {<span [class]="p.look">{{ p.text }}</span>}`,
})
export class CodeLine {
  readonly text = input.required<string>();
  readonly names = input<ReadonlyMap<string, string>>();
  protected readonly parts = computed(() => colour(this.text(), 0, undefined, this.names()).parts);
}
