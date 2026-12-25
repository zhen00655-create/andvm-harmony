import { AppPalette, makePalette } from '../theme/Appearance';
import { abilityAccessCtrl } from '@kit.AbilityKit';
import guest from 'libharmosail.so';

AppStorage.setOrCreate<boolean>('umlMicWanted', false);

@Component
export struct GuestMicrophone {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @StorageLink('umlMicWanted') @Watch('sync') wanted: boolean = false;
  @StorageLink('umlForeground') @Watch('sync') foreground: boolean = false;
  @State microphoneOn: boolean = false;
  @State asking: boolean = false;
  private attached: boolean = false;

  aboutToAppear(): void {
    this.attached = true;
    this.sync();
  }

  aboutToDisappear(): void {
    this.attached = false;
    this.wanted = false;
    guest.terminalSetMicrophone(false);
  }

  private sync(): void {
    this.microphoneOn = guest.terminalSetMicrophone(this.attached && this.foreground && this.wanted);
    if (this.attached && this.foreground && this.wanted && !this.microphoneOn) this.wanted = false;
  }

  private async toggle(): Promise<void> {
    if (this.microphoneOn) {
      this.wanted = false;
      return;
    }
    const context = this.getUIContext().getHostContext();
    if (this.asking || context === undefined) return;
    this.asking = true;
    try {
      const result = await abilityAccessCtrl.createAtManager().requestPermissionsFromUser(context,
        ['ohos.permission.MICROPHONE']);
      if (!this.attached) return;
      this.wanted = result.authResults.length === 1 &&
        result.authResults[0] === abilityAccessCtrl.GrantStatus.PERMISSION_GRANTED;
      if (!this.wanted) this.getUIContext().getPromptAction().showToast({ message: '麦克风权限未开启' });
    } catch (_) {
      if (this.attached) this.getUIContext().getPromptAction().showToast({ message: '未能获取麦克风权限' });
    } finally {
      this.asking = false;
    }
  }

  build() {
    Button(this.microphoneOn ? '麦克风 · 开' : '麦克风 · 关').id('uml-microphone').fontSize(14).height(42).borderRadius(9).backgroundColor(this.palette.raised).fontColor(this.palette.foreground)
      .enabled(!this.asking).onClick(() => this.toggle())
  }
}
