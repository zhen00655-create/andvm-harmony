import { common } from '@kit.AbilityKit';
import { preferences } from '@kit.ArkData';
import { util } from '@kit.ArkTS';

export interface PolicySection {
  title: string;
  body: string;
}

export interface PrivacyPolicy {
  version: string;
  title: string;
  operator: string;
  contact: string;
  sections: PolicySection[];
}

export function readPrivacyPolicy(context: common.Context): PrivacyPolicy {
  const data = context.resourceManager.getRawFileContentSync('privacy-policy.json');
  const policy = JSON.parse(util.TextDecoder.create('UTF-8').decodeToString(data)) as PrivacyPolicy;
  if (!policy.version || !policy.operator || !policy.contact || !policy.sections?.length) {
    throw new Error('隐私政策未配置完整');
  }
  return policy;
}

export function hasPrivacyConsent(context: common.Context): boolean {
  try {
    const policy = readPrivacyPolicy(context);
    return preferences.getPreferencesSync(context, { name: 'harmosail-privacy' })
      .getSync('acceptedVersion', '') === policy.version;
  } catch (_) {
    return false;
  }
}

export async function savePrivacyConsent(context: common.Context, version: string): Promise<void> {
  const saved = preferences.getPreferencesSync(context, { name: 'harmosail-privacy' });
  const previous = saved.getSync('acceptedVersion', '');
  saved.putSync('acceptedVersion', version);
  try {
    await saved.flush();
  } catch (error) {
    saved.putSync('acceptedVersion', previous);
    throw new Error('无法保存隐私选择');
  }
}
