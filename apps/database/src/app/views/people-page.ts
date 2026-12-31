import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { when } from '../data/format';
import { AppUser, People, USUAL, stateOf, usualOf, waysOf } from '../data/people';
import { Workspace } from '../state/workspace';
import { Dialog } from '../ui/dialog';
import { Connection, messageOf } from '../wire/connection';

/** Who may sign in to this service. They are not the users inside a file. */
@Component({
  selector: 'v-people-page',
  imports: [Dialog],
  host: { class: 'lines-page' },
  template: `
    <div class="users-head">
      <h1>Users of this app</h1>
      <p class="mid">Who may sign in here, and what they may do. A file can have users of its own besides.</p>
      <span class="form-gap"></span>
      <button type="button" class="button main" [disabled]="!link.ready()" (click)="edit(null)">New user</button>
    </div>
    @if (problem(); as p) {
      <p class="bad-text users-problem" role="alert">{{ p }}</p>
    }
    @if (people(); as all) {
      <div class="people-table" tabindex="0" role="region" aria-label="Users of this app">
        <table class="lines">
          <thead><tr><th>Name</th><th>E-mail</th><th>Signs in with</th><th>May</th><th>State</th><th>Last sign-in</th><th><span class="unseen">Actions</span></th></tr></thead>
          <tbody>
            @for (u of all.users; track u.idx) {
              <tr>
                <th scope="row">{{ u.name }}{{ u.idx === link.me()?.user ? ' (you)' : '' }}</th>
                <td>{{ u.email }}</td>
                <td>{{ ways(u) }}</td>
                <td class="people-may">{{ may(u) }}</td>
                <td>{{ state(u) }}</td>
                <td>{{ u.login_ms ? time(u.login_ms) : 'never' }}</td>
                <td class="people-do">
                  <button type="button" class="link" [attr.aria-label]="'Change ' + u.name" (click)="edit(u)">Change</button>
                  <button type="button" class="link" [attr.aria-label]="'Delete ' + u.name" [disabled]="u.idx === link.me()?.user" (click)="drop(u)">Delete</button>
                </td>
              </tr>
            }
          </tbody>
        </table>
      </div>
      <p class="lines-note">What is changed here counts with the next thing that this user does. Providers, keys of the network and rules for passwords are set with "vcol users".</p>
    } @else if (!problem()) {
      <div class="message"><p role="status">Looking</p></div>
    }
    @if (editing(); as e) {
      <v-dialog [title]="e.user ? 'Change ' + e.user.name : 'New user of this app'" (closed)="leave()">
        <form autocomplete="off" (submit)="$event.preventDefault(); save()">
          <label>Name <input #n class="field" autocomplete="off" spellcheck="false" autofocus [value]="name()" (input)="name.set(n.value)" /></label>
          <label>E-mail address, if you like <input #m class="field" type="email" autocomplete="off" [value]="email()" (input)="email.set(m.value)" /></label>
          <label>{{ e.user ? 'New password. Empty: it stays as it is' : 'Password' }} <input #p class="field" [type]="shown() ? 'text' : 'password'" autocomplete="new-password" [value]="password()" (input)="password.set(p.value)" /></label>
          <label class="choice"><input type="checkbox" [checked]="shown()" (change)="shown.set(!shown())" /> Show</label>
          <label class="choice"><input type="checkbox" [checked]="must()" (change)="must.set(!must())" /> It has to be changed at the next sign-in</label>
          <fieldset class="picks">
            <legend>May</legend>
            @for (u of USUAL; track u[0]; let k = $index) {
              <label class="choice"><input type="radio" name="may" [checked]="usual() === k" (change)="usual.set(k)" /> {{ u[1] }}</label>
            }
            <label class="choice"><input type="radio" name="may" [checked]="usual() < 0" (change)="usual.set(-1)" /> Something else</label>
          </fieldset>
          @if (usual() < 0) {
            <label>Permissions <textarea #t class="field code" rows="3" spellcheck="false" [value]="own()" (input)="own.set(t.value)"></textarea></label>
            <p class="mid">Rights are select, insert, update, delete, create, alter, drop, execute, grant and all. With "on" they hold only there; a semicolon stands between several:</p>
            <pre class="command">{{ example() }}</pre>
          }
          @if (e.user && e.user.idx !== link.me()?.user) {
            <label class="choice"><input type="checkbox" [checked]="active()" (change)="active.set(!active())" /> The account works</label>
          }
          @if (wrong(); as w) {
            <p class="bad-text" role="alert">{{ w }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" [disabled]="busy()" (click)="leave()">Cancel</button>
            <button type="submit" class="button main" [disabled]="busy() || !name().trim() || (e.user ? password().length > 0 && password().length < 8 : password().length < 8)">{{ e.user ? 'Save' : 'Create' }}</button>
          </div>
        </form>
        <p class="mid">A password has 8 characters or more. Tell it to the user yourself: it cannot be read again.</p>
      </v-dialog>
    }
  `,
})
export class PeoplePage {
  protected readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  protected readonly USUAL = USUAL;
  protected readonly people = signal<People | null>(null);
  protected readonly problem = signal<string | null>(null);
  protected readonly editing = signal<{ readonly user: AppUser | null } | null>(null);
  protected readonly name = signal('');
  protected readonly email = signal('');
  protected readonly password = signal('');
  protected readonly own = signal('');
  protected readonly usual = signal(3);
  protected readonly must = signal(true);
  protected readonly active = signal(true);
  protected readonly shown = signal(false);
  protected readonly busy = signal(false);
  protected readonly wrong = signal<string | null>(null);
  protected readonly ways = waysOf;
  protected readonly time = when;
  protected readonly state = (u: AppUser): string => stateOf(u, Date.now());
  protected readonly may = (u: AppUser): string => USUAL[usualOf(u.permissions ?? '')]?.[1] ?? u.permissions ?? '';
  protected readonly example = computed(() => {
    const folder = this.people()?.folders[0] ?? '/data';
    return `select on "${folder}/*";\nselect, insert on "${folder}/shop.vcol#main.orders"`;
  });

