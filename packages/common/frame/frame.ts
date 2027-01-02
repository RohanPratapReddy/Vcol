import { NgComponentOutlet, NgTemplateOutlet } from '@angular/common';
import { Component, DestroyRef, ElementRef, HostListener, afterNextRender, afterRenderEffect, booleanAttribute, computed, inject, input, viewChild } from '@angular/core';
import { clock, plural } from '../data';
import { DropPlace } from '../drop/drop';
import { Icon } from '../ui/icon';
import { Menu } from '../ui/menu';
import { Link } from '../wire/link';
import { PAGE } from '../pc/computer';
import { Left } from './left';
import { PageBox } from './page-box';
import { Shell } from './shell';
import type { Lent, Side } from './use';
import { besides } from './use';
import { Top } from './top';

/** The window of every app: with one use as an app by itself, with several and the bar at the left as the hub. */
@Component({
  selector: 'v-frame',
  imports: [NgComponentOutlet, NgTemplateOutlet, DropPlace, Icon, Menu, Left, PageBox, Top],
  host: { class: 'app', '[class.beside]': 'bar()' },
  template: `
    @if (bar()) {
      <ng-content select="[uses]" />
    }
    <v-top />
    <section class="tools" aria-label="Commands">
      @if (shell.use(); as u) {
        @if (u.bar) {
          <ng-container *ngComponentOutlet="u.bar; injector: u.injector" />
        }
        @for (t of u.tools(); track $index) {
          @if (t === '|') {
            <i></i>
          } @else {
            <button type="button" class="tool" [class.on]="t.on" [disabled]="!t.run" [attr.aria-label]="t.word" [title]="t.word" (click)="t.run?.()"><v-icon [name]="t.icon" /></button>
          }
        }
        @if (u.mode; as m) {
          @if (shell.now()?.key !== PC && (m.shown?.() ?? true)) {
            <div class="seg end" role="group" aria-label="Look or change">
              @for (w of m.words; track w) {
                <button type="button" [attr.aria-pressed]="m.change() === ($index === 1)" (click)="m.turn($index === 1)">{{ w }}</button>
              }
            </div>
          }
        }
      }
    </section>
    <div class="middle" [class.no-left]="!shell.left()">
      @if (shell.left()) {
        <v-left (click)="leave($event)" />
      }
      <div class="work">
        <div #tabs class="tabs" role="tablist" aria-label="Pages" (wheel)="tabs.scrollLeft = tabs.scrollLeft + $event.deltaY">
          @for (p of shell.pages(); track p.no) {
            <div class="tab" [class.chosen]="p === shell.now()" (auxclick)="$event.button === 1 && shell.close(p)">
              @if (shell.joined(); as j) {
                <v-icon [name]="j.sign(p)" [class.ink]="p === shell.now()" />
              }
              <button type="button" role="tab" [attr.aria-selected]="p === shell.now()" [title]="p.title()" (click)="shell.go(p)">{{ p.title() }}</button>
              @if (p.mark()) {
                <span class="mark" aria-label="not saved">&nbsp;•</span>
              }
              <button type="button" class="sq" [attr.aria-label]="'Close ' + p.title()" (click)="shell.close(p)"><v-icon name="close-tab" /></button>
            </div>
          }
          @if (shell.joined(); as j) {
            <button type="button" class="sq" aria-label="Another page" title="Another page" (click)="j.plus($event)"><v-icon name="plus" /></button>
          }
        </div>
        <main class="page" [class.halves]="!!shell.joined()?.beside()" [attr.aria-label]="shell.now()?.title()">
          @if (link.state() === 'lost') {
            <div class="note" role="alert" [style]="'flex: none; border-radius: 0'">No connection to the service. Trying again. What you see may be out of date.</div>
          }
          @for (p of shell.pages(); track p.no) {
            <v-page-box class="page-in" [hidden]="p !== shell.now()" [page]="p" [shown]="p === shell.now()" />
          }
          @if (shell.joined()?.beside(); as b) {
            <div class="page-in other"><ng-container *ngComponentOutlet="b.view; inputs: $any(b.inputs)" /></div>
          }
        </main>
        @if (shell.right() && side(); as s) {
          <aside class="right" [attr.aria-label]="s.title">
            <div class="right-head">
              @if (sides().length > 1) {
                <div class="tabset" role="tablist">
                  @for (x of sides(); track $index) {
                    <button type="button" role="tab" [title]="x.title" [attr.aria-selected]="x === s" (click)="shell.use()!.sideAt.set($index)">{{ x.title }}</button>
                  }
                </div>
              } @else {
                <span class="cut" [title]="s.title">{{ s.title }}</span>
              }
              <button type="button" class="sq" aria-label="Hide the details" (click)="shell.turn('right')"><v-icon name="hide-details" /></button>
            </div>
            <div class="right-body">
              @if (s.template) {
                <ng-container *ngTemplateOutlet="s.template" />
              } @else if (s.view) {
                <ng-container *ngComponentOutlet="s.view; inputs: $any(s.inputs ?? {}); injector: shell.use()!.injector" />
              }
              @if (shell.joined(); as j) {
                <ng-container *ngComponentOutlet="j.ways" />
              }
            </div>
          </aside>
        }
      </div>
    </div>
    @if (shell.below() && shell.joined() && !shell.listed()) {
      <section class="below term" aria-label="Terminal below the page"><ng-container *ngComponentOutlet="shell.joined()!.below" /></section>
    } @else if (shell.listed() || shell.below()) {
      <section class="below" aria-label="Problems and jobs">
        <div class="row">
          <b class="val">{{ shell.problems().length ? 'Problems' : 'No problems' }}</b>
          @if (shell.problems().length > 1) {
            <button type="button" class="btn" (click)="shell.settle()">All seen</button>
          }
          <button type="button" class="btn" (click)="shut()">Close</button>
        </div>
        @for (p of shell.problems(); track p) {
          <div class="row">
            <span class="mut">{{ time(p.at) }}</span><v-icon name="warn" class="amb" /><b class="half cut" [title]="p.of">{{ p.of }}</b>
            <span class="val">{{ p.text }}<br /><span class="mut">{{ p.advice }}</span></span>
            @if (p.page && shell.pages().includes(p.page) && p.page !== shell.now()) {
              <button type="button" class="btn" (click)="shell.go(p.page)">Go there</button>
            }
            <button type="button" class="btn" title="Takes it off the list" (click)="shell.settle(p)">Seen</button>
          </div>
        }
        @for (j of shell.jobs(); track j.no) {
          <div class="row">
            <span class="mut">{{ time(j.at) }}</span><span class="half">{{ j.name }}</span>
            <span class="val cut">{{ words[j.state] }}{{ j.total && j.state === 'runs' ? ' ' + Math.round((100 * j.done) / j.total) + ' %' : '' }} {{ j.text }}</span>
            @if (j.state === 'runs') {
              <button type="button" class="btn" (click)="j.stop()">Stop</button>
            }
          </div>
        } @empty {
          <div class="wait">No jobs since the start.</div>
        }
      </section>
    } @else {
      <span></span>
    }
    <footer class="state">
      <span>{{ link.state() === 'lost' ? 'No connection' : (shell.joined()?.where() ?? 'This computer') }}</span>
      <span>{{ shell.use()?.count() }}</span>
      <button type="button" (click)="problems()">Problems {{ shell.problems().length }}</button>
      @if (shell.going()) {
        <button type="button" (click)="running()">{{ jobs(shell.going()) }}</button>
      }
      @if (shell.joined()?.commands() && shell.use()?.command(); as c) {
        <button type="button" class="command cut" title="Open it in the terminal" (click)="shell.joined()?.type(c)">&gt; {{ c }}</button>
      }
      <span class="end" role="status">{{ shell.use()?.status() }}</span>
    </footer>

    <v-drop />
    @if (shell.menuAt(); as m) {
      <v-menu [items]="m.items" [at]="m" (closed)="shell.menuAt.set(null)" />
    }
    @for (o of shell.over(); track o) {
      <ng-container *ngComponentOutlet="o.view; inputs: $any(o.inputs); injector: shell.use()?.injector" />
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
export class Frame {
  protected readonly Math = Math;
  /** The page with the drives has a switch of its own. */
  protected readonly PC = PAGE;
  protected readonly shell = inject(Shell);
  protected readonly link = inject(Link);
  /** With the bar of the uses at the left. */
  readonly bar = input(false, { transform: booleanAttribute });
  private readonly top = viewChild.required(Top);
  protected readonly words = { runs: 'running', done: 'done', stopped: 'stopped', failed: 'did not work:' } as const;
  protected readonly time = clock;
  protected readonly jobs = (n: number): string => `${plural(n, 'job')} running`;
  protected readonly sides = computed<readonly (Partial<Side> & { readonly title: string; readonly template?: Lent['template'] })[]>(() => {
    const lent = this.shell.now()?.lent() ?? [];
    return lent.length ? lent.map((l) => ({ title: l.title(), template: l.template })).filter((l) => l.title) : this.shell.now()?.key === PAGE ? [] : besides(this.shell.now(), this.shell.use()?.side() ?? []);
  });
  protected readonly side = computed(() => this.sides()[this.shell.use()?.sideAt() ?? 0] ?? this.sides()[0]);
  private readonly tabs = viewChild<ElementRef<HTMLElement>>('tabs');
  constructor() {
    // the tab of the page that is shown is always in sight
    afterRenderEffect(() => {
      const p = this.shell.now();
      p?.title(); // it may become longer
      this.shell.pages();
      if (p) this.tabs()?.nativeElement.querySelector('.chosen')?.scrollIntoView({ block: 'nearest', inline: 'nearest' });
    });
    // and when a pane beside it opens
    const see = new ResizeObserver(() => this.again());
    afterNextRender(() => this.tabs() && see.observe(this.tabs()!.nativeElement));
    inject(DestroyRef).onDestroy(() => see.disconnect());
  }
  /** Over the page the list goes away once something was chosen in it. */
  protected leave(e: Event): void {
    const t = e.target as Element;
    if (this.shell.narrow() && t.closest('.left-row') && !t.closest('.fold')) this.shell.left.set(false);
  }
  protected problems(): void {
    if (this.shell.listed()) this.shut();
    else this.shell.listed.set(true);
  }
  protected shut(): void {
    this.shell.listed.set(false);
    if (!this.shell.joined()) this.shell.below.set(false);
  }
  protected running(): void {
    const j = this.shell.joined();
    if (j) j.jobs();
    else this.shell.listed.set(true);
  }
  @HostListener('window:resize')
  protected again(): void {
    this.tabs()?.nativeElement.querySelector('.chosen')?.scrollIntoView({ block: 'nearest', inline: 'nearest' });
  }
  @HostListener('document:keydown', ['$event'])
  protected key(e: KeyboardEvent): void {
    if (e.defaultPrevented || this.shell.over().length) return;
    const ctrl = e.ctrlKey || e.metaKey;
    const now = this.shell.now();
    if ((ctrl || (e.altKey && this.bar())) && !e.shiftKey && e.key.toLowerCase() === 'k') this.top().focus();
    else if (ctrl && e.key.toLowerCase() === 'w' && now) void this.shell.close(now);
    else if (ctrl && e.key === 'Tab') this.next(e.shiftKey ? -1 : 1);
    else if (!this.shell.use()?.key(e)) return;
    e.preventDefault();
  }
  private next(way: number): void {
    const all = this.shell.pages();
    const p = all[(all.indexOf(this.shell.now()!) + way + all.length) % all.length];
    if (p) this.shell.go(p);
  }
}
