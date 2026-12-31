import { Component, computed, effect, inject, input, resource } from '@angular/core';
import { copyText, plural } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { Icon } from '../../../packages/common/ui/icon';
import type { IconName } from '../../../packages/common/ui/icons';
import { Place } from '../../../packages/common/wire/link';
import type { HomeUse } from '../home';
import { signOf } from '../joint';
import type { UseId } from '../state';

/** One step back (`places origin`). `proved`: worked out from the files; else somebody has written it down. */
interface StepBack {
  readonly use: UseId;
  readonly at: Place;
  readonly name: string;
  readonly file: string;
  readonly what: string;
  readonly when: string;
  readonly proved: boolean;
  readonly by?: string;
}
const NUMBERS = ['no step', 'one step', 'two steps', 'three steps', 'four steps', 'five steps', 'six steps'];

@Component({
  selector: 'h-origin',
  imports: [Icon],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    <div class="body">
      <div class="head"><h1>Where {{ number() }} comes from</h1><span class="mut">one step after the other, through all uses</span></div>
      @for (s of steps.value() ?? []; track $index) {
        <div class="line" [style]="'margin-bottom: 14px; gap: 14px'"><b class="mut" [style]="'width: 14px'">{{ $index + 1 }}</b>
          <button type="button" class="big-choice" [style]="'flex: 1; grid-template-columns: 24px 1.6fr .6fr 1.2fr 20px'" [attr.aria-current]="$first ? 'step' : null" (click)="open(s)">
            <v-icon [name]="sign(s)" class="ink" /><span><b>{{ s.name }}</b><br /><span class="mut">{{ s.what }}</span></span><b>{{ s.file }}</b><span class="mut">{{ s.when }}</span><v-icon name="unfold" />
          </button>
        </div>
      } @empty {
        <div class="wait">{{ steps.isLoading() ? 'Going back, step by step ..' : 'Nothing is known about where it comes from.' }}</div>
      }
      @if (steps.value()?.length) {
        <div class="note plain"><b>What is known, and what is not</b><span>{{ known() }}</span></div>
      }
    </div>
    <div class="foot"><span class="said">Only looked at</span><button type="button" class="btn" [disabled]="!steps.value()?.length" (click)="copy()">Copy as text</button><button type="button" class="btn main" [disabled]="!steps.value()?.length" (click)="open(steps.value()![0]!)">Open step 1</button></div>
  `,
})
export class OriginPage {
  private readonly shell = inject(Shell);
  readonly u = input.required<HomeUse>();
  readonly at = input.required<Place>();
  readonly table = input.required<string>();
  readonly number = input.required<string>();
  readonly what = input.required<string>();
  protected readonly steps = resource({
    params: () => ({ at: this.at(), table: this.table() }),
    loader: async ({ params: p, abortSignal }): Promise<readonly StepBack[]> => {
      const back = await this.shell.try(() => this.u().hub.ask<readonly StepBack[]>({ do: 'origin', table: p.table }, p.at, abortSignal));
      return back ? [{ use: 'dataset', at: p.at, name: this.what(), file: back[0]?.file ?? '', what: `worked out from ${p.table}`, when: 'read now', proved: true }, ...back] : [];
    },
  });
  protected readonly known = computed(() => {
    const l = this.steps.value() ?? [];
    const list = (n: readonly number[]): string => (n.length === 1 ? `Step ${n[0]} is` : `Steps ${n.slice(0, -1).join(', ')} and ${n.at(-1)} are`);
    const a = l.flatMap((s, k) => (s.proved ? [k + 1] : []));
    const b = l.flatMap((s, k) => (s.proved ? [] : [k + 1]));
    const by = [...new Set(l.filter((s) => !s.proved && s.by).map((s) => s.by))].join(' and ');
    return `${list(a)} worked out from the files.${b.length ? ` ${list(b).replace(/ (is|are)$/, b.length === 1 ? ' was' : ' were')} written down${by ? ` by ${by}` : ''}, nobody has proved ${b.length === 1 ? 'it' : 'them'}.` : ''}`;
  });
  constructor() {
    effect(() => {
      const n = this.steps.value()?.length ?? 0;
      this.u().status.set(n ? `${this.number()}, ${NUMBERS[n] ?? plural(n, 'step')} back` : '');
    });
  }
  protected sign(s: StepBack): IconName {
    return s.use === 'dataset' && s.name.startsWith('Table ') ? 'tab' : signOf(s.use);
  }
  protected open(s: StepBack): void {
    void this.u().joint.openIn(s.use, s.at);
  }
  protected copy(): void {
    void copyText([`Where ${this.number()} comes from`, ...(this.steps.value() ?? []).map((s, k) => `${k + 1}. ${s.name} (${s.file}): ${s.what}, ${s.when}${s.proved ? '' : ' (written down, not proved)'}`)].join('\n')).then(() => this.shell.say('Copied'));
  }
}
