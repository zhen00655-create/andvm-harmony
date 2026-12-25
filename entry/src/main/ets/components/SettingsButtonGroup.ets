// SPDX-License-Identifier: GPL-2.0-only
import { AppPalette, makePalette } from '../theme/Appearance';

@Component
export struct SettingsButtonGroup {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  title: string = '';
  idPrefix: string = '';
  labels: string[] = [];
  ids: string[] = [];
  @Prop current: number = 0;
  @Prop optionCount: number = 3;
  @Prop firstEnabled: number = 0;
  choose: (index: number) => void = () => {};

  private optionWidth(label: string): number {
    return label.length > 3 ? 72 : this.optionCount > 3 ? 42 : 54;
  }

  private groupWidth(): number {
    let width = 0;
    for (const label of this.labels.slice(0, this.optionCount)) width += this.optionWidth(label) + 6;
    return width - 6;
  }

  build() {
    Row({ space: 6 }) {
      Text(this.title).fontSize(15).fontColor(this.palette.foreground).layoutWeight(1)
      Row({ space: 6 }) {
        ForEach(this.labels.slice(0, this.optionCount), (label: string, index: number) => {
          Button(label, { type: ButtonType.Normal }).id(this.idPrefix + (this.ids[index] ?? index.toString()))
            .layoutWeight(this.optionWidth(label)).height(34).padding(0).borderRadius(8)
            .fontSize(14).labelStyle({ maxLines: 1, minFontSize: 11, maxFontSize: 14 })
            .fontWeight(this.current === index ? FontWeight.Medium : FontWeight.Regular)
            .backgroundColor(this.current === index ? this.palette.selected : this.palette.raised)
            .fontColor(this.current === index ? this.palette.selectedText : this.palette.secondary)
            .accessibilitySelected(this.current === index).enabled(index >= this.firstEnabled)
            .onClick(() => this.choose(index))
        })
      }.width('70%').constraintSize({ maxWidth: this.groupWidth() })
    }.width('100%')
  }
}
