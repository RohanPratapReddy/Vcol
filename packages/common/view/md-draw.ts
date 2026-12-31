import { Component, Directive, ElementRef, booleanAttribute, effect, forwardRef, inject, input, output } from '@angular/core';

export interface Ml {
  readonly t: string;
  readonly a?: Readonly<Record<string, string>>;
  readonly c?: readonly (Ml | string)[];
}
export type Word =
  | string
  | { readonly k: 'em' | 'strong' | 'strike'; readonly in: readonly Word[] }
  | { readonly k: 'link'; readonly url: string; readonly to: 'web' | 'mail' | 'place' | 'file' | null; readonly title?: string; readonly in: readonly Word[] }
  | { readonly k: 'picture'; readonly url: string; readonly to: string | null; readonly text: string }
  | { readonly k: 'code' | 'tag'; readonly text: string }
  | { readonly k: 'math'; readonly block?: boolean; readonly tex: string; readonly ml?: Ml; readonly why?: string }
  | { readonly k: 'mark'; readonly note: number }
  | { readonly k: 'break' };
export interface Block {
  readonly k: 'quote' | 'list' | 'item' | 'text' | 'head' | 'code' | 'html' | 'rule' | 'table' | 'row' | 'cell' | 'math' | 'note';
  readonly from: number;
  readonly to: number;
  readonly level?: number;
  readonly id?: string;
  readonly in?: readonly (Word | Block)[];
  readonly side?: 'l' | 'c' | 'r';
  readonly word?: string;
  readonly text?: string;
  readonly tex?: string;
  readonly ml?: Ml;
  readonly why?: string;
  readonly first?: number;
  readonly done?: boolean;
  readonly head?: boolean;
  readonly number?: number;
}
export interface Tree {
  readonly blocks: readonly Block[];
  readonly notes: readonly Block[];
  readonly lines: number;
}

const MATH = new Set('math mrow mi mn mo mtext mspace ms mfrac msqrt mroot msub msup msubsup munder mover munderover mmultiscripts mprescripts mtable mtr mtd mstyle mpadded mphantom merror none'.split(' '));
const SAFE = new Set('display displaystyle scriptlevel mathvariant stretchy symmetric largeop movablelimits accent accentunder fence separator form lspace rspace minsize maxsize width height depth voffset linethickness columnalign rowspacing columnspacing columnspan rowspan class dir'.split(' '));
/** Only elements and attributes of formulas; everything else is left out. */
export function math(m: Ml | string): Node {
  if (typeof m === 'string') return document.createTextNode(m);
  const e = document.createElementNS('http://www.w3.org/1998/Math/MathML', MATH.has(m.t) ? m.t : 'mrow');
  for (const [k, v] of Object.entries(m.a ?? {})) if (SAFE.has(k)) e.setAttribute(k, v);
  for (const c of m.c ?? []) e.append(math(c));
  return e;
}

@Directive({ selector: '[vMath]' })
export class MathOf {
  readonly vMath = input.required<{ readonly tex?: string; readonly ml?: Ml }>();
  constructor() {
    const host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
    effect(() => {
      const m = this.vMath();
      host.replaceChildren(m.ml ? math(m.ml) : document.createTextNode(m.tex ?? ''));
    });
  }
}

export interface Went {
  readonly to: 'web' | 'mail' | 'place' | 'file';
  readonly url: string;
}

@Component({
  selector: 'v-words',
  imports: [forwardRef(() => Words), MathOf],
  template: `@for (w of of(); track $index) {@if (text(w); as t) {{{ t }}} @else {@let x = $any(w);@switch (x.k) {@case ('em') {<em><v-words [of]="x.in" (went)="went.emit($event)" /></em>}@case ('strong') {<strong><v-words [of]="x.in" (went)="went.emit($event)" /></strong>}@case ('strike') {<del><v-words [of]="x.in" (went)="went.emit($event)" /></del>}@case ('link') {@if (x.to) {<button type="button" class="link" [title]="x.title ?? x.url" (click)="went.emit({ to: x.to, url: x.url })"><v-words [of]="x.in" (went)="went.emit($event)" /></button>} @else {<v-words [of]="x.in" (went)="went.emit($event)" />}}@case ('picture') {<span class="outer" [title]="x.url">{{ x.text || 'picture' }}: {{ x.url }}</span>}@case ('code') {<code>{{ x.text }}</code>}@case ('tag') {{{ x.text }}}@case ('math') {<span [vMath]="x" [title]="x.why ?? ''"></span>}@case ('mark') {<sup>{{ x.note }}</sup>}@case ('break') {<br />}}}}`,
})
export class Words {
  readonly of = input.required<readonly Word[]>();
  readonly went = output<Went>();
  protected readonly text = (w: Word): string => (typeof w === 'string' ? w : '');
}

