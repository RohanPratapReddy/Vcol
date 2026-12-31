import { Component, inject, signal } from '@angular/core';
import { DESK, desk } from '../wire/desk';
import { messageOf } from '../wire/connection';
import { Link } from '../wire/link';

/** All that is to be seen while there is no way to the service, or nobody has signed in to it. */
@Component({
  selector: 'v-sign-in',
  host: { class: 'sheet', role: 'main', '[style]': '\'height: 100%\'' },
  template: `
    <div class="center">
      @if (locked()) {
        <h1>Vcol is locked</h1>
        <p>This account has users of Vcol. Their file needs its password before anything opens.</p>
        <form class="line" (submit)="$event.preventDefault(); unlock(u.value)"><input #u class="field" type="password" aria-label="Password" autofocus /><button class="btn main" [disabled]="busy()">Open</button></form>
      } @else if (link.state() === 'refused') {
        <h1>{{ desktop ? 'Vcol could not begin' : 'This page has no connection' }}</h1>
        <p>{{ desktop ? 'Close it and start it again.' : 'The address of the app works once and for 30 seconds, and only in the tab that opened it.\nStart it again: it opens a new page.' }}</p>
      } @else if (link.state() === 'signing') {
        <h1>{{ link.me() ? 'Choose a new password' : 'Sign in to Vcol' }}</h1>
        <p>{{ link.me() ? 'It has to be changed before you go on.' : link.put() ? 'You were signed out: ' + link.put() : 'Whoever started this app makes the accounts, and can give you a new password.' }}</p>
        <form [style]="'display: grid; gap: 10px; width: 300px; text-align: left'" (submit)="$event.preventDefault(); link.me() ? change(a.value, b.value) : enter(a.value, b.value)">
          <label for="s1" class="half">{{ link.me() ? 'Password until now' : 'Name or e-mail address' }}</label>
          <input id="s1" #a class="field" [type]="link.me() ? 'password' : 'text'" [attr.autocomplete]="link.me() ? 'current-password' : 'username'" autofocus />
          <label for="s2" class="half">{{ link.me() ? 'New password, 8 characters or more' : 'Password' }}</label>
          <input id="s2" #b class="field" type="password" [attr.autocomplete]="link.me() ? 'new-password' : 'current-password'" />
          <button class="btn main" [disabled]="busy()">{{ link.me() ? 'Save' : 'Sign in' }}</button>
        </form>
      } @else {
        <h1>Vcol</h1>
        <p role="status">Connecting ..</p>
      }
      @if (problem()) {
        <p class="amb" role="alert">{{ problem() }}</p>
      }
    </div>
  `,
})
export class SignIn {
  protected readonly desktop = DESK;
  protected readonly link = inject(Link);
  protected readonly busy = signal(false);
  protected readonly problem = signal('');
  readonly locked = signal(false);

  private async go(f: () => Promise<unknown>): Promise<void> {
    this.busy.set(true);
    this.problem.set('');
    try {
      await f();
    } catch (e) {
      this.problem.set(messageOf(e));
    } finally {
      this.busy.set(false);
    }
  }
  protected enter(name: string, password: string): void {
    void this.go(() => this.link.enter(name, password));
  }
  protected change(was: string, now: string): void {
    void this.go(() => this.link.password(was, now));
  }
  protected unlock(password: string): void {
    void this.go(async () => {
      await desk.unlock(password);
      this.locked.set(false);
      this.link.start();
    });
  }
}
