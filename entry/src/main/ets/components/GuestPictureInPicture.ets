// SPDX-License-Identifier: GPL-2.0-only
import { PiPWindow } from '@kit.ArkUI';
import guest from 'libharmosail.so';
import { setLinuxPipVisible } from '../runtime/LinuxBackground';

@Component
export struct GuestPictureInPicture {
  closed: () => void = () => {};
  private source: XComponentController = new XComponentController();
  private controller?: PiPWindow.PiPController;
  private surfaceId: string = '';
  private disposed: boolean = false;

  private async start(): Promise<void> {
    try {
      const surfaceId = this.source.getXComponentSurfaceId();
      if (!guest.terminalFrameSurface(surfaceId, true)) throw new Error('无法连接来宾画面');
      this.surfaceId = surfaceId;
      const controller = await PiPWindow.create({
        context: this.getUIContext().getHostContext()!,
        componentController: this.source,
        templateType: PiPWindow.PiPTemplateType.VIDEO_LIVE,
        contentWidth: 640, contentHeight: 480
      });
      if (this.disposed) return;
      this.controller = controller;
      controller.on('stateChange', (state: PiPWindow.PiPState, reason: string) => {
        if (this.disposed) return;
        if (state === PiPWindow.PiPState.STOPPED) this.finish(false, true);
        if (state === PiPWindow.PiPState.ERROR) this.failed(reason);
      });
      setLinuxPipVisible(true);
      await controller.startPiP();
      if (!this.disposed) controller.setPiPControlEnabled(PiPWindow.PiPControlType.VIDEO_PLAY_PAUSE, false);
    } catch (error) {
      if (!this.disposed) this.failed(String(error));
    }
  }

  private failed(reason: string): void {
    this.getUIContext().getPromptAction().showToast({ message: '无法打开画中画：' + reason });
    this.finish(true, true);
  }

  private finish(stopWindow: boolean, notify: boolean): void {
    if (this.disposed) return;
    this.disposed = true;
    const controller = this.controller;
    if (controller) {
      controller.off('stateChange');
      if (stopWindow) controller.stopPiP().catch(() => {});
    }
    if (this.surfaceId) guest.terminalFrameSurface(this.surfaceId, false);
    setLinuxPipVisible(false);
    if (notify) this.closed();
  }

  aboutToDisappear(): void {
    this.finish(true, false);
  }

  build() {
    XComponent({ id: 'guest-pip-source', type: XComponentType.SURFACE, controller: this.source })
      .width('100%').aspectRatio(4 / 3).hitTestBehavior(HitTestMode.None)
      .onLoad(() => this.start())
  }
}
