import { Component, DestroyRef, computed, inject } from '@angular/core';
import { count, plural, size } from '../data/format';
import { TYPES } from '../data/ddl';
import { typeOf } from '../data/schema';
import { FORMATS, Found, FoundColumn, FoundTable, ImportDraft, Imports, loneFile, oneFile } from '../state/imports';
import { Desk } from '../state/desk';
import { rowOf, whyOf } from '../state/jobs';
import { Workspace } from '../state/workspace';
import { Sql } from '../ui/sql';
import { Connection, messageOf } from '../wire/connection';

const word = (v: unknown): string => (v === null || v === undefined ? '' : typeof v === 'string' ? v : JSON.stringify(v));

/** All files of a folder that was dropped, their names from this folder on. */
async function below(dir: FileSystemDirectoryEntry, at = dir.name): Promise<{ path: string; data: File }[]> {
  const reader = dir.createReader();
  const out: { path: string; data: File }[] = [];
  for (;;) {
    // it gives them in portions, and an empty one at the end
    const some = await new Promise<FileSystemEntry[]>((ok, no) => reader.readEntries(ok, no));
    if (!some.length) return out;
    for (const e of some) {
      const path = `${at}/${e.name}`;
      if (e.isDirectory) out.push(...(await below(e as FileSystemDirectoryEntry, path)));
      else out.push({ path, data: await new Promise<File>((ok, no) => (e as FileSystemFileEntry).file(ok, no)) });
    }
  }
}

/** What a dump has that a table here cannot have, one line each. */
function lost(report: Found['report']): string[] {
  const words = (v: unknown): string => (v && typeof v === 'object' ? Object.values(v).map(word).filter(Boolean).join(', ') : word(v));
  return (report?.tables ?? []).flatMap((t) => [...(t.not_carried_over ?? []), ...(t.changed ?? [])].map((x) => `${t.table}: ${words(x)}`));
}

