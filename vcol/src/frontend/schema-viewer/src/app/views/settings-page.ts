import { Component, inject } from '@angular/core';
import { RIGHTS_MODES } from '../data/rights';
import { Autosave, timeWords } from '../state/autosave';
import { Cluster } from '../state/cluster';
import { FileSettings } from '../state/file-settings';
import { Layouts } from '../state/layouts';
import { Notices } from '../state/notices';
import { Colours, OWN_COLOURS, Prefs, SIZES, Theme } from '../state/prefs';
import { Workspace } from '../state/workspace';

/** Two halves: what lies in the file and counts for everybody, and how the app looks for this person. */
@Component({
  selector: 'v-settings-page',
  host: { class: 'settings-page' },
  template: `
    <h1>Settings</h1>
    <p class="mid">Changes for this file are saved only after a question.</p>
    <div class="settings-halves">
      <section aria-labelledby="set-file">
        <h2 id="set-file">This file</h2>
        <p class="mid">{{ work.files.active() ? work.files.active()!.name + ', for everybody who uses it' : 'No file is open.' }}</p>
        @if (work.files.active(); as f) {
          @if (file.closed(); as c) {
            <p class="warn-text">{{ c }}</p>
          }
          <fieldset [disabled]="!!file.closed()">
            <legend>Rights</legend>
            @for (m of modes; track m[0]) {
              <label class="setting-way"><input type="radio" name="rights" [checked]="f.whose()?.mode === m[0]" (click)="$event.preventDefault(); f.whose()?.mode === m[0] || file.rights(f, m[0])" /><span><b>{{ m[1] }}</b><small>{{ m[2] }}</small></span></label>
            }
            <small>A choice that would lock you out is refused. <button type="button" class="link" (click)="work.area.set('users')">Users</button></small>
          </fieldset>
          <div class="setting">
            <h3>Cluster</h3>
            <p>{{ cluster.of(f)?.map?.mode === 'net' ? 'The keys are spread over several computers.' : cluster.of(f)?.map?.mode === 'files' ? 'The keys are spread over several files.' : 'Off. This file has all the keys.' }} <button type="button" class="link" (click)="work.area.set('cluster')">Show</button></p>
          </div>
          @if (cluster.of(f); as c) {
            @if (c.map.mode === 'net') {
              <fieldset [disabled]="!!file.closed()">
                <legend>Addresses in the cluster</legend>
                <p>IP addresses: always encrypted</p>
                <label class="setting-switch"><input type="checkbox" role="switch" [checked]="c.hide === 'all'" (click)="$event.preventDefault(); hide(c.hide !== 'all')" /><span>Names of computers: encrypt them too</span></label>
                <small>Only the computers of the cluster can read an encrypted address.</small>
              </fieldset>
            }
          }
          <fieldset [disabled]="!!file.closed() || file.calc() === null">
            <legend>Commands</legend>
            <label class="setting-switch"><input type="checkbox" role="switch" [checked]="file.calc() === true" (click)="$event.preventDefault(); file.keepCalc(f, !file.calc())" /><span>Functions: keep their commands after they have run</span></label>
          </fieldset>
          <fieldset [disabled]="!!file.closed() || file.versions() === null">
            <legend>Versions</legend>
            <label class="setting-switch"><input type="checkbox" role="switch" [checked]="file.versions() === true" (click)="$event.preventDefault(); file.keepVersions(f, !file.versions())" /><span>Keep a version with every save in this app</span></label>
            <small>Then every save can be taken back on the page History. The file grows with every save.</small>
          </fieldset>
          <fieldset [disabled]="!!file.closed() || !saves.times()">
            <legend>Autosave</legend>
            <label class="setting-switch"><input type="checkbox" role="switch" [checked]="saves.on()" (click)="$event.preventDefault(); saves.change(f, { on: !saves.on() })" /><span>Save changed rows by themselves</span></label>
            @if (saves.on() && saves.times(); as t) {
              <p class="save-times">
                <label>After the last change
                  <select #after class="field" (change)="saves.change(f, { after: +after.value }); after.value = '' + t.after_ms">
                    @for (ms of choices([1000, 2000, 5000, 30000, 60000, 0], t.after_ms); track ms) {
                      <option [value]="ms" [selected]="ms === t.after_ms">{{ timeWords(ms) }}</option>
                    }
                  </select>
                </label>
                <label>At the latest every
                  <select #every class="field" (change)="saves.change(f, { every: +every.value }); every.value = '' + t.every_ms">
                    @for (ms of choices([5000, 60000, 300000, 600000, 0], t.every_ms); track ms) {
                      <option [value]="ms" [selected]="ms === t.every_ms">{{ timeWords(ms) }}</option>
                    }
                  </select>
                </label>
              </p>
            }
            <small>{{ saves.times() === null ? 'A file on another computer is saved only with "Save".' : file.versions() ? 'This file keeps a version with every save, so changed rows wait for "Save".' : 'A row is saved when you have left it and nothing in it is missing.' }}</small>
          </fieldset>
        }
      </section>
      <section aria-labelledby="set-app">
        <h2 id="set-app">This app</h2>
        <p class="mid">Only for you. It changes at once.</p>
        <fieldset>
          <legend>Theme</legend>
          <div class="choices" role="group" aria-label="Theme">
            @for (t of themes; track t[0]) {
              <button type="button" [attr.aria-pressed]="prefs.theme() === t[0]" (click)="prefs.theme.set(t[0])">{{ t[1] }}</button>
            }
          </div>
        </fieldset>
        @for (s of sizes; track s.name) {
          <fieldset>
            <legend>{{ s.name }}</legend>
            <div class="choices" role="group" [attr.aria-label]="s.name">
              @for (z of SIZES; track z) {
                <button type="button" [attr.aria-pressed]="s.is() === z" (click)="s.is.set(z)">{{ sizeWords[z] }}</button>
              }
            </div>
          </fieldset>
        }
        <fieldset>
          <legend>Colours</legend>
          <div class="choices" role="group" aria-label="Colours">
            @for (c of colours; track c[0]) {
              <button type="button" [attr.aria-pressed]="prefs.colours() === c[0]" (click)="prefs.colours.set(c[0])">{{ c[1] }}</button>
            }
          </div>
          <p class="setting-sample code"><span class="sql-word">SELECT</span> name, <span class="sql-number">42</span>, <span class="sql-text">'text'</span>, <span class="sql-program">with_tax</span>(price) <span class="sql-word">FROM</span>&ngsp;<span class="table-name">orders</span></p>
          @if (prefs.colours() === 'own') {
            <div class="own-colours">
              @for (c of own; track c[0]) {
                <label><input #x type="color" [value]="colour(c[0])" (input)="choose(c[0], x.value)" /> {{ c[1] }}
                  @if (pale(c[0])) {
                    <small class="warn-text">hard to read here</small>
                  }
                </label>
              }
              <button type="button" class="button" (click)="prefs.own.set({})">As delivered</button>
            </div>
          }
        </fieldset>
        <fieldset>
          <legend>Behaviour</legend>
          <label class="setting-switch"><input type="checkbox" role="switch" [checked]="prefs.pinMenu()" (change)="prefs.pinMenu.set(!prefs.pinMenu())" /><span>Pin menu: it stays open</span></label>
          <label class="setting-switch"><input type="checkbox" role="switch" [checked]="prefs.panels()" (change)="prefs.panels.set(!prefs.panels())" /><span>Open the results when something runs</span></label>
          <label class="setting-switch"><input type="checkbox" role="switch" [checked]="prefs.bars()" (change)="prefs.bars.set(!prefs.bars())" /><span>Always show scroll bars</span></label>
          <label class="setting-switch"><input type="checkbox" role="switch" [checked]="prefs.tell()" [disabled]="!notices.can" (click)="$event.preventDefault(); notices.turn()" /><span>Tell me on the desktop when a job is over</span></label>
          <small>{{ notices.words() }}</small>
        </fieldset>
        <div class="form-foot">
          <button type="button" class="button" (click)="work.area.set('shortcuts')">Shortcuts</button>
          <button type="button" class="button" (click)="layouts.standard()">Reset layout</button>
        </div>
      </section>
    </div>
  `,
})
export class SettingsPage {
  protected readonly work = inject(Workspace);
  protected readonly prefs = inject(Prefs);
  protected readonly layouts = inject(Layouts);
  protected readonly notices = inject(Notices);
  protected readonly file = inject(FileSettings);
  protected readonly cluster = inject(Cluster);
  protected readonly saves = inject(Autosave);
  protected readonly timeWords = timeWords;
  protected readonly choices = (all: readonly number[], now: number): readonly number[] => (all.includes(now) ? all : [now, ...all]);
  protected readonly modes = RIGHTS_MODES;
  protected readonly SIZES = SIZES;
  protected readonly own = OWN_COLOURS;
  protected readonly themes: readonly (readonly [Theme, string])[] = [['light', 'Light'], ['dark', 'Dark'], ['system', 'Like the system']];
  protected readonly colours: readonly (readonly [Colours, string])[] = [['standard', 'Standard'], ['blind', 'Colour-blind'], ['own', 'Custom']];
  protected readonly sizeWords = { small: 'Small', normal: 'Normal', large: 'Large', largest: 'Very large' };
  protected readonly sizes = [{ name: 'Text size', is: this.prefs.size }, { name: 'Code size', is: this.prefs.code }];

