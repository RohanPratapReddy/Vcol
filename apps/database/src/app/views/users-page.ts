import { Component, computed, effect, inject, input, signal, untracked } from '@angular/core';
import { count, plural } from '../data/format';
import { EVERYBODY, EVERYTHING, Person, Place, PlaceKind, RIGHTS, Right, Tick, dropCommand, fits, placeKey } from '../data/rights';
import type { OpenFile } from '../state/files';
import { Rights } from '../state/rights';
import { Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Sql } from '../ui/sql';
import { messageOf } from '../wire/connection';

interface Row {
  readonly key: string;
  readonly label: string;
  readonly note: string;
  readonly look: string;
  readonly who: string;
  readonly place: Place;
}

interface Entry {
  readonly key: string;
  readonly label: string;
  readonly note: string;
  readonly look: string;
  readonly chosen: boolean;
  readonly pick: () => void;
}

interface Group {
  readonly name: string;
  readonly add?: 'user' | 'role';
  readonly entries: readonly Entry[];
  readonly none: string;
}

/** So many lines of the table; more are found by their name. */
const MOST = 200;
const LOOK: Readonly<Record<PlaceKind, string>> = { all: '', database: '', table: 'table-name', function: 'sql-program', procedure: 'sql-program' };

/** Who may do what in a file: one user with all places, or one place with all users. */
@Component({
  selector: 'v-users-page',
  imports: [Icon, Sql],
  host: { class: 'users-page' },
  template: `
    <div class="users-head">
      <h1>Users</h1>
      <p class="mid">{{ about() }}</p>
      <div class="choices" role="group" aria-label="How the rights are shown">
        <button type="button" [attr.aria-pressed]="rights.by() === 'person'" (click)="rights.by.set('person')">By person</button>
        <button type="button" [attr.aria-pressed]="rights.by() === 'object'" (click)="rights.by.set('object')">By object</button>
      </div>
      <span class="form-gap"></span>
      <button type="button" class="button" [disabled]="!changes().size || rights.saving()" (click)="rights.set(file(), none)">Discard</button>
      <button type="button" class="button main" [disabled]="!changes().size || rights.saving() || !!closed()" (click)="rights.save(file())">{{ changes().size ? 'Save ' + word(changes().size) : 'Save' }}</button>
    </div>
    @if (rights.problem(); as p) {
      <p class="bad-text users-problem" role="alert">{{ p }}</p>
    }
    @if (!known() || file().locked()) {
      <div class="message"><p role="status">{{ file().locked() ? 'Log in to see the rights.' : rights.problem() ? '' : 'Looking' }}</p>
        @if (file().locked()) {
          <button type="button" class="button main" (click)="rights.entering.set(file())">Log in</button>
        }
      </div>
    } @else {
      <div class="users-middle">
        <nav class="users-list" aria-label="Users, roles and objects">
          @for (g of groups(); track g.name) {
            <div class="users-group">
              <h2>{{ g.name }}</h2>
              @if (g.add; as a) {
                <button type="button" class="plain small" [title]="'New ' + a" [attr.aria-label]="'New ' + a" [disabled]="!!closed()" (click)="rights.window.set({ file: file(), what: a, person: null })"><v-icon name="plus" /></button>
              }
            </div>
            @for (e of g.entries; track e.key) {
              <button type="button" class="users-entry" [class.chosen]="e.chosen" [attr.aria-current]="e.chosen ? 'true' : null" (click)="e.pick()"><span [class]="e.look">{{ e.label }}</span><span class="mid">{{ e.note }}</span></button>
            } @empty {
              <p class="users-none mid">{{ g.none }}</p>
            }
          }
          <p class="users-foot mid">{{ file().name }}, revision {{ known()!.revision }}</p>
        </nav>
        <div class="users-work">
          <div class="users-who">
            <div>
              <h2>{{ title() }}</h2>
              <p class="mid">{{ under() }}</p>
            </div>
            <span class="form-gap"></span>
            @if (person(); as p) {
              @if (!p.role) {
                <button type="button" class="button" [disabled]="!!closed()" (click)="rights.window.set({ file: file(), what: 'roles', person: p })">Roles</button>
                <button type="button" class="button" [disabled]="!!closed()" (click)="rights.window.set({ file: file(), what: 'password', person: p })">Password</button>
              }
              <button type="button" class="button" [disabled]="!!closed()" (click)="drop(p)">Delete</button>
            }
          </div>
          @if (closed(); as c) {
            <p class="users-note warn-text">{{ c }}</p>
          }
          @if (rows().length > 30 || filter()) {
            <input #find class="field users-find" type="search" placeholder="Filter by name" aria-label="Filter by name" [value]="filter()" (input)="filter.set(find.value)" />
          }
          <div class="users-table" tabindex="-1">
            <table class="lines rights">
              <thead>
                <tr>
                  <th>{{ rights.by() === 'person' ? 'On' : 'Who' }}</th>
                  @for (r of all; track r) {
                    <th class="right-cell">{{ r }}</th>
                  }
                </tr>
              </thead>
              <tbody>
                @for (l of shown(); track l.key) {
                  <tr>
                    <th scope="row"><span [class]="l.look">{{ l.label }}</span>&ngsp;<span class="mid">{{ l.note }}</span></th>
                    @for (r of all; track r) {
                      @let t = tick(l, r);
                      <td class="right-cell" [class.is-new]="t?.change === 'new'" [class.is-gone]="t?.change === 'removed'">
                        @if (t) {
                          <label [title]="tip(l, r, t)">
                            <input type="checkbox" [checked]="t.own || !!t.from" [disabled]="!!closed() || rights.saving() || (!t.own && !!t.from && !t.change)" [attr.aria-label]="r + ': ' + (l.label || title())" (click)="$event.preventDefault(); turn(l, r)" />
                            <span>{{ t.change ?? (t.own ? '' : (t.from ?? '')) }}</span>
                          </label>
                        }
                      </td>
                    }
                  </tr>
                }
              </tbody>
            </table>
            @if (rows().length > shown().length) {
              <p class="lines-note">{{ number(rows().length - shown().length) }} more: filter by name to see them.</p>
            }
            @if (texts().length) {
              <section class="users-changes" aria-label="Changes that are not saved">
                <h2>Changes {{ changes().size }}</h2>
                @for (t of texts(); track t.database) {
                  @if (texts().length > 1) {
                    <p class="mid">In {{ t.database }}, saved on its own:</p>
                  }
                  <ul>
                    @for (c of t.commands; track c.sql) {
                      <li [class.is-new]="c.give" [class.is-gone]="!c.give"><span aria-hidden="true">{{ c.give ? '+' : '−' }}</span><v-sql [text]="c.sql" /></li>
                    }
                  </ul>
                }
              </section>
            }
            <div class="users-note mid">
              <p>A name beside a tick says where the right comes from. It is changed there.</p>
              <p>Rights protect over the network and in sealed files. Other programs can open a local file that is not sealed.</p>
              @if (mode() === 'off') {
                <p>Rights are off in this file: everybody may do everything, whatever stands here. <button type="button" class="link" (click)="work.area.set('settings')">Settings</button></p>
              } @else if (mode() === 'passwords') {
                <p>The account that owns the file may do everything until it logs in as a user.</p>
              }
            </div>
          </div>
        </div>
      </div>
    }
  `,
})
export class UsersPage {
  readonly file = input.required<OpenFile>();
  protected readonly rights = inject(Rights);
  protected readonly work = inject(Workspace);
  protected readonly all = RIGHTS;
  protected readonly none = new Map();
  protected readonly filter = signal('');

