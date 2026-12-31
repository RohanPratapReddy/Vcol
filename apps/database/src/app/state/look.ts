/**
 * How Vcol looks, as settings.json says it (docs/reference/settings.md, appearance). The same file stands in packages/common/frame and in
 * apps/database/src/app/state, so that the database app can be built alone.
 *
 * The page is drawn before the service has said anything, so each app keeps a copy for its next start. The file counts, with two exceptions:
 * what was chosen and has not arrived there yet, and what somebody has chosen who may not change the file. That stays in this browser.
 */
export type Theme = 'system' | 'light' | 'dark';
export const SIZES = ['small', 'normal', 'large', 'largest'] as const;
export type Size = (typeof SIZES)[number];
export type Colours = 'standard' | 'blind' | 'own';
/** The colours of code that a person can choose. */
export const OWN_COLOURS = [['command', 'Commands'], ['table', 'Tables'], ['number', 'Numbers'], ['text', 'Text'], ['program', 'Programs'], ['variable', 'Variables']] as const;
export type ColourName = (typeof OWN_COLOURS)[number][0];
export type Own = Readonly<Partial<Record<ColourName, string>>>;

export interface Looks {
  readonly theme: Theme;
  readonly colours: Colours;
  readonly own: Own;
  readonly size: Size;
  readonly code: Size;
}
export const PLAIN: Looks = { theme: 'system', colours: 'standard', own: {}, size: 'normal', code: 'normal' };
/** Where the copy stands: as in the file, on its way there, or only here. undefined: from before there was such a file. */
export type Where = 'file' | 'due' | 'here' | undefined;

const own = (x: unknown): Own => {
  const o = (x ?? {}) as Record<string, unknown>;
  return Object.fromEntries(OWN_COLOURS.flatMap(([n]) => (typeof o[n] === 'string' && /^#[0-9a-f]{6}$/i.test(o[n]) ? [[n, o[n].toLowerCase()]] : [])));
};
/** Makes sure of what a cookie or the file says: what is not known is as delivered. */
export function looksOf(x: Readonly<Record<string, unknown>> | null | undefined): Looks {
  const size = (v: unknown): Size => SIZES.find((s) => s === v) ?? 'normal';
  const colours = x?.['colours'];
  const theme = x?.['theme'];
  return {
    theme: theme === 'light' || theme === 'dark' ? theme : 'system',
    colours: colours === 'blind' || colours === 'colorblind' ? 'blind' : colours === 'own' ? 'own' : 'standard',
    own: own(x?.['own']),
    size: size(x?.['size']),
    code: size(x?.['code']),
  };
}
const NAMES = { theme: 'appearance.theme', colours: 'appearance.colors', own: 'appearance.ownColors', size: 'appearance.textSize', code: 'appearance.codeSize' } as const;
const KEYS = Object.keys(NAMES) as (keyof Looks)[];
const said = (l: Looks, k: keyof Looks): string => (k === 'own' ? JSON.stringify(OWN_COLOURS.map(([n]) => l.own[n] ?? '')) : (l[k] as string));
export const sameLooks = (a: Looks, b: Looks): boolean => KEYS.every((k) => said(a, k) === said(b, k));

/** Puts it on the page. `num`: the colour of numbers has this name in the styles all apps share. */
export function showLooks(l: Looks): void {
  const { dataset, style } = document.documentElement;
  if (l.theme === 'system') delete dataset['theme'];
  else dataset['theme'] = l.theme;
  dataset['size'] = l.size;
  dataset['code'] = l.code;
  dataset['colours'] = l.colours;
  for (const [name] of OWN_COLOURS) {
    const c = l.colours === 'own' ? l.own[name] : undefined;
    for (const v of name === 'number' ? ['--number', '--num'] : [`--${name}`]) {
      if (c) style.setProperty(v, c);
      else style.removeProperty(v);
    }
  }
}

/** Brings the look of one window and settings.json together. */
export class LookKeeper {
  private file: Looks | null = null;
  private timer = 0;

  /**
   * @param ask a question about "settings"
   * @param now what is seen, from the copy
   * @param where as the copy of this app says it
   * @param use shows what the file says
   * @param noted `where` is another one now: the copy is written again
   * @param lost was it only the connection?
   */
  constructor(
    private readonly ask: (ask: object) => Promise<unknown>,
    private now: Looks,
    public where: Where,
    private readonly use: (l: Looks) => void,
    private readonly noted: () => void,
    private readonly lost: (e: unknown) => boolean,
  ) {}

  private at(w: Where): void {
    if (this.where === w) return;
    this.where = w;
    this.noted();
  }

  /** The service can be asked. Each time the connection is there again, too: the file may have changed. */
  async begin(): Promise<void> {
    let r: { readonly settings?: readonly { readonly key: string; readonly value: unknown }[] };
    try {
      r = (await this.ask({ do: 'show', only: 'appearance' })) as typeof r;
    } catch {
      return; // an older service, or no connection: the copy counts
    }
    const v = Object.fromEntries((r?.settings ?? []).map((s) => [s.key, s.value]));
    const file = looksOf(Object.fromEntries(KEYS.map((k) => [k, v[NAMES[k]]])));
    this.file = file;
    if (this.where === 'here') return;
    // chosen before there was a file, or while the page was closing
    if (this.where === 'due' || (!this.where && sameLooks(file, PLAIN) && !sameLooks(this.now, PLAIN))) return this.save();
    if (!sameLooks(file, this.now)) {
      this.now = file;
      this.use(file);
    }
    this.at('file');
  }

  /** Somebody has chosen something. A colour that is being picked comes many times. */
  change(now: Looks): void {
    if (sameLooks(now, this.now)) return;
    this.now = now;
    this.at('due');
    clearTimeout(this.timer);
    this.timer = window.setTimeout(() => void this.save(), 400);
  }

  private async save(): Promise<void> {
    clearTimeout(this.timer);
    const file = this.file;
    if (!file) return;
    const to = this.now;
    const set: Record<string, unknown> = {};
    for (const k of KEYS) if (said(to, k) !== said(file, k)) set[NAMES[k]] = said(to, k) === said(PLAIN, k) ? null : k === 'colours' && to.colours === 'blind' ? 'colorblind' : to[k];
    try {
      if (Object.keys(set).length) await this.ask({ do: 'set', set });
      this.file = to;
      if (sameLooks(to, this.now)) this.at('file');
    } catch (e) {
      if (!this.lost(e)) this.at('here');
    }
  }
}
