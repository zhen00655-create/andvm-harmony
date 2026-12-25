// SPDX-License-Identifier: GPL-2.0-only
import { PiPWindow, BuilderNode, NodeController, FrameNode, UIContext } from '@kit.ArkUI';
import { setLinuxPipVisible } from '../runtime/LinuxBackground';

interface Preview {
  text: string;
  name: string;
  foreground: string;
  background: string;
  scroller: Scroller;
}

@Builder
function terminalPreview(value: Preview) {
  Column({ space: 6 }) {
    Text(value.name).fontSize(12).fontWeight(FontWeight.Bold).fontColor(value.foreground).width('100%')
    Scroll(value.scroller) {
      Text(value.text).fontSize(11).fontFamily('monospace').fontColor(value.foreground)
        .width('100%')
    }.layoutWeight(1).width('100%').align(Alignment.BottomStart)
  }.padding(12).width('100%').height('100%').backgroundColor(value.background)
}

class TerminalPreviewController extends NodeController {
  private node?: BuilderNode<[Preview]>;
  scroller: Scroller = new Scroller();
  private scrollTimer: number = -1;
  value: Preview = { text: '', name: '终端', foreground: '#FFFFFF', background: '#111111', scroller: this.scroller };
  makeNode(context: UIContext): FrameNode | null {
    this.node = new BuilderNode<[Preview]>(context);
    this.node.build(wrapBuilder(terminalPreview), this.value);
    this.refresh(this.value);
    return this.node.getFrameNode();
  }
  refresh(value: Preview): void {
    this.value = value;
    if (!this.node) return;
    this.node.update(value);
    if (this.scrollTimer >= 0) clearTimeout(this.scrollTimer);
    this.scrollTimer = setTimeout(() => { this.scrollTimer = -1; this.scroller.scrollEdge(Edge.Bottom); }, 0);
  }
  release(): void {
    if (this.scrollTimer >= 0) clearTimeout(this.scrollTimer);
    this.node?.dispose(); this.node = undefined;
  }
}

@Component
export struct TerminalPictureInPicture {
  @Prop @Watch('refresh') text: string = '';
  @Prop @Watch('refresh') name: string = '终端';
  @Prop @Watch('refresh') foreground: string = '#FFFFFF';
  @Prop @Watch('refresh') canvasColor: string = '#111111';
  closed: () => void = () => {};
  private source: XComponentController = new XComponentController();
  private preview: TerminalPreviewController = new TerminalPreviewController();
  private controller?: PiPWindow.PiPController;
  private disposed: boolean = false;

  private refresh(): void {
    this.preview.refresh({ text: this.text, name: this.name, foreground: this.foreground, background: this.canvasColor, scroller: this.preview.scroller });
  }

  private async start(): Promise<void> {
    try {
      this.refresh();
      const controller = await PiPWindow.create({
        context: this.getUIContext().getHostContext()!, componentController: this.source,
        templateType: PiPWindow.PiPTemplateType.VIDEO_LIVE, contentWidth: 640, contentHeight: 480,
        customUIController: this.preview
      });
      if (this.disposed) { controller.stopPiP().catch(() => {}); return; }
      this.controller = controller;
      controller.on('stateChange', (state: PiPWindow.PiPState) => {
        if (state === PiPWindow.PiPState.STOPPED || state === PiPWindow.PiPState.ERROR) this.finish(true);
      });
      await controller.startPiP();
      if (!this.disposed) {
        setLinuxPipVisible(true);
        controller.setPiPControlEnabled(PiPWindow.PiPControlType.VIDEO_PLAY_PAUSE, false);
      }
    } catch (_) {
      if (!this.disposed) this.getUIContext().getPromptAction().showToast({ message: '无法打开终端小窗，请使用鸿蒙系统小窗' });
      this.finish(true);
    }
  }

  private finish(notify: boolean): void {
    if (this.disposed) return;
    this.disposed = true;
    this.controller?.off('stateChange');
    this.controller?.stopPiP().catch(() => {});
    this.preview.release();
    setLinuxPipVisible(false);
    if (notify) this.closed();
  }

  aboutToDisappear(): void { this.finish(false); }
  build() {
    // Only a PiP anchor: never attaches a guest GPU surface or requests a desktop.
    XComponent({ id: 'terminal-pip-source', type: XComponentType.SURFACE, controller: this.source })
      .width(1).height(1).hitTestBehavior(HitTestMode.None).accessibilityLevel('no')
      .onLoad(() => this.start())
  }
}