/** Markdown, drawn from the tree of the engine. Every part of the text goes in as text: nothing in a file can become a part of the page. */
@Component({
  selector: 'v-blocks',
  imports: [forwardRef(() => Blocks), Words, MathOf],
  host: { '[style]': '\'display: contents\'' },
  template: `
    @for (b of of(); track $index) {
      @switch (b.k) {
        @case ('head') {
          <div role="heading" [attr.aria-level]="b.level" [id]="b.id" [style.font]="font(b.level!)" [style.margin]="b.level === 1 ? '0 0 8px' : '18px 0 8px'"><v-words [of]="$any(b.in)" (went)="went.emit($event)" /></div>
        }
        @case ('text') {
          <p><v-words [of]="$any(b.in)" (went)="went.emit($event)" /></p>
        }
        @case ('quote') {
          <blockquote><v-blocks [of]="$any(b.in)" [ticks]="ticks()" (went)="went.emit($event)" (tick)="tick.emit($event)" /></blockquote>
        }
        @case ('list') {
          @if (b.first !== undefined) {
            <ol [attr.start]="b.first">
              @for (i of $any(b.in); track $index) {
                <li><v-blocks [of]="i.in" [ticks]="ticks()" (went)="went.emit($event)" (tick)="tick.emit($event)" /></li>
              }
            </ol>
          } @else {
            <ul>
              @for (i of $any(b.in); track $index) {
                @if (i.done !== undefined) {
                  <li class="task tick">
                    <input type="checkbox" aria-label="Done" [checked]="i.done" [disabled]="!ticks()" (change)="tick.emit(i.from)" />
                    <span><v-blocks [of]="i.in" [ticks]="ticks()" (went)="went.emit($event)" (tick)="tick.emit($event)" /></span>
                  </li>
                } @else {
                  <li><v-blocks [of]="i.in" [ticks]="ticks()" (went)="went.emit($event)" (tick)="tick.emit($event)" /></li>
                }
              }
            </ul>
          }
        }
        @case ('code') {
          <pre>{{ b.text }}</pre>
        }
        @case ('html') {
          <pre title="HTML in the text stays text">{{ b.text }}</pre>
        }
        @case ('math') {
          <div [style]="'text-align: center'" [vMath]="b" [title]="b.why ?? ''"></div>
        }
        @case ('rule') {
          <hr />
        }
        @case ('table') {
          <table>
            @for (r of $any(b.in); track $index) {
              <tr>
                @for (c of r.in; track $index) {
                  @if (r.head) {
                    <th [style.text-align]="side(c.side)"><v-words [of]="c.in" (went)="went.emit($event)" /></th>
                  } @else {
                    <td [style.text-align]="side(c.side)"><v-words [of]="c.in" (went)="went.emit($event)" /></td>
                  }
                }
              </tr>
            }
          </table>
        }
        @case ('note') {
          <div class="line" [style]="'align-items: baseline'"><sup>{{ b.number }}</sup><div><v-blocks [of]="$any(b.in)" (went)="went.emit($event)" /></div></div>
        }
      }
    }
  `,
})
export class Blocks {
  readonly of = input.required<readonly Block[]>();
  /** Boxes of tasks can be ticked. */
  readonly ticks = input(false, { transform: booleanAttribute });
  readonly tick = output<number>();
  readonly went = output<Went>();
  protected readonly font = (n: number): string => (n === 1 ? '700 22px/30px var(--sans)' : n === 2 ? '700 16px/22px var(--sans)' : '700 14px/20px var(--sans)');
  protected readonly side = (s?: string): string | null => (s === 'r' ? 'right' : s === 'c' ? 'center' : null);
}

export function flatText(all: readonly Word[]): string {
  return all.map((w) => (typeof w === 'string' ? w : 'in' in w ? flatText(w.in) : 'text' in w ? w.text : 'tex' in w ? w.tex : '')).join('');
}
export interface Facts {
  readonly heads: readonly { readonly id: string; readonly text: string; readonly level: number; readonly line: number }[];
  readonly links: readonly { readonly url: string; readonly to: string | null }[];
  readonly tasks: number;
  readonly done: number;
  readonly formulas: readonly { readonly from: number; readonly to: number; readonly tex: string }[];
}
export function factsOf(t: Tree | null): Facts {
  const heads: { id: string; text: string; level: number; line: number }[] = [];
  const links = new Map<string, { url: string; to: string | null }>();
  const formulas: { from: number; to: number; tex: string }[] = [];
  let tasks = 0;
  let done = 0;
  let line = 0;
  const go = (x: Word | Block): void => {
    if (typeof x === 'string') return;
    if ('from' in x) line = x.from;
    if (x.k === 'head') heads.push({ id: x.id ?? '', text: flatText((x.in ?? []) as readonly Word[]), level: x.level ?? 1, line: x.from });
    if (x.k === 'link') links.set(x.url, { url: x.url, to: x.to });
    if (x.k === 'math') formulas.push({ from: line, to: 'to' in x && typeof x.to === 'number' ? x.to : line, tex: x.tex ?? '' });
    if (x.k === 'item' && x.done !== undefined) {
      tasks++;
      if (x.done) done++;
    }
    if ('in' in x && x.in) for (const c of x.in) go(c as Word | Block);
  };
  for (const b of t?.blocks ?? []) go(b);
  return { heads, links: [...links.values()], tasks, done, formulas };
}
