import { Component, computed, effect, inject, input } from '@angular/core';
import { ending } from '../data';
import { Shell } from '../frame/shell';
import { Page, Side, Use } from '../frame/use';
import { Entropy, EntropySide } from './entropy';
import { ViewHead } from './head';
import { Hex } from './hex';
import { HexSide } from './hex-side';
import { Md, MdSide } from './md';
import { Media, MediaSide } from './media';
import { AllowSide, MediaAs, MediaAsSide, Office, OfficeSide, OpenIn, OpenInSide, SaveAs } from './other';
import { OnlyWords, Paper, PaperSide } from './paper';
import { Pdf, PdfSide } from './pdf';
import { TableSide, TableView } from './table';
import { Txt, TxtSide } from './txt';
import { Viewed, Way } from './viewed';

const MEDIA = ['picture', 'sound', 'film'];
/** One file in a tab, in every way that it can be looked at. What was opened once stays, so nothing typed gets lost by looking at the bytes. */
@Component({
  selector: 'v-view-page',
  imports: [ViewHead, Md, Txt, Hex, Entropy, Paper, OnlyWords, Pdf, Media, Office, OpenIn, SaveAs, MediaAs, TableView],
  host: { class: 'sheet', '[style.height.%]': '100' },
  template: `
    @if (v().openIn()) {
      <v-open-in [v]="v()" />
    } @else if (v().saveAs()) {
      @if (media()) {
        <v-media-as [v]="v()" />
      } @else {
        <v-save-as [v]="v()" />
      }
    }
    <div class="sheet" [style.flex]="1" [hidden]="v().openIn() || v().saveAs()">
      <v-view-head [v]="v()" />
      @if (v().keeper.older; as o) {
        <div class="line" [style]="'flex: none; margin: 0 24px 10px; padding: 8px 14px; border-radius: 6px; background: var(--bar)'"><span [style]="'flex: 1'">{{ o.said }}</span>
          @for (a of o.acts; track a[0]) {
            <button type="button" class="btn" [class.main]="$last" (click)="a[1]()">{{ a[0] }}</button>
          }
        </div>
      }
      @if (v().damaged(); as d) {
        <div class="note" role="alert" [style]="'flex: none; margin: 0 24px 10px'"><b>{{ v().name }} cannot be opened</b><span>{{ d }} Below are its bytes; nothing was changed. An older copy or version helps best. What can still be saved, says <span class="mono">vcol repair {{ v().name }}</span></span></div>
      }
      @if (!v().ready()) {
        <p class="wait">Looking what it is ..</p>
      } @else {
        @for (w of ways(); track w) {
          @if (seen().has(w)) {
            <div class="sheet" [style.flex]="1" [hidden]="now() !== w">
              @switch (w) {
                @case ('hex') { <v-hex [v]="v()" /> }
                @case ('entropy') { <v-entropy [v]="v()" /> }
                @case ('md') { <v-md [v]="v()" /> }
                @case ('table') { <v-table [v]="v()" /> }
                @case ('text') { <v-txt [v]="v()" /> }
                @case ('words') { <v-only-words [v]="v()" /> }
                @case ('paper') { <v-paper [v]="v()" /> }
                @case ('pdf') { <v-pdf [v]="v()" /> }
                @case ('office') { <v-office [v]="v()" /> }
                @case ('media') { <v-media [v]="v()" /> }
              }
            </div>
          }
        }
      }
    </div>
  `,
})
export class ViewPage {
  readonly v = input.required<Viewed>();
  protected readonly media = computed(() => MEDIA.includes(this.v().kind()));
  protected readonly now = computed(() => partOf(this.v(), this.v().way()));
  protected readonly ways = computed(() => [...new Set(this.v().ways().map((w) => partOf(this.v(), w)))]);
  private readonly was = new Set<string>();
  protected readonly seen = computed(() => {
    if (this.v().ready()) this.was.add(this.now());
    return new Set(this.was);
  });
  private readonly shell = inject(Shell);
  constructor() {
    effect(() => {
      const p = this.shell.pages().find((x) => x.inputs['v'] === this.v());
      p?.mark.set(this.v().unsaved());
      if (p && this.shell.now() === p) p.use.status.set(this.v().status());
    });
  }
}
function partOf(v: Viewed, w: Way): string {
  const k = v.kind();
  if (w === 'hex' || w === 'entropy' || w === 'table') return w;
  if (MEDIA.includes(k)) return 'media';
  if (k === 'markdown') return 'md';
  if (k === 'pdf') return w === 'text' ? 'words' : 'pdf';
  if (k === 'slides') return 'office';
  if (k === 'document') return ending(v.name) !== 'docx' ? 'office' : w === 'text' ? 'words' : 'paper';
  return 'text';
}
/** What stands beside the page. */
export function sidesOf(v: Viewed): readonly Side[] {
  const one = (title: string, view: Side['view']): readonly Side[] => [{ title, view, inputs: { v } }];
  if (v.openIn()) return [{ title: 'How it goes', view: OpenInSide }];
  if (v.saveAs()) return MEDIA.includes(v.kind()) ? [{ title: 'Your ffmpeg can write', view: MediaAsSide }] : [];
  if (!v.ready()) return [];
  const o = v.other();
  if (o && !o.on && v.way() !== 'hex') return [{ title: 'Without it', view: AllowSide, inputs: { v, of: o.of } }];
  switch (partOf(v, v.way())) {
    case 'hex': return one('Bytes', HexSide);
    case 'entropy': return one('What this says', EntropySide);
    case 'md': return one('In this text', MdSide);
    case 'table': return one('This table', TableSide);
    case 'text': return one('This text', TxtSide);
    case 'media': return one(v.kind() === 'picture' ? 'This picture' : v.kind() === 'sound' ? 'This recording' : 'This film', MediaSide);
    case 'office': return one('This file', OfficeSide);
    case 'paper': return one(v.change() ? 'This paragraph' : 'In this document', PaperSide);
    default: return one('In this file', v.kind() === 'pdf' ? PdfSide : PaperSide);
  }
}
const WORDS: Readonly<Record<string, string>> = { md: 'md', table: 'data', text: 'text', words: 'docx', paper: 'docx', pdf: 'pdf', media: 'media' };
/** The command that shows the same in a terminal. */
export function commandOf(v: Viewed): string {
  const where = v.inside ? `${v.place.path.split('/').pop()} ${v.inside}` : v.name;
  return v.way() === 'entropy' ? `vcol hex ${where} --entropy` : v.way() === 'hex' ? `vcol hex ${where}` : `vcol ${WORDS[partOf(v, v.way())] ?? 'hex'} ${where}`;
}
/** Opens a file in a tab of `use`, or brings the tab to the front that shows it already. */
export function openViewed(shell: Shell, use: Use, v: Viewed, want?: Way): Page {
  const key = `view:${v.place.folder}:${v.place.path}:${v.inside}`;
  const p = shell.open(new Page(use, key, v.name, ViewPage, { v }));
  const there = p.inputs['v'] as Viewed;
  if (there === v) {
    p.leaving = () => v.leaving();
    void shell.try(() => v.begin(want));
  } else if (want) {
    if (want === 'entropy') there.entropy.set(true);
    if (there.ways().includes(want)) there.way.set(want);
  }
  return p;
}
