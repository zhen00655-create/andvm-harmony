import { AppPalette, makePalette } from '../theme/Appearance';
// SPDX-License-Identifier: GPL-2.0-only
import { bundleManager, common } from '@kit.AbilityKit';
import { util } from '@kit.ArkTS';
import guest from 'libharmosail.so';
import { PrivacyContent } from './PrivacyContent';
import { savePrivacyConsent } from '../privacy/PrivacyPolicy';
import { cancelLinuxBackground } from '../runtime/LinuxBackground';

interface LicenseFile {
  path: string;
  name: string;
}

@Component
export struct SettingsAbout {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @Link page: string;
  @State private version: string = '';
  @State private licenses: LicenseFile[] = [];
  @State private licenseTitle: string = '';
  @State private licenseText: string = '';
  @State private licenseError: boolean = false;
  @State private inventoryError: boolean = false;
  private selectedPath: string = '';

  aboutToAppear(): void {
    bundleManager.getBundleInfoForSelf(bundleManager.BundleFlag.GET_BUNDLE_INFO_DEFAULT)
      .then((info: bundleManager.BundleInfo) => { this.version = info.versionName + ' (' + info.versionCode + ')'; })
      .catch(() => { this.version = '版本信息暂不可用'; });
    this.loadInventory();
  }

  private async loadInventory(): Promise<void> {
    const manager = this.getUIContext().getHostContext()!.resourceManager;
    const files: LicenseFile[] = [];
    this.inventoryError = false;
    for (const dir of ['', 'native-licenses']) {
      try {
        const names = await manager.getRawFileList(dir);
        names.sort().forEach((name: string) => {
          if (/\.(txt|md)$/i.test(name) && /license|licence|copying|copyright|notice/i.test(name)) {
            files.push({ path: dir ? dir + '/' + name : name,
              name: name.replace(/\.(txt|md)$/i, '').replace(/-/g, ' · ') });
          }
        });
      } catch (_) { this.inventoryError = true; }
    }
    this.licenses = files;
  }

  private async readLicense(file: LicenseFile): Promise<void> {
    this.selectedPath = file.path;
    this.licenseTitle = file.name;
    this.licenseText = '正在读取…';
    this.licenseError = false;
    this.page = 'license';
    try {
      const bytes = await this.getUIContext().getHostContext()!.resourceManager.getRawFileContent(file.path);
      if (this.selectedPath === file.path) this.licenseText = util.TextDecoder.create('UTF-8').decodeToString(bytes);
    } catch (_) {
      this.licenseText = '无法读取这份随包声明，请重试或在源码仓库查看。';
      this.licenseError = true;
    }
  }

  private open(url: string): void {
    const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
    context.openLink(url).catch(() => {
      this.getUIContext().getPromptAction().showToast({ message: '无法打开链接，请稍后重试' });
    });
  }

  private withdraw(): void {
    this.getUIContext().showAlertDialog({
      title: '撤回同意并退出',
      message: '这会结束当前 Linux 会话。请先保存文件并在终端执行 sync；已保存的磁盘不会删除，下次打开需重新阅读同意。',
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: { value: '撤回并退出', action: async () => {
        const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
        try {
          await savePrivacyConsent(context, '');
          guest.terminalSetMicrophone(false);
          guest.terminalClearLocation();
          AppStorage.setOrCreate<boolean>('umlForeground', false);
          cancelLinuxBackground();
          guest.terminalStop();
          guest.stop();
          await this.getUIContext().getRouter().replaceUrl({ url: 'pages/Privacy' });
          await context.terminateSelf();
        } catch (_) {
          this.getUIContext().getPromptAction().showToast({ message: '操作未完成，请重试或关闭应用' });
        }
      } }
    });
  }

  @Builder
  linkRow(title: string, subtitle: string, id: string, action: () => void) {
    Button() {
      Row({ space: 12 }) {
        Column({ space: 5 }) {
          Text(title).fontSize(16).fontColor(this.palette.foreground).width('100%')
          Text(subtitle).fontSize(12).fontColor(this.palette.muted).width('100%')
        }.layoutWeight(1).alignItems(HorizontalAlign.Start)
        Text('›').fontSize(22).fontColor(this.palette.muted)
      }.width('100%').padding(14)
    }.id(id).width('100%').type(ButtonType.Normal).borderRadius(12)
      .backgroundColor(this.palette.raised).onClick(action)
  }