@Component({
  selector: 'v-import-page',
  imports: [Sql],
  host: { class: 'form-page', '(dragover)': 'over($event)', '(drop)': 'drop($event)' },
  template: `
    <h1>Import</h1>
    @if (d(); as d) {
      <p class="mid">Into {{ d.file.name }}. The file you choose is only read.</p>
      <div class="form-line">
        <div class="file-field">
          <span id="import-file">File</span>
          <span class="file-row">
            <span class="field file-name" [class.mid]="!d.source()">{{ d.source()?.name ?? 'Choose a file, or drop it here' }}</span>
            <button type="button" class="button" [disabled]="d.running() || !work.files.up(d.file)" (click)="pick.click()">Choose</button>
            <button type="button" class="button" title="A folder of mongodump" [disabled]="d.running() || !work.files.up(d.file)" (click)="folder.click()">Folder</button>
          </span>
          <input #pick class="unseen" type="file" tabindex="-1" aria-labelledby="import-file" (change)="chosen(d, pick)" />
        </div>
        <input #folder class="unseen" type="file" webkitdirectory tabindex="-1" aria-label="Folder of mongodump" (change)="chosenFolder(d, folder)" />
        <label class="narrow">
          Format
          <select #format class="field" [disabled]="!d.source() || d.source()!.folder || d.running()" (change)="d.format.set(format.value); again(d)">
            @if (!d.format()) {
              <option value="" selected></option>
            }
            @if (d.format() === 'dump') {
              <option value="dump" selected>Dump</option>
            }
            @for (f of formats; track f[0]) {
              <option [value]="f[0]" [selected]="f[0] === d.format()">{{ f[1] }}</option>
            }
          </select>
        </label>
        @if (sheets().length > 1) {
          <label class="narrow">
            Sheet
            <select #sheet class="field" [disabled]="d.running()" (change)="d.sheet.set(sheet.value); again(d)">
              @for (s of sheets(); track s) {
                <option [value]="s" [selected]="s === d.sheet()">{{ s }}</option>
              }
            </select>
          </label>
        }
      </div>
      <small role="status">{{ d.busy() ?? foundWords() }}</small>
      @if (d.format() === 'xlsx' && d.source()) {
        <label class="choice"><input #names type="checkbox" [checked]="d.names()" (change)="d.names.set(names.checked); again(d)" />The first row holds the names of the columns</label>
      }

      @if (d.found(); as found) {
        @if (d.dump()) {
          @if (d.databases().length > 1) {
            <p>New databases: <b class="code">{{ d.databases().join(', ') }}</b></p>
            <small>This dump has several databases. They keep their names.</small>
          } @else {
            <div class="form-line">
              <label>New tables in the database<input #db class="field" type="text" spellcheck="false" autocomplete="off" [value]="d.name()" (input)="d.name.set(db.value)" /></label>
            </div>
            <small>A dump brings its own tables, so they go into a database of their own.</small>
          }
          <h2>Tables</h2>
          <div class="wide-lines">
            <table class="lines">
              <thead><tr><th>Table</th><th>Rows</th><th>Columns</th><th>Links</th></tr></thead>
              <tbody>
                @for (t of dumped(); track $index) {
                  <tr><td class="code">{{ d.databases().length > 1 ? t.database + '.' : '' }}{{ t.name }}</td><td class="code">{{ rows(t.rows) }}</td><td class="code mid">{{ columnsOf(t) }}</td><td>{{ linksOf(t) }}</td></tr>
                }
              </tbody>
            </table>
          </div>
          @if (left().length) {
            <h2>Different in the tables <span class="mid">{{ left().length }}</span></h2>
            <ul class="left-list">
              @for (l of left(); track $index) {
                <li class="code">{{ l }}</li>
              }
            </ul>
          }
          @if (found.report?.other_statements; as n) {
            <h2>Cannot be taken over <span class="mid">{{ n === 1 ? '1 command' : n + ' commands' }}</span></h2>
            @if (found.other) {
              <pre class="command left-list" tabindex="0"><v-sql [text]="found.other" /></pre>
            }
            <p>They are kept beside the file in {{ d.file.name }}.import, so you can write them anew. None of them is run.</p>
          }
          <p><label class="choice"><input #strict type="checkbox" [checked]="d.strict()" (change)="d.strict.set(strict.checked)" />Stop when something cannot be taken over</label></p>
        } @else {
          <fieldset class="into">
            <legend>Into</legend>
            <label class="choice"><input type="radio" name="into" [checked]="d.into() === 'new'" (change)="into(d, 'new')" />A new table</label>
            <label class="choice"><input type="radio" name="into" [checked]="d.into() === 'add'" [disabled]="!tables().length" (change)="into(d, 'add')" />Add to a table</label>
          </fieldset>
          <div class="form-line">
            @if (d.into() === 'new') {
              <label>Name<input #name class="field" type="text" spellcheck="false" autocomplete="off" [value]="d.name()" (input)="d.name.set(name.value)" /></label>
            } @else {
              <label>
                Table
                <select #table class="field" (change)="d.table.set(table.value); imports.match(d)">
                  @for (t of tables(); track t) {
                    <option [value]="t" [selected]="t === d.table()">{{ t }}</option>
                  }
                </select>
              </label>
            }
            @if (databases().length > 1) {
              <label class="narrow">
                Database
                <select #db class="field" (change)="database(d, db.value)">
                  @for (x of databases(); track x) {
                    <option [value]="x" [selected]="x === d.database()">{{ x }}</option>
                  }
                </select>
              </label>
            }
          </div>
          @if (d.into() === 'add' && d.key(); as key) {
            <p><label class="choice"><input #replace type="checkbox" [checked]="d.replace()" (change)="d.replace.set(replace.checked)" />Rows with the same {{ listed(key) }} replace the old ones</label></p>
          }
          <h2>Columns</h2>
          <div class="wide-lines">
            <table class="lines ways">
              <thead><tr><th>In the file</th><th>First value</th><th>Type</th><th>Goes into</th></tr></thead>
              <tbody>
                @for (c of found.columns ?? []; track c.name; let k = $index) {
                  <tr>
                    <td class="code">{{ c.name }}</td>
                    <td class="code first-value" [class.num]="isNumber(c)">{{ first(c) }}</td>
                    @if (d.into() === 'new' && d.ways()[k]?.to) {
                      <td>
                        <select #kind class="field code type-field" [attr.aria-label]="'Type of ' + c.name" (change)="retype(d, k, kind.value)">
                          <option value="" [selected]="!d.ways()[k]?.type">{{ type(c) }}</option>
                          @for (t of typesBut(type(c)); track t) {
                            <option [value]="t" [selected]="t === d.ways()[k]?.type">{{ t }}</option>
                          }
                        </select>
                      </td>
                    } @else {
                      <td class="code mid">{{ type(c) }}</td>
                    }
                    <td>
                      <span class="way">
                        @if (d.into() === 'new') {
                          <input type="checkbox" [checked]="!!d.ways()[k]?.to" [attr.aria-label]="'Import ' + c.name" (change)="way(d, k, d.ways()[k]?.to ? '' : c.name)" />
                          @if (d.ways()[k]?.to) {
                            <input #to class="field" type="text" spellcheck="false" autocomplete="off" [attr.aria-label]="'Name for ' + c.name" [value]="d.ways()[k]?.to" (change)="way(d, k, to.value.trim())" />
                          } @else {
                            <span class="mid">not imported</span>
                          }
                        } @else {
                          <select #to class="field" [attr.aria-label]="c.name + ' goes into'" (change)="way(d, k, to.value)">
                            <option value="" [selected]="!d.ways()[k]?.to">not imported</option>
                            @for (n of columns(); track n) {
                              <option [value]="n" [selected]="n === d.ways()[k]?.to">{{ n }}</option>
                            }
                          </select>
                          @if (!d.ways()[k]?.to && !columns().includes(c.name)) {
                            <span class="warn-text">{{ d.table() }} has no such column</span>
                          }
                        }
                      </span>
                    </td>
                  </tr>
                }
              </tbody>
            </table>
          </div>
          <p>If one row does not fit, nothing is added, and you see which row it is.</p>
        }
      }
      @if (d.problem(); as p) {
        <div class="import-problem" role="alert">
          <p class="bad-text">{{ p }}</p>
          @if (d.faults().length) {
            <ul>
              @for (f of d.faults().slice(0, 20); track $index) {
                <li><b>{{ rowOf(f) }}</b> {{ why(f) }}</li>
              }
            </ul>
          }
        </div>
      }
      @if (twice(); as t) {
        <p class="warn-text">Two columns go into {{ t }}.</p>
      }
      <div class="form-foot">
        <button type="button" class="button main" [disabled]="!ready()" (click)="imports.start(d)">{{ button() }}</button>
        <button type="button" class="button" (click)="imports.cancel()">Cancel</button>
      </div>
    }
  `,
})
export class ImportPage {
  protected readonly imports = inject(Imports);
  protected readonly link = inject(Connection);
  private readonly work = inject(Workspace);
  protected readonly formats = FORMATS;
  protected readonly rows = count;
  protected readonly d = this.imports.now;

