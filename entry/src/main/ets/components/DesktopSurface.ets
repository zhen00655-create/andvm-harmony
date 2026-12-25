// SPDX-License-Identifier: GPL-2.0-only
@Component
export struct DesktopSurface {
  ready: (id: string) => void = () => {};
  removed: (id: string) => void = () => {};
  private controller: XComponentController = new XComponentController();
  private surfaceId: string = '';

  aboutToDisappear(): void {
    if (this.surfaceId) this.removed(this.surfaceId);
  }

  build() {
    XComponent({ id: 'desktop-scanout', type: XComponentType.TEXTURE, controller: this.controller })
      .width('100%').height('100%').hitTestBehavior(HitTestMode.None)
      .onLoad(() => {
        this.surfaceId = this.controller.getXComponentSurfaceId();
        if (this.surfaceId && this.surfaceId !== '0') this.ready(this.surfaceId);
      })
  }
}