  build() {
    Column({ space: 14 }) {
      if (this.page === 'about') {
        Image(this.palette.dark ? $r('app.media.logo_white') : $r('app.media.logo_black')).width(64).height(64).borderRadius(16).accessibilityLevel('no')
        Text('鸿舟').fontSize(25).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
        Text(this.version).id('about-version').fontSize(13).fontColor(this.palette.muted)
        Text('灵感来源于 imxieyi 的 Kernarium，在鸿蒙上运行 Linux。感谢上游作者与所有开源贡献者。')
          .fontSize(14).fontColor(this.palette.secondary).width('100%').lineHeight(22)
        this.linkRow('隐私政策', '离线查看信息处理说明、权限用途与联系方式', 'about-privacy',
          () => { this.page = 'privacy'; })
        this.linkRow('开源仓库', 'GitHub · 源代码', 'about-source',
          () => this.open('https://github.com/GaryChangCN/HarmoSail'))
        this.linkRow('项目官网', '使用说明与项目介绍', 'about-website',
          () => this.open('https://harmosail.garychang.cn/'))
        this.linkRow('Kernarium', 'imxieyi/Kernarium', 'about-upstream',
          () => this.open('https://github.com/imxieyi/Kernarium'))
        this.linkRow('第三方开源软件', '离线查看随包许可证与版权声明', 'about-licenses',
          () => { this.page = 'licenses'; })
        this.linkRow('许可证与分发说明', '鸿舟 · GPL-2.0-only；各组件适用各自许可', 'about-distribution',
          () => this.open('https://github.com/GaryChangCN/HarmoSail/blob/main/docs/third-party.md'))
      } else if (this.page === 'privacy') {
        PrivacyContent()
        Button('撤回同意并退出').id('privacy-withdraw').width('100%')
          .backgroundColor(this.palette.raised).fontColor(this.palette.foreground).onClick(() => this.withdraw())
      } else if (this.page === 'licenses') {
        Text('以下声明直接读取自当前安装包，可离线查看与复制。').fontSize(14).fontColor(this.palette.secondary).width('100%')
        ForEach(this.licenses, (file: LicenseFile) => {
          this.linkRow(file.name, '许可证 / 版权与署名', 'license-' + file.path.replace(/[^a-zA-Z0-9]/g, '-'),
            () => { this.readLicense(file); })
        }, (file: LicenseFile) => file.path)
        if (this.inventoryError || this.licenses.length === 0) {
          Text('部分随包声明未能读取。').fontColor(this.palette.warning)
          Button('重新读取').onClick(() => this.loadInventory())
        }
        Text('Debian、Weston 及发行版软件包的完整声明位于 Linux 内的 /usr/share/doc/<包名>/copyright。Node.js 与随附 npm 的声明位于 /usr/local/lib/nodejs/LICENSE。DeepSeek Harness 及其依赖清单位于 /opt/harmosail/harness/DEPENDENCIES.json，完整声明位于同目录的 THIRD-PARTY-NOTICES.txt。')
          .id('license-guest-notices').fontSize(13).lineHeight(21).fontColor(this.palette.secondary).copyOption(CopyOptions.LocalDevice)
        Text('查看声明不代表组合二进制已满足再分发条件。项目当前仅公开源码；各组件许可与对应源码要求详见分发说明。')
          .fontSize(13).lineHeight(21).fontColor(this.palette.secondary)
      } else if (this.page === 'license') {
        Text(this.licenseTitle).fontSize(17).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground).width('100%')
        Text(this.licenseText).id('license-text').fontSize(13).lineHeight(20).fontColor(this.palette.secondary)
          .copyOption(CopyOptions.LocalDevice).width('100%')
        if (this.licenseError) {
          Button('重试').onClick(() => this.readLicense({ path: this.selectedPath, name: this.licenseTitle }))
        }
      }
    }.width('100%').alignItems(HorizontalAlign.Start)
  }
}