  protected readonly databases = computed(() => (this.d()?.file.databases() ?? []).map((x) => x.name));
  protected readonly tables = computed(() => (this.d()?.file.contents().get(this.d()!.database())?.tables ?? []).filter((t) => !t.read_only).map((t) => t.name));
  protected readonly columns = computed(() => this.d()?.target()?.columns.map((c) => c.name) ?? []);
  protected readonly dumped = computed<readonly (FoundTable & { readonly database: string })[]>(() => this.d()?.found()?.databases?.flatMap((x) => x.tables.map((t) => ({ ...t, database: x.name }))) ?? []);
  protected readonly left = computed(() => lost(this.d()?.found()?.report));
  protected readonly sheets = computed(() => (this.d()?.found()?.sheets ?? []).map((s) => (typeof s === 'string' ? s : s.name)));
  protected readonly foundWords = computed(() => {
    const d = this.d();
    const f = d?.found();
    if (!f) return 'CSV, JSON lines, Excel, or a dump of another database. A folder of mongodump is chosen with Folder.';
    const from = d?.source() ? `${size(d.source()!.size)}. ` : '';
    if (f.format === 'dump') return `${from}${plural(this.dumped().length, 'table')} found.`;
    return `${from}${plural(f.rows ?? 0, 'row')} found.${f.errors ? ` ${plural(f.errors, 'cell')} with an error in it ${f.errors === 1 ? 'is' : 'are'} empty.` : ''}`;
  });
  protected readonly twice = computed(() => {
    const to = this.d()?.dump() ? [] : (this.d()?.ways().map((w) => w.to).filter(Boolean) ?? []);
    return to.find((t, k) => to.indexOf(t) !== k) ?? null;
  });
  protected readonly ready = computed(() => {
    const d = this.d();
    if (!d?.found() || d.busy() || d.running() || !this.work.files.up(d.file) || this.twice()) return false;
    if (d.dump()) return (d.databases().length > 1 || !!d.name().trim()) && this.dumped().length > 0;
    return d.ways().some((w) => w.to) && (d.into() === 'new' ? !!d.name().trim() : !!d.target());
  });
  protected readonly button = computed(() => {
    const f = this.d()?.found();
    if (this.d()?.running()) return 'Importing';
    return !f ? 'Import' : f.format === 'dump' ? `Import ${plural(this.dumped().length, 'table')}` : `Import ${plural(f.rows ?? 0, 'row')}`;
  });

