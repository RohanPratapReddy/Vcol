import { NgComponentOutlet, NgTemplateOutlet } from '@angular/common';
import { Component, Injectable, Injector, computed, effect, inject, untracked } from '@angular/core';
import { Drops } from '../../../../../packages/common/drop/drops';
import { Computer } from '../../../../../packages/common/pc/computer';
import { PageBox } from '../../../../../packages/common/frame/page-box';
import { Shell } from '../../../../../packages/common/frame/shell';
import { Lent, Use, besides } from '../../../../../packages/common/frame/use';
import { Icon } from '../../../../../packages/common/ui/icon';
import { Menu } from '../../../../../packages/common/ui/menu';
import type { Place } from '../../../../../packages/common/wire/link';
import { showLooks } from '../../../../../packages/common/frame/look';
import { Prefs } from '../state/prefs';
import { Workspace } from '../state/workspace';

/** This app, as the parts that all apps share know it. */
@Injectable({ providedIn: 'root' })
class Database extends Use {
  readonly id = 'database';
  readonly word = 'Database';
  readonly icon = 'db';
  override readonly computer = false;
  private readonly work = inject(Workspace);
  constructor() {
    super(inject(Injector));
  }
  /** The last file is closed. */
  home(): void {
    this.work.area.set(this.work.files.open().length ? 'files' : 'work');
  }
  async openFile(at: Place): Promise<boolean> {
    if (!/\.vcolx?$/.test(at.path) || !(await this.work.openFile(at.folder, at.path))) return false;
    this.work.home();
    return true;
  }
}

/** Files that are no databases, each in the viewer for its kind: the same ones as in all other apps, in a frame of their own. */
@Component({
  selector: 'v-looking',
  imports: [Icon, Menu, NgComponentOutlet, NgTemplateOutlet, PageBox],
  host: { class: 'vw' },
  template: `
    <div class="middle no-left">
      <div class="work">
        <div class="tabs" role="tablist" aria-label="Files in viewers">
          <button type="button" class="link" [style]="'flex: none; padding: 0 16px'" (click)="work.area.set('files')">This computer</button>
          @for (p of shell.pages(); track p.no) {
            <div class="tab" [class.chosen]="p === shell.now()" (auxclick)="$event.button === 1 && shell.close(p)">
              <button type="button" role="tab" [attr.aria-selected]="p === shell.now()" [title]="p.title()" (click)="shell.go(p)">{{ p.title() }}</button>
              @if (p.mark()) {
                <span class="mark" aria-label="not saved">&nbsp;•</span>
              }
              <button type="button" class="sq" [attr.aria-label]="'Close ' + p.title()" (click)="shell.close(p)"><v-icon name="close-tab" /></button>
            </div>
          }
        </div>
        <div class="page" role="region" [attr.aria-label]="shell.now()?.title() ?? 'No file'">
          @for (p of shell.pages(); track p.no) {
            <v-page-box class="page-in" [hidden]="p !== shell.now()" [page]="p" [shown]="p === shell.now()" />
          } @empty {
            <p class="wait">Looking ..</p>
          }
          @for (j of shell.jobs(); track j.no) {
            @if (j.state === 'runs') {
              <div class="foot">
                <span class="said">{{ j.name }}{{ j.total ? ', ' + Math.round((100 * j.done) / j.total) + ' %' : ' ..' }}</span>
                <button type="button" class="btn" (click)="j.stop()">Stop</button>
              </div>
            }
          }
        </div>
        @if (shell.right() && side(); as s) {
          <aside class="right" [attr.aria-label]="s.title()">
            <div class="right-head">
              <span class="cut">{{ s.title() }}</span>
              <button type="button" class="sq" aria-label="Hide the details" title="Hide the details" (click)="shell.turn('right')"><v-icon name="hide-details" /></button>
            </div>
            <div class="right-body"><ng-container *ngTemplateOutlet="s.template" /></div>
          </aside>
        } @else if (shell.right() && other(); as s) {
          <aside class="right" [attr.aria-label]="s.title">
            <div class="right-head">
              <span class="cut">{{ s.title }}</span>
              <button type="button" class="sq" aria-label="Hide the details" title="Hide the details" (click)="shell.turn('right')"><v-icon name="hide-details" /></button>
            </div>
            <div class="right-body"><ng-container *ngComponentOutlet="s.view; inputs: $any(s.inputs ?? {})" /></div>
          </aside>
        } @else if (side() || other()) {
          <button type="button" class="sq" [style]="'position: absolute; top: 8px; right: 8px'" aria-label="Show the details" title="Show the details" (click)="shell.turn('right')"><v-icon name="hide-details" /></button>
        }
      </div>
    </div>
    @if (shell.menuAt(); as m) {
      <v-menu [items]="m.items" [at]="m" (closed)="shell.menuAt.set(null)" />
    }
    @for (o of shell.over(); track o) {
      <ng-container *ngComponentOutlet="o.view; inputs: $any(o.inputs)" />
    }
    @if (shell.toast(); as t) {
      <div class="toast" role="status">
        <span>{{ t.text }}</span>
        @if (t.word) {
          <button type="button" class="btn" (click)="shell.toast.set(null); t.run?.()">{{ t.word }}</button>
        }
        <button type="button" class="sq" aria-label="Close" (click)="shell.toast.set(null)"><v-icon name="cross" /></button>
      </div>
    }
  `,
})
export class Looking {
  protected readonly Math = Math;
  protected readonly shell = inject(Shell);
  protected readonly work = inject(Workspace);
  protected readonly side = computed<Lent | null>(() => this.shell.now()?.lent().find((l) => l.title()) ?? null);

  /** What a page says itself, such as the versions of a file. */
  protected readonly other = computed(() => (this.side() ? null : (besides(this.shell.now(), [])[0] ?? null)));

  constructor() {
    const { shell, work } = this;
    const drops = inject(Drops);
    const prefs = inject(Prefs);
    const use = inject(Database);
    inject(Computer); // asks before a file on a drive is changed
    if (!shell.uses().length) {
      shell.uses.set([use]);
      shell.use.set(use);
      shell.other = (at) => drops.file(at);
      shell.older = (at, keep) => drops.older(at, keep);
    }
    // how the window looks is led by this app
    effect(() => {
      const l = prefs.looks();
      untracked(() => {
        shell.looks.set(l);
        showLooks(l);
      });
    });
    effect(() => work.looked.set({ said: use.status(), many: shell.pages().length, unsaved: shell.pages().filter((p) => p.mark()).length + shell.kept() }));
    effect(() => {
      const all = work.toLook();
      if (!all.length) return;
      untracked(() => {
        work.toLook.set([]);
        void (async () => {
          for (const x of all) await ('given' in x ? drops.show(x.given.map((data) => ({ path: data.name, data }))) : drops.file(x));
          if (!shell.pages().length && !shell.over().length && work.area() === 'looking') use.home();
        })();
      });
    });
  }
}
