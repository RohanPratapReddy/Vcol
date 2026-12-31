import { startApp } from '../../packages/common/frame/start';
import { GitUse } from './git/git';
import { FOR_GIT } from './git/open';
import { VersionUse } from './version';

startApp(FOR_GIT ? GitUse : VersionUse);
