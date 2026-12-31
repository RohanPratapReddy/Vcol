import { NgComponentOutlet } from '@angular/common';
import { Component, computed, effect, inject, input } from '@angular/core';
import { LendSide } from '../frame/lend';
import type { Shell } from '../frame/shell';
import { Page, Use } from '../frame/use';
import { ViewPage, sidesOf } from '../view/view-page';
import { Viewed } from '../view/viewed';
import type { Link, Place } from '../wire/link';
import { nameOf } from '../wire/link';
import { Drops } from './drops';

/** A file that is no file of Vcol, in the viewer for its kind. Every app shows it so, with the pane beside it. */
@Component({
  selector: 'v-loose',
  imports: [LendSide, NgComponentOutlet, ViewPage],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @if (held() || table()) {
      <div class="line" [style]="'flex: none; padding: 6px 24px; margin: 0; background: var(--bar)'">
        @if (held(); as h) {
          <span class="mut cut">{{ drops.changed().has(h) ? 'Changed here. The file on this computer is as it was' : 'A copy of a file on this computer' }}</span>
        }
        <span [style]="'flex: 1'"></span>
        @if (table()) {
          <button type="button" class="link" title="With pages, charts and formulas" (click)="keep()">Make a dataset of it ..</button>
        }
        @if (held(); as h) {
          <button type="button" class="link" (click)="drops.back(h)">Save to this computer ..</button>
          @if (drops.many() > 1) {
            <button type="button" class="link" (click)="drops.list()">All {{ drops.many() }} files</button>
          }
        }
      </div>
    }
    <v-view-page class="sheet" [style.flex]="1" [v]="x()" />
    @for (s of sides(); track s.view) {
      <ng-template [vSide]="s.title"><ng-container *ngComponentOutlet="s.view; inputs: $any(s.inputs ?? {})" /></ng-template>
    }
  `,
})
export class LoosePage {
  readonly x = input.required<Viewed>();
  readonly page = input.required<{ now: Page | null }>();
  readonly shell = input.required<Shell>();
  protected readonly drops = inject(Drops);
  protected readonly held = computed(() => this.drops.of(this.x().place));
  protected readonly sides = computed(() => sidesOf(this.x()));
  private readonly dataset = computed(() => this.shell().uses().find((u) => u.id === 'dataset') as (Use & { import(from: Place): void }) | undefined);
  protected readonly table = computed(() => !!this.dataset() && this.x().ways().includes('table'));
  constructor() {
    effect(() => {
      const p = this.page().now;
      p?.mark.set(this.x().unsaved());
      if (p && this.shell().now() === p) p.use.status.set(this.x().status());
    });
  }
  protected keep(): void {
    this.shell().use.set(this.dataset()!);
    this.dataset()!.import(this.x().place);
  }
}

export async function openLoose(drops: Drops, shell: Shell, link: Link, use: Use, at: Place, name: string): Promise<void> {
  const key = `loose:${at.folder}:${at.path}`;
  const there = shell.pages().find((p) => p.use === use && p.key === key);
  if (there) return shell.go(there);
  const f = await link.use<{ size: number; mtime: number }>('file', at, { do: 'facts' });
  const held = drops.of(at);
  const v = new Viewed(link, shell, { folder: at.folder, path: at.path }, '', [held ? 'This computer' : (link.folders()[at.folder] ?? ''), ...name.split('/')], {
    app: 'hub',
    holds: held ? 'this window' : (link.folders()[at.folder] ?? ''),
    saves: held ? 'Saving changes the copy in this window, not yet the file on this computer' : 'Saving writes the file itself',
    keeps: held ? ['The file on this computer stays as it is', 'Only the copy here is written.'] : ['The file of before stays only if you kept it as a version', 'The file is written anew as a whole.'],
    why: () => null,
    saved: () => drops.wasChanged(at),
    ...(held ? { takeOut: () => drops.back(held) } : {}),
  }, f.size, f.mtime);
  const box: { now: Page | null } = { now: null };
  const p = new Page(use, key, nameOf(name), LoosePage, { x: v, page: box, shell });
  box.now = p;
  p.leaving = () => v.leaving();
  shell.open(p);
  await v.begin();
}
