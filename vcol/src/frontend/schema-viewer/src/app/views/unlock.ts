import { Component, inject, signal } from '@angular/core';
import { Desk } from '../state/desk';
import { messageOf } from '../wire/connection';

/** The desktop program, when this account has users of Vcol: the password of their file comes first. */
@Component({
  selector: 'v-unlock',
  host: { class: 'sign-in', role: 'main' },
  template: `
    <h1>Vcol is locked</h1>
    <p>There are users of Vcol on this account. The password of their file opens it; then each one signs in.</p>
    <form class="form-column" (submit)="$event.preventDefault(); go()">
      <label>Password of the file of users<input #pw class="field" type="password" autocomplete="off" autofocus [value]="text()" (input)="text.set(pw.value)" /></label>
      @if (wrong(); as w) {
        <p class="bad-text" role="alert">{{ w }}</p>
      }
      <div class="form-foot end"><button type="submit" class="button main" [disabled]="!text() || busy()">{{ busy() ? 'Opening' : 'Open' }}</button></div>
    </form>
  `,
})
export class Unlock {
  private readonly desk = inject(Desk);
  protected readonly text = signal('');
  protected readonly busy = signal(false);
  protected readonly wrong = signal<string | null>(null);

  protected async go(): Promise<void> {
    if (this.busy()) return;
    this.busy.set(true);
    this.wrong.set(null);
    try {
      await this.desk.unlock(this.text());
    } catch (e) {
      this.wrong.set(messageOf(e));
    } finally {
      this.text.set('');
      this.busy.set(false);
    }
  }
}
