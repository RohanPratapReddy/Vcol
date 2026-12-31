import { Component, ElementRef, computed, inject, input, signal, viewChild } from '@angular/core';
import { NgTemplateOutlet } from '@angular/common';
import { Moving } from '../state/moving';
import { Prefs } from '../state/prefs';
import { Edge, SHARE, TableTab, Workspace } from '../state/workspace';
import { Icon } from '../ui/icon';
import { Menu, MenuItem } from '../ui/menu';
import { TablePage } from './table-page';

/** One table, or two of them with a border that can be drawn. */
@Component({
  selector: 'v-panes',
  imports: [Icon, Menu, NgTemplateOutlet, TablePage],
  host: { class: 'panes', '[class.below]': 'work.pair() && !work.pair()!.row' },
  template: `
    @if (work.pair(); as b) {
      <ng-container *ngTemplateOutlet="pane; context: { t: b.first, share: b.share }" />
      <div
        class="splitter"
        #bar
        role="separator"
        tabindex="0"
        aria-label="Border between the two tables"
        [class.flat]="!b.row"
        [attr.aria-orientation]="b.row ? 'vertical' : 'horizontal'"
        [attr.aria-valuenow]="b.share"
        [attr.aria-valuemin]="S.least"
        [attr.aria-valuemax]="S.most"
        [title]="'Drag it, or use the arrow keys. A double click makes both the same size'"
        (pointerdown)="drag($event)"
        (dblclick)="work.share(S.first)"
        (keydown)="key($event)"
      ></div>
      <ng-container *ngTemplateOutlet="pane; context: { t: b.second, share: 100 - b.share }" />
    } @else {
      <v-table-page [tab]="tab()" />
    }
    <ng-template #pane let-t="t" let-share="share">
      <section class="pane" [style.flex-grow]="share" [class.now]="t === work.now()" [attr.aria-label]="t ? 'Table ' + t.name : 'Free place'" (pointerdown)="use(t)" (focusin)="use(t)">
        @if (t) {
          <header class="pane-head">
            <span class="pane-grip" title="Drag it to another place" (pointerdown)="moving.start($event, { what: 'table', name: t.name, tab: t })"><v-icon name="move" /><b class="table-name">{{ t.name }}</b><span class="mid">{{ t.file.name }}, {{ t.database }}</span></span>
            @if (t.edits.count()) {
              <span class="tab-dirty" title="not saved">●</span>
            }
            <span class="anchor">
              <button type="button" class="plain small" title="Move" [attr.aria-label]="'Move ' + t.name" aria-haspopup="menu" [attr.aria-expanded]="menu() === t" (click)="menu.set(menu() === t ? null : t)"><v-icon name="more" /></button>
              @if (menu() === t) {
                <v-menu class="to-left" [items]="items(t)" (closed)="menu.set(null)" />
              }
            </span>
            <button type="button" class="plain small" title="Take it out: its tab stays open" [attr.aria-label]="'Take ' + t.name + ' out'" (click)="out(t)"><v-icon name="close" /></button>
          </header>
          <v-table-page [tab]="t" />
        } @else {
          <div class="pane-free">
            <h2>Which table stands here?</h2>
            @if (others().length) {
              @for (o of others(); track o.name) {
                <button type="button" class="link" (click)="work.openTable(tab().file, tab().database, o.name, o.view)"><v-icon name="table" />{{ o.name }}</button>
              }
              <p class="mid">Or choose one in the list.</p>
            } @else {
              <p class="mid">Choose one in the list, or open another file.</p>
            }
            <button type="button" class="button" (click)="work.beside.set(null)">Only one table</button>
          </div>
        }
      </section>
    </ng-template>
  `,
})
export class Panes {
  readonly tab = input.required<TableTab>();
  protected readonly work = inject(Workspace);
  protected readonly moving = inject(Moving);
  protected readonly prefs = inject(Prefs);
  protected readonly S = SHARE;
  protected readonly menu = signal<TableTab | null>(null);
  private readonly bar = viewChild<ElementRef<HTMLElement>>('bar');
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;

  /** For a free place: the other tables of the same database. */
  protected readonly others = computed(() => {
    const t = this.tab();
    const c = t.file.contents().get(t.database);
    return [...(c?.tables ?? []).map((x) => ({ name: x.name, view: false })), ...(c?.views ?? []).map((name) => ({ name, view: true }))].filter((x) => x.name !== t.name).slice(0, 12);
  });

  protected use(t: TableTab | null): void {
    if (t && this.work.now() !== t && this.work.tabs().includes(t)) this.work.show(t);
  }

  protected items(t: TableTab): readonly MenuItem[] {
    const b = this.work.pair();
    const first = b?.first === t;
    const is: Edge = b?.row ? (first ? 'left' : 'right') : first ? 'top' : 'bottom';
    const to = (label: string, edge: Edge): MenuItem => ({ label, ...(is === edge ? { icon: 'check' as const } : {}), run: () => this.work.put(t, edge) });
    return [to('Left', 'left'), to('Right', 'right'), to('Above', 'top'), to('Below', 'bottom'), { label: 'Only this table', line: true, run: () => this.out(b && (first ? b.second : b.first)) }];
  }

  /** The other one stays and has the whole place. */
  protected out(t: TableTab | null): void {
    const b = this.work.beside();
    if (!b) return;
    const stays = b.first === t ? b.second : b.first;
    this.work.beside.set(null);
    if (stays) this.work.show(stays);
  }

  protected key(e: KeyboardEvent): void {
    const b = this.work.pair();
    const step = { ArrowLeft: -2, ArrowUp: -2, ArrowRight: 2, ArrowDown: 2 }[e.key];
    if (!b || !step) return;
    e.preventDefault();
    this.work.share(b.share + step);
  }

  protected drag(e: PointerEvent): void {
    const bar = this.bar()?.nativeElement;
    if (e.button || !bar) return;
    e.preventDefault();
    const row = this.work.pair()?.row ?? true;
    bar.setPointerCapture(e.pointerId);
    const move = (m: PointerEvent): void => {
      const r = this.host.getBoundingClientRect();
      this.work.share((100 * (row ? m.clientX - r.left : m.clientY - r.top)) / (row ? r.width : r.height));
    };
    const up = (): void => {
      bar.removeEventListener('pointermove', move);
      bar.removeEventListener('lostpointercapture', up);
    };
    bar.addEventListener('pointermove', move);
    bar.addEventListener('lostpointercapture', up);
  }
}
