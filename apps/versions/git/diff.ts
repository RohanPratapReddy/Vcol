import { Component, computed, input, output, signal } from '@angular/core';
import type { FileDiff } from './model';

const WORD = /("(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*')|\b(def|return|import|from|with|as|for|in|if|else|elif|is|or|and|not|None|assert|const|let|var|function|class|new|while|switch|case|break|continue|struct|static|void|int|char|fn|pub|use|impl|match|func|package|type|interface|export|public|private|try|except|catch|finally|throw|raise|true|false|null|True|False)\b|\b(\d[\d._xa-fA-F]*)\b/g;
/** Words, texts and numbers of source code, whatever its language. */
export function words(line: string): readonly { readonly t: string; readonly look: string }[] {
  if (/^\s*(#|\/\/|--|\/\*|\*)/.test(line)) return [{ t: line, look: 'mut' }];
  const out: { t: string; look: string }[] = [];
  let at = 0;
  for (const m of line.matchAll(WORD)) {
    if (m.index > at) out.push({ t: line.slice(at, m.index), look: '' });
    out.push({ t: m[0], look: m[1] ? 'grn' : m[2] ? 'pur' : 'numink' });
    at = m.index + m[0].length;
  }
  if (at < line.length) out.push({ t: line.slice(at), look: '' });
  return out;
}

/** What is different in one file. The sign stands before each line, so colour is not the only mark. */
@Component({
  selector: 'g-diff',
  template: `
    <div class="diff" role="table" [attr.aria-label]="'What is different in ' + of().path">
      @if (of().bytes) {
        <p class="mut" [style]="'padding: 10px 14px'">It is no text. Only that it changed can be said.</p>
      }
      @for (l of shown(); track $index) {
        <div class="diff-line" role="row" [class.new]="l.sign === '+'" [class.old]="l.sign === '-'" [class.at]="l.sign === '@'">
          <span class="no">{{ l.a || '' }}</span><button type="button" class="no" [disabled]="!says() || !(l.b || l.a)" [attr.aria-label]="'Say something to line ' + (l.b || l.a)" (click)="said.emit(l.b || l.a)">{{ l.b || '' }}</button><b>{{ l.sign === '@' || l.sign === ' ' ? '' : l.sign }}</b><span class="text">@if (l.sign === '@') {{{ l.text }}} @else {@for (w of words(l.text); track $index) {<span [class]="w.look">{{ w.t }}</span>}}</span>
        </div>
      }
      @if (lines().length > most()) {
        <button type="button" class="btn" [style]="'margin: 8px 14px'" (click)="most.set(most() * 4)">Show more lines</button>
      }
    </div>
  `,
})
export class Diff {
  readonly of = input.required<FileDiff>();
  /** Words can be said to a line. */
  readonly says = input(false);
  /** Without lines whose only change is in their blanks. */
  readonly bare = input(false);
  readonly said = output<number>();
  protected readonly words = words;
  protected readonly most = signal(1500);
  protected readonly lines = computed(() => {
    const all = this.of().lines;
    if (!this.bare()) return all;
    const plain = (s: string): string => s.replace(/\s+/g, '');
    const gone = new Set(all.filter((l) => l.sign === '-').map((l) => plain(l.text)));
    const came = new Set(all.filter((l) => l.sign === '+').map((l) => plain(l.text)));
    return all.filter((l) => !(l.sign === '-' && came.has(plain(l.text))) && !(l.sign === '+' && gone.has(plain(l.text))));
  });
  protected readonly shown = computed(() => this.lines().slice(0, this.most()));
}
