import { Component, ElementRef, afterRenderEffect, computed, effect, inject, signal, untracked } from '@angular/core';
import { ChangedProgram, DiffLine, KINDS, ProgramInfo, diff, headWords } from '../data/code';
import { plural } from '../data/format';
import { qvcol } from '../state/code';
import type { OpenFile, Programs } from '../state/files';
import { Workspace } from '../state/workspace';
import { Connection, VcolError, messageOf } from '../wire/connection';
import { DO } from '../wire/messages';
import { DiffText } from './diff-text';
import { Icon } from '../ui/icon';

interface Changes {
  readonly known: boolean;
  readonly approved: boolean;
  readonly revision: number;
  readonly objects: readonly ChangedProgram[];
}

interface Shown {
  readonly id: string;
  readonly program: ProgramInfo;
  readonly state: 'new' | 'changed' | 'gone' | 'same';
  readonly words: string;
  readonly note: string;
  readonly lines: readonly DiffLine[];
}

const idOf = (p: ProgramInfo): string => `${p.kind} ${p.database} ${p.name}`;
const GROUPS = { changed: 'Changed', new: 'New', gone: 'Gone', same: 'No change' } as const;

/** All texts of the programs, before the first of them may run on this computer. What is approved is exactly the state that is shown. */
@Component({
  selector: 'v-approval',
  imports: [DiffText, Icon],
  host: { class: 'approval' },
  template: `
    <div class="approval-bar">
      <h1>Approval</h1>
      <p>{{ sentence() }}</p>
      @if (known()) {
        <div class="toggles" role="group" aria-label="What is shown">
          <button type="button" [attr.aria-pressed]="!every()" (click)="every.set(false)">Changed</button>
          <button type="button" [attr.aria-pressed]="every()" (click)="every.set(true)">All</button>
        </div>
      } @else if (all().length) {
        <span class="mid">{{ viewedCount() }} of {{ all().length }} viewed</span>
      }
      <button type="button" class="button" (click)="work.home()">{{ approved() ? 'Close' : 'Not now' }}</button>
      @if (!approved() && !fixed()) {
        <button type="button" class="button main" [disabled]="!state() || busy() || !link.ready()" (click)="approve()">{{ known() ? 'Approve this state' : 'Approve all ' + all().length }}</button>
      }
    </div>
    @if (problem(); as p) {
      <div class="notice" role="alert"><p>{{ p }}</p><button type="button" class="button" (click)="load()">Read again</button></div>
    }
    <div class="approval-middle">
      <nav class="approval-list" aria-label="Programs">
        @for (g of groups(); track g.name) {
          <h2>{{ g.name }}<span>{{ g.items.length }}</span></h2>
          @for (s of g.items; track s.id) {
            <button type="button" (click)="go(s)"><span class="sql-program">{{ s.program.name }}</span><span class="side-note">{{ s.program.kind }}</span>
              @if (viewed().has(s.id)) {
                <span title="viewed"><v-icon name="check" /><span class="unseen">viewed</span></span>
              }
            </button>
          }
        }
      </nav>
      <div class="approval-texts" tabindex="0" aria-label="Texts of the programs">
        @for (s of shown(); track s.id) {
          <section [attr.data-id]="s.id">
            <h2><span class="sql-program">{{ s.program.name }}</span><span>{{ s.words }}</span><span class="approval-note">{{ s.note }}</span></h2>
            <v-diff [lines]="s.lines" />
          </section>
        } @empty {
          <div class="message"><h2>{{ state() ? 'Nothing to show' : 'Reading the programs' }}</h2>
            @if (state()) {
              <p>{{ all().length ? 'Nothing is different from what you approved.' : 'There are no programs beside this file.' }}</p>
            }
          </div>
        }
      </div>
    </div>
  `,
})
export class ApprovalPage {
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  private readonly host = inject<ElementRef<HTMLElement>>(ElementRef).nativeElement;
  private readonly file = computed(() => this.work.files.active());
  /** The list with its hash, and what is different; both of the same moment. */
  protected readonly state = signal<{ readonly file: OpenFile; readonly list: Programs; readonly changes: Changes } | null>(null);
  protected readonly every = signal(false);
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);
  protected readonly viewed = signal<ReadonlySet<string>>(new Set());
  protected readonly approved = computed(() => this.state()?.changes.approved ?? false);
  protected readonly known = computed(() => this.state()?.changes.known ?? false);

  protected readonly all = computed<readonly Shown[]>(() => {
    const s = this.state();
    if (!s) return [];
    const changes = new Map(s.changes.objects.map((c) => [idOf(c), c] as const));
    const out: Shown[] = [];
    const add = (p: ProgramInfo, c: ChangedProgram | undefined): void => {
      const state = c?.state ?? 'same';
      const now = state === 'gone' ? '' : (p.text ?? '');
      const lines = diff(state === 'new' ? '' : state === 'gone' ? (c?.was ?? c?.text ?? '') : (c?.was ?? now), now);
      const more = lines.filter((l) => l.sign === '+').length;
      const less = lines.filter((l) => l.sign === '-').length;
      const both = Math.min(more, less);
      const parts = [
        ...(both ? [`${plural(both, 'line')} changed`] : []),
        ...(more > both ? [`${more - both} new`] : []),
        ...(less > both ? [`${less - both} gone`] : []),
        ...(c && state === 'changed' && !!c.was_off !== p.off ? [p.off ? 'switched off' : 'switched on'] : []),
      ];
      // the first time nothing is compared, so plain text is easier to read than a green page
      const first = !s.changes.known;
      out.push({
        id: idOf(p), program: p, state, words: headWords(p),
        note: state === 'changed' ? parts.join(', ') : state === 'same' ? '' : first ? '' : state,
        lines: first ? lines.map((l) => ({ ...l, sign: ' ' as const, was: null })) : lines,
      });
    };
    for (const kind of KINDS) for (const p of s.list.objects) if (p.kind === kind) add(p, changes.get(idOf(p)));
    for (const c of s.changes.objects) if (c.state === 'gone') add(c, c);
    return out;
  });

  protected readonly shown = computed(() => (this.known() && !this.every() ? this.all().filter((s) => s.state !== 'same') : this.all()));
  protected readonly viewedCount = computed(() => this.all().filter((s) => this.viewed().has(s.id)).length);

  protected readonly groups = computed(() =>
    this.known()
      ? (['changed', 'new', 'gone', 'same'] as const).map((k) => ({ name: GROUPS[k], items: this.all().filter((s) => s.state === k) })).filter((g) => g.items.length)
      : KINDS.map((k) => ({ name: `${k[0]!.toUpperCase()}${k.slice(1)}s`, items: this.all().filter((s) => s.program.kind === k) })).filter((g) => g.items.length),
  );

  /** Why this person cannot approve them. */
  protected readonly fixed = computed(() => {
    const f = this.state()?.file;
    return f ? this.work.files.fixed(f) : null;
  });

  protected readonly sentence = computed(() => {
    const s = this.state();
    if (!s) return '';
    const fixed = this.fixed();
    if (fixed) return fixed;
    const where = s.file.far ? `on ${s.file.folderName}, for everybody who uses it` : 'on this computer';
    const n = (k: Shown['state']): number => this.all().filter((x) => x.state === k).length;
    if (s.changes.approved) return `The programs of ${qvcol(s.file)} are approved ${where}.`;
    if (!s.changes.known) return `${qvcol(s.file)} was made elsewhere. Read what its programs do. Until you approve, none runs, and tables with triggers cannot be changed.${s.file.far ? ` You approve them ${where}.` : ''}`;
    const words = [[n('changed'), 'changed'], [n('new'), 'new'], [n('gone'), 'gone']].filter(([k]) => k).map(([k, w]) => `${k} ${w}`).join(', ');
    return `${words || 'Something else than a program changed'} since ${s.file.far ? 'they were' : 'you'} last approved. Until then none runs, and tables with triggers cannot be changed.`;
  });

  constructor() {
    effect(() => {
      const f = this.file();
      // read again when the programs are at another state
      f?.programs();
      f?.no();
      untracked(() => void this.load());
    });
    const seen = new IntersectionObserver((all) => {
      const now = all.filter((e) => e.isIntersecting).map((e) => (e.target as HTMLElement).dataset['id']!);
      if (now.length) this.viewed.update((v) => new Set([...v, ...now]));
    });
    afterRenderEffect((over) => {
      this.shown();
      for (const s of this.host.querySelectorAll('section')) seen.observe(s);
      over(() => seen.disconnect());
    });
  }

  private round = 0;

  protected async load(): Promise<void> {
    const f = this.file();
    const round = ++this.round;
    if (this.state()?.file !== f) {
      this.state.set(null);
      this.viewed.set(new Set());
    }
    this.problem.set(null);
    if (!f?.no()) return;
    try {
      for (let k = 0; k < 5; k++) {
        const [list, changes] = await Promise.all([this.link.do<Programs>(f.no(), DO.CODE_LIST, 'texts'), this.link.do<Changes>(f.no(), DO.CODE_CHANGES)]);
        if (round !== this.round || !list || !changes) return;
        // the hash belongs to the list, the differences come with another answer: both must tell of the same texts
        const texts = new Map(list.objects.map((o) => [idOf(o), o] as const));
        const same = list.revision === changes.revision && list.approved === changes.approved && changes.objects.every((c) => (c.state === 'gone' ? !texts.has(idOf(c)) : texts.get(idOf(c))?.text === c.text));
        if (!same) continue;
        const was = this.state();
        if (was && was.list.hash !== list.hash) this.viewed.set(new Set());
        this.state.set({ file: f, list, changes });
        return;
      }
      this.problem.set('The programs are changing all the time. Nothing can be approved until they stay as they are for a moment.');
    } catch (e) {
      if (round === this.round && !(e instanceof VcolError && e.quiet)) this.problem.set(messageOf(e));
    }
  }

  protected async approve(): Promise<void> {
    const s = this.state();
    if (!s || this.busy()) return;
    this.busy.set(true);
    try {
      await this.work.files.alter(s.file, '', DO.CODE_APPROVE, s.list.hash);
      await this.work.files.refresh(s.file, null);
      this.work.home();
    } catch (e) {
      await this.load();
      this.problem.set(`Nothing was approved. ${messageOf(e)}`);
    } finally {
      this.busy.set(false);
    }
  }

  protected go(s: Shown): void {
    if (s.state === 'same' && this.known()) this.every.set(true);
    setTimeout(() => [...this.host.querySelectorAll<HTMLElement>('section')].find((x) => x.dataset['id'] === s.id)?.scrollIntoView({ block: 'start' }));
  }
}
