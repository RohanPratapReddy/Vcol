import { Component, ElementRef, afterNextRender, inject, input, output } from '@angular/core';

/** A window over the page. The browser keeps the focus inside, and Escape closes it. */
@Component({
  selector: 'v-dialog',
  template: `
    <dialog class="dialog" aria-labelledby="dialog-title" (cancel)="$event.preventDefault(); closed.emit()" (keydown)="$event.stopPropagation()">
      <h2 id="dialog-title">{{ title() }}</h2>
      <ng-content />
    </dialog>
  `,
})
export class Dialog {
  readonly title = input.required<string>();
  readonly closed = output<void>();
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;

  constructor() {
    afterNextRender(() => this.host.querySelector('dialog')?.showModal());
  }
}
