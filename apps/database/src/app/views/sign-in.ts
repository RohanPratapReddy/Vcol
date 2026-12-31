import { Component, OnDestroy, computed, inject, signal } from '@angular/core';
import { DESK } from '../wire/desk';
import { Provider } from '../state/provider';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';

/** All that is to be seen while nobody has signed in to the service. */
@Component({
  selector: 'v-sign-in',
  host: { class: 'sign-in', role: 'main' },
  template: `
    <h1>{{ link.me() ? 'Choose a new password' : 'Sign in to Vcol' }}</h1>
    @if (link.state() === 'refused') {
      @if (DESK) {
        <p>There is no connection to the service any more. Close Vcol and start it again.</p>
      } @else {
        <p>This page has no connection. Start <code>vcol app</code> again: it opens a new page.</p>
      }
    } @else {
      @if (link.state() !== 'signing') {
        <p role="status">No connection to the service. Trying again.</p>
      }
      @if (link.me(); as m) {
        <p>{{ m.name }}, your password has to be changed before you go on.</p>
        <form class="form-column" autocomplete="off" (submit)="$event.preventDefault(); change()">
          <label>Password until now<input #w class="field" [type]="kind()" autocomplete="current-password" autofocus [value]="was()" (input)="was.set(w.value)" /></label>
          <label>New password<input #a class="field" [type]="kind()" autocomplete="new-password" [value]="now()" (input)="now.set(a.value)" /></label>
          <label>New password again<input #b class="field" [type]="kind()" autocomplete="new-password" [value]="again()" (input)="again.set(b.value)" /></label>
          <small>{{ unlike() ?? '8 characters or more.' }}</small>
          <label class="choice"><input type="checkbox" [checked]="shown()" (change)="shown.set(!shown())" /> Show</label>
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="form-foot end">
            <button type="button" class="button" (click)="link.anew()">Somebody else</button>
            <button type="submit" class="button main" [disabled]="busy() || !was() || !now() || !again() || !!unlike() || link.state() !== 'signing'">Save</button>
          </div>
        </form>
      } @else {
        @if (link.put(); as t) {
          <p role="status">You were signed out: {{ t }}.</p>
        }
        @if (link.owner(); as o) {
          <p>The work of {{ o.name }} is still here. Only {{ o.name }} can go on with it. If somebody else signs in, what is not saved is lost.</p>
        }
        <form class="form-column" (submit)="$event.preventDefault(); enter()">
          @if (!link.owner()) {
            <label>Name or e-mail address<input #n class="field" type="text" name="username" autocomplete="username" spellcheck="false" autofocus [value]="name()" (input)="name.set(n.value)" /></label>
          }
          <label>Password<input #p class="field" [type]="kind()" name="password" autocomplete="current-password" [value]="was()" (input)="was.set(p.value)" /></label>
          <label class="choice"><input type="checkbox" [checked]="shown()" (change)="shown.set(!shown())" /> Show</label>
          @if (problem() ?? provider.problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="form-foot end">
            @if (link.owner()) {
              <button type="button" class="button" (click)="link.anew()">Somebody else</button>
            }
            <button type="submit" class="button main" [disabled]="busy() || !who() || !was() || link.state() !== 'signing'">{{ busy() ? 'Signing in' : 'Sign in' }}</button>
          </div>
        </form>
        @if (provider.waiting(); as w) {
          <p role="status">Sign in at {{ w }} in the other window. This page goes on by itself. <button type="button" class="link" (click)="provider.stop()">Cancel</button></p>
        } @else if (link.providers().length) {
          <div class="sign-in-others">
            @for (x of link.providers(); track x) {
              <button type="button" class="button" [disabled]="link.state() !== 'signing'" (click)="problem.set(null); provider.go(x)">Sign in with {{ x }}</button>
            }
          </div>
        }
        <p class="mid">Whoever started this app makes the accounts, and can give you a new password.</p>
      }
    }
  `,
})
export class SignIn implements OnDestroy {
  protected readonly DESK = DESK;
  protected readonly link = inject(Connection);
  protected readonly provider = inject(Provider);
  protected readonly name = signal('');
  protected readonly was = signal('');
  protected readonly now = signal('');
  protected readonly again = signal('');
  protected readonly shown = signal(false);
  protected readonly busy = signal(false);
  protected readonly problem = signal<string | null>(null);
  protected readonly kind = computed(() => (this.shown() ? 'text' : 'password'));
  protected readonly who = computed(() => this.link.owner()?.name ?? this.name().trim());
  protected readonly unlike = computed(() => (this.again() && this.now() !== this.again() ? 'The two new passwords are not the same.' : null));

  ngOnDestroy(): void {
    this.provider.stop();
  }

  private async go(work: () => Promise<void>, wrong: string): Promise<void> {
    if (this.busy()) return;
    this.busy.set(true);
    this.problem.set(null);
    try {
      await work();
    } catch (e) {
      this.problem.set(e instanceof VcolError && e.code === CODE.PERM ? wrong : messageOf(e));
    } finally {
      this.busy.set(false);
    }
  }

  protected enter(): Promise<void> {
    const word = this.was();
    this.was.set('');
    this.provider.stop();
    return this.go(() => this.link.enter(this.who(), word), 'Wrong name or password, or this account cannot sign in now.');
  }

  protected change(): Promise<void> {
    return this.go(() => this.link.password(this.was(), this.now()), 'The password until now is wrong.');
  }
}
