import { Component, computed, inject, input, resource } from '@angular/core';
import { asText, copyText, count, kindOf, moment, percent, plural, said, size, took } from '../../../packages/common/data';
import { Shell } from '../../../packages/common/frame/shell';
import { NotePart } from '../../../packages/common/notes/part';
import { Kv, Meter } from '../../../packages/common/ui/parts';
import type { ArchiveUse } from '../archive';
import { type Item, larger } from '../model';

const WHY = 'There is none. Switch to "Change" to add one.';
@Component({
  selector: 'a-archive-side',
  imports: [Kv, Meter, NotePart],
  template: `
    @if (u().archive(); as a) {
      @let i = a.info()!;
      <section class="part">
        <h3>In this archive</h3>
        <v-kv [of]="[['Files', count(i.files)], ['Folders', count(i.folders)], ['Unpacked', size(i.bytes)], ['Packed', size(i.size)]]" />
        <v-meter name="Packed" [part]="i.size" [all]="i.bytes" />
        @if (!a.boxed() && i.dead > 32768 && i.dead > i.size / 5) {
          <p class="small">About {{ size(i.dead) }} of it is left over from changes. Packed anew it takes less room.</p><button type="button" class="link" (click)="u().care()">Pack it anew ..</button>
        } @else {
        <p class="small">{{ i.size > i.bytes ? larger(i.bytes) : 'packed to ' + percent(i.size, i.bytes) + ' of its size' }}</p>
        }
      </section>
      <section class="part"><v-kv [of]="[['Changed', moment(a.mtime()) || '-'], ['Last tested', tested()], ['Encrypted', i.encrypted ? 'yes' : 'no'], ['Sealed by', i.sealed_by || 'nobody']]" /></section>
      <section class="part"><button type="button" class="btn main" (click)="u().unpack([])">Unpack all</button><button type="button" class="btn" (click)="u().test()">Test</button></section>
      <v-note-part [notes]="u().notes()" kind="archive" key="archive" [called]="a.name" [words]="false" [first]="true" [may]="u().changes()" [why]="why" />
      @if (!a.boxed()) {
        <section class="part">
          <h3>Earlier packings</h3>
          <p class="small">{{ u().older()?.count() ? count(u().older()!.count()) + ' are kept. Any file can be got from any of them.' : 'None is kept yet.' }}</p>
          <button type="button" class="link" (click)="u().earlier()">Show them</button>
        </section>
        <section class="part" [hidden]="u().change()"><p class="small">An archive opens in "Look". Nothing can be changed until you switch at the top right.</p></section>
      } @else {
        <section class="part"><h3>Who made it?</h3><p class="small">{{ i.sealed_by ? 'The seal names a key. Whose key it is, you have to know.' : 'Nobody sealed it. Whether it is whole can be tested, but not who sent it.' }}</p></section>
      }
    }
  `,
})
export class ArchiveSide {
  readonly u = input.required<ArchiveUse>();
  protected readonly larger = larger;
  protected readonly count = count;
  protected readonly size = size;
  protected readonly percent = percent;
  protected readonly why = WHY;
  protected readonly moment = moment;
  protected readonly tested = computed(() => {
    const t = this.u().archive()?.tested();
    return !t ? 'not since it is open' : t.report.notes.length ? `${plural(t.report.notes.length, 'file')} damaged` : 'today, complete';
  });
}

@Component({
  selector: 'a-folder-side',
  imports: [Kv, NotePart],
  template: `
    <section class="part"><v-kv [of]="[['Files', count(item().files)], ['Size', size(item().size)], ['Changed', moment(item().mtime) || '-']]" /></section>
    <v-note-part [notes]="u().notes()" kind="entry" [key]="item().path" [called]="item().name" [may]="u().changes()" [why]="why" (word)="u().searchAgain({ for: $event })" />
    <section class="part"><button type="button" class="link" (click)="u().unpack([item()])">Unpack this folder ..</button></section>
  `,
})
export class FolderSide {
  readonly u = input.required<ArchiveUse>();
  readonly item = input.required<Item>();
  protected readonly count = count;
  protected readonly size = size;
  protected readonly moment = moment;
  protected readonly why = WHY;
}

