import { AppPalette, makePalette } from '../theme/Appearance';
import { PolicySection, readPrivacyPolicy } from '../privacy/PrivacyPolicy';

@Component
export struct PrivacyContent {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @State private heading: string = '';
  @State private information: string = '';
  @State private sections: PolicySection[] = [];
  @State private error: boolean = false;

  aboutToAppear(): void {
    this.load();
  }

  private load(): void {
    try {
      const policy = readPrivacyPolicy(this.getUIContext().getHostContext()!);
      this.heading = policy.title;
      this.information = '更新／生效日期：' + policy.version + '\n开发者：' + policy.operator +
        '\n隐私联系邮箱：' + policy.contact;
      this.sections = policy.sections;
      this.error = false;
    } catch (_) {
      this.error = true;
    }
  }

  build() {
    Column({ space: 16 }) {
      if (this.error) {
        Text('无法读取随包隐私政策，请重试。').fontColor(this.palette.warning)
        Button('重试').onClick(() => this.load())
      } else {
        Text(this.heading).fontSize(22).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground).width('100%')
        Text(this.information).fontSize(14).lineHeight(22).fontColor(this.palette.secondary)
          .copyOption(CopyOptions.LocalDevice).width('100%')
        ForEach(this.sections, (section: PolicySection) => {
          Text(section.title).fontSize(17).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground).width('100%')
          Text(section.body).fontSize(14).lineHeight(23).fontColor(this.palette.secondary)
            .copyOption(CopyOptions.LocalDevice).width('100%')
        }, (section: PolicySection) => section.title)
      }
    }.width('100%').alignItems(HorizontalAlign.Start)
  }
}
