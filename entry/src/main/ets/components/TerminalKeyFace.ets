// SPDX-License-Identifier: GPL-2.0-only
import { AppPalette, makePalette } from '../theme/Appearance';

@Component
export struct TerminalKeyFace {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @Prop label: string;
  @Prop faceHeight: number;
  @Prop font: number;
  @Prop keyboardSwitch: boolean = false;
  @Prop virtual: boolean = false;
  @Prop selected: boolean = false;
  @Prop locked: boolean = false;
  @State private pressed: boolean = false;

  private ink(): string {
    return this.selected || this.pressed ? this.palette.selectedText : this.palette.secondary;
  }

  private touch(event: TouchEvent): void {
    if (event.type === TouchType.Down) this.pressed = true;
    if (event.type === TouchType.Up || event.type === TouchType.Cancel) this.pressed = false;
  }

  build() {
    // The button owns the full hit target. Only tint the inset key face.
    Stack() {
      Stack({ alignContent: Alignment.TopEnd }) {
        Row({ space: 1 }) {
          if (this.keyboardSwitch) {
            SymbolGlyph($r('sys.symbol.keyboard')).fontSize(this.font + 5).fontColor([this.ink()])
            SymbolGlyph($r('sys.symbol.arrow_left_arrow_right')).fontSize(this.font).fontColor([this.ink()])
          } else {
            Text(this.label).fontWeight(FontWeight.Medium).maxLines(1)
              .fontSize(this.font).minFontSize(8).maxFontSize(this.font).fontColor(this.ink())
          }
        }.justifyContent(FlexAlign.Center).width('100%').height('100%')
        if (this.locked) {
          Circle().width(4).height(4).fill(this.palette.accent).margin({ top: 3, right: 3 })
        }
      }.width('100%').height(this.faceHeight).borderRadius(6)
        .backgroundColor(this.selected ? this.palette.selected : (this.virtual ? this.palette.raised : this.palette.surface))
        .colorBlend(this.pressed ? '#33' + this.palette.accent.substring(1) : Color.Transparent)
        .hitTestBehavior(HitTestMode.None)
    }.width('100%').height('100%').accessibilityLevel('no-hide-descendants')
      .onTouch((event: TouchEvent) => this.touch(event))
  }
}
