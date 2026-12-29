import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { memberCommand, roleCommand, userCommand } from '../data/rights';
import { AboutPerson, Rights } from '../state/rights';
import { Dialog } from '../ui/dialog';
import { Sql } from '../ui/sql';
import { messageOf } from '../wire/connection';

const TITLES = { user: 'New user', role: 'New role', password: 'Password of ', roles: 'Roles of ' } as const;

/** A new user or role, another password, or which roles somebody has. Each is done at once, with the command shown. */
@Component({
  selector: 'v-person',
  imports: [Dialog, Sql],
  template: `
    @if (rights.window(); as w) {
      <v-dialog [title]="titles[w.what] + (w.person?.name ?? '')" (closed)="leave()">
        <form autocomplete="off" (submit)="$event.preventDefault(); go(w)">
          @if (w.what === 'user' || w.what === 'role') {
            <label>Name <input #n class="field" autocomplete="off" spellcheck="false" autofocus [value]="name()" (input)="name.set(n.value)" /></label>
          }
          @if (w.what === 'user') {
            <fieldset class="picks">
              <legend>Known by</legend>
              @for (k of ways; track k[0]) {
                <label class="choice"><input type="radio" name="way" [checked]="way() === k[0]" (change)="way.set(k[0])" /> {{ k[1] }}</label>
              }
            </fieldset>
          }
          @if (w.what === 'password' || (w.what === 'user' && way() === 'password')) {
            <label>Password <input #p class="field" [type]="shown() ? 'text' : 'password'" autocomplete="new-password" [value]="password()" (input)="password.set(p.value)" /></label>
            <label class="choice"><input type="checkbox" [checked]="shown()" (change)="shown.set(!shown())" /> Show</label>
            <p class="mid">8 characters or more. Tell it to the user yourself: it cannot be read again.</p>
          } @else if (w.what === 'user') {
            <label>{{ way() === 'account' ? 'Account' : 'Fingerprint of the key' }} <input #a class="field code" autocomplete="off" spellcheck="false" [value]="other()" (input)="other.set(a.value)" /></label>
            <p class="mid">{{ way() === 'account' ? 'The number of the account on the computer of the file, as "id -u" says it. On Windows its SID, as "whoami /user" says it.' : 'The 64 digits that "vcol keygen" has written, or the app under "Add server".' }}</p>
          }
          @if (w.what === 'roles') {
            @for (r of roles(); track r.name) {
              <label class="choice"><input type="checkbox" [checked]="chosen().has(r.name)" (change)="turn(r.name)" /> {{ r.name }}</label>
            } @empty {
              <p>There is no role in this file yet.</p>
            }
          }
          @if (sql().length) {
            <pre class="command">@for (s of sql(); track s) {<v-sql [text]="s + ';\\n'" />}</pre>
          }
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" [disabled]="busy()" (click)="leave()">Cancel</button>
            <button type="submit" class="button main" [disabled]="busy() || !ready()">{{ w.person ? 'Save' : 'Create' }}</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class PersonWindow {
  protected readonly rights = inject(Rights);
  protected readonly titles = TITLES;
  protected readonly ways = [['password', 'a password'], ['account', 'an account of the computer'], ['key', 'a key of the network']] as const;
  protected readonly name = signal('');
  protected readonly password = signal('');
  protected readonly other = signal('');
  protected readonly shown = signal(false);
  protected readonly way = signal<'password' | 'account' | 'key'>('password');
  protected readonly chosen = signal<ReadonlySet<string>>(new Set());
  protected readonly busy = signal(false);
  protected readonly problem = signal<string | null>(null);

  protected readonly roles = computed(() => this.rights.of(this.rights.window()?.file ?? null)?.persons.filter((p) => p.role) ?? []);

  constructor() {
    effect(() => {
      const w = this.rights.window();
      untracked(() => {
        const mode = w?.file.whose()?.mode;
        this.name.set('');
        this.password.set('');
        this.other.set('');
        this.shown.set(false);
        this.problem.set(null);
        this.way.set(mode === 'network' ? 'key' : mode === 'accounts' ? 'account' : 'password');
        this.chosen.set(new Set(w?.person?.roles ?? []));
      });
    });
  }

  private commands(w: AboutPerson, shown: boolean): string[] {
    switch (w.what) {
      case 'role':
        return [roleCommand(this.name().trim())];
      case 'user':
        return [userCommand('CREATE', this.name().trim(), this.way() === 'password' ? { password: this.password() } : { [this.way()]: this.other().trim() }, shown)];
      case 'password':
        return [userCommand('ALTER', w.person!.name, { password: this.password() }, shown)];
      default: {
        const had = new Set(w.person!.roles);
        return this.roles().filter((r) => had.has(r.name) !== this.chosen().has(r.name)).map((r) => memberCommand(!had.has(r.name), r.name, w.person!.name));
      }
    }
  }

  protected readonly ready = computed(() => {
    const w = this.rights.window();
    if (!w) return false;
    if (w.what === 'roles') return this.commands(w, true).length > 0;
    if (w.what !== 'password' && !this.name().trim()) return false;
    if (w.what === 'role') return true;
    return w.what === 'password' || this.way() === 'password' ? this.password().length >= 8 : !!this.other().trim();
  });
  protected readonly sql = computed(() => (this.ready() ? this.commands(this.rights.window()!, true) : []));

  protected turn(role: string): void {
    const s = new Set(this.chosen());
    if (!s.delete(role)) s.add(role);
    this.chosen.set(s);
  }

  protected leave(): void {
    if (!this.busy()) this.rights.window.set(null);
  }

  protected async go(w: AboutPerson): Promise<void> {
    if (this.busy() || !this.ready()) return;
    this.busy.set(true);
    this.problem.set(null);
    let done = 0;
    try {
      for (const c of this.commands(w, false)) {
        await this.rights.run(w.file, c);
        done++;
      }
      if (w.what === 'user' || w.what === 'role') {
        this.rights.by.set('person');
        this.rights.who.set(this.name().trim());
      }
      this.busy.set(false);
      this.leave();
    } catch (e) {
      this.problem.set(`${done ? `${done} of them are done. ` : ''}${messageOf(e)}`);
    } finally {
      this.busy.set(false);
    }
  }
}
