import { applyAppearance, refreshAppearance, initializeAppearance } from '../theme/Appearance';
import { UIAbility, Want, Configuration, ConfigurationConstant, AbilityConstant } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { beginLinuxBackground, cancelLinuxBackground, returnToLinuxForeground } from '../runtime/LinuxBackground';
import guest from 'libharmosail.so';
import { hasPrivacyConsent } from '../privacy/PrivacyPolicy';

export default class EntryAbility extends UIAbility {
  private page: string = 'pages/AndVmHome';

  onCreate(want: Want): void {
    initializeAppearance(this.context);
    AppStorage.setOrCreate<boolean>('umlMicWanted', false);
    const backend = String(want.parameters?.backend ?? '');
    if (backend === 'console') {
      this.page = 'pages/UmlBoot';
    } else if (backend === 'disks') {
      this.page = 'pages/StartupDisks';
    } else {
      this.page = 'pages/AndVmHome';
    }
    AppStorage.setOrCreate<boolean>('umlTestStartSpace', want.parameters?.startSpaceTest === 'on');
    AppStorage.setOrCreate<boolean>('umlCheckpoint', backend === 'checkpoint');
    const challenge = String(want.parameters?.challenge ?? '');
    if (/^[0-9a-f]{8}$/.test(challenge)) {
      AppStorage.setOrCreate<number>('umlChallenge', parseInt(challenge, 16));
    }
  }
  onWindowStageCreate(stage: window.WindowStage): void {
    AppStorage.setOrCreate<string>('privacyDestination', this.page);
    stage.loadContent(hasPrivacyConsent(this.context) ? this.page : 'pages/Privacy').then(async () => {
      applyAppearance(this.context);
    }, (error: Error) => {
      hilog.error(0x1001, 'HarmoSail', 'Page load failed: %{public}s', error.message);
    }).catch((error: Error) => hilog.warn(0x1001, 'HarmoSail', 'System bar appearance: %{public}s', error.message));
  }
  onConfigurationUpdate(config: Configuration): void {
    const mode = config.colorMode ?? this.context.config.colorMode;
    refreshAppearance(this.context, mode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK);
  }
  onForeground(): void {
    returnToLinuxForeground();
    guest.terminalSessionVisible(true);
    AppStorage.setOrCreate<boolean>('umlForeground', true);
  }
  onMemoryLevel(level: AbilityConstant.MemoryLevel): void {
    guest.terminalMemoryPressure(level === AbilityConstant.MemoryLevel.MEMORY_LEVEL_CRITICAL);
  }
  onBackground(): void {
    guest.terminalSessionVisible(false);
    AppStorage.setOrCreate<boolean>('umlForeground', false);
    guest.terminalSetMicrophone(false);
    guest.terminalClearLocation();
    beginLinuxBackground(guest.terminalRunning() && !guest.terminalSleeping());
  }
  onDestroy(): void {
    cancelLinuxBackground();
    guest.terminalStop();
    guest.stop();
  }
}
