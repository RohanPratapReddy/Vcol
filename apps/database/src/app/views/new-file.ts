import { Component, computed, inject, signal } from '@angular/core';
import { Imports } from '../state/imports';
import { Places, nameProblem } from '../state/places';
import { FAR } from '../state/servers';
import { Workspace } from '../state/workspace';
import { CODE, Connection, VcolError, messageOf } from '../wire/connection';

@Component({
  selector: 'v-new-file',
  host: { class: 'form-page' },
  template: `
    <h1>New file</h1>
    <p class="mid">Tables and rows go into the .vcol file, programs and commands into the .qvcol file beside it.</p>
    <form class="form-column" (submit)="$event.preventDefault(); create()">
      <label>Name<input #name class="field" type="text" spellcheck="false" autocomplete="off" [value]="text()" (input)="text.set(name.value)" /></label>
      <small>{{ makes() }}</small>
      <div class="file-field">
        <span>Folder</span>
        <span class="file-row">
          <span class="field file-name" [title]="places.nameOf(place())">{{ places.nameOf(place()) }}</span>
          <button type="button" class="button" aria-label="Choose a folder" [disabled]="!link.ready()" (click)="places.choose(place(), place.set.bind(place), true)">Choose</button>
        </span>
      </div>
      <small>A file that is already there is never replaced.</small>
      <label>First database<input #db class="field" type="text" spellcheck="false" autocomplete="off" [value]="database()" (input)="database.set(db.value)" /></label>
      <small>One file can hold several databases.</small>
      @if (guards()) {
        <fieldset>
          <legend>Protection</legend>
          <label class="radio"><input type="checkbox" [checked]="protect()" (change)="protect.set(!protect())" /><span>Encrypt it for this app<small>Only this app opens it from then on, for its users: no other program and no other command does.</small></span></label>
        </fieldset>
      }
      <fieldset>
        <legend>Start with</legend>
        <label class="radio"><input type="radio" name="start" [checked]="work.startWith() === 'nothing'" (change)="work.startWith.set('nothing')" /><span>An empty database<small>You add the tables yourself.</small></span></label>
        <label class="radio"><input type="radio" name="start" [checked]="work.startWith() === 'data'" (change)="work.startWith.set('data')" /><span>Data from a file<small>CSV, JSON lines, Excel, or a dump of another database. You choose it next.</small></span></label>
      </fieldset>
      @if (problem(); as p) {
        <p class="bad-text" role="alert">{{ p }}</p>
      }
      <div class="form-foot end">
        <button type="button" class="button" (click)="work.home()">Cancel</button>
        <button type="submit" class="button main" [disabled]="!stem() || !!wrong() || !database().trim() || busy() || !link.ready()">Create</button>
      </div>
    </form>
  `,
})
export class NewFile {
  protected readonly work = inject(Workspace);
  protected readonly link = inject(Connection);
  protected readonly places = inject(Places);
  private readonly imports = inject(Imports);
  protected readonly text = signal('');
  protected readonly database = signal('main');
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);
  protected readonly place = signal('0:');
  protected readonly protect = signal(false);
  /** With the users of the service; not on a server. */
  protected readonly guards = computed(() => this.link.signIn() && Places.target(this.place(), '').folder < FAR);

  protected readonly stem = computed(() => this.text().trim().replace(/\.vcol$/i, ''));
  protected readonly wrong = computed(() => nameProblem(this.stem()));
  protected readonly makes = computed(
    () => this.wrong() ?? (this.stem() ? `Makes ${this.stem()}.vcol. ${this.stem()}.qvcol follows with the first program or command.` : 'The ending .vcol comes by itself.'),
  );

  protected async create(): Promise<void> {
    if (this.busy() || !this.stem() || this.wrong()) return;
    const to = Places.target(this.place(), `${this.stem()}.vcol`);
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.work.files.create(to.folder, to.path, this.database().trim(), this.protect() && this.guards());
      this.work.now.set(null);
      if (this.work.area() !== 'new-file') return;
      if (this.work.startWith() === 'data') this.imports.open();
      else this.work.area.set('new-table');
      this.work.startWith.set('nothing');
    } catch (e) {
      this.problem.set(e instanceof VcolError && e.code === CODE.EXISTS ? `${this.stem()}.vcol is there already. Choose another name.` : messageOf(e));
    } finally {
      this.busy.set(false);
    }
  }
}