  protected readonly known = computed(() => this.rights.of(this.file()));
  protected readonly changes = computed(() => this.rights.changes(this.file()));
  protected readonly texts = computed(() => this.rights.texts(this.file()));
  protected readonly mode = computed(() => this.file().whose()?.mode ?? 'off');
  private readonly table = computed(() => this.rights.table(this.file()));
  private readonly places = computed(() => this.rights.places(this.file()));

  protected readonly closed = computed(() => {
    if (!this.work.files.up(this.file())) return 'No connection.';
    return this.work.files.fixed(this.file()) ?? this.known()?.only ?? null;
  });

  protected readonly about = computed(() => {
    if (this.file().locked()) return 'Rights go by passwords.';
    const p = this.known()?.persons ?? [];
    const users = p.filter((x) => !x.role).length;
    const how = { off: 'Rights are off.', network: 'Rights go by the keys of the network.', accounts: 'Rights go by keys and accounts.', passwords: 'Rights go by passwords.' }[this.mode()] ?? '';
    return `${plural(users, 'user')}, ${plural(p.length - users, 'role')}. ${how}`;
  });

  /** The chosen user or role; null: everybody. */
  protected readonly person = computed<Person | null>(() => (this.rights.by() === 'person' ? (this.known()?.persons.find((p) => p.name === this.rights.who()) ?? null) : null));
  private readonly place = computed(() => {
    const key = placeKey(this.rights.place());
    return this.places().find((p) => placeKey(p) === key) ?? EVERYTHING;
  });
  private readonly several = computed(() => (this.file().databases()?.length ?? 0) > 1);

  protected readonly title = computed(() => (this.rights.by() === 'person' ? (this.person()?.name ?? 'everybody') : this.place().name || this.place().database || 'everything'));
  protected readonly under = computed(() => {
    if (this.rights.by() === 'object') {
      const p = this.place();
      return p.kind === 'all' ? 'the whole file' : p.kind === 'database' ? 'database, and what is in it' : `${p.kind} in ${p.database}`;
    }
    const p = this.person();
    if (!p) return 'whoever may open the file, also without a name';
    const members = this.known()!.persons.filter((x) => x.roles.includes(p.name)).map((x) => x.name);
    if (p.role) return members.length ? `role of ${members.join(', ')}` : 'role that nobody has yet';
    return `user${p.roles.length ? `, ${p.roles.length > 1 ? 'roles' : 'role'} ${p.roles.join(', ')}` : ''}${p.knownBy ? `, known by ${p.knownBy}` : ''}`;
  });

