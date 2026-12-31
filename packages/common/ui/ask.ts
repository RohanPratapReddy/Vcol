import { Component, booleanAttribute, inject, input } from '@angular/core';
import { Shell } from '../frame/shell';
import { Win } from './win';

/** A question with a few buttons. It settles with the number of the button. */
@Component({
  selector: 'v-ask',
  imports: [Win],
  template: `
    <v-win [title]="title()" [width]="560" (closed)="shell.shut()">
      @for (l of lines(); track $index) {
        <p class="lines" [class.gap]="!$first">{{ l }}</p>
      }
      <ng-container foot>
        @for (b of buttons(); track $index) {
          <button type="button" class="btn" [class.main]="b[1]" (click)="shell.shut($index)">{{ b[0] }}</button>
        }
      </ng-container>
    </v-win>
  `,
})
export class AskWindow {
  protected readonly shell = inject(Shell);
  readonly title = input.required<string>();
  readonly lines = input<readonly string[]>([]);
  readonly buttons = input.required<readonly (readonly [string, boolean?])[]>();
}
export async function ask(shell: Shell, title: string, lines: readonly string[], buttons: readonly (readonly [string, boolean?])[]): Promise<number> {
  return (await shell.window<number>(AskWindow, { title, lines, buttons })) ?? -1;
}

/** One line of text. It settles with it, undefined when nothing was wanted. */
@Component({
  selector: 'v-ask-text',
  imports: [Win],
  template: `
    <v-win [title]="title()" [width]="480" (closed)="shell.shut()">
      <form id="ask-text" (submit)="$event.preventDefault(); send(box.value)">
        <label class="mut" for="ask-box">{{ word() }}</label>
        <input #box id="ask-box" class="field gap" [style]="'width: 100%'" autofocus autocomplete="off" [type]="secret() ? 'password' : 'text'" [value]="value()" (focus)="box.select()" />
        @if (note()) {
          <p class="small gap lines">{{ note() }}</p>
        }
      </form>
      <ng-container foot>
        <button type="button" class="btn" (click)="shell.shut()">Cancel</button>
        <button type="submit" form="ask-text" class="btn main">{{ button() }}</button>
      </ng-container>
    </v-win>
  `,
})
export class AskText {
  protected readonly shell = inject(Shell);
  readonly title = input.required<string>();
  readonly word = input('Name');
  readonly value = input('');
  readonly note = input('');
  readonly button = input('Done');
  readonly secret = input(false, { transform: booleanAttribute });
  protected send(v: string): void {
    if (v.trim()) this.shell.shut(this.secret() ? v : v.trim());
  }
}
export function askText(shell: Shell, o: { readonly title: string; readonly word?: string; readonly value?: string; readonly note?: string; readonly button?: string; readonly secret?: boolean }): Promise<string | undefined> {
  return shell.window<string>(AskText, o);
}
