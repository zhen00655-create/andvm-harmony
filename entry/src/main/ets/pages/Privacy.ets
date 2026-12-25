import { common } from '@kit.AbilityKit';
import { AppPalette, makePalette } from '../theme/Appearance';
import { PrivacyContent } from '../components/PrivacyContent';
import { readPrivacyPolicy, savePrivacyConsent } from '../privacy/PrivacyPolicy';

@Entry
@Component
struct Privacy {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @State private busy: boolean = false;

  private async accept(): Promise<void> {
    if (this.busy) return;
    this.busy = true;
    try {
      const context = this.getUIContext().getHostContext()!;
      await savePrivacyConsent(context, readPrivacyPolicy(context).version);
      const destination = AppStorage.get<string>('privacyDestination') ?? 'pages/Index';
      await this.getUIContext().getRouter().replaceUrl({ url: destination });
    } catch (_) {
      this.getUIContext().getPromptAction().showToast({ message: '未能保存或打开应用，请重试' });
    } finally {
      this.busy = false;
    }
  }

  private leave(): void {
    const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
    context.terminateSelf().catch(() => {
      this.getUIContext().getPromptAction().showToast({ message: '请从系统最近任务关闭应用' });
    });
  }

  onBackPress(): boolean {
    this.leave();
    return true;
  }

  build() {
    Column({ space: 14 }) {
      Text('欢迎使用鸿舟').fontSize(24).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
      Text('请先阅读隐私政策。位置和麦克风为可选功能，同意本政策不会开启这些权限。')
        .fontSize(14).lineHeight(22).fontColor(this.palette.secondary)
      Scroll() { PrivacyContent() }.layoutWeight(1).width('100%').id('privacy-content')
      Button('同意并继续').id('privacy-accept').width('100%').enabled(!this.busy)
        .backgroundColor(this.palette.accent).fontColor(this.palette.onAccent).onClick(() => this.accept())
      Button('暂不同意，退出应用').id('privacy-decline').width('100%').enabled(!this.busy)
        .backgroundColor(this.palette.raised).fontColor(this.palette.foreground).onClick(() => this.leave())
    }.width('100%').height('100%').padding(24).backgroundColor(this.palette.background)
  }
}
