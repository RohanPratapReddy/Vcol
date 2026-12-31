import { Component, computed, effect, inject, input, resource, signal } from '@angular/core';
import { copyText, count, plural, size } from '../data';
import { LendSide } from '../frame/lend';
import { Shell } from '../frame/shell';
import { Page, Use } from '../frame/use';
import { chooseFile } from '../ui/files';
import { Icon } from '../ui/icon';
import type { IconName } from '../ui/icons';
import { Pick, Seg, Tick } from '../ui/parts';
import { Link, Place, nameOf } from '../wire/link';

/** What a file is searched as (`Search.of` in backend/utils/app/app.proto). */
export const AS = { file: 1, archive: 2, disk: 3, tables: 4 } as const;
export type As = (typeof AS)[keyof typeof AS];
/** One line or cell with a hit (backend/utils/viewers/regex/regex.h, part 2). */
export interface PatternHit {
  readonly path?: string;
  readonly database?: string;
  readonly table?: string;
  readonly column?: string;
  readonly row?: number;
  readonly version?: number | string;
  readonly line?: number;
  readonly page?: number;
  readonly text: string;
  readonly from: number;
  readonly to: number;
}
interface Skipped {
  readonly path?: string;
  readonly table?: string;
  readonly column?: string;
  readonly error: string;
}
interface Answer {
  readonly hits: readonly PatternHit[];
  readonly files?: number;
  readonly bytes?: number;
  readonly skipped?: readonly Skipped[];
  readonly next?: object | null;
}
interface Checked {
  readonly good: boolean;
  readonly at?: number;
  readonly why?: string;
}
interface Group {
  readonly name: string;
  readonly icon: IconName;
  readonly hits: readonly PatternHit[];
}
const MOST = 1000;
const SHOWN = 50;
const SIGNS = [['.', 'any one letter'], ['[0-9]', 'one digit'], ['\\w+', 'a word'], ['a|b', 'a or b'], ['(ab)?', 'ab, or nothing'], ['x{2,4}', 'x two to four times'], ['^  $', 'begin and end of a line'], ['\\.', 'the point itself']] as const;

