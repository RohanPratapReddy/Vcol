import { Component, inject, signal } from '@angular/core';
import { Layouts, NAME_MOST } from '../state/layouts';
import { Dialog } from '../ui/dialog';

/** Saves how everything stands now, under a name. */
@Component({
  selector: 'v-layout-window',
  imports: [Dialog],
  template: `
    @if (layouts.naming()) {
      <v-dialog title="Save this layout" (closed)="leave()">
        <p>Where the list, the panels and two tables stand, and how wide they are. Only for you, on this computer.</p>
        <form class="layout-form" (submit)="$event.preventDefault(); save()">
          <label>Name<input #name class="field" type="text" autocomplete="off" autofocus [maxLength]="most" [value]="text()" (input)="text.set(name.value); wrong.set(null)" /></label>
          @if (there()) {
            <small>It takes the place of the one with this name.</small>
          }
          @if (wrong(); as w) {
            <p class="bad-text" role="alert">{{ w }}</p>
          }
          @if (layouts.all().length) {
            <ul class="layout-list" aria-label="Saved layouts">
              @for (l of layouts.all(); track l.name) {
                <li><span>{{ l.name }}</span><button type="button" class="link" [attr.aria-label]="'Delete ' + l.name" (click)="layouts.remove(l.name)">Delete</button></li>
              }
            </ul>
          }
          <div class="dialog-foot">
            <button type="button" class="button" (click)="leave()">Cancel</button>
            <button type="submit" class="button main" [disabled]="!text().trim()">Save</button>
          </div>
        </form>
      </v-dialog>
    }
  `,
})
export class LayoutWindow {
  protected readonly layouts = inject(Layouts);
  protected readonly most = NAME_MOST;
  protected readonly text = signal('');
  protected readonly wrong = signal<string | null>(null);
  protected readonly there = (): boolean => this.layouts.all().some((l) => l.name === this.text().trim());

  protected save(): void {
    const name = this.text().trim();
    if (!name) return;
    const no = this.layouts.save(name);
    if (no) this.wrong.set(no);
    else this.leave();
  }

  protected leave(): void {
    this.layouts.naming.set(false);
    this.text.set('');
    this.wrong.set(null);
  }
}
