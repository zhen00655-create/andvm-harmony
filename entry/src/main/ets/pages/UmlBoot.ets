import { common } from '@kit.AbilityKit';
import { TerminalPictureInPicture } from '../components/TerminalPictureInPicture';
import { SettingsButtonGroup } from '../components/SettingsButtonGroup';
import { ShortcutSettings } from '../components/ShortcutSettings';
import { defaultShortcuts } from '../input/TerminalShortcuts';
import { AppearanceSettings } from '../components/AppearanceSettings';
import { AppPalette, makePalette } from '../theme/Appearance';
import { TerminalSessions, TerminalSession, DesktopState, LinuxInfo, SshState } from '../input/TerminalSessions';
import { SettingsAbout } from '../components/SettingsAbout';
import { MobileTerminal } from '../components/MobileTerminal';
import { DesktopSurface } from '../components/DesktopSurface';
import { DesktopTrackpad } from '../input/DesktopTrackpad';
import { isBundledDesktop, hasBundledDesktop, prepareBundledDesktop } from '../storage/DesktopStarter';
import { SessionHeader, sessionHeaderHeight } from '../components/SessionHeader';
import { DesktopIme } from '../input/DesktopIme';
import { shortcutChord, shortcutNames } from '../input/DesktopKeyboard';
import { keyboardUsage } from '../input/Keyboard';
import guest, { GraphicsHolder, SessionStatistics } from 'libharmosail.so';
import { fileIo, statfs } from '@kit.CoreFileKit';
import { image } from '@kit.ImageKit';
import { util } from '@kit.ArkTS';
import { BusinessError } from '@kit.BasicServicesKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { PiPWindow, KeyboardAvoidMode, LengthMetrics, window } from '@kit.ArkUI';
import { cancelLinuxBackground } from '../runtime/LinuxBackground';
import BuildProfile from 'BuildProfile';
import { startSpaceNotice } from '../storage/StartSpace';
import { GuestLocation } from '../components/GuestLocation';
import { GuestPictureInPicture } from '../components/GuestPictureInPicture';
import { GuestMicrophone } from '../components/GuestMicrophone';

@Extend(Button)
function sessionKey(palette: AppPalette) {
  .height(42).borderRadius(9).padding({ left: 8, right: 8 })
  .fontSize(14).fontWeight(FontWeight.Medium).fontColor(palette.foreground).backgroundColor(palette.raised)
}

@Extend(Button)
function sendKey(palette: AppPalette) {
  .height(44).borderRadius(10).padding({ left: 16, right: 16 })
  .fontSize(15).fontWeight(FontWeight.Bold).fontColor(palette.onAccent).backgroundColor(palette.accent)
}

const memoryOptions = [0, 512, 1024, 1536, 2048];
const diskOptions = [2048, 4096, 8192];

let checkpoint: Promise<string> | undefined = undefined;
PersistentStorage.persistProp<string>('umlBootDisk', '');
PersistentStorage.persistProp<number>('umlBootMemory', 0);
PersistentStorage.persistProp<number>('umlBootCpus', 0);
PersistentStorage.persistProp<number>('umlRootCapacity', 0);
PersistentStorage.persistProp<boolean>('desktopMouseMode', false);
PersistentStorage.persistProp<string>('terminalShortcuts', defaultShortcuts);
PersistentStorage.persistProp<number>('terminalKeySize', 1);
PersistentStorage.persistProp<string>('terminalKeyboardLayout', 'compact');
PersistentStorage.persistProp<number>('terminalFontSize', 14);
PersistentStorage.persistProp<boolean>('terminalSwipePages', true);

interface TerminalListItem {
  id: string;
  name: string;
  exited: boolean;
  unread: boolean;
}

@Entry
@Component
struct UmlBoot {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @State output: string = '';
  @State mobileDesktop: boolean = false;
  @StorageLink('desktopPreparation') desktopPreparation: string = '';
  @State settings: boolean = false;
  @State captureAllowed: boolean = false;
  @State sshEnabled: boolean = false;
  @State sshBusy: boolean = false;
  @State sshMessage: string = '';
  @State sshKey: string = '';
  @State sshCommands: string = '';
  @State sshFingerprint: string = '';
  private sshForwardError: string = '';
  @State terminalPipRequested: boolean = false;
  @State terminalPipText: string = '';
  @State terminalPipName: string = '';
  private terminalPipId: string = '';

  private changeSsh(enabled: boolean): void {
    if (this.sshBusy || !this.sessions.ready) return;
    if (enabled && !this.sshKey.trim()) {
      this.sshMessage = '请先粘贴连接设备的 SSH 公钥';
      return;
    }
    if (!enabled && !guest.terminalSetSshForward(false)) {
      this.sshMessage = '无法关闭 SSH 入口，请重试';
      return;
    }
    this.sshBusy = true;
    this.sshEnabled = enabled;
    this.sshForwardError = '';
    this.sshMessage = '';
    this.sessions.setSsh(enabled, this.sshKey.trim());
  }

  private sshChanged(state: SshState): void {
    this.sshBusy = state.busy;
    this.sshMessage = state.message || this.sshForwardError;
    this.sshFingerprint = state.fingerprint;
    if (state.busy) return;
    if (state.enabled && !state.message) {
      if (!guest.terminalSetSshForward(true)) {
        this.sshForwardError = '无法开放 2222 端口，SSH 已取消开启，请检查端口占用';
        this.sshMessage = this.sshForwardError;
        this.sshBusy = true;
        this.sessions.setSsh(false, '');
        return;
      }
      this.sshCommands = guest.terminalSshAddresses();
      this.sshEnabled = true;
    } else if (!state.enabled) {
      guest.terminalSetSshForward(false);
      this.sshEnabled = false;
    }
  }

  private openFeedback(): void {
    const context = this.getUIContext().getHostContext() as common.UIAbilityContext;
    context.openLink('https://github.com/GaryChangCN/HarmoSail/issues').catch(() => {
      this.getUIContext().getPromptAction().showToast({ message: '无法打开 GitHub，请稍后重试' });
    });
  }

  private toggleWindow(): void {
    if (this.pipRequested || this.terminalPipRequested) {
      this.pipRequested = false; this.terminalPipRequested = false;
      return;
    }
    this.settings = false;
    this.ime.setVisible(false);
    if (this.showDisplay) { this.pipRequested = true; }
    else {
      this.terminalPipId = this.sessions.activeId;
      this.terminalPipRequested = true;
      this.updateTerminalPip();
    }
  }

  private updateTerminalPip(): void {
    if (!this.terminalPipRequested) return;
    const session = this.sessions.sessions.find((item: TerminalSession) => item.id === this.terminalPipId);
    if (!session) { this.terminalPipRequested = false; return; }
    this.terminalPipName = session.name + (session.exited ? ' · 已退出' : '');
    this.terminalPipText = session.transcript().split('\n').slice(-24).join('\n');
  }

  @State linuxInfo: LinuxInfo | undefined = undefined;
  @State diskBytes: number = 0;
  @State hostFreeBytes: number = 0;
  @State terminalDrawer: boolean = false;

  private openLinuxDesktop(): void {
    this.ime.setVisible(false);
    this.launchDesktopApp('desktop');
  }

  private launchDesktopApp(app: string): void {
    this.sessions.onDesktop = (state: DesktopState) => {
      if (state.phase === 'launching') {
        this.showDisplay = true; this.refreshDisplay();
      } else if ((state.phase === 'failed' || state.phase === 'needs_install') && this.showDisplay) {
        this.status = '桌面启动失败，请重试';
        this.getUIContext().getPromptAction().showToast({ message: this.status });
      }
    };
    this.sessions.launchApp(app);
  }

  @State terminalsReady: boolean = false;
  @State terminalItems: TerminalListItem[] = [];
  @State currentTerminal: string = '';
  @State terminalName: string = '';
  @State terminalExited: boolean = false;
  @State renameTerminal: string = '';
  @State renameValue: string = '';
  private sessions: TerminalSessions = new TerminalSessions(() => this.updateTerminals(),
    (message: string) => { this.getUIContext().getPromptAction().showToast({ message: message }); },
    (id: string, busy: boolean) => this.confirmCloseTerminal(id, busy));

  @State @Watch('menuPageChanged') settingsPage: string = 'home';
  @State menuWidth: number = 0;
  private menuScroller: Scroller = new Scroller();
  private detailScroller: Scroller = new Scroller();
  private menuOffset: number = 0;

  @State showBootLog: boolean = false;
  private bootDisk: string = '';
  @State currentResolution: string = '';
  @StorageLink('desktopMouseMode') mouseMode: boolean = false;
  private trackpad: DesktopTrackpad = new DesktopTrackpad((dx: number, dy: number, buttons: number, wheel: number) => {
    guest.terminalSendMouse(dx, dy, buttons | this.mouseButtons, wheel, 0);
  });
  @State shellVisible: boolean = false;
  @State starterError: string = '';
  @State desktopKeyboard: boolean = false;
  @State shortcutList: boolean = false;
  private ime: DesktopIme = new DesktopIme((visible: boolean) => { this.desktopKeyboard = visible; if (!visible) this.shortcutList = false; },
    () => { this.getUIContext().getPromptAction().showToast({ message: '桌面键盘暂不可用' }); });
  private attached: boolean = true;
  @State command: string = '';
  @State status: string = '正在启动';
  @State restartedInBackground: boolean = false;
  @State linuxSession: boolean = false;
  @StorageLink('linuxBackgroundNotice') backgroundNotice: string = '';
  @State active: boolean = false;
  @State sleeping: boolean = false;
  @State backgroundPaused: boolean = false;
  @State spacePaused: boolean = false;
  @State resumeRejected: boolean = false;
  @State spaceNotice: string = '';
  @StorageLink('umlBootMemory') nextMemory: number = 0;
  @StorageLink('umlRootCapacity') rootCapacity: number = 0;
  @State memoryLimit: number = 0;
  @StorageLink('umlBootCpus') nextCpus: number = 0;
  @State cpuLimit: number = 0;
  @State supportsGrowth: boolean = false;
  @StorageLink('umlBootDisk') nextDisk: string = '';
  @State supportsStarter: boolean = false;
  @State supportsDisplay: boolean = false;
  @State gnssPower: number = -1;
  @State supportsMic: boolean = false;
  @State showDisplay: boolean = false;
  @State desktopHasPicture: boolean = false;
  private desktopInteracted: boolean = false;
  @State pipRequested: boolean = false;
  private pipSupported: boolean = PiPWindow.isPiPEnabled();
  @State frame: image.PixelMap | undefined = undefined;
  @State showStatistics: boolean = false;
  @State statisticsText: string = '';
  @State graphicsMemoryText: string = '';
  @State virglHoldersText: string = '';
  @State venusHoldersText: string = '';
  private lastSample?: SessionStatistics = undefined;
  private surfaceId: string = '';
  private surfaceFrame: number = 0;
  private surfaceRequested: boolean = false;
  @State private surfaceVisible: boolean = false;
  private submittedFrames: number = 0;
  private lastSubmitted: number = 0;
  private sampleTicks: number = 0;
  private pageVisible: boolean = true;
  private pixels?: ArrayBuffer = undefined;
  private revision: number = -1;
  @State frameWidth: number = 640;
  @State frameHeight: number = 480;
  private resizeTimer: number = -1;
  private requestedWidth: number = 0;
  private requestedHeight: number = 0;
  @State viewWidth: number = 0;
  @State viewHeight: number = 0;
  private pressedKeys: Set<number> = new Set<number>();
  private mouseButtons: number = 0;
  private mouseX: number = NaN;
  private mouseY: number = NaN;
  private holdTimer: number = -1;
  private heldContact: number = -1;
  private consumedContact: number = -1;
  private heldX: number = 0;
  private heldY: number = 0;
  private heldViewX: number = 0;
  private heldViewY: number = 0;
  private contactIds: number[] = new Array<number>(10).fill(-1);
  private timer: number = -1;
  private decoder: util.TextDecoder = util.TextDecoder.create('UTF-8');
  private pendingControl: string = '';
  private scroller: Scroller = new Scroller();
  private followTerminal: boolean = true;
  private readingOffset: number = 0;
  @State private terminalRevision: number = 0;
  @State private terminalBack: number = 0;
  private serialSession: TerminalSession = new TerminalSession('', (text: string) => guest.terminalSend(text));