/** Searches a file with a pattern: any file, an archive, a file system or the texts of tables, also in the versions that are kept. */
@Component({
  selector: 'v-patterns',
  imports: [Icon, LendSide, Pick, Seg, Tick],
  template: `
    <div class="body tight" [style]="'display: flex; flex-direction: column; padding: 14px 24px 0'">
      <div class="head"><h1>Search with a pattern</h1><span class="mut cut">in {{ name() }}</span></div>
      <div class="line">
        <v-seg name="What is looked for" [of]="ways" [width]="80" [(value)]="way" />
        <input #t class="field mono" [style]="'flex: 1; max-width: 460px'" autofocus autocomplete="off" spellcheck="false" [attr.aria-label]="way() === 'words' ? 'Words' : 'Pattern'" [attr.aria-invalid]="!!wrong()" aria-describedby="pattern-says" [value]="text()" (input)="text.set(t.value)" (keydown.enter)="go()" />
        <button type="button" class="btn main" [disabled]="!text() || !!wrong() || !!stop()" (click)="go()">Search</button>
        <button type="button" class="btn" (click)="other()">Another file ..</button>
      </div>
      <p id="pattern-says" class="small" role="status" [class.amb]="!!wrong()" [style]="'margin: 8px 0; min-height: 18px'">{{ wrong() || (way() === 'words' ? 'Just these letters; no sign has a special meaning' : '') }}</p>
      <div [style]="'flex: 1; overflow: auto'">
        @for (g of groups(); track g.name) {
          <div [style]="'padding-bottom: 12px; border-bottom: 1px solid var(--line); margin-bottom: 12px'">
            <div class="line"><v-icon [name]="g.icon" /><span class="strong cut" [style]="'flex: 1'">{{ g.name }}</span><span class="mut">{{ plural(g.hits.length, 'place') }}</span></div>
            @for (h of open().has(g.name) ? g.hits : g.hits.slice(0, SHOWN); track $index) {
              <button type="button" class="left-row" [title]="h.text" [disabled]="!opens()" (click)="show(h)"><span class="mono mut cut" [style]="'flex: none; width: 150px'">{{ whereOf(h) }}</span><span class="cut mut">{{ h.text.slice(0, h.from) }}<span class="hit" [style]="'color: var(--ink)'">{{ h.text.slice(h.from, h.to) }}</span>{{ h.text.slice(h.to) }}</span></button>
            }
            @if (g.hits.length > SHOWN && !open().has(g.name)) {
              <button type="button" class="link" (click)="unfold(g.name)">All {{ count(g.hits.length) }} ..</button>
            }
          </div>
        } @empty {
          <p class="mut">{{ stop() ? 'Looking ..' : over() ? 'Nothing fits.' : '' }}</p>
        }
        @if (skipped().length) {
          <details class="small"><summary>{{ plural(skipped().length, 'part') }} could not be searched</summary>
            @for (s of skipped(); track $index) {
              <p>{{ [s.path, s.table, s.column].filter(isText).join(', ') || name() }}: {{ s.error }}</p>
            }
          </details>
        }
      </div>
    </div>
    <div class="foot"><span class="said" role="status">{{ foot() }}</span>
      @if (stop()) {
        <button type="button" class="btn" (click)="stop()!.abort()">Stop</button>
      } @else {
        @if (hits().length) {
          <button type="button" class="btn" (click)="copy()">Copy the list</button>
        }
        @if (next()) {
          <button type="button" class="btn main" (click)="on()">Go on</button>
        }
      }
    </div>
    <ng-template vSide="How it looks">
      <section class="part"><h3>Search it as</h3><v-pick name="Search it as" [of]="kinds" [(value)]="kind" /></section>
      <section class="part"><h3>Capitals</h3><v-pick name="Capitals" [of]="cases" [(value)]="big" /></section>
      <section class="part">
        <v-tick [(value)]="whole">Whole words only</v-tick>
        <v-tick [(value)]="across" note="A place may go over the ends of lines">Over several lines</v-tick>
        <v-tick [(value)]="binary" note="Also files with bytes that are no letters" [off]="kind() === AS.tables">All kinds of files</v-tick>
        <v-tick [(value)]="versions" note="Newest first; what is the same in several is told once">Also in kept versions</v-tick>
      </section>
      @if (kind() === AS.archive || kind() === AS.disk) {
        <section class="part"><h3>Only these files</h3><input #n class="field" aria-label="Only these files" placeholder="all, or such as *.log" [value]="names()" (input)="names.set(n.value)" /></section>
      }
      @if (way() === 'pattern') {
        <section class="part"><h3>Signs</h3>
          @for (s of signs; track s[0]) {
            <div class="line small"><span class="mono" [style]="'width: 70px'">{{ s[0] }}</span><span>{{ s[1] }}</span></div>
          }
        </section>
      }
    </ng-template>
  `,
})
export class Patterns {
  private readonly shell = inject(Shell);
  private readonly link = inject(Link);
  readonly u = input.required<Use>();
  readonly at = input.required<Place>();
  readonly first = input.required<As>();
  protected readonly AS = AS;
  protected readonly SHOWN = SHOWN;
  protected readonly signs = SIGNS;
  protected readonly plural = plural;
  protected readonly count = count;
  protected readonly isText = (s: string | undefined): s is string => !!s;
  protected readonly ways = [['words', 'Words'], ['pattern', 'Pattern']] as const;
  protected readonly kinds = [[AS.file, 'One file, or a document'], [AS.archive, 'An archive'], [AS.disk, 'A file system'], [AS.tables, 'Tables']] as const;
  protected readonly cases = [['', 'matter when one is typed'], ['yes', 'always matter'], ['no', 'never matter']] as const;
  protected readonly way = signal<'words' | 'pattern'>('pattern');
  protected readonly text = signal('');
  protected readonly kind = signal<As>(AS.file);
  protected readonly big = signal<'' | 'yes' | 'no'>('');
  protected readonly whole = signal(false);
  protected readonly across = signal(false);
  protected readonly binary = signal(false);
  protected readonly versions = signal(false);
  protected readonly names = signal('');
  /** Another file than the one that is open. */
  private readonly else = signal<Place | null>(null);
  private readonly place = computed(() => this.else() ?? this.at());
  protected readonly name = computed(() => nameOf(this.place().path));

  protected readonly hits = signal<readonly PatternHit[]>([]);
  protected readonly skipped = signal<readonly Skipped[]>([]);
  protected readonly next = signal<object | null>(null);
  protected readonly over = signal(false);
  protected readonly stop = signal<AbortController | null>(null);
  protected readonly open = signal<ReadonlySet<string>>(new Set());
  private readonly bytes = signal(0);
  /** The question whose places are shown: it goes on with the same words, whatever is in the fields by then. */
  private asked: { readonly as: As; readonly at: Place; readonly ask: { readonly do: string } & Readonly<Record<string, unknown>> } | null = null;