  protected hide(all: boolean): void {
    const f = this.work.files.active();
    if (f) this.file.ask(f, all ? 'Encrypt the names of computers too?' : 'Encrypt only IP addresses?', 'All files of the cluster are told.', `CLUSTER HIDE ${all ? 'all' : 'ips'}`, 'Save');
  }

  /** The colour that is shown now, as six digits. */
  protected colour(name: string): string {
    this.prefs.own();
    return hex(resolved(name));
  }

  protected choose(name: string, value: string): void {
    this.prefs.own.update((o) => ({ ...o, [name]: value }));
  }

  /** Less contrast to the page than letters need. */
  protected pale(name: string): boolean {
    this.prefs.own();
    this.prefs.theme();
    const [a, b] = [bright(resolved(name)), bright(resolved('bg'))];
    return (Math.max(a, b) + 0.05) / (Math.min(a, b) + 0.05) < 4.5;
  }
}

/** What a colour of the page is at the moment: the browser works out light and dark. */
function resolved(name: string): readonly number[] {
  const el = document.createElement('i');
  el.style.color = `var(--${name})`;
  document.body.append(el);
  const c = getComputedStyle(el).color;
  el.remove();
  return (c.match(/[\d.]+/g) ?? []).slice(0, 3).map(Number);
}
const hex = (c: readonly number[]): string => `#${c.map((x) => Math.round(x).toString(16).padStart(2, '0')).join('')}`;
const bright = (c: readonly number[]): number => {
  const [r = 0, g = 0, b = 0] = c.map((x) => (x / 255 <= 0.04045 ? x / 255 / 12.92 : ((x / 255 + 0.055) / 1.055) ** 2.4));
  return 0.2126 * r + 0.7152 * g + 0.0722 * b;
};