  private serialOutput(text: string): void {
    this.serialSession.render(text);
    this.terminalRevision = this.serialSession.revision;
  }

  private updateTerminals(): void {
    this.updateTerminalPip();
    const selected = this.sessions.active();
    this.currentTerminal = this.sessions.activeId;
    if (!this.terminalsReady && this.sessions.ready && this.settings &&
      (this.settingsPage === 'storage' || this.settingsPage === 'performance')) this.sessions.requestSystemInfo();
    this.terminalsReady = this.sessions.ready;
    this.shellVisible = this.sessions.ready;
    this.terminalName = selected?.name ?? '无终端';
    this.terminalExited = selected?.exited ?? true;
    this.terminalRevision = selected?.revision ?? 0;
    this.terminalItems = this.sessions.sessions.map((item: TerminalSession): TerminalListItem => {
      return { id: item.id, name: item.name, exited: item.exited, unread: item.unread };
    });
  }

  private confirmCloseTerminal(id: string, busy: boolean): void {
    if (!busy) { this.sessions.close(id); return; }
    this.getUIContext().showAlertDialog({ title: '关闭正在运行任务的终端？',
      message: '该终端的 shell 和关联任务将收到挂断信号。已脱离终端的服务可能继续运行。其他终端不受影响。',
      primaryButton: { value: '取消', action: () => {} },
      secondaryButton: { value: '关闭终端', action: () => { this.sessions.close(id); } } });
  }

