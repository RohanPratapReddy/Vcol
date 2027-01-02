import { Component, ElementRef, afterRenderEffect, booleanAttribute, computed, input, model, output, viewChild } from '@angular/core';
import { Icon } from './icon';
import type { IconName } from './icons';

/** Several words in one line of which one holds. */
@Component({
  selector: 'v-seg',
  imports: [Icon],
  template: `
    <div class="seg" role="group" [attr.aria-label]="name()">
      @for (o of of(); track o[0]) {
        <button type="button" [class.sign]="!!o[2]" [style.min-width.px]="o[2] ? null : width()" [attr.aria-pressed]="o[0] === value()" [attr.aria-label]="o[1]" [title]="o[2] ? o[1] : ''" (click)="value.set(o[0])">
          @if (o[2]; as i) {
            <v-icon [name]="i" />
          } @else {
            {{ o[1] }}
          }
        </button>
      }
    </div>
  `,
})
export class Seg<T> {
  readonly name = input('');
  readonly of = input.required<readonly (readonly [T, string, IconName?])[]>();
  readonly value = model.required<T>();
  readonly width = input(80);
}

/** One of several, from a list that opens. */
@Component({
  selector: 'v-pick',
  imports: [Icon],
  host: { class: 'pick' },
  template: `
    <select #s class="field" [attr.aria-label]="name()" [disabled]="off()" (change)="take($event)">
      @for (o of of(); track $index) {
        <option [value]="$index" [hidden]="!!o[2]" [selected]="o[0] === value()">{{ o[1] }}</option>
      }
    </select>
    <v-icon name="choose" />
  `,
})
export class Pick<T> {
  readonly name = input.required<string>();
  /** The third: it is only what the closed field says, and cannot be chosen. */
  readonly of = input.required<readonly (readonly [T, string, boolean?])[]>();
  readonly value = model.required<T>();
  readonly off = input(false, { transform: booleanAttribute });
  private readonly box = viewChild.required<ElementRef<HTMLSelectElement>>('s');
  constructor() {
    // when the list itself becomes another one, the browser keeps the row, not the value
    afterRenderEffect(() => {
      const k = this.of().findIndex((o) => o[0] === this.value());
      this.box().nativeElement.selectedIndex = k;
    });
  }
  protected take(e: Event): void {
    const o = this.of()[Number((e.target as HTMLSelectElement).value)];
    if (o) this.value.set(o[0]);
  }
}

@Component({
  selector: 'v-tick',
  host: { '[style]': '\'display: block\'' },
  template: `
    <label class="tick">
      <input type="checkbox" [checked]="value()" [disabled]="off()" (change)="value.set($any($event.target).checked)" />
      <span><ng-content /></span>
      @if (note()) {
        <span class="small lines">{{ note() }}</span>
      }
    </label>
  `,
})
export class Tick {
  readonly value = model.required<boolean>();
  readonly note = input('');
  readonly off = input(false, { transform: booleanAttribute });
}

/** One of several, all to be seen. */
@Component({
  selector: 'v-choice',
  template: `
    <div class="ticks" [class.wide]="notes()" role="radiogroup" [attr.aria-label]="name()">
      @for (o of of(); track $index) {
        <label class="tick">
          <input type="radio" [name]="id" [checked]="o[0] === value()" (change)="value.set(o[0])" />
          <span>{{ o[1] }}</span>
          @if (o[2]) {
            <span class="small">{{ o[2] }}</span>
          }
        </label>
      }
    </div>
  `,
})
export class Choice<T> {
  private static no = 0;
  protected readonly id = `r${++Choice.no}`;
  readonly name = input.required<string>();
  readonly of = input.required<readonly (readonly [T, string, string?])[]>();
  readonly value = model.required<T>();
  protected readonly notes = computed(() => this.of().some((o) => o[2]));
}

@Component({
  selector: 'v-meter',
  template: `<div class="meter" [class.big]="big()" role="meter" aria-valuemin="0" aria-valuemax="100" [attr.aria-valuenow]="now()" [attr.aria-label]="name()"><span [style.width.%]="now()"></span></div>`,
})
export class Meter {
  readonly name = input('');
  readonly part = input.required<number>();
  readonly all = input.required<number>();
  readonly big = input(false, { transform: booleanAttribute });
  protected readonly now = computed(() => (this.all() > 0 ? Math.max(0, Math.min(100, Math.round((100 * this.part()) / this.all()))) : 0));
}

/** Names and what they are worth, below each other. */
@Component({
  selector: 'v-kv',
  template: `
    <dl class="kv" [class.wide]="wide()">
      @for (p of of(); track $index) {
        <dt>{{ p[0] }}</dt>
        <dd [class]="p[2] ?? ''" [title]="p[1]">{{ p[1] }}</dd>
      }
    </dl>
  `,
})
export class Kv {
  readonly of = input.required<readonly (readonly [string, string, string?])[]>();
  readonly wide = input(false, { transform: booleanAttribute });
}

export interface RowOf {
  readonly icon?: IconName;
  readonly look?: string;
  readonly name: string;
  readonly value?: string;
  readonly note?: string;
  readonly now?: boolean;
  /** It is a way to go on, not a setting. */
  readonly go?: boolean;
  readonly run?: (() => unknown) | null;
}
/** Settings, or ways to go on, below each other in a box. */
@Component({
  selector: 'v-rows',
  imports: [Icon],
  template: `
    <div class="rows">
      @for (r of of(); track $index) {
        <button type="button" class="row" [class.now]="r.now" [class.bold]="r.go" [disabled]="!r.run" (click)="r.run?.()">
          @if (r.icon; as i) {
            <v-icon [name]="i" [class]="r.look ?? ''" />
          }
          <span class="key cut" [style.width.px]="key()">{{ r.name }}</span>
          <span class="val cut">{{ r.value ?? '' }}</span>
          @if (r.note) {
            <span class="small">{{ r.note }}</span>
          }
          @if (r.run) {
            <v-icon [name]="r.go ? 'unfold' : 'choose'" />
          }
        </button>
      }
    </div>
  `,
})
export class Rows {
  readonly of = input.required<readonly RowOf[]>();
  readonly key = input(188);
}

/** Where one is; each part leads there. */
@Component({
  selector: 'v-path',
  imports: [Icon],
  template: `
    <nav class="path" aria-label="Where this is">
      @for (p of of(); track $index; let last = $last) {
        <button type="button" [attr.aria-current]="last ? 'page' : null" (click)="went.emit($index)">{{ p }}</button>
        @if (!last) {
          <v-icon name="unfold" />
        }
      }
    </nav>
  `,
})
export class Path {
  readonly of = input.required<readonly string[]>();
  readonly went = output<number>();
}
