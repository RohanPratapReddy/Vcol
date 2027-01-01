import { bootstrapApplication } from '@angular/platform-browser';
import { provideBrowserGlobalErrorListeners } from '@angular/core';
import { Link } from '../../../packages/common/wire/link';
import { App } from './app/app';
import { Connection } from './app/wire/connection';

// the viewers of the other apps talk over the same line
bootstrapApplication(App, { providers: [provideBrowserGlobalErrorListeners(), { provide: Connection, useExisting: Link }] }).catch((e) => console.error(e));
