import { Component, computed, effect, inject, signal } from '@angular/core';
import { plural } from '../data/format';
import { Servers } from '../state/servers';
import { Workspace } from '../state/workspace';
import { Dialog } from '../ui/dialog';
import { Connection, VcolError, messageOf } from '../wire/connection';

const reasonOf = (e: unknown): string => (e instanceof VcolError && e.quiet && !e.sure ? 'No connection to the service.' : messageOf(e));

/** Adds a server, or changes one. Where the keys lie and what their passwords are, only the service knows. */
@Component({
  selector: 'v-server-page',
  imports: [Dialog],
  host: { class: 'form-page server-page' },
  template: `
    <h1>{{ was ? 'Change ' + was.name : 'Add a server' }}</h1>
    <p class="mid">The connection is encrypted. Both sides prove who they are with keys.</p>
    <form class="form-column" (submit)="$event.preventDefault(); add()">
      <label>Name<input #n class="field" type="text" spellcheck="false" autocomplete="off" [value]="name()" (input)="name.set(n.value)" /></label>
      <small>Shown in the list. Only for you.</small>
      <label>Address<input #a class="field" type="text" spellcheck="false" autocomplete="off" [placeholder]="was?.hidden ? 'IP address hidden: it stays as it is' : 'store.example:8266'" [value]="address()" (input)="address.set(a.value); fresh()" /></label>
      <small>Host name and port.</small>
      <div class="file-field">
        <label for="own-key">Your key</label>
        <span class="file-row">
          <select #k id="own-key" class="field" (change)="key.set(k.value); fresh()">
            <option value="" [selected]="!key()">{{ was ? was.key + '.key, as it is' : servers.keys().length ? 'Choose a key' : 'There is no key yet' }}</option>
            @for (x of servers.keys(); track x.id) {
              <option [value]="x.id" [selected]="x.id === key()">{{ x.name }}.key{{ x.folder ? ', in ' + x.folder : '' }}{{ x.locked ? ', with a password' : '' }}</option>
            }
            <option value="path:" [selected]="key() === 'path:'">Another file</option>
          </select>
          <button type="button" class="button" (click)="making.set(true)">New key</button>
        </span>
      </div>
      <small>Stays on this computer. Keys (NAME.key) in the folders that vcol app was started with are listed too.</small>
      @if (key() === 'path:') {
        <label>Path of the key<input #kp class="field code" type="text" spellcheck="false" autocomplete="off" placeholder="~/keys/me.key" [value]="path()" (input)="path.set(kp.value); fresh()" /></label>
        <small>The whole path on this computer. The page never reads the key itself; only vcol app does.</small>
        <label>Password of the key<input #kw class="field" type="password" autocomplete="off" [value]="password()" (input)="password.set(kw.value); fresh()" /></label>
        <small>Empty when it has none. Asked for once every time vcol app is started. It is not stored.</small>
      }
      @if (chosen(); as x) {
        @if (x.locked) {
          <label>Password of the key<input #w class="field" type="password" autocomplete="off" [value]="password()" (input)="password.set(w.value); fresh()" /></label>
          <small>Asked for once every time vcol app is started. It is not stored.</small>
        } @else {
          <p class="key-line">
            <span>Whoever runs the server puts this line into its list of clients. With rw at the end you may also write, with rwp also change, approve and run programs.</span>
            <code tabindex="0">{{ x.fingerprint }} r</code>
          </p>
        }
      }
      <div class="file-field">
        <label for="peer">Key of the server</label>
        <span class="file-row">
          <input #p id="peer" class="field" type="text" spellcheck="false" autocomplete="off" [placeholder]="was ? 'stays as it is' : 'store.pub, or its fingerprint'" [value]="peerName() || peer()" (input)="peer.set(p.value); peerName.set(''); fresh()" />
          <button type="button" class="button" (click)="f.click()">Choose file</button>
          <input #f class="unseen" type="file" accept=".pub" tabindex="-1" aria-label="File with the key of the server" (change)="read(f)" />
        </span>
      </div>
      <small>You get this file from whoever runs the server.</small>
      @if (good(); as g) {
        <div class="test-good" role="status"><b>The server answers and its key is right.</b><span>{{ g }}</span></div>
      }
      @if (problem(); as p) {
        <p class="bad-text" role="alert">{{ p }}</p>
      }
      <div class="form-foot">
        <button type="button" class="button" [disabled]="!ready()" (click)="test()">{{ busy() === 'test' ? 'Testing' : 'Test' }}</button>
        <span class="form-gap"></span>
        <button type="button" class="button" (click)="work.area.set('files')">Cancel</button>
        <button type="submit" class="button main" [disabled]="!ready() || !name().trim()">{{ was ? 'Save' : 'Add' }}</button>
      </div>
    </form>
    @if (making()) {
      <v-dialog title="New key" (closed)="making.set(false)">
        <form (submit)="$event.preventDefault(); make()">
          <label>Name<input #kn class="field" type="text" spellcheck="false" autocomplete="off" [value]="keyName()" (input)="keyName.set(kn.value)" /></label>
          <label>Password<input #p1 class="field" type="password" autocomplete="new-password" [value]="first()" (input)="first.set(p1.value)" /></label>
          <label>The same again<input #p2 class="field" type="password" autocomplete="new-password" [value]="second()" (input)="second.set(p2.value)" /></label>
          <p class="mid">Without a password, whoever can read your files can use the key. Nobody can bring back a password that was forgotten.</p>
          @if (keyProblem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" (click)="making.set(false)">Cancel</button>
            <button type="submit" class="button main" [disabled]="!keyName().trim() || first() !== second() || !!busy()">Make the key</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class ServerPage {
  protected readonly work = inject(Workspace);
  protected readonly servers = inject(Servers);
  private readonly link = inject(Connection);
  protected readonly was = this.servers.editing();
  protected readonly name = signal(this.was?.name ?? '');
  protected readonly address = signal(this.was?.address ?? '');
  protected readonly key = signal(this.was?.keyId ?? '');
  protected readonly password = signal('');
  /** Of a key that is not in the list. */
  protected readonly path = signal('');
  protected readonly peer = signal('');
  protected readonly peerName = signal('');
  protected readonly problem = signal<string | null>(null);
  protected readonly good = signal<string | null>(null);
  protected readonly busy = signal<'test' | 'add' | 'key' | null>(null);
  protected readonly chosen = computed(() => {
    const k = this.servers.keys().find((x) => x.id === this.key());
    const made = this.made();
    return k && made?.key === k.id ? { ...k, locked: false, fingerprint: made.fingerprint } : k;
  });
  protected readonly ready = computed(() => this.link.ready() && !this.busy() && (!!this.was || (!!this.address().trim() && !!this.key() && !!this.peer().trim())) && (this.key() !== 'path:' || !!this.path().trim()));

  protected readonly making = signal(false);
  protected readonly keyName = signal('');
  protected readonly first = signal('');
  protected readonly second = signal('');
  protected readonly keyProblem = signal<string | null>(null);
  private readonly made = signal<{ readonly key: string; readonly fingerprint: string } | null>(null);

  constructor() {
    void this.servers.load().catch(() => undefined); // a key may have come into a folder meanwhile
    effect(() => {
      if (!this.key() && !this.was && this.servers.keys().length === 1) this.key.set(this.servers.keys()[0]!.id);
    });
  }

  protected fresh(): void {
    this.good.set(null);
    this.problem.set(null);
  }

  protected async read(f: HTMLInputElement): Promise<void> {
    const file = f.files?.[0];
    f.value = '';
    if (!file) return;
    this.fresh();
    if (file.size > 32768) {
      this.problem.set(`${file.name} is no key of a server.`);
      return;
    }
    this.peer.set(await file.text());
    this.peerName.set(file.name);
  }

  private fields(): { name: string; address: string; key: string; password: string; peer: string } {
    return { name: this.name().trim(), address: this.address().trim(), key: this.key() === 'path:' ? `path:${this.path().trim()}` : this.key(), password: this.password(), peer: this.peerName() ? this.peer() : this.peer().trim() };
  }

  protected async test(): Promise<void> {
    this.fresh();
    this.busy.set('test');
    try {
      const said = await this.link.server<{ rights: string; files: number }>('test', this.was?.no ?? 0, this.fields());
      const may = [['r', 'read'], ['w', 'write'], ['p', 'change programs']].filter(([k]) => said?.rights.includes(k!)).map(([, w]) => w).join(' and ');
      this.good.set(`You may ${may} there. ${plural(said?.files ?? 0, 'file')} found.`);
    } catch (e) {
      this.problem.set(reasonOf(e));
    } finally {
      this.busy.set(null);
    }
  }

  protected async add(): Promise<void> {
    if (!this.ready() || !this.name().trim()) return;
    this.fresh();
    this.busy.set('add');
    try {
      const said = await this.link.server<{ no: number }>(this.was ? 'change' : 'add', this.was?.no ?? 0, this.fields());
      const no = said?.no ?? 0;
      // a connection made with the old settings is of no use any more
      if (this.was?.state) await this.link.server('connect', no).catch(() => undefined);
      await this.servers.load();
      if (this.work.area() === 'server') this.work.showServer(no);
    } catch (e) {
      this.problem.set(reasonOf(e));
    } finally {
      this.busy.set(null);
    }
  }

  protected async make(): Promise<void> {
    if (this.busy() || !this.keyName().trim() || this.first() !== this.second()) return;
    this.keyProblem.set(null);
    this.busy.set('key');
    const password = this.first();
    try {
      const said = await this.link.server<{ key: string; fingerprint: string }>('key', 0, { name: this.keyName().trim(), password });
      await this.servers.load();
      this.made.set(said);
      this.key.set(said?.key ?? '');
      this.password.set(password);
      this.making.set(false);
      this.fresh();
    } catch (e) {
      this.keyProblem.set(reasonOf(e));
    } finally {
      this.first.set('');
      this.second.set('');
      this.busy.set(null);
    }
  }
}

/** Asks for the password of a key. It goes to the service, which forgets it when it ends. */
@Component({
  selector: 'v-password',
  imports: [Dialog],
  template: `
    @if (servers.asking(); as s) {
      <v-dialog [title]="'Connect to ' + s.name" (closed)="leave()">
        <form (submit)="$event.preventDefault(); go()">
          <label>Password of {{ s.key }}.key<input #w class="field" type="password" autocomplete="off" [value]="password()" (input)="password.set(w.value)" /></label>
          <p class="mid">It is asked for once every time vcol app is started, and it is not stored.</p>
          @if (problem(); as p) {
            <p class="bad-text" role="alert">{{ p }}</p>
          }
          <div class="dialog-foot">
            <button type="button" class="button" (click)="leave()">Cancel</button>
            <button type="submit" class="button main" [disabled]="!password() || busy()">Connect</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class PasswordWindow {
  protected readonly servers = inject(Servers);
  private readonly link = inject(Connection);
  protected readonly password = signal('');
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);

  protected leave(): void {
    this.password.set('');
    this.problem.set(null);
    this.servers.asking.set(null);
  }

  protected async go(): Promise<void> {
    const s = this.servers.asking();
    if (!s || this.busy()) return;
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.link.server('connect', s.no, { password: this.password() });
      this.leave();
      await this.link.server('connect', s.no);
    } catch (e) {
      this.problem.set(reasonOf(e));
      this.password.set('');
    } finally {
      this.busy.set(false);
    }
  }
}