  @Builder
  terminalSessionsPanel() {
    Column() {
      Row() {
        Text('终端会话').fontSize(20).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
        Blank()
        Button({ type: ButtonType.Normal }) {
          Row({ space: 4 }) {
            Stack() {
              Rect().width(12).height(1.5).fill(this.palette.accent)
              Rect().width(1.5).height(12).fill(this.palette.accent)
            }.width(16).height(20).accessibilityLevel('no')
            Text('新建').fontSize(14).fontWeight(FontWeight.Medium).fontColor(this.palette.accent)
          }.justifyContent(FlexAlign.Center).alignItems(VerticalAlign.Center)
        }.id('terminal-new').height(32).padding({ left: 10, right: 10, top: 0, bottom: 0 }).borderRadius(8)
          .backgroundColor(this.palette.raised).accessibilityText('新建终端')
          .enabled(this.terminalItems.length < 8 && this.active)
          .opacity(this.terminalItems.length < 8 && this.active ? 1 : 0.45)
          .onClick(() => { this.sessions.create(); this.terminalDrawer = false; })
        Button('完成', { type: ButtonType.Normal }).id('terminals-done').height(32)
          .padding({ left: 10, right: 10, top: 0, bottom: 0 }).margin({ left: 6 }).borderRadius(8)
          .fontSize(14).fontColor(this.palette.secondary).backgroundColor(Color.Transparent)
          .onClick(() => { this.terminalDrawer = false; })
      }.width('100%').alignItems(VerticalAlign.Center).padding({ left: 20, right: 12, top: 12, bottom: 12 })
      Divider().color(this.palette.border)
      Scroll() {
        Column({ space: 8 }) {
          ForEach(this.terminalItems, (item: TerminalListItem) => {
            Column({ space: 8 }) {
              Row({ space: 8 }) {
                Button() {
                  Column({ space: 4 }) {
                    Text(item.name).fontSize(16).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground).width('100%')
                    Text(item.exited ? '已退出' : (item.unread ? '有新输出' : (item.id === this.currentTerminal ? '当前终端' : '运行中')))
                      .fontSize(12).fontColor(this.palette.muted).width('100%')
                  }.width('100%')
                }.id('terminal-select-' + item.id).layoutWeight(1).type(ButtonType.Normal).padding(0)
                  .backgroundColor(Color.Transparent).onClick(() => {
                    this.sessions.select(item.id); this.terminalDrawer = false;
                  })
                Button({ type: ButtonType.Normal }) {
                  Row({ space: 3 }) {
                    ForEach([0, 1, 2], (_dot: number) => {
                      Circle().width(3).height(3).fill(this.palette.secondary)
                    })
                  }.justifyContent(FlexAlign.Center).alignItems(VerticalAlign.Center).accessibilityLevel('no')
                }.id('terminal-actions-' + item.id).width(32).height(32).padding(0).borderRadius(8)
                  .responseRegion({ x: -4, y: -4, width: 40, height: 40 })
                  .backgroundColor(Color.Transparent).accessibilityText(item.name + '，更多操作').bindMenu([
                  { value: '重命名', action: () => { this.renameTerminal = item.id; this.renameValue = item.name; } },
                  { value: '关闭终端', action: () => { this.sessions.checkClose(item.id); } }
                ])
              }.width('100%')
              if (this.renameTerminal === item.id) {
                Row({ space: 8 }) {
                  TextInput({ text: this.renameValue }).id('terminal-rename-input').layoutWeight(1).maxLength(24)
                    .onChange((value: string) => { this.renameValue = value; })
                  Button('保存').id('terminal-rename-save').sessionKey(this.palette).enabled(this.renameValue.trim().length > 0)
                    .onClick(() => { this.sessions.rename(item.id, this.renameValue); this.renameTerminal = ''; })
                }
              }
            }.width('100%').padding(14).borderRadius(12)
              .backgroundColor(item.id === this.currentTerminal ? this.palette.selected : this.palette.raised)
          }, (item: TerminalListItem) => item.id)
        }.width('100%').padding({ left: 16, right: 16, top: 12, bottom: 12 })
          .alignItems(HorizontalAlign.Start).justifyContent(FlexAlign.Start)
      }.id('terminal-session-list').layoutWeight(1).width('100%').align(Alignment.TopStart)
    }.id('terminal-session-panel').width('100%').height('100%')
      .alignItems(HorizontalAlign.Start).justifyContent(FlexAlign.Start)
  }

  private layoutTerminal(): void {
    if (this.followTerminal) {
      this.scroller.scrollEdge(Edge.Bottom);
    } else {
      this.scroller.scrollTo({ xOffset: 0, yOffset: this.readingOffset, animation: false });
    }
  }

  private useNative: boolean = guest.hasNativeLinux() && AppStorage.get<boolean>('umlCheckpoint') !== true;

  async aboutToAppear(): Promise<void> {
    this.getUIContext().setKeyboardAvoidMode(KeyboardAvoidMode.RESIZE);
    try {
      if (this.useNative) {
        const context = this.getUIContext().getHostContext()!;
        this.mobileDesktop = hasBundledDesktop(context);
        await this.prepareAndStart();
      } else {
        checkpoint = checkpoint ?? guest.bootUml(AppStorage.get<number>('umlChallenge') ?? (Date.now() >>> 0));
        this.output = await checkpoint;
        this.status = '内核已输出首条日志';
      }
    } catch (err) {
      this.status = '启动失败';
      this.output = String(err);
    }
  }

  private async prepareAndStart(): Promise<void> {
    try {
      this.starterError = '';
      if (this.mobileDesktop) {
        this.status = '正在准备 Debian';
        this.nextDisk = await prepareBundledDesktop(this.getUIContext().getHostContext()!, this.nextDisk);
      }
      if (this.attached) this.startNative();
    } catch (error) {
      this.status = '等待准备';
      this.starterError = (error as Error).message;
    }
  }

  private startNative(): void {
    if (this.timer >= 0) return;
    const context = this.getUIContext().getHostContext()!;
    try {
      this.spaceNotice = startSpaceNotice(context.filesDir, context.cacheDir, this.nextDisk);
    } catch (error) {
      this.spaceNotice = '读取手机可用空间失败，请重试。';
    }
    if (this.spaceNotice.length > 0) {
      this.status = '等待启动';
      return;
    }
    try {
      this.status = '正在启动';
      const memory = this.nextMemory || (this.mobileDesktop && isBundledDesktop(this.nextDisk) ? 1536 : 0);
      this.desktopRequestSent = false;
      guest.terminalStart(context.filesDir, memory, this.rootCapacity, this.nextDisk,
        BuildProfile.DEBUG && AppStorage.get<boolean>('umlTestStartSpace') === true, this.nextCpus);
      this.bootDisk = this.nextDisk;
      this.linuxSession = !this.nextDisk.endsWith('.android');
      this.active = true;
      this.timer = setInterval(() => this.refresh(), 90);
    } catch (error) {
      this.status = '启动失败';
      this.output = String(error);
    }
  }

  onPageShow(): void {
    this.pageVisible = true;
  }

  onBackPress(): boolean {
    if (!this.mobileDesktop || !this.active || !this.shellVisible || this.showDisplay ||
        this.settings || this.terminalDrawer || this.terminalExited || this.sleeping || this.spacePaused) return false;
    const input = (this.sessions.active() ?? this.serialSession).input;
    if (input.reading && !input.paging) return false;
    this.terminalBack++;
    return true;
  }

  onPageHide(): void {
    this.ime.setVisible(false);
    this.pageVisible = false;
    this.detachSurface();
    this.lastSample = undefined;
    this.sampleTicks = 0;
    this.cancelTouches();
    this.releaseKeys();
  }

  aboutToDisappear(): void {
    this.attached = false;
    cancelLinuxBackground();
    if (this.timer >= 0) clearInterval(this.timer);
    this.timer = -1;
    this.closeDisplay();
    if (this.useNative) guest.terminalStop();
  }

  private endHold(deliver: boolean): void {
    if (this.holdTimer >= 0) clearTimeout(this.holdTimer);
    this.holdTimer = -1;
    if (deliver && this.heldContact >= 0) {
      const slot = this.contactIds.indexOf(-1);
      if (slot >= 0) {
        this.contactIds[slot] = this.heldContact;
        guest.terminalSendTouch(slot, this.heldX, this.heldY, 1);
      }
    }
    this.heldContact = -1;
  }

  private cancelTouches(): void {
    this.trackpad.cancel();
    this.endHold(false);
    this.consumedContact = -1;
    this.contactIds.forEach((id: number, slot: number) => {
      if (id >= 0) guest.terminalSendTouch(slot, 0, 0, 2);
    });
    this.contactIds.fill(-1);
  }

  private fittedWidth(): number {
    return Math.min(this.viewWidth, this.viewHeight * this.frameWidth / this.frameHeight);
  }

  private setMouseMode(enabled: boolean): void {
    if (this.mouseMode === enabled) return;
    this.cancelTouches();
    this.mouseMode = enabled;
  }

  private touch(event: TouchEvent): void {
    if (this.desktopHasPicture && event.type === TouchType.Down) this.desktopInteracted = true;
    if (event.source === SourceType.Mouse && guest.terminalCanMouse()) return;
    if (this.mobileDesktop && this.mouseMode && guest.terminalCanMouse()) {
      if (event.type === TouchType.Cancel) { this.trackpad.cancel(); return; }
      const width = this.fittedWidth();
      if (width <= 0) return;
      const scale = this.frameWidth / width;
      const now = Date.now();
      event.changedTouches.forEach((p: TouchObject) => {
        if (event.type === TouchType.Down) this.trackpad.down(p.id, p.x, p.y, now);
        if (event.type === TouchType.Move) this.trackpad.move(p.id, p.x, p.y, scale);
        if (event.type === TouchType.Up) this.trackpad.up(p.id, p.x, p.y, scale, now);
      });
      return;
    }
    if (event.type === TouchType.Cancel) {
      this.endHold(false);
      this.consumedContact = -1;
      if (event.changedTouches.length === 0) this.cancelTouches();
      event.changedTouches.forEach((point: TouchObject) => {
        const slot = this.contactIds.indexOf(point.id);
        if (slot >= 0) {
          guest.terminalSendTouch(slot, 0, 0, 2);
          this.contactIds[slot] = -1;
        }
      });
      return;
    }
    const width = this.fittedWidth();
    const height = width * this.frameHeight / this.frameWidth;
    if (width <= 0 || height <= 0) return;
    event.changedTouches.forEach((point: TouchObject) => {
      // The image itself receives direct contacts. Its coordinates already
      // exclude the centered letterbox, including while the IME resizes it.
      const x = point.x / width;
      const y = point.y / height;
      if (this.mobileDesktop) {
        if (point.id === this.consumedContact) {
          if (event.type === TouchType.Up) this.consumedContact = -1;
          return;
        }
        if (this.heldContact >= 0) {
          if (point.id === this.heldContact && event.type === TouchType.Move &&
            Math.hypot(point.x - this.heldViewX, point.y - this.heldViewY) < 8) return;
          this.endHold(true);
        }
        if (event.type === TouchType.Down && event.touches.length === 1 &&
          x >= 0 && x <= 1 && y >= 0 && y <= 1) {
          this.heldContact = point.id;
          this.heldViewX = point.x;
          this.heldViewY = point.y;
          this.heldX = Math.round(x * 32767);
          this.heldY = Math.round(y * 32767);
          this.holdTimer = setTimeout(() => {
            const clicked = guest.terminalContextClick(this.heldX, this.heldY);
            if (clicked) this.consumedContact = this.heldContact;
            this.endHold(!clicked);
          }, 550);
          return;
        }
      }
      let slot = this.contactIds.indexOf(point.id);
      if (x < 0 || y < 0 || x > 1 || y > 1) {
        if (slot >= 0) {
          guest.terminalSendTouch(slot, 0, 0, 2);
          this.contactIds[slot] = -1;
        }
        return;
      }
      const pressed = event.type !== TouchType.Up;
      if (slot < 0) {
        if (event.type !== TouchType.Down) return;
        slot = this.contactIds.indexOf(-1);
        if (slot < 0) return;
        this.contactIds[slot] = point.id;
      }
      guest.terminalSendTouch(slot, Math.round(x * 32767), Math.round(y * 32767), pressed ? 1 : 0);
      if (!pressed) this.contactIds[slot] = -1;
    });
  }

  private releaseKeys(): void {
    this.mouseX = NaN;
    this.mouseY = NaN;
    if (this.mouseButtons !== 0) {
      guest.terminalSendMouse(0, 0, 0, 0, 0);
      this.mouseButtons = 0;
    }
    this.pressedKeys.forEach((usage: number) => { guest.terminalSendKey(usage, false); });
    this.pressedKeys.clear();
  }

  private forwardMouse(event: MouseEvent): void {
    if (!guest.terminalCanMouse()) return;
    const order = [MouseButton.Left, MouseButton.Right, MouseButton.Middle, MouseButton.Back, MouseButton.Forward];
    if (event.pressedButtons !== undefined) {
      this.mouseButtons = 0;
      event.pressedButtons.forEach((button: MouseButton) => {
        const index = order.indexOf(button);
        if (index >= 0) this.mouseButtons |= 1 << index;
      });
    } else {
      const index = order.indexOf(event.button);
      if (index >= 0 && event.action === MouseAction.Press) this.mouseButtons |= 1 << index;
      if (index >= 0 && event.action === MouseAction.Release) this.mouseButtons &= ~(1 << index);
    }
    const width = this.fittedWidth();
    if (width <= 0) return;
    const x = Math.round(event.x * this.frameWidth / width);
    const y = Math.round(event.y * this.frameWidth / width);
    let dx = Math.round(event.rawDeltaX ?? 0);
    let dy = Math.round(event.rawDeltaY ?? 0);
    // Absolute pointing devices can report positions without hardware deltas.
    if (dx === 0 && dy === 0 && Number.isFinite(this.mouseX) && event.action === MouseAction.Move) {
      dx = x - this.mouseX;
      dy = y - this.mouseY;
    }
    this.mouseX = x;
    this.mouseY = y;
    guest.terminalSendMouse(dx, dy, this.mouseButtons, 0, 0);
  }

  private focusVisibleControl(id: string): void {
    try {
      this.getUIContext().getFocusController().requestFocus(id);
    } catch (error) {
      // The window may lose its focus scope while switching displays or IMEs.
      const code = (error as BusinessError).code;
      if (code !== 150002) hilog.warn(0x1001, 'HarmoSail', 'Focus request failed: %{public}d', code);
    }
  }

  private forwardKey(event: KeyEvent): boolean {
    const usage = keyboardUsage(event.keyCode);
    if (usage === 0 || (event.type !== KeyType.Down && event.type !== KeyType.Up)) return false;
    const pressed = event.type === KeyType.Down;
    if (pressed === this.pressedKeys.has(usage)) return pressed;
    if (!guest.terminalSendKey(usage, pressed)) return false;
    if (pressed) this.pressedKeys.add(usage);
    else this.pressedKeys.delete(usage);
    return true;
  }

  private resizeDesktop(): void {
    if (!this.mobileDesktop || !this.showDisplay || this.pipRequested || !this.viewWidth || !this.viewHeight) return;
    if (this.resizeTimer >= 0) clearTimeout(this.resizeTimer);
    this.resizeTimer = setTimeout(() => {
      this.resizeTimer = -1;
      // The IME changes the visible surface, while the folded window and its
      // system bars determine the virtual monitor. Keep those extents separate.
      const ui = this.getUIContext();
      const name = ui.getWindowName();
      if (!name) return;
      let height: number;
      try {
        const host = window.findWindow(name);
        const bounds = host.getWindowProperties().windowRect;
        const bars = host.getWindowAvoidAreaIgnoringVisibility(window.AvoidAreaType.TYPE_SYSTEM);
        const nav = host.getWindowAvoidAreaIgnoringVisibility(window.AvoidAreaType.TYPE_NAVIGATION_INDICATOR);
        height = ui.px2vp(bounds.height - bars.topRect.height - (nav.bottomRect.height > 0 ? 0 : bars.bottomRect.height))
          - sessionHeaderHeight;
      } catch (error) {
        // A window being transferred between screens may briefly have no geometry.
        hilog.warn(0x1001, 'HarmoSail', 'Desktop window geometry unavailable: %{public}d', (error as BusinessError).code);
        return;
      }
      const width = this.viewWidth;
      if (height <= 0 || width <= 0) return;
      // Render at device pixels. Wayland buffer scaling controls UI density;
      // reducing the monitor resolution here would blur text on the host.
      const pixelsWide = ui.vp2px(width);
      const pixelsHigh = ui.vp2px(height);
      const scale = Math.min(1, 2880 / Math.max(pixelsWide, pixelsHigh));
      const w = Math.max(480, Math.round(pixelsWide * scale / 2) * 2);
      const h = Math.max(480, Math.round(pixelsHigh * scale / 2) * 2);
      if (w === this.requestedWidth && h === this.requestedHeight) return;
      if (guest.terminalSetDisplayMode(w, h)) {
        this.requestedWidth = w;
        this.requestedHeight = h;
        hilog.info(0x1001, 'HarmoSail', 'Desktop requested %{public}d x %{public}d', w, h);
      }
    }, 350);
  }

  private detachSurface(): void {
    if (this.surfaceId) guest.terminalDesktopSurface(this.surfaceId, false);
    this.surfaceFrame = 0;
    this.surfaceRequested = false;
    this.surfaceVisible = false;
    this.revision = -1;
  }

  private closeDisplay(): void {
    this.ime.setVisible(false);
    this.detachSurface();
    if (this.resizeTimer >= 0) clearTimeout(this.resizeTimer);
    this.resizeTimer = -1;
    this.releaseKeys();
    this.cancelTouches();
    this.pipRequested = false;
    this.showDisplay = false;
    this.pixels = undefined;
    this.revision = -1;
    const old = this.frame;
    this.frame = undefined;
    old?.release();
  }

  private desktopRequestSent: boolean = false;

  private refreshDisplay(): void {
    if (!this.showDisplay || !this.pageVisible) return;
    if (!this.desktopRequestSent) this.desktopRequestSent = guest.terminalRequestDesktop();
    const mode = guest.terminalDisplayDimensions();
    const w = mode >>> 16;
    const h = mode & 65535;
    if (w < 1 || h < 1 || w > 2880 || h > 2880) return;
    if (w !== this.frameWidth || h !== this.frameHeight) {
      this.cancelTouches();
      this.frameWidth = w;
      this.frameHeight = h;
      hilog.info(0x1001, 'HarmoSail', 'Desktop framebuffer %{public}d x %{public}d', w, h);
      this.currentResolution = w + ' × ' + h;
      this.pixels = undefined;
      this.revision = -1;
    }
    if (this.surfaceId && !this.pipRequested &&
        (this.surfaceRequested || this.desktopHasPicture || !this.mobileDesktop || !isBundledDesktop(this.bootDisk))) {
      // The GPU binds asynchronously. A blank CPU copy during that handoff
      // must not stop polling for the first frame on the new surface.
      this.surfaceRequested = true;
      const presented = guest.terminalDesktopSurface(this.surfaceId, true);
      if (presented > 0) {
        if (presented !== this.surfaceFrame) this.submittedFrames++;
        this.surfaceFrame = presented;
        if (!this.surfaceVisible) {
          this.desktopHasPicture = true;
          this.surfaceVisible = true;
          const old = this.frame;
          this.frame = undefined;
          this.pixels = undefined;
          this.revision = -1;
          old?.release();
        }
        return;
      }
    } else if (this.surfaceRequested || this.surfaceVisible) {
      this.detachSurface();
    }
    if (this.surfaceVisible) {
      this.surfaceVisible = false;
      this.revision = -1;
    }
    if (!this.pixels) this.pixels = new ArrayBuffer(w * h * 4);
    const next = guest.terminalReadFrame(this.revision, this.pixels);
    if (next < 0 || next === this.revision) return;
    if (this.mobileDesktop && isBundledDesktop(this.bootDisk) && !this.desktopInteracted) {
      // KMS can show a cursor, then clear the surface again while Plasma starts.
      const pixels = new Uint32Array(this.pixels);
      const stride = Math.max(1, Math.floor(pixels.length / 2048));
      let lit = 0;
      for (let i = 0; i < pixels.length && lit < 16; i += stride) {
        if ((pixels[i] & 0x00F0F0F0) !== 0) lit++;
      }
      this.desktopHasPicture = lit >= 16;
    }
    const old = this.frame;
    this.frame = image.createPixelMapSync(this.pixels, { size: { width: this.frameWidth, height: this.frameHeight },
      srcPixelFormat: image.PixelMapFormat.BGRA_8888, pixelFormat: image.PixelMapFormat.BGRA_8888,
      alphaType: image.AlphaType.OPAQUE });
    this.revision = next;
    this.submittedFrames++;
    old?.release();
  }

  private formatPool(name: string, bytes: number, limit: number): string {
    return name + ' ' + (bytes / 1048576).toFixed(2) + '/' + (limit / 1048576).toFixed(0) + ' MiB';
  }

  private holderText(label: string, total: number, rows: GraphicsHolder[]): string {
    const holders: string[] = [];
    for (const row of rows) {
      const owner = row.pid ? row.name + ' (PID ' + row.pid + ')' : '上下文 ' + row.contextId;
      holders.push(owner + '　' + row.bytes + ' B');
    }
    return holders.length ? label + '（共 ' + total + ' B）\n' +
      holders.join('\n') : '';
  }

  private updateStatistics(): void {
    const sample = guest.terminalStatistics();
    const pools: string[] = [];
    if (sample.legacyBudget > 0) pools.push(this.formatPool('2D', sample.legacyBytes, sample.legacyBudget));
    if (sample.virglBudget > 0) pools.push(this.formatPool('Virgl', sample.virglBytes, sample.virglBudget));
    if (sample.blobBudget > 0) pools.push(this.formatPool('Venus 共享区', sample.blobBytes, sample.blobBudget));
    this.graphicsMemoryText = pools.length > 0 ? '图形资源　' + pools.join('　') +
      '　内存不足 ' + sample.resourceRefusals + ' 次' : '';
    this.virglHoldersText = this.holderText('Virgl 资源持有者', sample.virglHeldBytes, sample.virglHolders);
    this.venusHoldersText = this.holderText('Vulkan 设备内存持有者', sample.venusHeldBytes, sample.venusHolders);
    const last = this.lastSample;
    this.lastSample = sample;
    if (last !== undefined && sample.monotonicUs > last.monotonicUs) {
      const elapsed = sample.monotonicUs - last.monotonicUs;
      const cpu = last.cpuUs >= 0 && sample.cpuUs >= last.cpuUs ?
        (100 * (sample.cpuUs - last.cpuUs) / elapsed).toFixed(0) + '%' : '—';
      const updates = last.scanoutUpdates >= 0 && sample.scanoutUpdates >= last.scanoutUpdates ?
        ((sample.scanoutUpdates - last.scanoutUpdates) * 1000000 / elapsed).toFixed(1) : '—';
      const frames = ((this.submittedFrames - this.lastSubmitted) * 1000000 / elapsed).toFixed(1);
      this.statisticsText = 'vCPU ' + cpu + '　来宾画面更新 ' + updates + ' 次/秒　界面提交 ' + frames + ' 帧/秒';
    } else {
      this.statisticsText = '正在采样…';
    }
    this.lastSubmitted = this.submittedFrames;
  }

  private refresh(): void {
    if (!this.supportsDisplay) this.supportsDisplay = guest.terminalCanDisplay();
    const gnssPower = guest.terminalGnssPower();
    if (gnssPower !== this.gnssPower) this.gnssPower = gnssPower;
    if (!this.supportsMic) this.supportsMic = guest.terminalCanMicrophone();
    this.refreshDisplay();
    this.active = guest.terminalRunning();
    if (this.linuxSession && guest.terminalTakeRestartNotice()) this.restartedInBackground = true;
    if (this.active && this.showStatistics && this.pageVisible && ++this.sampleTicks >= 10) {
      this.sampleTicks = 0;
      this.updateStatistics();
    }
    const sleepState = this.active ? guest.terminalSleepState() : 0;
    this.sleeping = sleepState !== 0;
    this.spacePaused = sleepState === 2;
    this.backgroundPaused = sleepState === 3;
    if (!this.spacePaused) this.resumeRejected = false;
    if (this.memoryLimit === 0) this.memoryLimit = guest.terminalMaxRam();
    if (this.cpuLimit === 0) this.cpuLimit = guest.terminalMaxCpus();
    if (!this.supportsGrowth) this.supportsGrowth = guest.terminalCanGrowRoot();
    if (!this.supportsStarter) this.supportsStarter = guest.terminalCanBootStarter();
    const bytes = guest.terminalRead();
    if (this.sessions.started) {
      this.sessions.read(bytes);
    } else if (bytes.length > 0) {
      // Alpine ash asks for the cursor column at a prompt. The request can span reads.
      const query = '\x1b[6n';
      const chunk = this.decoder.decodeToString(bytes, { stream: this.active });
      const screenActive = this.mobileDesktop && this.shellVisible;
      if (screenActive) this.serialOutput(chunk);
      let text = this.pendingControl + chunk;
      this.pendingControl = '';
      const suffix = text.match(/\x1b(?:\[[0-?]*[ -/]*|\][^\x07\x1b]*(?:\x1b)?)?$/);
      if (this.active && suffix !== null) {
        this.pendingControl = suffix[0].slice(0, 1024);
        text = text.slice(0, -suffix[0].length);
      }
      // The scrollback is plain text. Getty resets the palette and probes the
      // terminal size, and Bash toggles bracketed paste around every prompt.
      const parts = text.replace(/\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)/g, '').split(query);
      for (let i = 0; i < parts.length; i++) {
        const visible = parts[i].replace(/\x1b\[[0-?]*[ -/]*[@-~]/g, '').replace(/\x1bM|[\r\x00]/g, '');
        this.output = (this.output + visible).slice(-48000);
        if (this.mobileDesktop && !this.shellVisible) {
          // Hide the boot transcript until the first login or shell prompt.
          const automatic = isBundledDesktop(this.bootDisk);
          const prompt = automatic ? this.output.match(/(?:^|\n)[\w.-]+@[\w.-]+:[^\n]*?[#$] /) : this.output.match(/(?:^|\n)([^\n]*login: ?|[\w.-]+@[\w.-]+:[^\n]*?[#$] |[^\n]*:~# )/);
          if (prompt && prompt.index !== undefined) {
            if (automatic) {
              this.sessions.start();
              return;
            }
            this.shellVisible = true;
            const initial = this.output.slice(prompt.index).trimStart().replace(/\n/g, '\r\n');
            this.serialOutput(initial);
          }
        } else if (this.mobileDesktop && !screenActive) {
          this.serialOutput(visible.replace(/\n/g, '\r\n'));
        }
        // ash requests its prompt width. A getty can already have handed the
        // TTY to Bash when the UI reads its earlier terminal-size probes.
        if (!screenActive && i < parts.length - 1 && this.active && /[#$] $/.test(this.output)) {
          const column = (this.output.length - this.output.lastIndexOf('\n') - 1) % 160 + 1;
          guest.terminalSend('\x1b[1;' + column.toString() + 'R');
        }
      }
      if (!screenActive && this.mobileDesktop && this.shellVisible && this.pendingControl)
        this.serialOutput(this.pendingControl);
    }
    this.status = this.active ? (this.sessions.started && !this.sessions.ready ? '准备终端' : '运行中') : '已退出';
    if (!this.active && this.timer >= 0) {
      this.captureAllowed = false; this.sshEnabled = false; this.sshBusy = false;
      this.terminalPipRequested = false;
      this.pipRequested = false;
      cancelLinuxBackground();
      clearInterval(this.timer);
      this.timer = -1;
      const reason = guest.terminalEndReason();
      if (reason === 'poweroff') this.status = 'Linux 已关机';
      if (reason === 'bootloader') this.status = '来宾请求进入引导程序，已停止';
      if (reason === 'halt') this.status = 'Linux 已停机';
      if (reason === 'error') this.status = '内核运行失败';
      if (reason === 'restart') {
        this.status = 'Linux 正在重启';
        try {
          const context = this.getUIContext().getHostContext()!;
          context.getApplicationContext().restartApp({ bundleName: context.applicationInfo.name,
            abilityName: 'EntryAbility' });
        } catch (error) {
          this.status = '请重新打开鸿舟';
        }
      }
    }
  }

  private memoryMenu(): MenuElement[] {
    const items: MenuElement[] = [
      { value: '查看当前内存', action: () => {
        const ram = guest.terminalRamBacking();
        const mib = 1024 * 1024;
        const message = ram.capacityBytes > 0 ?
          '来宾内存容量 ' + Math.round(ram.capacityBytes / mib) + ' MiB\n内存后备文件已分配 ' +
            (ram.allocatedBytes / mib).toFixed(1) + ' MiB' : '尚无正在运行的来宾';
        this.getUIContext().showAlertDialog({ title: '当前内存', message: message,
          confirm: { value: '关闭', action: () => {} } });
      } },
      { value: this.showStatistics ? '隐藏运行统计' : '显示运行统计', action: () => {
        this.showStatistics = !this.showStatistics;
        this.lastSample = undefined;
        this.sampleTicks = 0;
        if (this.showStatistics) this.updateStatistics();
      } },
      { value: '下次启动使用默认内存', action: () => { this.nextMemory = 0; } }
    ];
    [128, 256, 384, 512, 768, 1024, 1536, 2048].forEach((mib: number) => {
      if (mib <= this.memoryLimit) {
        items.push({ value: '下次启动使用 ' + mib + ' MiB', action: () => { this.nextMemory = mib; } });
      }
    });
    return items;
  }

  private submit(ending: string = '\n', discardDraft: boolean = false): void {
    try {
      const input = (discardDraft ? '' : this.command) + ending;
      if (this.sessions.ready ? this.sessions.send(input) : guest.terminalSend(input)) {
        this.command = '';
        this.followTerminal = true;
      } else this.status = '输入繁忙，请重试';
    } catch (_) {
      this.status = '输入过长，请分段发送';
    }
  }

  @Builder
  sectionTitle(label: string) {
    Text(label).fontSize(15).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
      .margin({ top: 10 }).width('100%')
  }

  @Builder
  resourceControls() {
    Flex({ wrap: FlexWrap.Wrap, space: { main: LengthMetrics.vp(6), cross: LengthMetrics.vp(6) } }) {
      if (this.linuxSession && this.cpuLimit > 1) {
        Button(this.nextCpus === 0 ? 'CPU · 默认' : 'CPU · ' + this.nextCpus)
          .id('uml-cpus').sessionKey(this.palette).bindMenu([
            { value: '下次启动使用默认 CPU 数', action: () => { this.nextCpus = 0; } },
            { value: '下次启动使用 1 个 CPU', action: () => { this.nextCpus = 1; } },
            { value: '下次启动使用 2 个 CPU', action: () => { this.nextCpus = 2; } }
          ])
      }
      if (this.supportsGrowth && this.rootCapacity === 0 && this.nextDisk === '') {
        Button('根盘').id('uml-disk').sessionKey(this.palette).margin({ right: 6 }).bindMenu([
          { value: '下次启动将根盘扩至 1 GiB', action: () => { this.rootCapacity = 1024; } }
        ])
      }
      if (this.useNative) {
        Button(this.nextMemory === 0 ? '内存 · 默认' : '内存 · ' + this.nextMemory + ' MiB')
          .id('uml-memory').sessionKey(this.palette).margin({ right: 8 })
          .bindMenu(this.memoryMenu())
      }

    }
    if (this.backgroundNotice.length > 0) {
      Text(this.backgroundNotice).id('uml-background-notice').fontSize(13).fontColor(this.palette.secondary)
        .width('100%')
    }

  }

  @Builder
  deviceControls() {
    if (this.supportsDisplay || this.supportsMic || this.gnssPower >= 0) {
      Flex({ wrap: FlexWrap.Wrap, space: { main: LengthMetrics.vp(6), cross: LengthMetrics.vp(6) } }) {
        if (!this.mobileDesktop && this.supportsDisplay) {
          Button(this.showDisplay ? '返回终端' : '图形显示').id('uml-display-toggle').sessionKey(this.palette)
            .onClick(() => {
              if (this.showDisplay) this.closeDisplay();
              else { this.showDisplay = true; this.refreshDisplay(); }
            })
        }
        if (this.showDisplay && this.linuxSession && this.pipSupported) {
          Button(this.pipRequested ? '关闭画中画' : '画中画').id('uml-pip').sessionKey(this.palette)
            .enabled(this.pipRequested || (this.active && !this.sleeping))
            .onClick(() => this.toggleWindow())
        }
        if (this.supportsMic) { GuestMicrophone() }
        if (this.gnssPower >= 0) { GuestLocation({ powered: this.gnssPower === 1 }) }
      }
    }
  }

  @Builder
  statistics() {
    if (this.showStatistics && this.active) {
      Text(this.statisticsText).id('uml-statistics').fontSize(13).fontColor(this.palette.foreground).width('100%')
      if (this.graphicsMemoryText.length > 0) {
        Text(this.graphicsMemoryText).id('uml-graphics-memory').fontSize(13).fontColor(this.palette.foreground).width('100%')
      }
      if (this.virglHoldersText.length > 0) {
        Text(this.virglHoldersText).id('uml-virgl-holders').fontSize(13).fontColor(this.palette.foreground).width('100%')
      }
      if (this.venusHoldersText.length > 0) {
        Text(this.venusHoldersText).id('uml-venus-holders').fontSize(13).fontColor(this.palette.foreground).width('100%')
      }
    }
  }

  private menuPageChanged(): void {
    if (this.settingsPage !== 'home' && this.settingsPage !== 'shortcuts') {
      setTimeout(() => { this.detailScroller.scrollTo({ xOffset: 0, yOffset: 0 }); }, 0);
    }
  }

  private openMenuPage(page: string): void {
    if (this.settingsPage === 'home') this.menuOffset = this.menuScroller.currentOffset().yOffset;
    this.settingsPage = page;
    if (page === 'network') {
      this.sessions.onSsh = (state: SshState) => this.sshChanged(state);
      this.sessions.requestSsh();
      this.sshCommands = guest.terminalSshAddresses();
    }
    if (page === 'storage' || page === 'performance') {
      this.sessions.onSystemInfo = (info: LinuxInfo) => { this.linuxInfo = info; };
      this.sessions.requestSystemInfo();
      const dir = this.getUIContext().getHostContext()!.filesDir;
      this.hostFreeBytes = statfs.getFreeSizeSync(dir);
      try { this.diskBytes = fileIo.statSync(dir + '/' + this.bootDisk).size; } catch (_) {}
    }
    this.detailScroller.scrollTo({ xOffset: 0, yOffset: 0 });
  }

  private menuBack(): void {
    this.settingsPage = this.settingsPage === 'license' ? 'licenses' :
      (this.settingsPage === 'licenses' || this.settingsPage === 'privacy' ? 'about' : ('home'));
    if (this.settingsPage === 'home') {
      setTimeout(() => { this.menuScroller.scrollTo({ xOffset: 0, yOffset: this.menuOffset }); }, 0);
    } else this.detailScroller.scrollTo({ xOffset: 0, yOffset: 0 });
  }

  private menuTitle(): string {
    switch (this.settingsPage) {
      case 'background': return '后台运行';
      case 'terminal': return '终端';
      case 'desktop': return '桌面与交互';
      case 'shortcuts': return '键盘快捷键';
      case 'appearance': return '外观设置';
      case 'software': return '预装软件';
      case 'network': return '网络';
      case 'storage': return 'Linux 版本';
      case 'performance': return '性能与资源';
      case 'permissions': return '权限';
      case 'diagnostics': return '诊断';
      case 'about': return '关于鸿舟';
      case 'privacy': return '隐私政策';
      case 'licenses': return '第三方开源软件';
      case 'license': return '许可证与声明';
      default: return '鸿舟';
    }
  }

  @Builder
  menuText(text: string) {
    Text(text).fontSize(14).lineHeight(22).fontColor(this.palette.secondary).width('100%')
  }

  @Builder
  menuRow(title: string, detail: string, page: string) {
    Button() {
      Row({ space: 12 }) {
        Column({ space: 4 }) {
          Text(title).fontSize(16).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground).width('100%')
          Text(detail).fontSize(12).fontColor(this.palette.muted).width('100%')
        }.layoutWeight(1)
        Text('›').fontSize(24).fontColor(this.palette.muted).accessibilityLevel('no')
      }.width('100%').padding({ left: 16, right: 16, top: 13, bottom: 13 })
    }.id('menu-' + page).width('100%').type(ButtonType.Normal).borderRadius(12)
      .backgroundColor(this.palette.raised).onClick(() => { if (page === 'feedback') this.openFeedback(); else this.openMenuPage(page); })
  }

  @Builder
  menuHome() {
    this.sectionTitle('App 设置')
    this.menuRow('外观设置', '终端字号、滑动与配色', 'appearance')
    this.menuRow('键盘快捷键', '排列终端快捷键、切换虚拟键盘', 'shortcuts')
    this.sectionTitle('运行与交互')
    this.menuRow('后台运行', '系统小窗、窗口化与后台指引', 'background')
    this.menuRow('终端', '输入、快捷键与历史输出', 'terminal')
    if (this.supportsDisplay) this.menuRow('桌面与交互', '缩放、鼠标与触摸', 'desktop')
    this.sectionTitle('系统')
    this.menuRow('Linux 版本', '发行版、内核与架构', 'storage')
    this.menuRow('预装软件', '开发工具与图形应用', 'software')
    this.menuRow('性能与资源', 'CPU、内存与存储空间', 'performance')
    this.menuRow('网络', '虚拟网卡与本地服务', 'network')
    this.menuRow('权限', '桌面截图、麦克风与位置访问', 'permissions')
    this.sectionTitle('支持')
    this.menuRow('反馈与建议', 'GitHub Issues', 'feedback')
    this.menuRow('诊断', '启动日志与故障排查', 'diagnostics')
    this.menuRow('关于鸿舟', '版本、源码与开源声明', 'about')
  }

  @Builder
  backgroundSettings() {
    this.sectionTitle('鸿蒙系统小窗')
    this.menuText('用系统提供的小窗入口，将鸿舟切换为浮动窗口，再打开手机浏览器或其他应用。保留小窗可见，Linux 与本地服务继续在同一会话中运行。')
    this.menuText('在系统多任务或窗口管理界面选择鸿舟的小窗入口；入口名称与位置以当前系统为准。点击小窗可返回应用。')
    this.sectionTitle('应用内窗口化')
    this.menuText('在终端开启时显示当前会话的实时输出，在桌面开启时显示 Linux 桌面。终端小窗不会启动图形环境；输入命令可返回应用或使用鸿蒙系统小窗。')
    if (this.pipSupported && this.linuxSession) {
      Button(this.pipRequested || this.terminalPipRequested ? '关闭窗口化' : '开启窗口化').id('uml-pip').sendKey(this.palette)
        .enabled(this.pipRequested || this.terminalPipRequested || (this.active && !this.sleeping && this.terminalsReady))
        .onClick(() => this.toggleWindow())
    } else this.menuText('当前设备或会话暂不支持应用内画中画，可使用鸿蒙系统小窗。')
    this.sectionTitle('多任务卡片锁定')
    Text('进入系统多任务界面，下滑鸿舟卡片，出现锁图标后即已锁定。')
      .id('background-lock-guide').fontSize(14).lineHeight(22).fontColor(this.palette.secondary).width('100%')
    this.menuText('锁定可减少后台清理，但不保证持续执行。鸿舟不会因切后台主动挂起 Linux；关闭浮窗、锁屏后，系统仍可能暂停或回收应用。')
    if (this.backgroundNotice.length > 0) {
      this.sectionTitle('系统后台状态')
      Text(this.backgroundNotice).id('uml-background-notice').fontSize(13).lineHeight(21).fontColor(this.palette.muted).width('100%')
    }
  }

  private sizeLabel(bytes: number | undefined): string {
    if (bytes === undefined) return '—';
    return bytes >= 1073741824 ? (bytes / 1073741824).toFixed(2) + ' GiB' : (bytes / 1048576).toFixed(1) + ' MiB';
  }

  @Builder
  settingsDetail() {
    if (this.settingsPage === 'appearance') {
      AppearanceSettings()
    } else if (this.settingsPage === 'background') {
      this.backgroundSettings()
    } else if (this.settingsPage === 'terminal') {
      this.sectionTitle('一体化输入')
      this.menuText('轻点 shell 提示符后的输入区域，使用鸿蒙键盘输入。按回车或底部 ↵ 执行命令。')
      this.sectionTitle('快捷操作')
      this.menuText('默认可用 Ctrl+C 中断命令，用 ↑ 和 ↓ 浏览命令历史。在「App 设置」的「键盘快捷键」中可调整顺序，添加切换键盘、收起和输入模式等按键。')
      this.sectionTitle('输出与滚动')
      this.menuText('上下滑动查看终端历史输出，回到最底部后继续跟随输出。长按文字可复制；终端保留程序输出的颜色、背景色与加粗样式。')
    } else if (this.settingsPage === 'desktop') {
      this.sectionTitle('显示')
      this.menuText('分辨率跟随屏幕，文字与控件使用高分屏缩放。')
      Text('当前输出 · ' + (this.currentResolution || '等待桌面启动')).id('desktop-resolution').fontSize(13).fontColor(this.palette.secondary)
      SettingsButtonGroup({ title: '输入模式', idPrefix: 'settings-', labels: ['触摸', '鼠标'],
        ids: ['touch', 'mouse'], current: this.mouseMode ? 1 : 0, optionCount: 2,
        choose: (index: number) => this.setMouseMode(index === 1) })
      this.menuText('触摸模式直接点击目标。鼠标模式滑动移动指针，轻点左键，长按右键；连点两次并按住可拖动，双指上下滑动可滚动。')
      this.sectionTitle('键盘')
      this.menuText('点击桌面顶部键盘按钮，使用鸿蒙键盘向当前桌面应用输入。快捷栏提供 Esc、Tab、方向键与常用组合键。')
    } else if (this.settingsPage === 'storage') {
      this.sectionTitle(this.linuxInfo?.distribution ?? '正在读取 Linux 信息…')
      this.menuText('内核 · ' + (this.linuxInfo?.kernel ?? '—'))
      this.menuText('架构 · ' + (this.linuxInfo?.architecture ?? '—'))
      this.menuText('Debian 系统与文件由终端、Linux 桌面共享。桌面只在首次打开时启动。')
    } else if (this.settingsPage === 'software') {
      this.sectionTitle('开发与命令行')
      this.menuText('Node.js、npm、Python 3、Git、curl、OpenSSH 客户端与服务端、jq、nano、less、unzip、bash-completion。')
      this.sectionTitle('DeepSeek Harness')
      this.menuText('官方 @deepseek-ai/dsh。终端运行 dsh；Web 模式可通过手机浏览器访问，账号和密钥由你自行配置。')
      this.sectionTitle('Linux 桌面')
      this.menuText('鸿舟精简桌面与内置文件窗口、Weston、Mousepad 编辑器、foot 图形终端；另附 Thunar 文件管理器。')
      this.sectionTitle('网络工具')
      this.menuText('iproute2、iputils-ping、ca-certificates。npm 默认使用 npmmirror 镜像。')
    } else if (this.settingsPage === 'network') {
      this.sectionTitle('虚拟网卡')
      this.menuText('Debian 使用 virtio 虚拟网卡，通过宿主的用户态网络访问互联网，共用手机当前的 Wi-Fi 或移动网络。')
      this.menuText('来宾地址 · 10.0.2.15\n网关 · 10.0.2.2\nDNS · 10.0.2.3')
      this.sectionTitle('手机浏览器访问')
      this.menuText('服务监听 0.0.0.0 或 10.0.2.15；手机浏览器访问 http://127.0.0.1:8080，此入口转发 TCP 8080。仅监听来宾 127.0.0.1 的服务不能直接从手机访问。')
      this.sectionTitle('SSH 远程终端')
      this.menuText('开启后允许通过手机网络地址的 2222 端口登录 Debian。仅接受下方公钥，使用 debian 用户；关闭后停止服务并断开 SSH 会话。每次启动 Linux 默认关闭。')
      TextArea({ text: this.sshKey, placeholder: '粘贴连接设备的 SSH 公钥，如 ssh-ed25519 AAAA…' })
        .id('ssh-public-key').height(100).fontSize(13).fontColor(this.palette.foreground)
        .backgroundColor(this.palette.raised).borderRadius(10).enabled(!this.sshEnabled && !this.sshBusy)
        .onChange((value: string) => { this.sshKey = value; })
      this.menuText('公钥在连接设备的 ~/.ssh/id_ed25519.pub 中；没有密钥时先在该设备执行 ssh-keygen -t ed25519。不要粘贴私钥。')
      Row() {
        Text(this.sshBusy ? '正在切换…' : '允许 SSH 连接').fontColor(this.palette.foreground).layoutWeight(1)
        Toggle({ type: ToggleType.Switch, isOn: this.sshEnabled }).id('settings-ssh')
          .selectedColor(this.palette.accent).enabled(this.terminalsReady && !this.sshBusy && (this.sshEnabled || this.sshKey.trim().length > 0))
          .onChange((enabled: boolean) => { if (enabled !== this.sshEnabled) this.changeSsh(enabled); })
      }.width('100%')
      if (this.sshMessage) this.menuText(this.sshMessage)
      if (this.sshEnabled) {
        Text(this.sshCommands || '暂未取得网络地址，请连接 Wi-Fi 后重新进入此页。')
          .id('ssh-connection').fontFamily('monospace').fontSize(13).fontColor(this.palette.foreground)
          .copyOption(CopyOptions.LocalDevice).width('100%')
        Text(this.sshFingerprint).fontSize(12).fontColor(this.palette.secondary).copyOption(CopyOptions.LocalDevice)
        this.menuText('电脑与手机需处于可互通的网络；多个地址中选择手机 Wi-Fi 地址。首次连接请核对主机指纹。')
      }
    } else if (this.settingsPage === 'performance') {
      this.sectionTitle('用户态执行引擎')
      this.menuText('Kernarium · 完整 ARM64 执行器')
      SettingsButtonGroup({ title: 'CPU', idPrefix: 'resource-cpu-', labels: ['默认', '1 核', '2 核'],
        current: this.nextCpus, optionCount: Math.min(3, this.cpuLimit + 1),
        choose: (index: number) => { this.nextCpus = index; } })
      this.menuText('当前 · ' + (this.linuxInfo?.cpus ?? '—') + ' 个 CPU')
      SettingsButtonGroup({ title: '内存 (GiB)', idPrefix: 'resource-memory-', labels: ['默认', '0.5', '1', '1.5', '2'],
        ids: memoryOptions.map((value: number) => value.toString()), current: memoryOptions.indexOf(this.nextMemory),
        optionCount: memoryOptions.filter((value: number) => value <= this.memoryLimit).length,
        choose: (index: number) => { this.nextMemory = memoryOptions[index]; } })
      this.menuText('已用 ' + this.sizeLabel(this.linuxInfo?.memoryUsedBytes) + ' / ' + this.sizeLabel(this.linuxInfo?.memoryBytes))
      this.sectionTitle('存储')
      this.menuText('系统镜像 · ' + this.sizeLabel(this.diskBytes))
      this.menuText('可写空间 · 已用 ' + this.sizeLabel(this.linuxInfo?.usedBytes) + ' / ' + this.sizeLabel(this.linuxInfo?.totalBytes))
      this.menuText('手机可用 · ' + this.sizeLabel(this.hostFreeBytes))
      SettingsButtonGroup({ title: '容量 (GiB)', idPrefix: 'resource-disk-', labels: ['2', '4', '8'],
        ids: diskOptions.map((value: number) => value.toString()), current: diskOptions.indexOf(this.rootCapacity || 2048),
        firstEnabled: diskOptions.filter((value: number) => value * 1048576 < (this.linuxInfo?.totalBytes ?? 0)).length,
        choose: (index: number) => { this.rootCapacity = diskOptions[index]; } })
      this.menuText('资源选择在下次启动 Linux 时生效。可写空间只扩容，不缩小；实际手机占用随写入增加。')
      Button('刷新用量').id('resource-refresh').sessionKey(this.palette).onClick(() => this.openMenuPage('performance'))
      Button(this.showStatistics ? '隐藏运行统计' : '显示运行统计').id('settings-statistics').sessionKey(this.palette)
        .onClick(() => { this.showStatistics = !this.showStatistics; this.lastSample = undefined;
          this.sampleTicks = 0; if (this.showStatistics) this.updateStatistics(); })
      this.statistics()
    } else if (this.settingsPage === 'permissions') {
      this.sectionTitle('Linux 桌面截图')
      Row() {
        Text('允许桌面截图').fontColor(this.palette.foreground).layoutWeight(1)
        Toggle({ type: ToggleType.Switch, isOn: this.captureAllowed }).id('settings-capture')
          .selectedColor(this.palette.accent).enabled(this.active && this.linuxSession)
          .onChange((enabled: boolean) => {
            if (guest.terminalSetCaptureAllowed(enabled)) this.captureAllowed = enabled;
            else this.getUIContext().getPromptAction().showToast({ message: '当前内核暂不支持截图授权' });
          })
      }.width('100%')
      this.menuText('允许当前 Debian 用户的程序（包括 DSH）截取 Linux 桌面，不包含鸿蒙其他应用。关闭后拒绝新截图，已生成的图片不会删除。每次启动 Linux 默认关闭。')
      this.sectionTitle('设备访问')
      this.menuText('麦克风：允许前台 Linux 录音程序读取声音。位置共享：向 Linux 定位设备提供经纬度、时间和精度；只允许大致位置也可使用。Linux 程序可能保存或按你的指令发送这些数据。')
      this.menuText('仅点击开启后才申请系统权限，拒绝不影响终端和桌面。每次启动默认关闭；离开此页或进入后台停止输入。也可在鸿蒙系统应用权限设置中撤销授权。')
      if (this.supportsMic) { GuestMicrophone() }
      if (this.gnssPower >= 0) { GuestLocation({ powered: this.gnssPower === 1 }) }
      if (!this.supportsMic && this.gnssPower < 0) this.menuText('当前会话未启用麦克风或位置设备。')
    } else if (this.settingsPage === 'diagnostics') {
      this.menuText('日志仅用于排查问题，分享前请检查其中的文件路径、地址与其他个人信息。')
      Button(this.showBootLog ? '收起启动日志' : '查看启动日志').id('settings-boot-log').sessionKey(this.palette)
        .onClick(() => { this.showBootLog = !this.showBootLog; })
      if (this.showBootLog) {
        Text(this.output).id('uml-boot-log').fontFamily('monospace').fontSize(12).lineHeight(18)
          .fontColor(this.palette.secondary).copyOption(CopyOptions.LocalDevice).width('100%')
      }
    } else {
      SettingsAbout({ page: $settingsPage })
    }
  }

  @Builder
  settingsPanel() {
    Column() {
      Row({ space: 10 }) {
        if (this.settingsPage === 'home') {
          Image(this.palette.dark ? $r('app.media.logo_white') : $r('app.media.logo_black')).width(32).height(32).borderRadius(8).accessibilityLevel('no')
        } else {
          Button({ type: ButtonType.Normal }) {
            SymbolGlyph($r('sys.symbol.chevron_left')).fontSize(20).fontColor([this.palette.secondary])
          }.id('settings-back').width(32).height(32).padding(0).borderRadius(8)
            .backgroundColor(Color.Transparent).responseRegion({ x: -6, y: -6, width: 44, height: 44 })
            .accessibilityText('返回上一级').onClick(() => this.menuBack())
        }
        Text(this.menuTitle()).id('settings-title').fontSize(20).fontWeight(FontWeight.Bold)
          .fontColor(this.palette.foreground).layoutWeight(1).maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
        Button('完成', { type: ButtonType.Normal }).id('settings-done').height(32)
          .padding({ left: 10, right: 10, top: 0, bottom: 0 }).fontSize(14).fontColor(this.palette.secondary)
          .backgroundColor(Color.Transparent)
          .onClick(() => { this.settings = false; })
      }.width('100%').padding({ left: 20, right: 12, top: 12, bottom: 12 })
      Divider().color(this.palette.border)
      if (this.settingsPage === 'home') {
        Scroll(this.menuScroller) {
          Column({ space: 8 }) { this.menuHome() }
            .width('100%').padding({ left: 16, right: 16, bottom: 24 }).alignItems(HorizontalAlign.Start)
        }.id('settings-menu-scroll').layoutWeight(1).width('100%').align(Alignment.TopStart)
      } else if (this.settingsPage === 'shortcuts') {
        ShortcutSettings()
      } else {
        Scroll(this.detailScroller) {
          Column({ space: 14 }) { this.settingsDetail() }
            .width('100%').padding({ left: 20, right: 20, top: 14, bottom: 32 }).alignItems(HorizontalAlign.Start)
        }.id('settings-detail-scroll').layoutWeight(1).width('100%').align(Alignment.TopStart)
      }
    }.width('100%').height('100%')
  }

  @Builder
  terminalScreen() {
    if (this.terminalsReady && !this.currentTerminal) {
      Column({ space: 14 }) {
        Text('暂无终端').fontSize(22).fontColor(this.palette.foreground)
        Button('新建终端').id('terminal-empty-new').sendKey(this.palette).onClick(() => this.sessions.create())
      }.layoutWeight(1).width('100%').justifyContent(FlexAlign.Center)
    } else if (this.mobileDesktop && !this.shellVisible && !this.starterError &&
        (this.active || this.status === '正在准备 Debian')) {
      Column({ space: 12 }) {
        Image(this.palette.dark ? $r('app.media.logo_white') : $r('app.media.logo_black')).width(64).height(64).accessibilityLevel('no')
        Text(this.active ? '正在启动 Linux' : '正在准备 Debian')
          .fontSize(22).fontWeight(FontWeight.Medium).fontColor(this.palette.secondary)
        Row({ space: 8 }) {
          LoadingProgress().width(16).height(16).color(this.palette.accent)
          Text(this.active ? '等待登录提示' : '正在检查并准备启动盘').fontSize(14).fontColor(this.palette.muted)
        }
      }.layoutWeight(1).width('100%').justifyContent(FlexAlign.Center).backgroundColor(this.palette.canvas)
    } else {
      Scroll(this.scroller) {
        Text(this.output).id('uml-console').fontFamily('monospace').fontSize(14).lineHeight(21)
          .width('100%').fontColor(this.palette.foreground).copyOption(CopyOptions.LocalDevice)
          .onSizeChange(() => this.layoutTerminal())
      }.id('uml-scrollback').layoutWeight(1).width('100%').backgroundColor(this.palette.canvas)
        .onWillScroll((_left: number, vertical: number, _state: ScrollState, source: ScrollSource) => {
          if (vertical < 0 && source !== ScrollSource.SCROLLER && source !== ScrollSource.SCROLLER_ANIMATION)
            this.followTerminal = false;
        })
        .onDidScroll((_left: number, vertical: number) => {
          if (!this.followTerminal) {
            this.readingOffset = this.scroller.currentOffset().yOffset;
            if (vertical > 0 && this.scroller.isAtEnd()) this.followTerminal = true;
          }
        })
        .padding({ left: 16, right: 12, top: 14, bottom: 8 }).align(Alignment.TopStart)
    }
  }

  @Builder
  terminalControls() {
    Row({ space: 8 }) {
      TextInput({ text: this.command, placeholder: '输入 Linux 命令' }).id('uml-command')
        .height(44).borderRadius(10).backgroundColor(this.palette.raised).fontColor(this.palette.foreground).placeholderColor(this.palette.muted).caretColor(this.palette.accent)
        .enabled(this.active && !this.sleeping).layoutWeight(1).enterKeyType(EnterKeyType.Send)
        .onChange((v: string) => this.command = v).onSubmit(() => this.submit())
      if (!this.showDisplay && !this.mobileDesktop) {
        Button('按键').id('uml-terminal-keys').fontSize(13).enabled(this.active && !this.sleeping)
          .bindMenu([
            { value: 'Tab 补全', action: () => this.submit('\t') },
            { value: '上一条命令 ↑', action: () => this.submit('\x1b[A') },
            { value: '下一条命令 ↓', action: () => this.submit('\x1b[B') },
            { value: 'Esc', action: () => this.submit('\x1b') },
            { value: 'Ctrl+D', action: () => this.submit('\x04') }
          ])
      }
      if (!this.mobileDesktop) {
        Button('Ctrl+C').id('uml-interrupt').sessionKey(this.palette).enabled(this.active && !this.sleeping)
          .onClick(() => this.submit('\x03', true))
      }
      Button('发送').id('uml-send').sendKey(this.palette).enabled(this.active && !this.sleeping).onClick(() => this.submit())
    }.width('100%').padding({ left: 10, right: 10, top: 2, bottom: 8 })
  }

  @Builder
  session() {
    Column({ space: this.mobileDesktop ? 0 : 8 }) {
      if (this.mobileDesktop) {
        SessionHeader({
          desktop: this.showDisplay, showControls: this.showDisplay, canDisplay: this.terminalsReady && this.active && this.supportsDisplay,
          ready: this.active && this.shellVisible && !this.sleeping && !this.spacePaused,
          status: this.sleeping ? '休眠中' : (this.spacePaused ? '已暂停' :
            (this.active && !this.shellVisible ? '等待终端' : this.status)),
          selectTerminal: () => { this.closeDisplay(); },
          selectDesktop: () => this.openLinuxDesktop(),
          mouseMode: this.mouseMode, canMouse: this.showDisplay && guest.terminalCanMouse(),
          setMouseMode: (enabled: boolean) => this.setMouseMode(enabled),
          keyboardOpen: this.desktopKeyboard,
          toggleKeyboard: () => { this.ime.setVisible(!this.desktopKeyboard); },
          hasTerminals: this.terminalsReady, terminalName: this.terminalName,
          openTerminals: () => { this.ime.setVisible(false); this.terminalDrawer = true; },
          openSettings: () => { this.ime.setVisible(false); this.cancelTouches(); this.settingsPage = 'home'; this.menuOffset = 0; this.settings = true; }
        }).bindSheet($$this.settings, this.settingsPanel(), {
          height: '90%', preferType: this.menuWidth >= 600 ? SheetType.SIDE : SheetType.BOTTOM,
          width: this.menuWidth >= 600 ? 420 : '100%', backgroundColor: this.palette.surface, showClose: false,
          dragBar: false,
          onWillDismiss: (action: DismissSheetAction) => {
            if (action.reason === DismissReason.PRESS_BACK && this.settingsPage !== 'home') this.menuBack();
            else action.dismiss();
          }
        })
        if (this.starterError) {
          Text(this.starterError).fontColor(this.palette.warning).padding(12)
          Button('重试').sendKey(this.palette).onClick(() => { this.prepareAndStart(); })
        }
      } else {
        Row() {
          Text('ARM64 UML').fontSize(24).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
          Blank()
          Text(this.status).id('uml-status').fontSize(14).fontColor(this.palette.accent)
        }.width('100%')
        this.resourceControls()
      }
      if (this.restartedInBackground) {
        Column() {
          Row({ space: 6 }) {
            Text('↻').fontSize(20).fontColor(this.palette.accent).width(32)
              .textAlign(TextAlign.Center).accessibilityLevel('no')
            Column({ space: 2 }) {
              Text('Linux 已重新启动').fontSize(13).fontWeight(FontWeight.Medium)
                .fontColor(this.palette.foreground).lineHeight(20).textAlign(TextAlign.Center).width('100%')
              Text('上次后台会话已结束，已重新载入启动盘。')
                .id('uml-restart-notice').fontSize(12).lineHeight(18).fontColor(this.palette.secondary)
                .textAlign(TextAlign.Center).width('100%')
            }.layoutWeight(1).justifyContent(FlexAlign.Center)
            Button('×', { type: ButtonType.Normal }).id('uml-restart-dismiss')
              .width(32).height(36).padding(0).borderRadius(8).fontSize(22)
              .backgroundColor(Color.Transparent).fontColor(this.palette.muted)
              .accessibilityText('关闭会话提示').onClick(() => { this.restartedInBackground = false; })
          }.width('100%').alignItems(VerticalAlign.Center).padding({ left: 8, right: 8, top: 8, bottom: 8 })
            .backgroundColor(this.palette.surface).borderRadius(12).border({ width: 1, color: this.palette.border })
        }.width('100%').padding({ left: 12, right: 12, top: 4, bottom: 8 })
      }
      if (!this.mobileDesktop) { this.statistics() }
      if (this.spaceNotice.length > 0) {
        Text(this.spaceNotice).id('uml-storage-notice').fontSize(15).fontColor(this.palette.foreground).width('100%')
        Button('重新检查空间').id('uml-storage-retry').onClick(() => this.startNative())
      }
      if (this.spacePaused) {
        Text(this.resumeRejected ? '当前可用空间仍不足 1.5 GiB，请释放空间后再试。' :
          '手机可用空间低于 1 GiB，Linux 已暂停。释放至 1.5 GiB 后可继续运行。')
          .id('uml-space-paused').fontColor(this.palette.foreground).width('100%')
        Button('恢复 Linux').id('uml-space-resume').onClick(() => {
          this.resumeRejected = !guest.terminalResumeForSpace();
        })
      } else if (this.backgroundPaused) {
        Text('正在恢复 Linux 会话…').id('uml-background-waking').fontColor(this.palette.foreground)
      } else if (this.sleeping) {
        Button('唤醒 Linux').id('uml-wake').fontSize(13).onClick(() => guest.terminalWake())
      }
      if (!this.mobileDesktop) { this.deviceControls() }
      if (this.showDisplay) {
        Stack({ alignContent: Alignment.TopStart }) {
          Stack({ alignContent: Alignment.Center }) {
            if (this.pipRequested) {
              GuestPictureInPicture({ closed: () => { this.pipRequested = false; } })
            }
            Stack() {
              if (!this.pipRequested) {
                DesktopSurface({
                  ready: (id: string) => { this.surfaceId = id; },
                  removed: (id: string) => {
                    if (this.surfaceId === id) { this.detachSurface(); this.surfaceId = ''; }
                  }
                })
              }
              if (!this.surfaceVisible) {
                Image(this.frame).width('100%').height('100%').objectFit(ImageFit.Fill)
                  .hitTestBehavior(HitTestMode.None)
              }
            }.width(this.fittedWidth()).height(this.fittedWidth() * this.frameHeight / this.frameWidth)
              .id('desktop-image').accessibilityDescription(this.surfaceVisible ? 'GPU surface' : 'PixelMap')
              .onTouch((event: TouchEvent) => this.touch(event))
            if (this.mobileDesktop && isBundledDesktop(this.bootDisk) && !this.desktopHasPicture) {
              Column({ space: 10 }) {
                LoadingProgress().width(24).height(24).color(this.palette.accent)
                Text('正在启动 Linux 桌面').fontSize(17).fontWeight(FontWeight.Medium).fontColor(this.palette.secondary)
              }.id('desktop-waiting').padding(16).borderRadius(12)
                .backgroundColor(this.palette.overlay).hitTestBehavior(HitTestMode.None)
            }
          }.id('uml-display').width('100%').height(LayoutPolicy.matchParent)
            .ignoreLayoutSafeArea([LayoutSafeAreaType.SYSTEM], [LayoutSafeAreaEdge.BOTTOM])
            .backgroundColor(Color.Black)
            .onAreaChange((_old: Area, area: Area) => {
              if (this.viewWidth === Number(area.width) && this.viewHeight === Number(area.height)) return;
              this.cancelTouches();
              this.viewWidth = Number(area.width);
              this.viewHeight = Number(area.height);
              this.resizeDesktop();
            })
            .focusable(true).focusOnTouch(true)
            .defaultFocus(true)
            .onVisibleAreaChange([0], (visible: boolean) => {
              if (visible && this.pageVisible && this.showDisplay && !this.desktopKeyboard && !this.settings) {
                this.focusVisibleControl('uml-display');
              }
            })
            .onBlur(() => this.releaseKeys())
            .onKeyEvent((event: KeyEvent) => this.desktopKeyboard ? false : this.forwardKey(event))
            .onHover((inside: boolean) => {
              if (!inside) { this.mouseX = NaN; this.mouseY = NaN; }
            })
            .onMouse((event: MouseEvent) => this.forwardMouse(event))
            .onAxisEvent((event: AxisEvent) => {
              if (event.source !== SourceType.Mouse || event.action !== AxisAction.UPDATE || !guest.terminalCanMouse()) return;
              const step = 120 * (event.scrollStep || 1);
              const vertical = Math.sign(event.getVerticalAxisValue()) * step;
              const horizontal = Math.sign(event.getHorizontalAxisValue()) * step;
              if (vertical || horizontal) guest.terminalSendMouse(0, 0, this.mouseButtons, vertical, horizontal);
            })
        }.width('100%').layoutWeight(1)
      } else {
        if (this.mobileDesktop && this.active && this.shellVisible && (!this.terminalsReady || this.currentTerminal)) {
          ForEach([this.currentTerminal], (id: string) => {
            Column() {
              MobileTerminal({ session: this.sessions.active() ?? this.serialSession, sessions: this.sessions,
                revision: this.terminalRevision, backCount: this.terminalBack,
                blocked: this.terminalExited || this.sleeping || this.spacePaused || this.settings || this.terminalDrawer })
            }.width('100%').layoutWeight(1)
          }, (id: string) => id || 'serial')
        } else {
          this.terminalScreen()
        }
      }
      if (this.terminalPipRequested) {
        TerminalPictureInPicture({ text: this.terminalPipText, name: this.terminalPipName,
          foreground: this.palette.foreground, canvasColor: this.palette.canvas,
          closed: () => { this.terminalPipRequested = false; } })
      }
      if (this.terminalsReady && !this.showDisplay && this.terminalExited && this.currentTerminal) {
        Text('此终端已退出，可从侧边会话列表新建或切换终端。').id('terminal-exited')
          .fontSize(13).fontColor(this.palette.muted).padding(10)
      }
      if (this.mobileDesktop && this.showDisplay) {
        if (this.desktopKeyboard) {
          Row({ space: 4 }) {
            Button(this.shortcutList ? '返回' : '快捷键').id('desktop-shortcuts').sessionKey(this.palette)
              .fontSize(13).width(64).padding(0).focusOnTouch(false)
              .onClick(() => { this.shortcutList = !this.shortcutList; })
            if (this.shortcutList) {
              Scroll() {
                Row({ space: 4 }) {
                  ForEach(shortcutNames, (name: string) => {
                    Button(name).sessionKey(this.palette).id('desktop-chord-' + name).focusOnTouch(false)
                      .onClick(() => this.ime.key(shortcutChord(name)))
                  })
                }
              }.layoutWeight(1).scrollable(ScrollDirection.Horizontal).scrollBar(BarState.Off)
            } else {
              ForEach(['Esc', 'Tab', '←', '↑', '↓', '→'], (label: string, index: number) => {
                Button(label).id('desktop-key-' + index).sessionKey(this.palette).padding(0).layoutWeight(1).focusOnTouch(false)
                  .onClick(() => this.ime.key([[41], [43], [80], [82], [81], [79]][index]))
              })
            }
          }.width('100%').padding({ left: 8, right: 8, top: 4, bottom: 4 })
        }
      } else if (this.useNative && !this.mobileDesktop) {
        this.terminalControls()
      }
    }.width('100%').height('100%').padding(this.mobileDesktop ? 0 : 12).backgroundColor(this.palette.background)
  }

  build() {
    Stack() {
      Column().width('100%').height('100%').backgroundColor(this.palette.background)
        .expandSafeArea([SafeAreaType.SYSTEM], [SafeAreaEdge.TOP, SafeAreaEdge.BOTTOM])
        .hitTestBehavior(HitTestMode.None).accessibilityLevel('no')
      this.session()
    }.width('100%').height('100%')
      .onSizeChange((_old: SizeOptions, next: SizeOptions) => { this.menuWidth = Number(next.width); })
      .bindSheet($$this.terminalDrawer, this.terminalSessionsPanel(), {
        preferType: SheetType.BOTTOM, width: '100%', height: '50%',
        backgroundColor: this.palette.surface, showClose: false, dragBar: false
      })
  }
}
