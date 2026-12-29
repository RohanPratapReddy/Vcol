import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { userCommand, whoCanGrant } from '../data/rights';
import { nameWord } from '../data/code';
import { FileSettings } from '../state/file-settings';
import type { OpenFile } from '../state/files';
import { Rights } from '../state/rights';
import { Dialog } from '../ui/dialog';
import { Sql } from '../ui/sql';
import { CODE, VcolError, messageOf } from '../wire/connection';

/** Passwords for a file where nobody is the owner, as on a server: they are switched on by naming a user who can switch them off again, and one is logged in as that user. */
@Component({
  selector: 'v-turn-on',
  imports: [Dialog, Sql],
  template: `
    @if (settings.turning(); as f) {
      <v-dialog [title]="'Turn on passwords in ' + f.name" (closed)="leave()">
        <p>From then on whoever opens the file has to log in. So that you do not lock yourself out, name a user of the file with all rights. You are logged in as that user.</p>
        <form autocomplete="off" (submit)="$event.preventDefault(); go(f)">
          @if (there().length) {
            <fieldset class="picks">
              <legend>User</legend>
              @for (n of there(); track n) {
                <label class="choice"><input type="radio" name="who" [checked]="who() === n" (change)="who.set(n)" /> {{ n }}</label>
              }
              <label class="choice"><input type="radio" name="who" [checked]="who() === null" (change)="who.set(null)" /> A new user</label>
            </fieldset>
          } @else {
            <p>{{ looked() ? 'No user of this file has a password and all rights yet, so one is made here.' : 'Looking' }}</p>
          }
          @if (who() === null) {
            <label>Name <input #n class="field" autocomplete="off" spellcheck="false" [value]="name()" (input)="name.set(n.value)" /></label>
          }
          <label>Password <input #p class="field" [type]="shown() ? 'text' : 'password'" [autocomplete]="who() === null ? 'new-password' : 'off'" [value]="password()" (input)="password.set(p.value)" /></label>
          <label class="choice"><input type="checkbox" [checked]="shown()" (change)="shown.set(!shown())" /> Show</label>
          @if (who() === null) {
            <p class="mid">8 characters or more. It cannot be read again: keep it.</p>
          }
          @if (ready()) {
            <pre class="command">@for (s of commands(true); track s) {<v-sql [text]="s + ';\\n'" />}</pre>
          }
          @if (problem(); as x) {
            <p class="bad-text" role="alert">{{ x }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" [disabled]="busy()" (click)="leave()">Cancel</button>
            <button type="submit" class="button main" [disabled]="busy() || !ready()">Turn on</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class TurnOnWindow {
  protected readonly settings = inject(FileSettings);
  private readonly rights = inject(Rights);
  protected readonly there = signal<readonly string[]>([]);
  protected readonly looked = signal(false);
  /** null: a new one. */
  protected readonly who = signal<string | null>(null);
  protected readonly name = signal('');
  protected readonly password = signal('');
  protected readonly shown = signal(false);
  protected readonly busy = signal(false);
  protected readonly problem = signal<string | null>(null);
  protected readonly ready = computed(() => this.looked() && (this.who() === null ? !!this.name().trim() && this.password().length >= 8 : !!this.password()));

  constructor() {
    effect(() => {
      const f = this.settings.turning();
      untracked(() => {
        this.there.set([]);
        this.looked.set(false);
        this.who.set(null);
        this.name.set('');
        this.password.set('');
        this.shown.set(false);
        this.problem.set(null);
        if (f) void this.look(f);
      });
    });
  }

  private async look(f: OpenFile): Promise<void> {
    await this.rights.load(f);
    if (this.settings.turning() !== f) return;
    const k = this.rights.of(f);
    if (!k) {
      this.problem.set(this.rights.problem() ?? 'The users of this file could not be read.');
      return;
    }
    const names = whoCanGrant(k.persons, k.grants).filter((p) => /password/.test(p.knownBy)).map((p) => p.name);
    this.there.set(names);
    this.who.set(names[0] ?? null);
    this.looked.set(true);
  }

  protected commands(shown: boolean): string[] {
    const name = this.who() ?? this.name().trim();
    const by = { password: this.password() };
    const last = userCommand('AS', name, by, shown);
    return this.who() === null ? [userCommand('CREATE', name, by, shown), `GRANT all, grant ON * TO ${nameWord(name)}`, last] : [last];
  }

  protected leave(): void {
    if (!this.busy()) this.settings.turning.set(null);
  }

  protected async go(f: OpenFile): Promise<void> {
    if (this.busy() || !this.ready()) return;
    this.busy.set(true);
    this.problem.set(null);
    const name = this.who() ?? this.name().trim();
    const word = this.password();
    let done = 0;
    try {
      const all = this.commands(false);
      await this.settings.turnOn(f, all, name, word, () => done++);
      this.busy.set(false);
      this.leave();
    } catch (e) {
      const made = done && this.who() === null;
      if (made) {
        // the user is there now, and is used at the next try
        this.there.update((t) => [...t, name]);
        this.who.set(name);
      }
      this.problem.set(`${made ? `The user ${name} was made. ` : ''}Passwords are not on: ${e instanceof VcolError && e.code === CODE.PERM ? 'the name or the password is wrong.' : messageOf(e)}`);
    } finally {
      this.busy.set(false);
    }
  }
}
