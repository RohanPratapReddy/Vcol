import { Component, computed, input } from '@angular/core';
import { ICONS, IconName, IconShape } from './icons';

@Component({
  selector: 'v-icon',
  host: { class: 'icon', 'aria-hidden': 'true' },
  template: `
    <svg [attr.width]="shape().size" [attr.height]="shape().size" [attr.viewBox]="box()">
      @if (shape().fill; as fill) {
        <path class="icon-fill" [attr.d]="fill" />
      }
      <path [attr.d]="shape().line" />
    </svg>
  `,
})
export class Icon {
  readonly name = input.required<IconName>();
  protected readonly shape = computed<IconShape>(() => ICONS[this.name()]);
  protected readonly box = computed(() => `0 0 ${this.shape().size} ${this.shape().size}`);
}
