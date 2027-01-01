import { Component, booleanAttribute, computed, inject, input, output, resource, signal } from '@angular/core';
import { Shell } from '../frame/shell';
import { askText } from '../ui/ask';
import { Win } from '../ui/win';
import { Note, NoteText, Notes, textOf, textWith, wordsOf } from './notes';

/** Title, text and keywords of one thing. What somebody else wrote meanwhile is shown before it is written over. */
@Component({
  selector: 'v-note-window',
  imports: [Win],
  template: `
    <v-win [title]="'Description of ' + called()" [width]="560" (closed)="shell.shut()">
      @if (taken()) {
        <div class="note"><b>Somebody changed it meanwhile.</b><span class="lines">{{ theirs() }}</span></div>
      }
      @if (title()) {
        <label><b>Title</b><input #t class="field" [style]="'width: 100%; margin: 6px 0 16px'" autofocus maxlength="300" [value]="name()" (input)="name.set(t.value)" (keydown.enter)="go()" /></label>
      }
      <label><b>About it</b><textarea #a class="field lines" [style]="'width: 100%; height: 120px; margin: 6px 0 16px; padding: 8px 10px; resize: vertical'" [attr.autofocus]="title() ? null : ''" maxlength="100000" [value]="about()" (input)="about.set(a.value)"></textarea></label>
      @if (words()) {
        <label><b>Keywords</b><input #k class="field" [style]="'width: 100%; margin: 6px 0 4px'" placeholder="contract, flat" [value]="tags()" (input)="tags.set(k.value)" (keydown.enter)="go()" /></label>
        <p class="small">Words with commas between them.@if (known().length) { In use: }
          @for (w of known(); track w) {
            <button type="button" class="link small" (click)="add(w)">{{ w }}</button>&ngsp;
          }
        </p>
      }
      @if (first()) {
        <label><b>Shown first</b><input #f class="field" [style]="'width: 100%; margin: 6px 0 4px'" placeholder="the list of files" [value]="shows()" (input)="shows.set(f.value)" (keydown.enter)="go()" /></label>
        <p class="small">A file in it, such as notes/read-me.md. It opens together with {{ called() }}.</p>
      }
      @if (wrong()) {
        <p class="amb gap" role="alert">{{ wrong() }}</p>
      }
      <ng-container foot>
        <button type="button" class="btn" (click)="shell.shut()">Cancel</button>
        <button type="button" class="btn main" [disabled]="busy()" (click)="go()">{{ taken() ? 'Save mine' : 'Save' }}</button>
      </ng-container>
    </v-win>
  `,
})
export class NoteWindow {
  protected readonly shell = inject(Shell);
  readonly notes = input.required<Notes>();
  readonly kind = input.required<string>();
  readonly key = input.required<string>();
  readonly called = input.required<string>();
  readonly title = input(true);
  readonly words = input(true);
  readonly first = input(false);
  /** Members that the page adds by itself, such as the last known path. */
  readonly more = input<NoteText>({});
  /** As it was when the window opened, or when somebody else's change was shown. */
  readonly seen = input<Note>();
  private readonly later = signal<{ readonly note: Note | undefined } | null>(null);
  protected readonly taken = computed(() => !!this.later());
  protected readonly theirs = computed(() => {
    const n = this.later()?.note;
    return n ? [textOf(n, 'title'), textOf(n, 'about'), wordsOf(n).join(', ')].filter(Boolean).join('\n') : 'They took it away.';
  });
  private readonly typed = { name: signal<string | null>(null), about: signal<string | null>(null), tags: signal<string | null>(null), shows: signal<string | null>(null) };
  private field(k: keyof NoteWindow['typed'], was: () => string) {
    const s = this.typed[k];
    return Object.assign(computed(() => s() ?? was()), { set: (v: string) => s.set(v) });
  }
  protected readonly name = this.field('name', () => textOf(this.seen(), 'title'));
  protected readonly about = this.field('about', () => textOf(this.seen(), 'about'));
  protected readonly tags = this.field('tags', () => wordsOf(this.seen()).join(', '));
  protected readonly shows = this.field('shows', () => textOf(this.seen(), 'first'));
  protected readonly busy = signal(false);
  protected readonly wrong = signal('');
  private readonly list = computed(() => [...new Set(this.tags().split(',').map((w) => w.trim().replace(/\s+/g, ' ')).filter(Boolean))]);
  protected readonly known = computed(() => this.notes().words().filter((w) => !this.list().includes(w)).slice(0, 12));

  protected add(w: string): void {
    this.tags.set([...this.list(), w].join(', '));
  }
  protected async go(): Promise<void> {
    if (this.busy()) return;
    this.busy.set(true);
    this.wrong.set('');
    const was = this.later() ? this.later()!.note : this.seen();
    const said = { ...(this.title() ? { title: this.name().trim() } : {}), about: this.about().trim(), ...(this.words() ? { tags: this.list() } : {}), ...(this.first() ? { first: this.shows().trim() } : {}) };
    const own = textWith(was?.text, said);
    const only = own && Object.keys(own).every((k) => k in this.more());
    try {
      if (await this.notes().save(this.kind(), this.key(), own && !only ? { ...own, ...this.more() } : null, was)) this.shell.shut(true);
      else this.later.set({ note: this.notes().find(this.kind(), this.key()) });
    } catch (e) {
      this.wrong.set(e instanceof Error ? e.message : String(e));
    } finally {
      this.busy.set(false);
    }
  }
}