  private readonly labelOf = (p: Place): string => (p.kind === 'all' ? 'everything' : p.kind === 'database' ? p.database : this.several() ? `${p.database}.${p.name}` : p.name);

  protected readonly groups = computed<readonly Group[]>(() => {
    const persons = this.known()?.persons ?? [];
    if (this.rights.by() === 'person') {
      const now = this.person()?.name ?? EVERYBODY;
      const entry = (p: Person): Entry => {
        const n = persons.filter((x) => x.roles.includes(p.name)).length;
        return { key: p.name, label: p.name, note: p.role ? (n ? plural(n, 'user') : '') : p.roles.join(', '), look: '', chosen: now === p.name, pick: () => this.rights.who.set(p.name) };
      };
      return [
        { name: 'Users', add: 'user', entries: persons.filter((p) => !p.role).map(entry), none: 'No users yet' },
        { name: 'Roles', add: 'role', entries: persons.filter((p) => p.role).map(entry), none: 'No roles yet' },
        { name: 'All', entries: [{ key: EVERYBODY, label: 'everybody', note: 'all users', look: '', chosen: now === EVERYBODY, pick: () => this.rights.who.set(EVERYBODY) }], none: '' },
      ];
    }
    const now = placeKey(this.place());
    const words: readonly (readonly [string, readonly PlaceKind[], string])[] = [['All', ['all', 'database'], ''], ['Tables', ['table'], 'No tables'], ['Functions', ['function'], 'No functions'], ['Procedures', ['procedure'], 'No procedures']];
    return words.map(([name, kinds, none]) => ({
      name, none,
      entries: this.places().filter((p) => kinds.includes(p.kind)).map((p) => ({ key: placeKey(p), label: this.labelOf(p), note: p.kind === 'database' ? 'database' : '', look: LOOK[p.kind], chosen: placeKey(p) === now, pick: () => this.rights.place.set(p) })),
    }));
  });

  protected readonly rows = computed<readonly Row[]>(() => {
    const has = this.filter().trim().toLowerCase();
    const fits = (label: string): boolean => !has || label.toLowerCase().includes(has);
    if (this.rights.by() === 'object') {
      const place = this.place();
      const line = (who: string, note: string): Row => ({ key: who, label: who === EVERYBODY ? 'everybody' : who, note, look: '', who, place });
      const p = this.known()?.persons ?? [];
      return [line(EVERYBODY, ''), ...p.filter((x) => x.role).map((x) => line(x.name, 'role')), ...p.filter((x) => !x.role).map((x) => line(x.name, ''))].filter((l) => fits(l.label));
    }
    const who = this.person()?.name ?? EVERYBODY;
    return this.places()
      .map((place): Row => ({ key: placeKey(place), label: this.labelOf(place), note: place.kind === 'all' || place.kind === 'table' ? '' : place.kind, look: LOOK[place.kind], who, place }))
      .filter((l) => fits(l.label));
  });
  protected readonly shown = computed(() => this.rows().slice(0, MOST));

  constructor() {
    effect(() => {
      const f = this.file();
      if (!f.no() || f.locked()) return;
      f.programs(); // users and rights stand beside them
      f.login();
      untracked(() => void this.rights.load(f));
    });
    effect(() => {
      this.rights.by();
      this.rights.who();
      untracked(() => this.filter.set(''));
    });
  }

  /** null: this right makes no sense there. */
  protected tick(l: Row, r: Right): Tick | null {
    return fits(l.place, r) ? this.table().tick(l.who, l.place, r) : null;
  }

  protected tip(l: Row, r: Right, t: Tick): string {
    if (t.change) return 'Not saved yet';
    if (t.own || !t.from) return `${r} on ${this.labelOf(l.place)}`;
    return `Through ${t.from}. It is changed there.`;
  }

  protected turn(l: Row, r: Right): void {
    this.rights.set(this.file(), this.table().turned(l.who, l.place, r));
  }

  protected drop(p: Person): void {
    const f = this.file();
    const sql = dropCommand(p);
    this.work.asking.set({
      title: `Delete the ${p.role ? 'role' : 'user'} ${p.name}?`,
      text: `${p.role ? 'Whoever has it loses the rights that came with it.' : 'What was given to this user goes, too.'} This cannot be undone.`,
      sql, yes: 'Delete',
      run: async () => {
        try {
          await this.rights.run(f, sql);
          this.rights.who.set(EVERYBODY);
          return null;
        } catch (e) {
          return `Nothing was deleted: ${messageOf(e)}`;
        }
      },
    });
  }

  protected readonly word = (n: number): string => plural(n, 'change');
  protected readonly number = count;
}
