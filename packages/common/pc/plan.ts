import { Component, computed, inject, input, signal } from '@angular/core';
import { count, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { Choice, Kv, Pick, Tick } from '../ui/parts';
import { Win } from '../ui/win';
import type { Answer, Copied, Plan, There } from './copy';

const WAYS: readonly (readonly [There, string, string])[] = [
  ['leave', 'Leave them', 'What is there stays. Those files are not copied.'],
  ['both', 'Keep both', 'The copies get a number in their names.'],
  ['newer', 'Only when newer', 'Replaced only where yours was changed later.'],
  ['replace', 'Replace them', 'What is there now is gone after this.'],
];
const SINGLE: readonly (readonly [There | '', string])[] = [['', 'as above'], ['leave', 'leave it'], ['both', 'keep both'], ['newer', 'when newer'], ['replace', 'replace it']];
const BOX = 'max-height: 190px; overflow: auto';

/** Everything there is to know before something is copied, and the one question about it. Nothing is written yet. */
@Component({
  selector: 'v-plan',
  imports: [Win, Kv, Choice, Pick, Tick],
  template: `
    <v-win [title]="'Copy ' + what() + ' to ' + called() + '?'" [width]="680" (closed)="shell.shut()">
      <v-kv [of]="facts()" />
      @if (missing(); as m) {
        <div class="note gap" role="alert"><b>There is not enough room</b><span>{{ size(m) }} are missing. Free some room, or choose fewer files.</span></div>
      }
      @if (plan().there.length) {
        <h3 class="gap">{{ plural(there(), 'name') }} {{ there() === 1 ? 'is' : 'are' }} there already</h3>
        <v-choice name="What to do with names that are there" [of]="ways" [(value)]="way" />
        <div class="gap" [style]="box" role="group" aria-label="Names that are there already">
          @for (n of plan().there; track n) {
            <div class="line" [style]="'margin: 0 0 4px'"><span class="cut" [style]="'flex: 1'" [title]="n">{{ n }}</span><v-pick [name]="'What to do with ' + n" [of]="single" [value]="each()[n] ?? ''" (valueChange)="one(n, $any($event))" /></div>
          }
          @if (plan().there_more; as m) {
            <p class="small">and {{ count(m) }} more, as chosen above</p>
          }
        </div>
      }
      @if (plan().cannot.length) {
        <h3 class="gap">{{ plural(cannot(), 'thing') }} cannot be copied</h3>
        <div [style]="box">
          @for (c of plan().cannot; track $index) {
            <p class="lines"><b>{{ c.name }}</b><span class="mut" [style]="'margin-left: 10px'">{{ c.why }}</span></p>
          }
          @if (plan().cannot_more; as m) {
            <p class="small">and {{ count(m) }} more</p>
          }
        </div>
        <p class="small">All the others are copied.</p>
      }
      @if (plan().cloud.files; as n) {
        <p class="gap amb">{{ plural(n, 'file') }}, {{ size(plan().cloud.bytes) }}, {{ n === 1 ? 'lies' : 'lie' }} in a cloud and {{ leave() ? 'will be left out' : 'will be fetched from there first' }}.</p>
        <v-tick [(value)]="leave">leave {{ n === 1 ? 'it' : 'them' }} out</v-tick>
      }
      @if (plan().lost.length) {
        <h3 class="gap">Not the same in the copy</h3>
        @for (l of plan().lost; track l) {
          <p class="small">{{ l }}</p>
        }
      }
      <div class="gap"><v-tick [(value)]="compare" note="Takes about as long again.">read every copy again and compare it</v-tick></div>
      <ng-container foot>
        <button type="button" class="btn" (click)="shell.shut()">Cancel</button>
        <button type="button" class="btn main" [disabled]="!some() || (missing() && !plan().there.length)" (click)="go()">Copy</button>
      </ng-container>
    </v-win>
  `,
})
export class PlanWindow {
  protected readonly shell = inject(Shell);
  readonly plan = input.required<Plan>();
  readonly what = input.required<string>();
  readonly called = input.required<string>();
  protected readonly ways = WAYS;
  protected readonly single = SINGLE;
  protected readonly box = BOX;
  protected readonly count = count;
  protected readonly plural = plural;
  protected readonly size = size;
  protected readonly way = signal<There>('leave');
  protected readonly each = signal<Readonly<Record<string, There>>>({});
  protected readonly compare = signal(true);
  /** What lies in a cloud is not fetched. */
  protected readonly leave = signal(false);
  protected readonly there = computed(() => this.plan().there.length + (this.plan().there_more ?? 0));
  protected readonly cannot = computed(() => this.plan().cannot.length + (this.plan().cannot_more ?? 0));
  protected readonly some = computed(() => this.plan().files + this.plan().folders + this.plan().links > 0);
  protected readonly missing = computed(() => (this.plan().room ? Math.max(0, this.plan().bytes - this.plan().room) : 0));
  protected readonly facts = computed(() => {
    const p = this.plan();
    const out: [string, string][] = [['To copy', [plural(p.files, 'file'), p.folders ? plural(p.folders, 'folder') : '', size(p.bytes)].filter(Boolean).join(', ')]];
    if (p.links) out.push(['Links', `${count(p.links)}, copied as links`]);
    if (p.room) out.push(['Room there', size(p.room)]);
    return out;
  });
  protected one(name: string, way: There | ''): void {
    const { [name]: _, ...rest } = this.each();
    this.each.set(way ? { ...rest, [name]: way } : rest);
  }
  protected go(): void {
    this.shell.shut({ there: this.way(), each: this.each(), compare: this.compare(), ...(this.leave() ? { cloud: 'leave' as const } : {}) } satisfies Answer);
  }
}

/** What could not be copied, by name. */
@Component({
  selector: 'v-copied',
  imports: [Win],
  template: `
    <v-win [title]="plural(not(), 'thing') + (not() === 1 ? ' was not copied' : ' were not copied')" [width]="640" (closed)="shell.shut()">
      <p>{{ good() }}</p>
      <div class="gap" [style]="box">
        @for (n of notes(); track $index) {
          <p class="lines"><b>{{ n.path }}</b><span class="mut" [style]="'margin-left: 10px'">{{ n.error }}</span></p>
        }
        @if (not() > notes().length) {
          <p class="small">and {{ count(not() - notes().length) }} more</p>
        }
      </div>
      <ng-container foot><button type="button" class="btn main" (click)="shell.shut()">Close</button></ng-container>
    </v-win>
  `,
})
export class CopiedWindow {
  protected readonly shell = inject(Shell);
  readonly notes = input.required<Copied['notes']>();
  readonly not = input.required<number>();
  readonly good = input.required<string>();
  protected readonly box = BOX;
  protected readonly count = count;
  protected readonly plural = plural;
}
