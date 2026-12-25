import { appTasks, OhosAppContext, OhosPluginId } from '@ohos/hvigor-ohos-plugin';
import { hvigor } from '@ohos/hvigor';
import { existsSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

hvigor.getRootNode().afterNodeEvaluate(node => {
  const context = node.getContext(OhosPluginId.OHOS_APP_PLUGIN) as OhosAppContext;
  const file = join(node.getNodePath(), '.local',
    context.getBuildMode() === 'release' ? 'release-signing.json' : 'debug-signing.json');
  if (!existsSync(file)) return;
  const profile = context.getBuildProfileOpt();
  if (profile.app.signingConfigs?.length) return;
  profile.app.signingConfigs = JSON.parse(readFileSync(file, 'utf8'));
  context.setBuildProfileOpt(profile);
});
export default { system: appTasks, plugins: [] };