@Component({
  selector: 'a-file-side',
  imports: [Kv, NotePart],
  template: `
    @if (first.value(); as t) {
      <section class="part"><button type="button" class="box pale" [style]="'display: block; overflow: hidden; width: 100%; height: 190px; padding: 12px 14px; text-align: left'" (click)="u().show(item())"><span class="small lines">{{ t }}</span></button></section>
    }
    <section class="part"><v-kv [of]="facts()" /></section>
    <v-note-part [notes]="u().notes()" kind="entry" [key]="item().path" [called]="item().name" [may]="u().changes()" [why]="why" (word)="u().searchAgain({ for: $event })" />
    @if (same().length) {
      <section class="part">
        <h3>The same file is also in</h3>
        @for (s of same().slice(0, 5); track s.path) {
          <button type="button" class="link cut" (click)="u().go(above(s.path))">{{ s.path }}</button>
        }
        <p class="small">Its bytes are kept once.</p>
      </section>
    }
    <section class="part">
      <button type="button" class="link" (click)="u().unpack([item()])">Unpack this file ..</button>
      @if (first.value()) {
        <button type="button" class="link" (click)="copy()">Copy as text</button>
      }
    </section>
  `,
})
export class FileSide {
  private readonly shell = inject(Shell);
  readonly u = input.required<ArchiveUse>();
  readonly item = input.required<Item>();
  protected readonly why = WHY;
  protected readonly above = (p: string): string => p.slice(0, Math.max(0, p.lastIndexOf('/')));
  protected readonly text = computed(() => ['text', 'markdown', 'table'].includes(kindOf(this.item().name)));
  protected readonly first = resource({
    params: () => (this.text() && this.item().size ? this.item() : undefined),
    loader: async ({ params: i, abortSignal }) => {
      const a = this.u().archive()!;
      return asText(await a.link.useBytes('archive', a.place, { do: 'read', name: i.path, start: 0, count: Math.min(i.size, 1200), ...(a.boxed() ? { untrusted: true } : {}) }, { stop: abortSignal }));
    },
  });
  protected readonly same = computed(() => (this.item().entry ? (this.u().archive()?.same(this.item().entry!) ?? []) : []));
  protected readonly facts = computed(() => {
    const i = this.item();
    const m = i.entry?.mode ?? 0;
    const k = kindOf(i.name);
    return [['Kind', i.entry?.target ? `leads to ${i.entry.target}` : k === 'other' ? 'file' : k], ['Size', size(i.size)], ['Changed', moment(i.mtime)], ['Rights', `${m & 0o004 ? 'all read' : m & 0o040 ? 'the group reads' : 'one reads'}${m & 0o111 ? ', may be started' : ''}`]] as const;
  });
  protected copy(): void {
    void this.shell.try(async () => {
      const a = this.u().archive()!;
      if (this.item().size > 10e6) return this.shell.say('It is too large to be copied as a text');
      await copyText(asText(await a.link.useBytes('archive', a.place, { do: 'read', name: this.item().path })));
      this.shell.say('Copied');
    });
  }
}

@Component({
  selector: 'a-search-side',
  template: `
    <section class="part"><h3>Letters</h3><p class="small">Whether capitals matter is chosen beside the field. It holds for A to Z.</p></section>
    <section class="part"><h3>Which files</h3><p class="small">Only texts, unless you ask for the others too. Those have to be unpacked and take longer.</p></section>
    <section class="part"><h3>Take care</h3><p class="small">A text is searched as it is written. There are no signs with a special meaning.</p></section>
  `,
})
export class SearchSide {}

@Component({
  selector: 'a-care-side',
  imports: [Kv],
  template: `
    @if (u().archive()?.tested(); as t) {
      <section class="part">
        <h3 [class]="t.report.notes.length ? 'amb' : 'grn'">{{ t.report.notes.length ? 'Not complete' : 'Complete' }}</h3>
        <v-kv [of]="[['When', said(t.at)], ['Files', count(t.report.files)], ['Errors', count(t.report.notes.length)], ['Took', took(t.took)]]" />
      </section>
    } @else {
      <section class="part"><p class="small">Not tested since it is open.</p></section>
    }
    <section class="part"><button type="button" class="btn main" (click)="u().test()">Test now</button></section>
    <section class="part"><h3>History</h3><p class="small">With it a file beside the archive tells who changed what, and when. It is switched on with vcol history FILE on.</p></section>
  `,
})
export class CareSide {
  readonly u = input.required<ArchiveUse>();
  protected readonly count = count;
  protected readonly said = said;
  protected readonly took = took;
}
