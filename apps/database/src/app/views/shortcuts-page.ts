import { Component, computed, inject, signal } from '@angular/core';
import { ACTIONS, ActionId, holderOf, keyName, problemOf } from '../state/keys';
import { Prefs } from '../state/prefs';
import { Workspace } from '../state/workspace';

/** Which key does what. A click on a key, and the next key that is pressed takes its place. */
@Component({
  selector: 'v-shortcuts-page',
  host: { class: 'settings-page' },
  template: `
    <div class="users-head shortcuts-head">
      <button type="button" class="button" (click)="work.area.set('settings')">Back</button>
      <h1>Shortcuts</h1>
      <span class="form-gap"></span>
      <button type="button" class="button" [disabled]="!changed()" (click)="prefs.keys.set({}); wrong.set(null)">Reset all</button>
    </div>
    <p class="mid">Only for you, on this computer. Click a key to change it. {{ changed() ? changed() + ' changed.' : 'All as delivered.' }}</p>
    <div class="shortcut-groups">
      @for (g of groups; track g.name) {
        <section [attr.aria-label]="g.name">
          <h2>{{ g.name }}</h2>
          @for (a of g.all; track a.id) {
            <div class="shortcut">
              <span>{{ a.name }}</span>
              @if (prefs.keys()[a.id]) {
                <button type="button" class="link" [attr.aria-label]="'Reset the key of ' + a.name" (click)="reset(a.id)">Reset</button>
              }
              <button type="button" class="key" [class.on]="asking() === a.id" [attr.aria-label]="a.name + ': ' + prefs.key(a.id) + '. Change it'" (click)="asking.set(a.id); wrong.set(null)" (keydown)="take($event, a.id)" (blur)="stop(a.id)">{{ asking() === a.id ? 'Press a key' : prefs.key(a.id) }}</button>
            </div>
            @if (wrong()?.id === a.id) {
              <p class="bad-text" role="alert">{{ wrong()!.text }}</p>
            }
          }
        </section>
      }
    </div>
    <p class="mid">Escape leaves a key as it is. Keys that the browser needs itself, such as Ctrl+W and Ctrl+T, cannot be chosen. On a Mac, Cmd counts as Ctrl.</p>
  `,
})
export class ShortcutsPage {
  protected readonly work = inject(Workspace);
  protected readonly prefs = inject(Prefs);
  protected readonly asking = signal<ActionId | null>(null);
  protected readonly wrong = signal<{ readonly id: ActionId; readonly text: string } | null>(null);
  protected readonly changed = computed(() => Object.keys(this.prefs.keys()).length);
  protected readonly groups = [...new Set(ACTIONS.map((a) => a.group))].map((name) => ({ name, all: ACTIONS.filter((a) => a.group === name) }));

  protected stop(id: ActionId): void {
    if (this.asking() === id) this.asking.set(null);
  }

  protected take(e: KeyboardEvent, id: ActionId): void {
    if (this.asking() !== id) return;
    if (e.key === 'Tab' && !e.ctrlKey && !e.altKey) return; // goes on, and the key stays
    e.preventDefault();
    e.stopPropagation();
    if (e.key === 'Escape') {
      this.asking.set(null);
      return;
    }
    const key = keyName(e);
    if (!key) return;
    const own = this.prefs.keys();
    const other = holderOf(own, id, key);
    const no = problemOf(key) ?? (other ? `${key} is the key of ${other.name}. Change that one first.` : null);
    this.asking.set(null);
    if (no) {
      this.wrong.set({ id, text: no });
      return;
    }
    this.wrong.set(null);
    const next = { ...own };
    if (key === ACTIONS.find((a) => a.id === id)!.key) delete next[id];
    else next[id] = key;
    this.prefs.keys.set(next);
  }

  protected reset(id: ActionId): void {
    const first = ACTIONS.find((a) => a.id === id)!.key;
    const other = holderOf({ ...this.prefs.keys(), [id]: undefined }, id, first);
    if (other) {
      this.wrong.set({ id, text: `${first} is the key of ${other.name} now. Change that one first.` });
      return;
    }
    const next = { ...this.prefs.keys() };
    delete next[id];
    this.wrong.set(null);
    this.prefs.keys.set(next);
  }
}