/** The description of one thing, in the right pane. */
@Component({
  selector: 'v-note-part',
  template: `
    @if (notes(); as all) {
      @if (all.ready()) {
        <section class="part">
          <h3>Description</h3>
          @if (note(); as n) {
            @if (text(n, 'title')) {
              <p class="strong lines">{{ text(n, 'title') }}</p>
            }
            @if (text(n, 'about')) {
              <p class="lines" [style]="'max-height: 220px; overflow: auto'">{{ text(n, 'about') }}</p>
            }
            @if (tags(n).length) {
              <p [style]="'display: flex; flex-wrap: wrap; gap: 6px; margin: 8px 0'" aria-label="Keywords">
                @for (w of tags(n); track w) {
                  <button type="button" class="chip cut" [style]="'margin: 0; max-width: 100%'" [title]="'Find all with ' + w" (click)="word.emit(w)">{{ w }}</button>
                }
              </p>
            }
            @if (text(n, 'first') && first()) {
              <p class="small cut">Shown first: {{ text(n, 'first') }}</p>
            }
          }
          @if (may()) {
            <button type="button" class="link" (click)="edit()">{{ note() ? 'Change the description ..' : 'Add a description ..' }}</button>
          } @else if (!note()) {
            <p class="small">{{ why() || 'There is none.' }}</p>
          }
        </section>
      }
    }
  `,
})
export class NotePart {
  private readonly shell = inject(Shell);
  readonly notes = input.required<Notes | null>();
  readonly kind = input.required<string>();
  readonly key = input.required<string>();
  readonly called = input.required<string>();
  readonly may = input(false, { transform: booleanAttribute });
  readonly why = input('');
  readonly title = input(true);
  readonly words = input(true);
  readonly first = input(false);
  readonly more = input<NoteText>({});
  readonly word = output<string>();
  protected readonly note = computed(() => this.notes()?.find(this.kind(), this.key()));
  protected readonly text = textOf;
  protected readonly tags = wordsOf;
  protected edit(): void {
    void this.shell.window(NoteWindow, { notes: this.notes(), kind: this.kind(), key: this.key(), called: this.called(), title: this.title(), words: this.words(), first: this.first(), more: this.more(), seen: this.note() });
  }
}

/** Descriptions of things that are not there any more. They are never deleted by themselves. */
@Component({
  selector: 'v-note-lost',
  host: { '[style.display]': "'block'" },
  template: `
    @if (lost.hasValue() && lost.value().length) {
      <h2 [style]="'margin: 28px 0 10px'">{{ lost.value().length === 1 ? 'One description belongs' : lost.value().length + ' descriptions belong' }} to nothing</h2>
      <p class="small">What they are about got another name outside of this page, or is gone.</p>
      <div class="rows gap">
        @for (n of lost.value().slice(0, 100); track n.number) {
          <div class="row" [style]="'cursor: default'">
            <span class="key cut" [title]="was(n)">{{ was(n) }}</span><span class="val cut">{{ text(n, 'title') || text(n, 'about') || tags(n).join(', ') }}</span>
            @if (give()) {
              <button type="button" class="link" [disabled]="!may()" (click)="to(n)">Give it to ..</button>
            }
            <button type="button" class="link amb" [disabled]="!may()" (click)="drop(n)">Delete</button>
          </div>
        }
      </div>
    }
  `,
})
export class NoteLost {
  private readonly shell = inject(Shell);
  readonly notes = input.required<Notes | null>();
  readonly may = input(false, { transform: booleanAttribute });
  /** From what a person typed to the name of an object and what is added to its text; null: there is nothing like that. */
  readonly give = input<((typed: string) => Promise<{ readonly name: string; readonly more: NoteText } | null>) | null>(null);
  /** Said to be missing, but there. */
  readonly there = input<(n: Note) => boolean>(() => false);
  protected readonly text = textOf;
  protected readonly tags = wordsOf;
  protected readonly was = (n: Note): string => textOf(n, 'path') || (n.kind === 'version' ? `version ${n.name}` : n.kind === 'branch' ? `trial copy ${n.name}` : n.name);
  protected readonly lost = resource({
    params: () => (this.notes()?.all().length ? { n: this.notes()!, all: this.notes()!.all() } : undefined),
    loader: async ({ params: p }) => (await p.n.missing()).filter((n) => !this.there()(n)),
  });
  protected drop(n: Note): void {
    void this.notes()!.drop(n);
  }
  protected async to(n: Note): Promise<void> {
    const typed = await askText(this.shell, { title: `Whom does "${textOf(n, 'title') || this.was(n)}" belong to?`, word: 'Folder and name', value: this.was(n), button: 'Give it' });
    if (!typed) return;
    const to = await this.shell.try(() => this.give()!(typed));
    if (to === undefined) return;
    if (!to) return this.shell.say(`There is no ${typed}`);
    if (this.notes()!.find(n.kind, to.name)) return this.shell.say(`${typed} has a description already`);
    await this.notes()!.told(() => this.notes()!.save(n.kind, n.name, { ...n.text, ...to.more }, n, to.name), `It belongs to ${typed} now`);
  }
}
