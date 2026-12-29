import { Injectable, computed, inject } from '@angular/core';
import { RIGHTS_MODES } from '../data/rights';
import type { MenuItem } from '../ui/menu';
import { messageOf } from '../wire/connection';
import type { OpenFile } from './files';
import { Workspace } from './workspace';

/** Settings that lie in the file, for everybody who uses it. Each is saved only after a question that shows its command. */
@Injectable({ providedIn: 'root' })
export class FileSettings {
  private readonly work = inject(Workspace);

  /** null: not known, because this person may not see it. */
  readonly calc = computed(() => this.setting('calc keep'));
  readonly versions = computed(() => this.setting('versions keep'));

  private setting(name: string): boolean | null {
    const p = this.work.files.active()?.programs();
    if (!p) return null;
    return (p.objects as readonly { kind: string; name: string; text?: string }[]).find((o) => o.kind === 'setting' && o.name === name)?.text === 'on';
  }

  /** Why they cannot be changed here now; null: they can. */
  readonly closed = computed<string | null>(() => {
    const f = this.work.files.active();
    if (!f) return 'No file is open.';
    if (!this.work.files.up(f)) return f.far ? `No connection to ${f.folderName}.` : 'No connection to the service.';
    if (f.locked()) return 'Log in first.';
    return this.work.files.fixed(f);
  });

  ask(f: OpenFile, title: string, text: string, sql: string, yes: string): void {
    this.work.asking.set({
      title, text, sql, yes,
      run: async () => {
        try {
          await this.work.files.change(f, '', (run) => run(sql));
        } catch (e) {
          return `Nothing was changed: ${messageOf(e)}`;
        }
        await this.work.files.refresh(f, null);
        return null;
      },
    });
  }

  rights(f: OpenFile, mode: string): void {
    const m = RIGHTS_MODES.find((x) => x[0] === mode)!;
    const more = {
      off: 'The users and what they were given stay in the file, but nobody asks for them.',
      network: 'Whoever comes over the network has only the rights that were given to the user of that key.',
      accounts: 'Another account of this computer has only the rights that were given to its user. The account that owns the file keeps all rights.',
      passwords: 'Whoever opens the file in Vcol has to log in, over the network and with another account. The account that owns the file has all rights until it logs in.',
    }[m[0]];
    this.ask(f, `Rights in ${f.name}: ${m[1].toLowerCase()}?`, `${m[2]} ${more}`, `SET RIGHTS ${m[0]}`, 'Save');
  }

  keepCalc(f: OpenFile, on: boolean): void {
    this.ask(f, on ? 'Keep the commands of functions?' : 'Stop keeping the commands of functions?', on ? 'Formulas and functions stay among the commands of the file after they have run, for everybody who uses it.' : 'They are taken out after they have run.', `SET CALC KEEP ${on ? 'ON' : 'OFF'}`, 'Save');
  }

  keepVersions(f: OpenFile, on: boolean): void {
    this.ask(
      f,
      on ? 'Keep a version with every save?' : 'Stop keeping a version with every save?',
      on
        ? `Whoever saves rows in this app keeps the old ones as a version, so that one can go back to before it. ${f.name} grows with every save. Imports, commands and other programs do as before.`
        : 'Saved rows replace the old ones for good from now on. Versions that are there stay.',
      `SET VERSIONS KEEP ${on ? 'ON' : 'OFF'}`,
      'Save',
    );
  }

  menu(): MenuItem[] {
    const f = this.work.files.active();
    if (!f) return [];
    const no = this.closed();
    const mode = f.whose()?.mode;
    return RIGHTS_MODES.map(([m, word], k) => ({ label: `Rights: ${word.toLowerCase()}`, ...(k ? {} : { line: true }), ...(mode === m ? { icon: 'check' as const } : {}), ...(no || mode === m ? {} : { run: () => this.rights(f, m) }) }));
  }
}