  private readonly how = computed(() => ({
    pattern: this.text(),
    ...(this.way() === 'words' ? { regex: false } : {}),
    ...(this.big() ? { case: this.big() === 'yes' } : {}),
    ...(this.whole() ? { word: true } : {}),
    ...(this.across() ? { across: true } : {}),
  }));
  private readonly checked = resource({
    params: () => this.how(),
    loader: async ({ params, abortSignal }): Promise<Checked | null> => {
      if (!params.pattern) return null;
      await new Promise((ok) => setTimeout(ok, 200));
      return abortSignal.aborted ? null : this.link.search<Checked>(0, null, { do: 'check', ...params }, abortSignal);
    },
  });
  /** The service says it in English words; '': the pattern is good, or not looked at yet. */
  protected readonly wrong = computed(() => {
    const c = this.checked.hasValue() ? this.checked.value() : null;
    if (!c || c.good || !this.text()) return '';
    const letters = c.at === undefined ? 0 : new TextDecoder().decode(new TextEncoder().encode(this.text()).slice(0, c.at)).length;
    return `${c.why ?? 'This is no pattern'}${c.at === undefined ? '' : `, at letter ${letters + 1}`}`;
  });
  /** Places can be opened only in the file that is open here. */
  protected readonly opens = computed(() => !this.else());
  protected readonly groups = computed<readonly Group[]>(() => {
    const by = new Map<string, PatternHit[]>();
    for (const h of this.hits()) {
      const name = h.table !== undefined ? [h.database && h.database !== 'main' ? h.database : '', h.table || 'table'].filter(Boolean).join('.') : (h.path ?? this.name());
      const list = by.get(name);
      if (list) list.push(h);
      else by.set(name, [h]);
    }
    return [...by].map(([name, hits]) => ({ name, icon: hits[0]!.table !== undefined ? ('table' as const) : ('doc' as const), hits }));
  });
  protected readonly foot = computed(() => {
    const n = this.hits().length;
    if (!this.over() && !this.stop()) return '';
    return `${plural(n, 'place')}, ${size(this.bytes())} looked through${this.next() && !this.stop() ? '; there is more to look at' : ''}`;
  });

  constructor() {
    effect(() => this.kind.set(this.first()));
    effect(() => this.over() && this.u().status.set(`${plural(this.hits().length, 'place')} found`));
  }
  protected whereOf(h: PatternHit): string {
    const spot = h.column !== undefined ? `${h.column}, row ${count((h.row ?? 0) + 1)}` : h.page ? `page ${count(h.page)}` : h.line ? `line ${count(h.line)}` : '';
    return h.version === undefined ? spot : `${spot}, v. ${h.version}`;
  }
  protected unfold(name: string): void {
    this.open.update((s) => new Set(s).add(name));
  }
  protected async other(): Promise<void> {
    const f = await chooseFile(this.shell, { title: 'Search in which file?', button: 'Choose' });
    if (!f) return;
    this.else.set(f);
    this.kind.set(f.path.endsWith('.vcol') ? AS.tables : AS.file);
    this.clear();
  }
  private clear(): void {
    this.hits.set([]);
    this.skipped.set([]);
    this.next.set(null);
    this.over.set(false);
    this.open.set(new Set());
    this.bytes.set(0);
  }
  protected async go(): Promise<void> {
    if (!this.text() || this.wrong() || this.stop()) return;
    this.clear();
    const as = this.kind();
    const names = as === AS.archive || as === AS.disk ? this.names().split(',').map((n) => n.trim()).filter(Boolean) : [];
    this.asked = {
      as, at: this.place(),
      ask: { do: 'find', ...this.how(), ...(names.length ? { name: names } : {}), ...(this.binary() && as !== AS.tables ? { binary: true } : {}), ...(this.versions() ? { versions: true } : {}) },
    };
    await this.on();
  }
  /** Piece by piece, so that it can be stopped: one question has begun and ended before the next. */
  protected async on(): Promise<void> {
    const q = this.asked;
    if (!q || this.stop()) return;
    const stop = new AbortController();
    this.stop.set(stop);
    const until = this.hits().length + MOST;
    try {
      do {
        const r = await this.link.search<Answer>(q.as, q.at, { ...q.ask, most: until - this.hits().length, ...(this.next() ? { next: this.next() } : {}) }, stop.signal);
        this.hits.update((all) => [...all, ...r.hits]);
        this.skipped.update((all) => [...all, ...(r.skipped ?? [])]);
        this.bytes.update((n) => n + (r.bytes ?? 0));
        this.next.set(r.next ?? null);
      } while (this.next() && this.hits().length < until && !stop.signal.aborted);
      this.over.set(true);
    } catch (e) {
      if (stop.signal.aborted) this.over.set(true);
      else this.shell.fail(e);
    } finally {
      this.stop.set(null);
    }
  }
  protected show(h: PatternHit): void {
    void this.shell.try(async () => this.u().showHit(h));
  }
  protected copy(): void {
    void copyText(this.groups().flatMap((g) => g.hits.map((h) => [g.name, this.whereOf(h), h.text].filter(Boolean).join(': '))).join('\n')).then(() => this.shell.say('Copied'));
  }
}

/** The page for the file that a use has open. */
export function patterns(shell: Shell, u: Use, at: Place): void {
  shell.open(new Page(u, `patterns:${at.folder}:${at.path}`, 'Search with a pattern', Patterns, { u, at, first: u.searchedAs() ?? AS.file }));
}
