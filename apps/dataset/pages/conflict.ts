import { Component, computed, inject, input, linkedSignal } from '@angular/core';
import { Shell } from '../../../packages/common/frame/shell';
import { Choice } from '../../../packages/common/ui/parts';
import { Win } from '../../../packages/common/ui/win';
import { PageOf } from '../model';
import { PageDraft, changesOf } from './page';

type What = 'both' | 'mine' | 'theirs' | 'other';
/** Two people changed the same page. Both states are shown, and nothing is lost by any answer. */
@Component({
  selector: 'd-conflict',
  imports: [Win, Choice],
  template: `
    <v-win [title]="v().title() + ' was changed twice'" [width]="860" (closed)="shell.shut()">
      <p class="mut">You and somebody else changed the same page. Nothing is lost.</p>
      <div class="two gap">
        @for (s of sides(); track s.title) {
          <section class="box pad"><h2>{{ s.title }} <span class="mut">{{ s.note }}</span></h2>
            @for (l of s.lines; track $index) {
              <p>{{ l }}</p>
            }
            <p class="mut gap">{{ s.count }}</p>
          </section>
        }
      </div>
      <h2 class="gap">What to do</h2>
      <v-choice name="What to do" [of]="ways()" [(value)]="what" />
      <ng-container foot><button type="button" class="btn" (click)="shell.shut()">Later</button><button type="button" class="btn main" (click)="shell.shut(what())">Do it</button></ng-container>
    </v-win>
  `,
})
export class Conflict {
  readonly v = input.required<PageDraft>();
  readonly base = input.required<PageOf>();
  readonly theirs = input.required<PageOf>();
  protected readonly shell = inject(Shell);
  private readonly mine = computed(() => changesOf(this.base(), this.v().text()));
  private readonly other = computed(() => changesOf(this.base(), this.theirs()));
  /** Both can be kept when they did not touch the same block. */
  private readonly apart = computed(() => {
    const [a, b] = [this.mine(), this.other()];
    const theirs = new Set([...b.changed, ...b.gone]);
    return ![...a.changed, ...a.gone].some((k) => theirs.has(k));
  });
  protected readonly what = linkedSignal<What>(() => (this.apart() ? 'both' : 'other'));
  protected readonly ways = computed(() => [...(this.apart() ? [['both', 'Keep both changes', 'they do not touch the same block'] as const] : []), ['mine', 'Keep mine', 'theirs stays in the history'] as const, ['theirs', 'Take theirs', 'mine is thrown away'] as const, ['other', 'Save mine under another name', `"${this.v().title()} 2"`] as const] as readonly (readonly [What, string, string])[]);
  private lines(p: PageOf): readonly string[] {
    const c = changesOf(this.base(), p);
    const name = (from: PageOf, id: number): string => this.v().titleOf(from.rows.flat().find((b) => b.id === id)!);
    return [...(p.title !== this.base().title ? [`the title is "${p.title}"`] : []), ...c.changed.map((k) => `changed: ${name(p, k)}`), ...c.fresh.map((k) => `new: ${name(p, k)}`), ...c.gone.map((k) => `taken away: ${name(this.base(), k)}`)];
  }
  private countOf(p: PageOf): string {
    const n = new Map<string, number>();
    for (const b of p.rows.flat()) n.set(b.kind, (n.get(b.kind) ?? 0) + 1);
    return [...n].map(([k, c]) => `${c} ${{ cross: 'pivot table', whatif: 'what if' }[k] ?? k}${c === 1 ? '' : 's'}`).join(', ');
  }
  protected readonly sides = computed(() => [{ title: 'Yours', note: 'not saved', lines: this.lines(this.v().text()), count: this.countOf(this.v().text()) }, { title: 'Theirs', note: 'saved', lines: this.lines(this.theirs()), count: this.countOf(this.theirs()) }]);
}
