import { AppPalette, makePalette } from '../theme/Appearance';
import { abilityAccessCtrl } from '@kit.AbilityKit';
import { geoLocationManager } from '@kit.LocationKit';
import guest from 'libharmosail.so';

@Component
export struct GuestLocation {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @Prop @Watch('sync') powered: boolean = false;
  @StorageLink('umlForeground') @Watch('sync') foreground: boolean = false;
  @State sharing: boolean = false;
  @State asking: boolean = false;
  private attached: boolean = false;
  private callback?: (location: geoLocationManager.Location) => void;
  private generation: number = 0;
  private pendingRemoval: boolean = false;

  aboutToAppear(): void {
    this.attached = true;
  }

  aboutToDisappear(): void {
    this.attached = false;
    this.stop();
  }

  private stop(): void {
    this.generation++;
    guest.terminalClearLocation();
    if (this.callback !== undefined) {
      this.pendingRemoval = true;
      try {
        geoLocationManager.off('locationChange', this.callback);
        this.callback = undefined;
        this.pendingRemoval = false;
      } catch (_) {
        // Keep the registration so the next transition can retry removing it.
      }
    }
  }

  private sync(): void {
    if (!this.attached || !this.foreground || !this.sharing || !this.powered) {
      this.stop();
      return;
    }
    if (this.pendingRemoval) this.stop();
    if (this.callback !== undefined) return;
    const token = this.getUIContext().getHostContext()?.applicationInfo.accessTokenId;
    if (token === undefined) return;
    const manager = abilityAccessCtrl.createAtManager();
    const granted = abilityAccessCtrl.GrantStatus.PERMISSION_GRANTED;
    let approximate = true;
    try {
      if (manager.checkAccessTokenSync(token, 'ohos.permission.APPROXIMATELY_LOCATION') !== granted) {
        this.sharing = false;
        this.stop();
        return;
      }
      approximate = manager.checkAccessTokenSync(token, 'ohos.permission.LOCATION') !== granted;
    } catch (_) {
      this.sharing = false;
      return;
    }
    const registration = ++this.generation;
    const receive = (fix: geoLocationManager.Location): void => {
      if (registration !== this.generation || !this.foreground || !this.sharing || !this.powered) return;
      try {
        if (manager.checkAccessTokenSync(token, 'ohos.permission.APPROXIMATELY_LOCATION') !== granted) {
          this.sharing = false;
          this.stop();
          return;
        }
        const currentApproximate = manager.checkAccessTokenSync(token, 'ohos.permission.LOCATION') !== granted;
        if (currentApproximate !== approximate) {
          this.stop();
          this.sync();
          return;
        }
        guest.terminalReportLocation(fix.latitude, fix.longitude, fix.accuracy, fix.timeStamp, approximate);
      } catch (_) {
        this.sharing = false;
        this.stop();
      }
    };
    try {
      geoLocationManager.on('locationChange', {
        scenario: geoLocationManager.LocationRequestScenario.DAILY_LIFE_SERVICE, timeInterval: 1
      }, receive);
      this.callback = receive;
    } catch (_) {
      this.sharing = false;
      this.getUIContext().getPromptAction().showToast({ message: '系统定位服务不可用' });
    }
  }

  private async toggle(): Promise<void> {
    if (this.sharing) {
      this.sharing = false;
      this.stop();
      return;
    }
    const context = this.getUIContext().getHostContext();
    if (context === undefined || this.asking) return;
    this.asking = true;
    try {
      const result = await abilityAccessCtrl.createAtManager().requestPermissionsFromUser(context,
        ['ohos.permission.APPROXIMATELY_LOCATION', 'ohos.permission.LOCATION']);
      if (!this.attached) return;
      const coarse = result.permissions.indexOf('ohos.permission.APPROXIMATELY_LOCATION');
      this.sharing = coarse >= 0 && result.authResults[coarse] === abilityAccessCtrl.GrantStatus.PERMISSION_GRANTED;
      if (this.sharing) this.sync();
      else this.getUIContext().getPromptAction().showToast({ message: '位置权限未开启' });
    } catch (_) {
      if (this.attached) this.getUIContext().getPromptAction().showToast({ message: '未能获取位置权限' });
    } finally {
      this.asking = false;
    }
  }

  build() {
    Button(this.sharing ? '位置共享 · 开' : '位置共享 · 关').id('uml-location').fontSize(14).height(42).borderRadius(9).backgroundColor(this.palette.raised).fontColor(this.palette.foreground)
      .enabled(!this.asking).onClick(() => this.toggle())
  }
}
