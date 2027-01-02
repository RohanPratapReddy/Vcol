import { Component, computed, effect, inject, input, signal, untracked, viewChild } from '@angular/core';
import { copyText, later, plural, size } from '../data';
import { Shell } from '../frame/shell';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';
import { Kv } from '../ui/parts';
import { messageOf } from '../wire/connection';
import { Link } from '../wire/link';
import { Formula } from './formula';
import { Blocks, Facts, Tree, Went, factsOf } from './md-draw';
import { Source, types } from './source';
import { NoteState, Viewed } from './viewed';

/** What a page of Markdown and its right pane share. */
export class MdModel {
  readonly text = signal('');
  readonly tree = signal<Tree | null>(null);
  readonly facts = computed<Facts>(() => factsOf(this.tree()));
  readonly changed = signal<ReadonlySet<number>>(new Set());
  first = '';
  static of(v: Viewed): MdModel {
    let m = MdModel.all.get(v);
    if (!m) MdModel.all.set(v, (m = new MdModel()));
    return m;
  }
  private static readonly all = new WeakMap<Viewed, MdModel>();
}
/** Lines of the new text that stand nowhere in the old one, for the blue marks beside them. */
export function newLines(was: string, now: string): ReadonlySet<number> {
  const a = was.split('\n');
  const b = now.split('\n');
  let from = 0;
  while (from < a.length && from < b.length && a[from] === b[from]) from++;
  let end = 0;
  while (end < a.length - from && end < b.length - from && a[a.length - 1 - end] === b[b.length - 1 - end]) end++;
  const old = new Set(a.slice(from, a.length - end));
  const s = new Set<number>();
  for (let k = from; k < b.length - end; k++) if (!old.has(b[k]!)) s.add(k + 1);
  return s;
}
const TOOLS: readonly (readonly [IconName | null, string, string, string, boolean?])[] = [
  [null, 'Heading', '## ', '', true], [null, 'Bold', '**', '**'], ['link', 'Link', '[', '](address)'], ['rowsv', 'List', '- ', '', true], ['tick', 'Task', '- [ ] ', '', true],
  ['tab', 'Table', '\n| A | B |\n|---|---|\n|   |   |\n', ''], ['code', 'Code', '`', '`'],
];

