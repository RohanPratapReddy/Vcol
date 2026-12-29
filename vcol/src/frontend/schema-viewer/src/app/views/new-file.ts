import { Component, computed, effect, inject, signal, untracked } from '@angular/core';
import { Workspace } from '../state/workspace';
import { LATER } from '../ui/menu';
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
      <label>
        Folder
        <select #folder class="field" (change)="place.set(folder.value)">
          @for (p of places(); track p.key) {
            <option [value]="p.key" [selected]="p.key === place()">{{ p.name }}</option>
          }
        </select>
      </label>
      <small>A file that is already there is never replaced.</small>
      <label>First database<input #db class="field" type="text" spellcheck="false" autocomplete="off" [value]="database()" (input)="database.set(db.value)" /></label>
      <small>One file can hold several databases.</small>
      <fieldset>
        <legend>Start with</legend>
        <label class="radio"><input type="radio" name="start" checked /><span>An empty database<small>You add the tables yourself.</small></span></label>
        <label class="radio" [title]="later"><input type="radio" name="start" disabled /><span class="mid">Data from a file<small>{{ later }}</small></span></label>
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
  protected readonly later = LATER;
  protected readonly text = signal('');
  protected readonly database = signal('main');
  protected readonly problem = signal<string | null>(null);
  protected readonly busy = signal(false);
  protected readonly place = signal('0:');
  private readonly inside = signal<readonly { key: string; name: string }[]>([]);
  protected readonly places = computed(() => [...this.link.folders().map((name, k) => ({ key: `${k}:`, name })), ...this.inside()].sort((a, b) => a.name.localeCompare(b.name)));

  protected readonly stem = computed(() => this.text().trim().replace(/\.vcol$/i, ''));
  protected readonly wrong = computed(() => {
    const s = this.stem();
    return /[/\\:*?"<>|]/.test(s) || [...s].some((c) => c < ' ') ? 'A name has none of / \\ : * ? " < > |' : s.startsWith('.') ? 'A name does not begin with a dot.' : null;
  });
  protected readonly makes = computed(
    () => this.wrong() ?? (this.stem() ? `Makes ${this.stem()}.vcol. ${this.stem()}.qvcol follows with the first program or command.` : 'The ending .vcol comes by itself.'),
  );

  constructor() {
    effect(() => {
      if (this.link.ready()) untracked(() => void this.look());
    });
  }

  /** The folders one step below the named ones; deeper ones are reached by opening a file there first. */
  private async look(): Promise<void> {
    const found = await Promise.all(
      this.link.folders().map(async (name, k) => {
        const below = await this.link.list(k, '').catch(() => []);
        return below.filter((e) => e.folder).map((e) => ({ key: `${k}:${e.path}`, name: `${name}/${e.path}` }));
      }),
    );
    this.inside.set(found.flat());
  }

  protected async create(): Promise<void> {
    if (this.busy() || !this.stem() || this.wrong()) return;
    const at = this.place().indexOf(':');
    const below = this.place().slice(at + 1);
    this.busy.set(true);
    this.problem.set(null);
    try {
      await this.work.files.create(Number(this.place().slice(0, at)), `${below ? `${below}/` : ''}${this.stem()}.vcol`, this.database().trim());
      this.work.tab.set(null);
      if (this.work.area() === 'new-file') this.work.area.set('new-table');
    } catch (e) {
      this.problem.set(e instanceof VcolError && e.code === CODE.EXISTS ? `${this.stem()}.vcol is there already. Choose another name.` : messageOf(e));
    } finally {
      this.busy.set(false);
    }
  }
}
