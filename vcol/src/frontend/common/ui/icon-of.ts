import { Kind, kindOf } from '../data';
import type { IconName } from './icons';

const SIGNS: Readonly<Record<Kind, IconName>> = {
  picture: 'pic', sound: 'sound', film: 'film', table: 'tab', text: 'text', markdown: 'mark', document: 'doc', pdf: 'doc', slides: 'slide', sheet: 'grid', program: 'code', database: 'db', packed: 'pack', vcol: 'db', other: 'doc',
};
export const iconOf = (name: string): IconName => SIGNS[kindOf(name)];
