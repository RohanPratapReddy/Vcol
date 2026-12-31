import { Component, computed, inject, signal } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import { Win } from '../../../packages/common/ui/win';
import { STEPS } from '../steps';

@Component({
  selector: 'd-step-picker',
  imports: [Win, Icon],
  template: `
    <v-win title="Add a step" [width]="620" (closed)="shell.shut()">
      <input #q class="field" [style]="'width: 100%'" type="search" placeholder="Find a step" aria-label="Find a step" [value]="text()" (input)="text.set(q.value)" (keydown.enter)="first()" />
      <div class="two gap">
        @for (side of sides(); track $index) {
          <div>
            @for (g of side; track g.title) {
              <h3 class="mut">{{ g.title }}</h3>
              @for (s of g.steps; track s.do) {
                <button type="button" class="stepline" (click)="shell.shut(s.do)"><v-icon [name]="s.icon" /><b>{{ s.word }}</b><span class="small cut">{{ s.note }}</span></button>
              }
            }
          </div>
        }
      </div>
    </v-win>
  `,
})
export class StepPicker {
  protected readonly shell = inject(Shell);
  protected readonly text = signal('');
  private readonly fits = computed(() => STEPS.filter((s) => `${s.word} ${s.note}`.toLowerCase().includes(this.text().trim().toLowerCase())));
  protected readonly sides = computed(() => [['Choose rows', 'Order', 'Sum up'], ['Change columns', 'Show']].map((side) => side.map((title) => ({ title, steps: this.fits().filter((s) => s.group === title) })).filter((g) => g.steps.length)));
  protected first(): void {
    const s = this.fits()[0];
    if (s) this.shell.shut(s.do);
  }
}
