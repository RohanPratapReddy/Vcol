import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { Places } from '../state/places';
import { FAR, Servers, savesThere } from '../state/servers';
import { Dialog } from '../ui/dialog';
import { Icon } from '../ui/icon';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { SERVER } from '../wire/messages';

/** Chooses a folder. Only those that `vcol app` was started with can be reached, those of servers, and what lies below them. */
@Component({
  selector: 'v-folder',
  imports: [Dialog, Icon],
  template: `
    @if (places.choosing(); as c) {
      <v-dialog title="Choose a folder" (closed)="places.choosing.set(null)">
        <p class="crumbs">
          @if (roots().length > 1) {
            <button type="button" [disabled]="at() === null" (click)="go(null)">All folders</button>
          }
          @for (p of crumbs(); track p.key; let first = $first; let last = $last) {
            @if (!first || roots().length > 1) {
              <span>/</span>
            }
            <button type="button" [disabled]="last" (click)="go(p.key)">{{ p.name }}</button>
          }
        </p>
        @if (problem(); as p) {
          <p class="bad-text" role="alert">{{ p }}</p>
        }
        <ul class="folder-list" [attr.aria-busy]="busy()">
          @for (f of inside(); track f.key) {
            <li><button type="button" class="link" (click)="go(f.key)"><v-icon [name]="f.far ? 'server' : 'open'" />{{ f.name }}</button></li>
          } @empty {
            <li class="mid">{{ busy() ? 'Looking' : 'No folders in here.' }}</li>
          }
        </ul>
        <div class="dialog-foot">
          @if (places.askForFolder; as ask) {
            <button type="button" class="link" (click)="places.choosing.set(null); ask(c.done)">Another folder</button>
          }
          <button type="button" class="button" (click)="places.choosing.set(null)">Cancel</button>
          <button type="button" class="button main" [disabled]="at() === null || !!problem()" (click)="done()">Choose this folder</button>
        </div>
      </v-dialog>
    }
  `,
})
export class FolderWindow {
  protected readonly places = inject(Places);
  private readonly link = inject(Connection);
  private readonly servers = inject(Servers);
  /** null: above the folders of the service. */
  protected readonly at = signal<string | null>(null);
  protected readonly inside = signal<readonly { readonly key: string; readonly name: string; readonly far?: boolean }[]>([]);
  protected readonly busy = signal(false);
  protected readonly problem = signal<string | null>(null);
  protected readonly roots = computed(() => [
    ...this.link.folders().map((name, k) => ({ key: `${k}:`, name })),
    ...(this.places.choosing()?.far ? this.servers.all().filter((s) => (this.places.choosing()?.far === s.no ? savesThere(s) : this.places.choosing()?.far === true && (s.state !== SERVER.READY || s.rights.includes('w')))).map((s) => ({ key: `${FAR + s.no}:`, name: s.name, far: true })) : []),
  ]);
  protected readonly crumbs = computed(() => {
    const key = this.at();
    if (key === null) return [];
    const cut = key.indexOf(':') + 1;
    const parts = key.slice(cut).split('/').filter(Boolean);
    return [{ key: key.slice(0, cut), name: this.places.nameOf(key.slice(0, cut)) }, ...parts.map((name, k) => ({ key: key.slice(0, cut) + parts.slice(0, k + 1).join('/'), name }))];
  });
  private turn = 0;

  constructor() {
    effect(() => {
      const c = this.places.choosing();
      if (c) untracked(() => void this.go(c.place));
    });
  }

  protected async go(key: string | null): Promise<void> {
    const turn = ++this.turn;
    this.at.set(key);
    this.problem.set(null);
    this.inside.set(key === null ? this.roots() : []);
    if (key === null) return;
    this.busy.set(true);
    try {
      const to = Places.target(key, '');
      const found = await this.link.list(to.folder, to.path.replace(/\/$/, ''));
      if (turn !== this.turn) return;
      this.inside.set(found.filter((e) => e.folder).map((e) => ({ key: `${to.folder}:${e.path}`, name: e.path.slice(e.path.lastIndexOf('/') + 1) })).sort((a, b) => a.name.localeCompare(b.name)));
    } catch (e) {
      if (turn === this.turn) this.problem.set(e instanceof VcolError && e.quiet && !e.sure ? 'No connection to the service.' : messageOf(e));
    } finally {
      if (turn === this.turn) this.busy.set(false);
    }
  }

  protected done(): void {
    const c = this.places.choosing();
    const at = this.at();
    if (!c || at === null) return;
    this.places.choosing.set(null);
    c.done(at);
  }
}
