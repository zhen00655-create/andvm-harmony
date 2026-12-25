// SPDX-License-Identifier: GPL-2.0-only
import { SettingsButtonGroup } from './SettingsButtonGroup';
import { TerminalKeyFace } from './TerminalKeyFace';
import { AppPalette, makePalette } from '../theme/Appearance';
import { defaultShortcuts, shortcutsPerRow, shortcutLimit, availableShortcuts,
  shortcutLabel, shortcutList, placeShortcut, keyHeight, keyFont } from '../input/TerminalShortcuts';

const layouts = ['compact', 'full', 'auto'];

@Component
export struct ShortcutSettings {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @StorageLink('terminalShortcuts') saved: string = defaultShortcuts;
  @StorageLink('terminalKeyboardLayout') keyboardLayout: string = 'compact';
  @StorageLink('terminalKeySize') keySize: number = 1;
  @State private keys: string[] = [];
  @State private dragging: string = '';
  @State private target: number = -1;

  aboutToAppear(): void {
    this.keys = shortcutList(this.saved);
  }

  private save(next: string[]): void {
    this.keys = next;
    this.saved = next.join(' ');
  }

  private place(name: string, index: number): void {
    if (this.keys.length >= shortcutLimit && !this.keys.includes(name)) {
      this.getUIContext().getPromptAction().showToast({ message: '两行已满，请先移除一个快捷键' });
    } else {
      this.save(placeShortcut(this.keys, name, index));
    }
  }

  private remove(name: string): void {
    this.save(this.keys.filter((key: string) => key !== name));
  }

  private start(name: string): DragItemInfo {
    this.dragging = name;
    return { extraInfo: name };
  }

  private end(): void {
    this.dragging = '';
    this.target = -1;
  }

  private drop(index: number): void {
    if (!this.dragging) return;
    this.place(this.dragging, index);
    this.end();
  }

  @Builder
  slot(index: number) {
    Button({ type: ButtonType.Normal, stateEffect: false }) {
      if (this.keys[index]) {
        TerminalKeyFace({ label: shortcutLabel(this.keys[index]), keyboardSwitch: this.keys[index] === 'Switch',
          faceHeight: keyHeight(this.keySize) - 8, font: keyFont(this.keySize), selected: this.target === index })
      } else {
        Row().width('100%').height(keyHeight(this.keySize) - 8).borderRadius(6)
          .border({ width: 1, color: this.target === index ? this.palette.accent : this.palette.border })
      }
    }.id('shortcut-slot-' + index).layoutWeight(1).height(keyHeight(this.keySize)).padding({ left: 2, right: 2 })
      .backgroundColor(Color.Transparent).borderRadius(6)
      .accessibilityText(this.keys[index] ? '移除 ' + shortcutLabel(this.keys[index]) : '空位')
      .onClick(() => { if (this.keys[index]) this.remove(this.keys[index]); })
      .draggable(!!this.keys[index])
      .onDragStart(() => this.start(this.keys[index]))
      .onDragEnd(() => this.end())
      .onDragEnter(() => { if (this.dragging) this.target = index; })
      .onDragLeave(() => { if (this.target === index) this.target = -1; })
      .onDrop(() => this.drop(index))
  }

  @Builder
  previewRow(offset: number) {
    Row() {
      ForEach([0, 1, 2, 3, 4, 5, 6, 7], (index: number) => {
        this.slot(offset + index)
      })
    }.width('100%')
  }

  @Builder
  choice(name: string) {
    Button({ type: ButtonType.Normal, stateEffect: false }) {
      TerminalKeyFace({ label: shortcutLabel(name), keyboardSwitch: name === 'Switch',
        faceHeight: keyHeight(this.keySize) - 8, font: keyFont(this.keySize) })
    }.id('shortcut-add-' + name).width('12.5%').height(keyHeight(this.keySize))
      .padding({ left: 2, right: 2 }).borderRadius(6).backgroundColor(Color.Transparent)
      .accessibilityText('添加 ' + (name === 'Switch' ? '切换键盘' : shortcutLabel(name)))
      .onClick(() => this.place(name, this.keys.length))
      .draggable(true).onDragStart(() => this.start(name)).onDragEnd(() => this.end())
  }

  private remaining(): string[] {
    return availableShortcuts.filter((key: string) => !this.keys.includes(key));
  }

  build() {
    Column({ space: 10 }) {
      Row({ space: 8 }) {
        Text('当前快捷键').fontSize(15).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
        Text(this.keys.length + ' / ' + shortcutLimit).fontSize(12).fontColor(this.palette.muted)
        Blank()
        Button('恢复默认', { type: ButtonType.Normal }).id('shortcut-reset').height(34).padding(0)
          .fontColor(this.palette.accent).fontSize(14).backgroundColor(Color.Transparent)
          .onClick(() => { this.save(shortcutList(defaultShortcuts)); this.keySize = 1; this.keyboardLayout = 'compact'; })
      }.width('100%')
      Column() {
        this.previewRow(0)
        if (this.keys.length > shortcutsPerRow ||
          (this.keys.length === shortcutsPerRow && this.dragging && !this.keys.includes(this.dragging))) {
          this.previewRow(shortcutsPerRow)
        }
      }.width('100%').padding(4).backgroundColor(this.palette.canvas).borderRadius(12)
        .id('shortcut-preview').onDrop(() => this.drop(this.keys.length))
      Scroll() {
        Column({ space: 16 }) {
          Text('备选按键').fontSize(15).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
          Flex({ wrap: FlexWrap.Wrap }) {
            ForEach(this.remaining(), (name: string) => {
              this.choice(name)
            }, (name: string) => name)
          }.width('100%').padding(4).backgroundColor(this.palette.canvas).borderRadius(12)
            .onDrop(() => {
              if (this.keys.includes(this.dragging)) this.remove(this.dragging);
              this.end();
            })
          SettingsButtonGroup({ title: '虚拟键盘', idPrefix: 'shortcut-layout-', labels: ['精简', '完整', '自动'],
            current: layouts.indexOf(this.keyboardLayout),
            choose: (index: number) => { this.keyboardLayout = layouts[index]; } })
          SettingsButtonGroup({ title: '按键大小', idPrefix: 'shortcut-size-', labels: ['小', '中', '大'],
            current: this.keySize, choose: (index: number) => { this.keySize = index; } })
        }.width('100%').alignItems(HorizontalAlign.Start).padding({ top: 6, bottom: 32 })
      }.id('shortcut-options').width('100%').layoutWeight(1).align(Alignment.TopStart)
    }.width('100%').layoutWeight(1).alignItems(HorizontalAlign.Start)
      .padding({ left: 20, right: 20, top: 14 })
  }
}