@Component({
  selector: 'v-md',
  imports: [Blocks, Source, Icon, Formula],
  host: { class: 'sheet', '(keydown)': 'key($event)' },
  template: `
    @if (formula(); as f) {
      <v-formula [tex]="f.tex" [where]="f.where" [name]="v().name" (put)="put($event)" (closed)="formula.set(null)" />
    } @else {
      @if (writes()) {
        <div class="view-bar">
          @for (t of tools; track t[1]) {
            <button type="button" class="btn" [style]="'display: inline-flex; gap: 6px; align-items: center; min-width: 0; padding: 0 11px'" [disabled]="v().way() === 'read'" (click)="src()?.put(t[2], t[3], t[4])">
              @if (t[0]) {
                <v-icon [name]="t[0]" />
              }
              {{ t[1] }}
            </button>
          }
          <button type="button" class="btn" [style]="'display: inline-flex; gap: 6px; align-items: center; min-width: 0; padding: 0 11px'" (click)="formulaHere()"><v-icon name="sigma" />Formula</button>
        </div>
      }
      <div class="view-main" [style]="'flex-direction: row; gap: 12px'">
        @if (problem()) {
          <p class="wait">{{ problem() }}</p>
        }
        @if (v().way() !== 'read') {
          <v-source [name]="v().name" [text]="m().text()" [markdown]="true" [writes]="writes()" [wraps]="true" [changed]="m().changed()" (edited)="typed($event)" (undo)="undo($event)" (place)="line.set($event[0])" />
        }
        @if (v().way() !== 'source') {
          <div class="doc text">
            <v-blocks [of]="m().tree()?.blocks ?? []" [ticks]="writes()" (went)="go($event)" (tick)="tick($event)" />
            @if (m().tree()?.notes?.length) {
              <hr />
              <v-blocks [of]="m().tree()!.notes" (went)="go($event)" />
            }
          </div>
        }
      </div>
      <div class="foot">
        <span class="said">{{ writes() ? v().keeper.saves : (v().keeper.why() ?? 'Nothing is loaded from the internet, nothing in the text is run') }}</span>
        @if (writes()) {
          <button type="button" class="btn" [disabled]="!v().notes.state()?.changed" (click)="away()">Throw my changes away</button>
          <button type="button" class="btn main" [disabled]="!v().notes.state()?.changed" (click)="v().save(v().notes)">Save</button>
        } @else {
          <button type="button" class="btn" (click)="copy()">Copy ..</button>
          <button type="button" class="btn main" [disabled]="v().keeper.why() !== null" (click)="write()">Write</button>
        }
      </div>
    }
  `,
})
export class Md {
  private readonly link = inject(Link);
  private readonly shell = inject(Shell);
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => MdModel.of(this.v()));
  protected readonly writes = computed(() => this.v().change());
  protected readonly problem = signal('');
  private readonly filled = signal(false);
  protected readonly formula = signal<{ readonly tex: string; readonly where: string; readonly at: number; readonly n: number } | null>(null);
  protected readonly line = signal(1);
  protected readonly tools = TOOLS;
  protected readonly src = viewChild(Source);
  private queue: Promise<unknown> = Promise.resolve();
  private readonly draw = later(150, () => void this.redraw());

  constructor() {
    effect(() => {
      const v = this.v();
      const s = v.notes.state();
      const n = this.m().changed().size;
      if (s) v.tell(s.changed ? `${plural(n || 1, 'line')} changed, not saved` : `${v.name}: ${plural(s.lines, 'line')}, ${v.change() ? 'being written' : 'only looked at'}`);
    });
    effect(() => {
      const v = this.v();
      untracked(() => void this.load(v));
    });
    effect(() => {
      const v = this.v();
      if (this.filled() && v.way() !== 'read' && v.open()) untracked(() => v.change() || void v.writable(v.notes, 'markdown'));
      else if (v.keeper.why() !== null && v.change() && !v.unsaved()) untracked(() => v.change.set(false));
    });
  }
  private async load(v: Viewed): Promise<void> {
    try {
      await v.session('markdown');
      const t = await v.notes.ask<{ text: string }>({ do: 'text' });
      this.m().first = t.text;
      this.m().text.set(t.text);
      this.m().changed.set(new Set());
      this.filled.set(true);
      await this.redraw();
    } catch (e) {
      this.problem.set(messageOf(e));
    }
  }
  private async redraw(): Promise<void> {
    const t = await this.shell.try(() => this.v().notes.ask<Tree>({ do: 'tree' }));
    if (t) this.m().tree.set(t);
  }
  protected typed(c: { readonly at: number; readonly n: number; readonly text: string; readonly now: string }): void {
    const m = this.m();
    m.text.set(c.now);
    m.changed.set(newLines(m.first, c.now));
    this.queue = this.queue.then(() => this.shell.try(() => this.v().notes.do({ do: 'change', changes: [{ at: c.at, n: c.n, text: c.text }], typed: c.text.length === 1 })));
    this.draw();
  }
  protected undo(back: boolean): void {
    this.queue = this.queue.then(async () => {
      const at = await this.shell.try(() => this.v().notes.do<Partial<NoteState> & { at?: number; n?: number }>({ do: back ? 'undo' : 'redo' }));
      if (!at) return;
      const t = await this.v().notes.ask<{ text: string }>({ do: 'text' });
      this.m().text.set(t.text);
      this.m().changed.set(newLines(this.m().first, t.text));
      if (at.at !== undefined) this.src()?.select(at.at, at.n ?? 0);
      this.draw();
    });
  }
  protected key(e: KeyboardEvent): void {
    if (this.filled() && !this.writes() && types(e)) this.v().onlyLooks(this.v().notes, 'markdown');
  }
  protected async tick(line: number): Promise<void> {
    await this.shell.try(() => this.v().notes.do({ do: 'tick', line }));
    const t = await this.v().notes.ask<{ text: string }>({ do: 'text' });
    this.m().text.set(t.text);
    this.m().changed.set(newLines(this.m().first, t.text));
    await this.redraw();
  }
  protected async write(): Promise<void> {
    if (!(await this.v().write(this.v().notes, 'markdown'))) return;
    if (this.v().way() === 'read') this.v().way.set('both');
  }
  protected async away(): Promise<void> {
    await this.shell.try(() => this.v().throwAway(this.v().notes, 'markdown'));
    this.v().change.set(false);
    await this.load(this.v());
    if (this.v().way() !== 'read' && this.v().open()) await this.v().writable(this.v().notes, 'markdown');
  }
  protected copy(): void {
    const v = this.v();
    this.shell.menu({ clientX: innerWidth - 560, clientY: innerHeight - 190 }, [
      { label: 'Copy the text', icon: 'text', run: () => copyText(this.m().text()).then(() => this.shell.say('Copied')) },
      { label: 'Copy as a page (HTML)', icon: 'copy', run: () => this.shell.try(async () => copyText((await v.notes.ask<{ html: string }>({ do: 'html', title: v.name })).html)) },
      { label: 'Take the file out ..', icon: 'unpack', line: true, run: v.keeper.takeOut ? () => v.keeper.takeOut!(v) : null },
    ]);
  }
  protected go(w: Went): void {
    if (w.to === 'place') document.getElementById(`n-${decodeURIComponent(w.url.slice(1))}`)?.scrollIntoView({ behavior: 'smooth' });
    else void copyText(w.url).then(() => this.shell.say(w.to === 'file' ? `${w.url} lies beside this text. Its name is copied` : 'Nothing is opened from here. The address is copied'));
  }
  protected formulaHere(): void {
    const f = this.m().facts().formulas.find((x) => x.from <= this.line() && this.line() <= x.to);
    const lines = this.m().text().split('\n');
    const start = (line: number): number => lines.slice(0, line - 1).reduce((n, l) => n + l.length + 1, 0);
    if (f) {
      const from = start(f.from);
      const at = this.m().text().indexOf(f.tex, from);
      this.formula.set({ tex: f.tex, where: `${f.to > f.from ? `lines ${f.from} to ${f.to}` : `line ${f.from}`} of ${this.v().name}`, at: at < 0 ? from : at, n: at < 0 ? 0 : f.tex.length });
    } else {
      const at = start(this.line()) + (lines[this.line() - 1]?.length ?? 0);
      this.formula.set({ tex: '', where: `behind line ${this.line()} of ${this.v().name}`, at, n: 0 });
    }
  }
  protected put(tex: string): void {
    const f = this.formula()!;
    this.formula.set(null);
    const text = f.n ? tex : `\n\n$$\n${tex}\n$$\n`;
    const t = this.m().text();
    this.typed({ at: f.at, n: f.n, text, now: t.slice(0, f.at) + text + t.slice(f.at + f.n) });
  }
}

