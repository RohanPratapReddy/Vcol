import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { Provider } from '../state/provider';
import { Dialog } from '../ui/dialog';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';

/** The own account in the service: another password, and signing in with a provider. */
@Component({
  selector: 'v-account',
  imports: [Dialog],
  template: `
    @if (link.account() && link.me(); as m) {
      <v-dialog [title]="'Your account: ' + link.me()!.name" (closed)="leave()">
        <form autocomplete="off" (submit)="$event.preventDefault(); change()">
          <label>Password until now <input #w class="field" [type]="kind()" autocomplete="current-password" autofocus [value]="was()" (input)="was.set(w.value)" /></label>
          <label>New password <input #a class="field" [type]="kind()" autocomplete="new-password" [value]="now()" (input)="now.set(a.value)" /></label>
          <label>New password again <input #b class="field" [type]="kind()" autocomplete="new-password" [value]="again()" (input)="again.set(b.value)" /></label>
          <label class="choice"><input type="checkbox" [checked]="shown()" (change)="shown.set(!shown())" /> Show</label>
          @if (unlike()) {
            <p class="mid">The two new passwords are not the same.</p>
          }
          @if (problem() ?? provider.problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          @if (said(); as s) {
            <p role="status">{{ s }}</p>
          }
          @if (provider.waiting(); as w) {
            <p role="status">Sign in at {{ w }} in the other window. <button type="button" class="link" (click)="provider.stop()">Cancel</button></p>
          } @else {
            @for (x of link.providers(); track x) {
              <p><button type="button" class="link" (click)="join(x)">Sign in with {{ x }} from now on</button></p>
            }
          }
          <div class="dialog-foot">
            <button type="button" class="button" (click)="leave()">Close</button>
            <button type="submit" class="button main" [disabled]="busy() || !was() || !now() || !again() || unlike()">Change password</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class AccountWindow {
  protected readonly link = inject(Connection);
  protected readonly provider = inject(Provider);
  protected readonly was = signal('');
  protected readonly now = signal('');
  protected readonly again = signal('');
  protected readonly shown = signal(false);
  protected readonly busy = signal(false);
  protected readonly said = signal<string | null>(null);
  protected readonly problem = signal<string | null>(null);
  protected readonly kind = computed(() => (this.shown() ? 'text' : 'password'));
  protected readonly unlike = computed(() => !!this.again() && this.now() !== this.again());

  constructor() {
    effect(() => {
      if (!this.link.account()) return;
      untracked(() => {
        this.empty();
        this.said.set(null);
        this.problem.set(null);
        this.provider.problem.set(null);
      });
    });
  }

  private empty(): void {
    this.was.set('');
    this.now.set('');
    this.again.set('');
    this.shown.set(false);
  }

  protected leave(): void {
    this.empty();
    this.provider.stop();
    this.link.account.set(false);
  }

  protected async join(name: string): Promise<void> {
    this.said.set(null);
    this.problem.set(null);
    if (await this.provider.go(name, true)) this.said.set(`From now on you can sign in with ${name}.`);
  }

  protected async change(): Promise<void> {
    if (this.busy()) return;
    this.busy.set(true);
    this.problem.set(null);
    this.said.set(null);
    try {
      await this.link.password(this.was(), this.now());
      this.empty();
      this.said.set('The new password holds from now on.');
    } catch (e) {
      this.problem.set(e instanceof VcolError && e.code === CODE.PERM ? 'The password until now is wrong.' : messageOf(e));
    } finally {
      this.busy.set(false);
    }
  }
}
