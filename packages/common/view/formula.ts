import { Component, computed, effect, inject, input, output, resource, signal, untracked, viewChild, ElementRef } from '@angular/core';
import { Shell } from '../frame/shell';
import { Icon } from '../ui/icon';
import { Link } from '../wire/link';
import { MathOf, Ml } from './md-draw';

interface Drawn {
  readonly ml: Ml;
  readonly why?: string;
}
interface Group {
  readonly group: string;
  readonly items: readonly { readonly name: string; readonly tex: string }[];
}
interface Sign {
  readonly name: string;
  readonly sign: string;
  readonly group: string;
}

/** One formula of a text: drawn, written, and all that can be put in. */
@Component({
  selector: 'v-formula',
  imports: [MathOf, Icon],
  host: { class: 'sheet' },
  template: `
    <div class="body">
      <div class="head"><h1>Formula</h1><span class="mut">{{ where() }}</span></div>
      <div [style]="'display: grid; grid-template-columns: minmax(0, 560px) minmax(0, 1fr); gap: 44px'">
        <div>
          <h3>Drawn</h3>
          <div class="box gap" [style]="'display: grid; min-height: 206px; font-size: 22px; place-items: center; margin-top: 8px'" [vMath]="drawn.value() ?? { tex: text() }"></div>
          <h3 class="gap" [style]="'margin-top: 20px'">Written</h3>
          <textarea #area class="field mono" [style]="'width: 100%; min-height: 64px; margin-top: 8px'" spellcheck="false" aria-label="Formula, written" [value]="text()" (input)="text.set(area.value)"></textarea>
          <p class="small">{{ drawn.value()?.why ? 'Not understood: ' + drawn.value()!.why + '. ' : '' }}A part that is not known is shown as it is written, marked. The rest stays drawn.</p>
          <h3 class="gap" [style]="'margin-top: 20px'">Typed in one line</h3>
          <div class="line" [style]="'margin-top: 8px'">
            <input #one class="field mono" [style]="'flex: 1; height: 36px'" placeholder="a/(b+c), x_(i+1)" aria-label="Typed in one line" (keydown.enter)="linear(one.value)" />
            <button type="button" class="btn" (click)="linear(one.value)">Take over</button>
          </div>
          <p class="small" [style]="'margin-top: 8px'">Taken over as a whole, only with this button. The file keeps one way of writing.</p>
        </div>
        <div>
          <h3>Put in</h3>
          <div class="three" [style]="'gap: 8px 10px; margin-top: 8px'">
            @for (g of kinds.value() ?? []; track g.group) {
              <button type="button" class="box" [style]="'display: grid; grid-template-columns: 1fr 14px; align-items: center; padding: 8px 12px'" [class.now]="open() === g.group" (click)="open.set(open() === g.group ? '' : g.group)">
                <span class="half cut">{{ g.group }}</span><v-icon name="choose" [style]="'grid-row: 1 / 3; grid-column: 2'" />
                <span class="small cut">{{ g.items[0]?.name }}</span>
              </button>
            }
          </div>
          @if (items().length) {
            <div class="line gap" [style]="'flex-wrap: wrap; gap: 6px'">
              @for (i of items(); track i.name) {
                <button type="button" class="btn" [style]="'min-width: 0; padding: 0 10px'" (click)="insert(i.tex)">{{ i.name }}</button>
              }
            </div>
          }
          <h3 [style]="'margin-top: 22px'">Signs</h3>
          <div class="line" [style]="'margin-top: 8px'"><input #s class="field" [style]="'width: 200px'" aria-label="Sign" [value]="find()" (input)="find.set(s.value)" /><span class="small">by the beginning of the name</span></div>
          <div class="gap" [style]="'max-height: 230px; overflow: auto'">
            @for (x of (signs.value() ?? []).slice(0, 80); track x.name) {
              <button type="button" class="left-row" (click)="insert('\\\\' + x.name + ' ')"><span [style]="'width: 26px; font-size: 16px'">{{ x.sign }}</span><span class="num">\\{{ x.name }}</span></button>
            }
          </div>
          <p class="small">Also: indices above and below in their order, as T with μ above and ν below.</p>
        </div>
      </div>
    </div>
    <div class="foot">
      <span class="said">Work goes back to the text</span>
      <button type="button" class="btn" (click)="closed.emit()">Cancel</button>
      <button type="button" class="btn main" [disabled]="!text().trim()" (click)="put.emit(text().trim())">Put into the text</button>
    </div>
  `,
})
export class Formula {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly tex = input.required<string>();
  readonly where = input('');
  readonly name = input('');
  readonly put = output<string>();
  readonly closed = output<void>();
  protected readonly text = signal('');
  protected readonly open = signal('');
  protected readonly find = signal('de');
  private readonly area = viewChild.required<ElementRef<HTMLTextAreaElement>>('area');
  protected readonly drawn = resource({ params: () => this.text(), loader: ({ params }) => this.link.viewText<Drawn>('markdown', { do: 'math', tex: params, block: true }) });
  protected readonly kinds = resource({ loader: () => this.link.viewText<readonly Group[]>('markdown', { do: 'kinds' }) });
  protected readonly signs = resource({ params: () => this.find(), loader: ({ params }) => this.link.viewText<readonly Sign[]>('markdown', { do: 'signs', find: params }) });
  protected readonly items = computed(() => (this.kinds.hasValue() ? (this.kinds.value().find((g) => g.group === this.open())?.items ?? []) : []));
  constructor() {
    effect(() => {
      const t = this.tex();
      untracked(() => this.text.set(t));
    });
  }
  protected insert(tex: string): void {
    const a = this.area().nativeElement;
    a.focus();
    a.setRangeText(tex, a.selectionStart, a.selectionEnd, 'end');
    this.text.set(a.value);
  }
  protected async linear(text: string): Promise<void> {
    if (!text.trim()) return;
    const r = await this.shell.try(() => this.link.viewText<{ tex: string; why?: string }>('markdown', { do: 'linear', text }));
    if (r) this.text.set(r.tex);
  }
}
