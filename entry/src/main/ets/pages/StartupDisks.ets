import { AppPalette, makePalette } from '../theme/Appearance';
import { StarterSelector } from '../components/StarterSelector';

PersistentStorage.persistProp<number>('umlBootMemory', 0);

@Entry
@Component
struct StartupDisks {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @StorageLink('umlBootMemory') nextMemory: number = 0;

  build() {
    Column({ space: 12 }) {
      Text('选择启动系统').fontSize(24).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
      StarterSelector({ filesDir: this.getUIContext().getHostContext()!.filesDir, beforeBoot: true })
      Button(this.nextMemory === 0 ? '内存 · 默认' : '内存 · ' + this.nextMemory + ' MiB')
        .id('uml-memory').fontSize(13).bindMenu([
          { value: '下次启动使用默认内存', action: () => { this.nextMemory = 0; } }
        ])
    }.alignItems(HorizontalAlign.Start).width('100%').height('100%').padding(16).backgroundColor(this.palette.background)
  }
}
