import { Component, computed, inject, input } from '@angular/core';
import { size } from '../data';
import type { Use } from '../frame/use';
import { Icon } from '../ui/icon';
import { Meter } from '../ui/parts';
import { DESK } from '../wire/desk';
import { Link } from '../wire/link';
import { Computer, spotIcon } from './computer';
import { Spot, kindWord } from './drives';

/** Drives and the usual folders, for the first page of every app. */
@Component({
  selector: 'v-computer-places',
  imports: [Icon, Meter],
  template: `
    <section class="block">
      <h2>This computer</h2>
      @if (known().length) {
        <div class="line gap" [style]="'flex-wrap: wrap; gap: 8px; margin-bottom: 12px'">
          @for (s of known(); track s.no) {
            <button type="button" class="btn" [style]="'display: inline-flex; align-items: center; gap: 8px'" (click)="pc.visit(use(), s)"><v-icon [name]="icon(s)" />{{ s.name }}</button>
          }
        </div>
      }
      @if (pc.spots().length) {
        <div class="rows">
          @for (s of drives(); track s.no) {
            <button type="button" class="row bold" (click)="pc.visit(use(), s)">
              <v-icon [name]="icon(s)" /><span class="key cut" [style.width.px]="190">{{ s.name }}</span>
              <span class="val cut">{{ about(s) }}</span>
              @if (s.size) {
                <span class="small">{{ size(s.free) }} free of {{ size(s.size) }}</span><v-meter [style]="'width: 90px'" [name]="'Used of ' + s.name" [part]="s.size - s.free" [all]="s.size" />
              }
              <v-icon name="unfold" />
            </button>
          }
        </div>
      } @else if (pc.looked()) {
        <p class="mut">Vcol was started without a folder. Start it with one, for example: <span class="mono">vcol app Documents</span></p>
      } @else {
        <p class="mut">Looking ..</p>
      }
      @if (pc.looked() && !pc.whole()) {
        <p class="small gap">
          @if (desktop) {
            These are the folders you have opened.
            <button type="button" class="link" (click)="pc.another(use(), link)">Another folder ..</button>
          } @else {
            These are the folders that Vcol was started with. Whole drives are only shown in the window of Vcol, not in a browser.
          }
        </p>
      }
    </section>
  `,
})
export class ComputerPlaces {
  protected readonly pc = inject(Computer);
  protected readonly link = inject(Link);
  readonly use = input.required<Use>();
  /** Documents, Downloads ..: they lie on a drive that stands below with its free space. */
  protected readonly known = computed(() => this.pc.spots().filter((s) => s.kind === 'place'));
  protected readonly drives = computed(() => this.pc.spots().filter((s) => s.kind !== 'place'));
  protected readonly desktop = DESK;
  protected readonly icon = spotIcon;
  protected readonly size = size;
  protected readonly about = (s: Spot): string => (s.state === 'asking' ? 'asking ..' : s.state === 'silent' ? 'does not answer. Ask it again' : [kindWord(s), s.system, s.read_only ? 'read only' : ''].filter(Boolean).join(', '));
}
