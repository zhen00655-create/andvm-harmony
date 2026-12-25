import { AppPalette, makePalette } from '../theme/Appearance';
import { KeyboardAvoidMode } from '@kit.ArkUI';
import guest from 'libharmosail.so';
import { util } from '@kit.ArkTS';

@Entry
@Component
struct Index {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @State transcript: string = '';
  @State command: string = '';
  @State active: boolean = false;
  @State loading: boolean = false;
  @State status: string = '已关闭';
  private timer: number = -1;
  private decoder: util.TextDecoder = util.TextDecoder.create('UTF-8');
  private scroller: Scroller = new Scroller();
  private generation: number = 0;

  aboutToAppear(): void {
    this.getUIContext().setKeyboardAvoidMode(KeyboardAvoidMode.RESIZE);
    this.boot();
  }

  aboutToDisappear(): void {
    this.generation++;
    this.endPolling();
    guest.stop();
  }

  private endPolling(): void {
    if (this.timer >= 0) clearInterval(this.timer);
    this.timer = -1;
  }

  private async boot(): Promise<void> {
    if (this.loading || this.active) return;
    const ticket = ++this.generation;
    this.loading = true;
    this.transcript = '';
    this.command = '';
    this.status = '正在载入';
    this.decoder = util.TextDecoder.create('UTF-8');
    try {
      const manager = this.getUIContext().getHostContext()!.resourceManager;
      const image = await manager.getRawFileContent('linux-rv32.img');
      if (ticket !== this.generation) return;
      guest.start(image);
      this.active = true;
      this.status = '运行中';
      this.timer = setInterval(() => this.refresh(), 100);
    } catch (err) {
      this.status = '启动失败';
      this.transcript = String(err);
    } finally {
      this.loading = false;
    }
  }

  private refresh(): void {
    const isRunning = guest.running();
    const bytes = guest.read();
    if (bytes.length > 0) {
      const text = this.decoder.decodeToString(bytes, { stream: isRunning });
      this.transcript = (this.transcript + text.replace(/[\r\x00]/g, ''))
        .replace(/\x1b\[[0-9;?]*[a-zA-Z]/g, '').slice(-32000);
    }
    if (!isRunning) {
      this.endPolling();
      this.active = false;
      this.status = '已关闭';
    }
  }

  private submit(): void {
    try {
      if (guest.send(this.command + '\r')) {
        this.command = '';
        this.status = '运行中';
      } else {
        this.status = '输入繁忙，请重试';
      }
    } catch (_) {
      this.status = '输入过长，请分段发送';
    }
  }

  build() {
    Column({ space: 12 }) {
      Row() {
        Column({ space: 4 }) {
          Text($r('app.string.app_name')).fontSize(30).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
          Text('Linux 6.1.14  /  RV32IMA  /  64 MiB').fontSize(12).fontColor(this.palette.muted)
        }.alignItems(HorizontalAlign.Start)
        Blank()
        Text(this.status).id('status').fontSize(13).fontColor(this.palette.accent)
      }.width('100%')
      Text('串口终端').width('100%').fontColor(this.palette.foreground).fontSize(16)
      Scroll(this.scroller) {
        Text(this.transcript).id('console').width('100%').fontFamily('monospace')
          .fontSize(13).lineHeight(19).fontColor(this.palette.foreground).copyOption(CopyOptions.LocalDevice)
          .onAreaChange(() => this.scroller.scrollEdge(Edge.Bottom))
      }.layoutWeight(1).width('100%').backgroundColor(this.palette.canvas).borderRadius(12)
        .padding(12).align(Alignment.TopStart)
      Text('登录名 root，直接回车。文件随本次会话保留。')
        .width('100%').fontSize(12).fontColor(this.palette.muted)
      Row({ space: 8 }) {
        TextInput({ text: this.command, placeholder: '输入命令或登录名' })
          .id('command').layoutWeight(1).enabled(this.active).enterKeyType(EnterKeyType.Send)
          .onChange((value: string) => this.command = value).onSubmit(() => this.submit())
        Button('发送').id('send').enabled(this.active).backgroundColor(this.palette.accent).fontColor(this.palette.onAccent)
          .onClick(() => this.submit())
      }
      Row({ space: 12 }) {
        if (guest.hasNativeLinux() || guest.hasUml()) {
          Button('ARM64 启动').id('uml-boot')
            .onClick(() => this.getUIContext().getRouter().pushUrl({ url: 'pages/UmlBoot' }))
        }
        Button('Ctrl+C').id('interrupt').enabled(this.active).onClick(() => guest.send('\x03'))
        Button(this.active ? '关闭会话' : '启动 Linux').id('power').enabled(!this.loading)
          .onClick(() => {
            if (this.active) {
              guest.stop();
              this.refresh();
            } else {
              this.boot();
            }
          })
      }.width('100%').justifyContent(FlexAlign.Start)
    }.width('100%').height('100%').padding({ left: 16, right: 16, top: 24, bottom: 16 })
      .backgroundColor(this.palette.background)
  }
}
