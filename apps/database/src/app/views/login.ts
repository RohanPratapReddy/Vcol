import { Component, inject, signal } from '@angular/core';
import { Rights } from '../state/rights';
import { Workspace } from '../state/workspace';
import { Dialog } from '../ui/dialog';
import { CODE, VcolError, messageOf } from '../wire/connection';

/** Name and password of a user inside a file. The password goes to the service and is forgotten here at once. */
@Component({
  selector: 'v-login',
  imports: [Dialog],
  template: `
    @if (rights.entering(); as f) {
      <v-dialog [title]="f.login() ? 'You are ' + f.login() + ' in ' + f.name : 'Log in to ' + f.name" (closed)="leave()">
        @if (f.login()) {
          <p>After you log out you have the rights again that you had before. Open tables and programs of {{ f.name }} are closed.</p>
        } @else {
          <p>This file asks for a name and a password.</p>
        }
        <form autocomplete="off" (submit)="$event.preventDefault(); enter()">
          @if (!f.login()) {
            <label>Name <input #n class="field" name="user" autocomplete="off" spellcheck="false" autofocus [value]="name()" (input)="name.set(n.value)" /></label>
            <label>Password <input #p class="field" [type]="shown() ? 'text' : 'password'" name="word" autocomplete="off" [value]="password()" (input)="password.set(p.value)" /></label>
            <label class="choice"><input type="checkbox" [checked]="shown()" (change)="shown.set(!shown())" /> Show</label>
          }
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" [disabled]="busy()" (click)="leave()">Cancel</button>
            @if (f.login()) {
              <button type="submit" class="button main" [disabled]="busy()">Log out</button>
            } @else {
              <button type="submit" class="button main" [disabled]="busy() || !name().trim() || !password()">{{ busy() ? 'Logging in' : 'Log in' }}</button>
            }
          </div>
        </form>
        @if (!f.login()) {
          @if (!f.locked()) {
            <p class="mid">Is this your own file? Then you can go on without logging in: its owner has all rights. </p>
          }
          <p class="mid">The password is never stored.</p>
        }
      </v-dialog>
    }
  `,
})
export class LoginWindow {
  protected readonly rights = inject(Rights);
  private readonly work = inject(Workspace);
  protected readonly name = signal('');
  protected readonly password = signal('');
  protected readonly shown = signal(false);
  protected readonly busy = signal(false);
  protected readonly problem = signal<string | null>(null);

  protected leave(): void {
    if (this.busy()) return;
    this.password.set('');
    this.shown.set(false);
    this.problem.set(null);
    this.rights.entering.set(null);
  }

  protected async enter(): Promise<void> {
    const f = this.rights.entering();
    if (!f || this.busy()) return;
    this.problem.set(null);
    if (f.login() && this.work.unsaved().some((t) => t.file === f)) {
      this.problem.set('There are changes that are not saved. Save or discard them first.');
      return;
    }
    this.busy.set(true);
    const word = this.password();
    this.password.set('');
    try {
      if (f.login()) {
        for (const t of this.work.tabs().filter((x) => x.file === f)) this.work.drop(t);
        this.rights.forget(f);
        await this.work.files.logout(f);
        if (f.locked()) this.work.home();
      } else await this.work.files.login(f, this.name().trim(), word);
      this.busy.set(false);
      this.leave();
    } catch (e) {
      this.problem.set(e instanceof VcolError && e.code === CODE.PERM ? 'Wrong name or password.' : messageOf(e));
    } finally {
      this.busy.set(false);
    }
  }
}
