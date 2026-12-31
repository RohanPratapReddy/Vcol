import { provideBrowserGlobalErrorListeners } from '@angular/core';
import { bootstrapApplication } from '@angular/platform-browser';
import { Link } from '../../packages/common/wire/link';
import { Connection } from '../database/src/app/wire/connection';
import { HubApp } from './hub';

// the database app inside talks over the same line as all the others
bootstrapApplication(HubApp, { providers: [provideBrowserGlobalErrorListeners(), { provide: Connection, useExisting: Link }] }).catch((e) => console.error(e));
