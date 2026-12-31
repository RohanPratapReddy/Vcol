import { Component, computed, inject, input, linkedSignal, resource } from '@angular/core';
import { Page } from '../../../packages/common/frame/use';
import { Shell } from '../../../packages/common/frame/shell';
import { ask } from '../../../packages/common/ui/ask';
import { Pick } from '../../../packages/common/ui/parts';
import type { DatasetUse } from '../spreadsheet';

interface Need {
  readonly table: string;
  readonly column?: string;
  readonly found: string;
  readonly how: 'same' | 'name' | 'place' | '';
  readonly offers: readonly string[];
}
interface Foreign {
  readonly needs: readonly Need[];
  readonly objects: readonly { readonly name: string; readonly blocks: number; readonly fit: number }[];
}
const HOW = { same: 'same name, same type', name: 'same name', place: 'same place, same type', '': 'not found' } as const;

/** The pages belong to a file with another number. They are shown; whoever knows the files decides. */
@Component({
  selector: 'd-other-file',
  imports: [Pick],
  template: `
    @let d = u().d()!;
    <div class="body">
      <div class="head"><h1>These pages were made for another file</h1></div>
      <div class="note"><b>The pages are shown, but nothing is written yet.</b><span>This happens after copying a file, or when two files had the same name. Look at the table below, then decide.</span></div>
      <h2 class="gap">What the pages need, and what {{ d.name }} has</h2>
      @if (f.value(); as x) {
        <table class="plain"><thead><tr><th>The pages say</th><th>Found here</th><th>How sure</th></tr></thead><tbody>
          @for (n of x.needs; track $index; let k = $index) {
            <tr><td>{{ n.column ? n.table + ', column ' + n.column : 'table ' + n.table }}</td><td><v-pick [name]="'For ' + (n.column ?? n.table)" [of]="offers(n)" [value]="answers()[k] ?? ''" (valueChange)="answer(k, $event)" /></td><td [class]="n.how === 'same' ? 'grn' : n.how ? 'amb' : 'mut'">{{ answers()[k] === n.found ? how[n.how] : 'chosen by you' }}</td></tr>
          }
        </tbody></table>
        <h2 class="gap">What becomes of the pages</h2>
        @for (o of x.objects; track o.name) {
          <p>{{ o.name }}: <span class="mut">{{ missing() ? 'what does not fit says what it needs' : o.blocks ? 'all ' + o.blocks + ' blocks work with the answers above' : 'works with the answers above' }}</span></p>
        }
        <p class="mut gap">Nothing is deleted. What does not fit stays in the file and says what it needs.</p>
      } @else if (f.error()) {
        <p class="amb">{{ f.error()!.message }}</p>
      } @else {
        <p class="wait">Comparing ..</p>
      }
    </div>
    <div class="foot"><span class="said">The pages were made for another file</span><button type="button" class="btn" (click)="look()">Only look</button><button type="button" class="btn" (click)="not()">Not my pages</button><button type="button" class="btn main" [disabled]="!f.hasValue()" (click)="use()">Use them here</button></div>
  `,
})
export class OtherFile {
  /** This page itself: another one can be in front when the work is done. */
  private readonly thisPage = inject(Page);
  readonly u = input.required<DatasetUse>();
  private readonly shell = inject(Shell);
  protected readonly how = HOW;
  protected readonly f = resource({ params: () => this.u().d()?.place, loader: () => this.u().d()!.ask<Foreign>({ do: 'foreign' }) });
  protected readonly answers = linkedSignal<readonly string[]>(() => (this.f.value()?.needs ?? []).map((n) => n.found));
  protected readonly missing = computed(() => this.answers().some((a) => !a));
  protected offers(n: Need): readonly (readonly [string, string])[] {
    return [['', 'nothing'], ...n.offers.map((o) => [o, o] as const)];
  }
  protected answer(k: number, v: string): void {
    this.answers.update((l) => l.map((x, i) => (i === k ? v : x)));
  }
  private close(): void {
    void this.shell.close(this.thisPage, true);
  }
  protected look(): void {
    this.close();
    this.u().status.set('Only looking: the pages cannot be changed');
  }
  protected async not(): Promise<void> {
    if ((await ask(this.shell, 'Not my pages', ['They are taken out of Config.vcol for this file. A copy is kept beside it with the ending .old.'], [['Cancel'], ['Set them aside', true]])) !== 1) return;
    if (await this.shell.try(() => this.u().d()!.ask({ do: 'disown' }).then(() => true))) {
      this.close();
      await this.u().again();
    }
  }
  protected async use(): Promise<void> {
    const n = this.f.value()!.needs;
    if (await this.shell.try(() => this.u().d()!.ask({ do: 'adopt', answers: n.map((x, k) => ({ table: x.table, ...(x.column ? { column: x.column } : {}), to: this.answers()[k] })) }).then(() => true))) {
      this.close();
      await this.u().again();
      this.shell.say('The pages belong to this file now');
    }
  }
}
