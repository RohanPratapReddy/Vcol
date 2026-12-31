import { Component, input, linkedSignal } from '@angular/core';

const LEAST = 90;

/** A part at the lower end of the page, whose upper border can be drawn up and down. */
@Component({
  selector: 'v-bottom',
  host: { class: 'bottom', '[style.height.px]': 'height()' },
  template: `
    <div
      class="splitter flat"
      role="separator"
      aria-orientation="horizontal"
      tabindex="0"
      [attr.aria-label]="'Height of ' + name()"
      [attr.aria-valuenow]="height()"
      (pointerdown)="drag($event)"
      (keydown.arrowUp)="set(height() + 16); $event.preventDefault()"
      (keydown.arrowDown)="set(height() - 16); $event.preventDefault()"
    ></div>
    <ng-content />
  `,
})
export class Bottom {
  readonly name = input.required<string>();
  readonly first = input(240);
  protected readonly height = linkedSignal(() => this.first());

  protected set(h: number): void {
    this.height.set(Math.round(Math.max(LEAST, Math.min(window.innerHeight - 260, h))));
  }

  protected drag(e: PointerEvent): void {
    if (e.button) return;
    e.preventDefault();
    const bar = e.currentTarget as HTMLElement;
    const from = e.clientY + this.height();
    bar.setPointerCapture(e.pointerId);
    const move = (m: PointerEvent): void => this.set(from - m.clientY);
    const up = (): void => {
      bar.removeEventListener('pointermove', move);
      bar.removeEventListener('lostpointercapture', up);
    };
    bar.addEventListener('pointermove', move);
    bar.addEventListener('lostpointercapture', up);
  }
}
