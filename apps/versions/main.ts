import { startApp } from '../../packages/common/frame/start';
import { FOR_GIT } from './git/open';
import { VersionUse } from './version';

// most people never open the window for code: it is loaded when it is wanted
if (FOR_GIT) void import('./git/git').then((m) => startApp(m.GitUse));
else startApp(VersionUse);