@Component({
  selector: 'v-md-side',
  imports: [Kv],
  template: `
    <section class="part">
      <h3>Headings</h3>
      <div class="outline">
        @for (h of m().facts().heads; track $index) {
          <button type="button" [style.padding-left.px]="8 + 14 * (h.level - 1)" [class.half]="h.level === 1" (click)="show(h.id)">{{ h.text }}</button>
        } @empty {
          <span class="small">None in this text.</span>
        }
      </div>
    </section>
    <section class="part">
      <h3>Links</h3>
      @for (l of m().facts().links; track l.url) {
        <div class="cut blu half" [title]="l.url">{{ l.url }}</div>
        <div class="small">{{ l.to === 'file' ? 'a file beside this text' : l.to === 'place' ? 'a place in this text' : l.to ? 'outside, only its address is copied' : 'leads nowhere from here' }}</div>
      } @empty {
        <span class="small">None in this text.</span>
      }
    </section>
    <section class="part">
      <h3>Facts</h3>
      <v-kv [of]="facts()" />
    </section>
    <section class="part">
      <h3>Not shown by itself</h3>
      <p class="small">Pictures from the internet: only their address is shown. HTML in the text stays text.</p>
    </section>
  `,
})
export class MdSide {
  readonly v = input.required<Viewed>();
  protected readonly m = computed(() => MdModel.of(this.v()));
  protected readonly facts = computed(() => {
    const s = this.v().notes.state();
    const f = this.m().facts();
    if (!s) return [];
    return [['Size', size(s.bytes)], ['Letters', s.as.toUpperCase()], ['Line ends', s.ends.toUpperCase()], ...(f.tasks ? [['Tasks', `${f.done} of ${f.tasks} done`] as const] : []), ['Formulas', String(f.formulas.length)]] as const;
  });
  protected show(id: string): void {
    document.getElementById(id)?.scrollIntoView({ behavior: 'smooth' });
  }
}
