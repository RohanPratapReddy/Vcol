import { Component, computed, input } from '@angular/core';
import { ICONS, IconName } from './icons';

@Component({
  selector: 'v-icon',
  host: { class: 'icon', 'aria-hidden': 'true' },
  template: `<svg [attr.width]="size()" [attr.height]="size()" [attr.viewBox]="box()"><path [attr.d]="line()" /></svg>`,
})
export class Icon {
  readonly name = input.required<IconName>();
  private readonly shape = computed(() => ICONS[this.name()]);
  protected readonly size = computed(() => (typeof this.shape() === 'string' ? 14 : (this.shape()[0] as number)));
  protected readonly line = computed(() => (typeof this.shape() === 'string' ? this.shape() : this.shape()[1]) as string);
  protected readonly box = computed(() => `0 0 ${this.size()} ${this.size()}`);
}