  constructor() {
    effect(() => {
      if (this.link.epoch() && this.link.ready()) untracked(() => void this.load());
    });
  }

  private async load(): Promise<void> {
    try {
      this.people.set(await this.link.users<People>());
      this.problem.set(null);
    } catch (e) {
      this.problem.set(messageOf(e));
    }
  }

  protected edit(user: AppUser | null): void {
    const p = user?.permissions ?? '';
    this.name.set(user?.name ?? '');
    this.email.set(user?.email ?? '');
    this.password.set('');
    this.usual.set(user ? usualOf(p) : 3);
    this.own.set(p);
    this.must.set(user ? user.must_change : true);
    this.active.set(user?.status !== 'off');
    this.shown.set(false);
    this.wrong.set(null);
    this.editing.set({ user });
  }

  protected leave(): void {
    if (this.busy()) return;
    this.password.set('');
    this.editing.set(null);
  }

  protected async save(): Promise<void> {
    const u = this.editing()?.user ?? null;
    if (this.busy()) return;
    const permissions = this.usual() < 0 ? this.own().trim() : USUAL[this.usual()]![0];
    const name = this.name().trim();
    const email = this.email().trim();
    const password = this.password();
    const must = this.must();
    // only what is different: what somebody else changed meanwhile stays
    const fields = {
      ...(u?.name === name ? {} : { name }),
      ...((u?.email ?? '') === email ? {} : { email }),
      ...(password ? { password } : {}),
      ...(u && (u.permissions ?? '') === permissions ? {} : { permissions }),
      // a new password takes the mark away, so it is said again
      ...(u && u.must_change === must && !password ? {} : { mustChange: must }),
      ...(u && (u.status === 'active') !== this.active() ? { active: this.active() } : {}),
    };
    this.busy.set(true);
    this.wrong.set(null);
    try {
      await this.link.setUser(u?.idx ?? 0, fields);
      this.password.set('');
      this.editing.set(null);
      await this.load();
    } catch (e) {
      this.wrong.set(`Nothing was saved: ${messageOf(e)}`);
    } finally {
      this.busy.set(false);
    }
  }

  protected drop(u: AppUser): void {
    this.work.asking.set({
      title: `Delete ${u.name}?`,
      text: `${u.name} is signed out and cannot sign in to this app any more. Files stay as they are. This cannot be undone.`,
      yes: 'Delete',
      run: async () => {
        try {
          await this.link.removeUser(u.idx);
        } catch (e) {
          return `Nothing was deleted: ${messageOf(e)}`;
        }
        await this.load();
        return null;
      },
    });
  }
}
