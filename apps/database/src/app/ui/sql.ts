import { Component, computed, input } from '@angular/core';

const WORDS = new Set(
  ('ADD ALTER AND AUTO_INCREMENT BY CHECK COLUMN CONSTRAINT CREATE DATABASE DEFAULT DELETE DROP FOREIGN FROM IN INSERT INTO IS KEY LIKE NOT NULL ON OR PRIMARY REFERENCES RENAME SELECT SET ' +
    'TABLE TO TYPE UNIQUE UPDATE VALUES WHERE').split(' '),
);
const PARTS = /('(?:[^']|'')*'|"(?:[^"]|"")*"|\b\d+(?:\.\d+)?\b|[A-Za-z_]\w*|\s+|.)/g;

/** A command with the colours of the design. */
@Component({
  selector: 'v-sql',
  host: { class: 'sql code' },
  template: `@for (p of parts(); track $index) {<span [class]="p.look">{{ p.text }}</span>}`,
})
export class Sql {
  readonly text = input.required<string>();
  protected readonly parts = computed(() => {
    let before = '';
    return (this.text().match(PARTS) ?? []).map((text) => {
      let look = '';
      if (WORDS.has(text)) look = 'sql-word';
      else if (/^\d/.test(text)) look = 'sql-number';
      else if (text.startsWith("'")) look = 'sql-text';
      else if (/^["\w]/.test(text) && /^(TABLE|REFERENCES|INTO|FROM|UPDATE)$/.test(before)) look = 'table-name';
      if (text.trim()) before = text;
      return { text, look };
    });
  });
}