  protected readonly type = (c: FoundColumn): string => typeOf(c);
  protected readonly isNumber = (c: FoundColumn): boolean => typeof c.first === 'number';
  protected readonly first = (c: FoundColumn): string => c.text ?? word(c.first);
  protected readonly columnsOf = (t: FoundTable): string => t.columns.map((c) => c.name).join(', ');
  protected readonly linksOf = (t: FoundTable): string =>
    (t.rules?.foreign ?? []).map((f) => `${f.columns.join(', ')} to ${typeof f.table === 'string' ? f.table : (this.dumped().find((x) => (x as { number?: number }).number === f.table)?.name ?? 'another table')}`).join('; ');

  protected readonly typesBut = (found: string): readonly string[] => TYPES.filter((t) => t !== found);
  protected readonly listed = (names: readonly string[]): string => (names.length < 2 ? names.join() : `${names.slice(0, -1).join(', ')} and ${names.at(-1)}`);

  protected readonly rowOf = rowOf;
  protected readonly why = whyOf;

  protected chosen(d: ImportDraft, pick: HTMLInputElement): void {
    const f = pick.files?.[0];
    pick.value = ''; // the same file again is a new choice
    if (f) void this.imports.choose(d, oneFile(f));
  }

  protected chosenFolder(d: ImportDraft, pick: HTMLInputElement): void {
    const files = [...(pick.files ?? [])].map((data) => ({ path: data.webkitRelativePath, data }));
    pick.value = '';
    if (files.length) void this.imports.folder(d, files[0]!.path.split('/')[0]!, files);
  }

  constructor() {
    const desk = inject(Desk);
    desk.take = (name, files, folder) => {
      const d = this.d();
      if (!d || d.running() || !this.work.files.up(d.file)) return;
      if (folder) void this.imports.folder(d, name, files);
      else void this.imports.choose(d, loneFile(name, files[0]!.data));
    };
    inject(DestroyRef).onDestroy(() => (desk.take = null));
  }

  protected retype(d: ImportDraft, k: number, type: string): void {
    d.ways.update((all) => all.map((w, n) => (n === k ? { ...w, type } : w)));
  }

  protected again(d: ImportDraft): void {
    void this.imports.look(d);
  }

  protected into(d: ImportDraft, into: 'new' | 'add'): void {
    d.into.set(into);
    if (into === 'add' && !d.target()) {
      const t = this.work.tab();
      d.table.set(t && t.file === d.file && t.database === d.database() && this.tables().includes(t.name) ? t.name : (this.tables()[0] ?? ''));
    }
    this.imports.match(d);
  }

  protected async database(d: ImportDraft, name: string): Promise<void> {
    d.database.set(name);
    if (!d.file.contents().has(name)) await this.work.files.loadDatabase(d.file, name).catch(() => undefined);
    if (d.into() === 'add') d.table.set(this.tables()[0] ?? '');
    if (!this.tables().length) d.into.set('new');
    this.imports.match(d);
  }

  protected way(d: ImportDraft, k: number, to: string): void {
    d.ways.update((all) => all.map((w, n) => (n === k ? { ...w, to } : w)));
  }

  protected over(e: DragEvent): void {
    if (e.dataTransfer?.types.includes('Files')) e.preventDefault();
  }

  protected drop(e: DragEvent): void {
    const f = e.dataTransfer?.files[0];
    const entry = e.dataTransfer?.items[0]?.webkitGetAsEntry();
    if (!f) return;
    e.preventDefault();
    const d = this.d();
    if (!d || d.running() || !this.work.files.up(d.file)) return;
    if (entry?.isDirectory) void below(entry as FileSystemDirectoryEntry).then((files) => this.imports.folder(d, entry.name, files), (x: unknown) => d.problem.set(`This folder cannot be read: ${messageOf(x)}`));
    else void this.imports.choose(d, oneFile(f));
  }
}
