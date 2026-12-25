import { AppPalette, makePalette } from '../theme/Appearance';
import { fileIo, statfs } from '@kit.CoreFileKit';
import { BusinessError } from '@kit.BasicServicesKit';
import guest from 'libharmosail.so';
import { StarterSelector } from '../components/StarterSelector';
import { AppearanceSettings } from '../components/AppearanceSettings';

interface VmEntry {
  fileName: string;
  displayName: string;
  android: boolean;
  userdataBytes: number;
  diskBytes: number;
}

const VM_FILE_RE: RegExp = /^harmosail-vm-[a-zA-Z0-9_.-]+\.(img|erofs|android)$/;
const HEALTH_COLOR: string = '#34D399';
const DANGER_COLOR: string = '#F87171';

function vmDisplayName(fileName: string): string {
  const raw = fileName.replace(/^harmosail-vm-/, '').replace(/\.(img|erofs|android)$/, '');
  const marker = raw.indexOf('-');
  return marker > 0 ? raw.slice(marker + 1) : raw;
}

@Entry
@Component
struct AndVmHome {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @StorageLink('umlBootDisk') @Watch('onDiskChanged') nextDisk: string = '';
  @State vms: VmEntry[] = [];
  @State message: string = '';
  @State running: boolean = false;
  @State sleeping: boolean = false;
  @State storageUsedPercent: number = 0;
  @State storageUsed: number = 0;
  @State storageTotal: number = 0;
  @State showDetail: boolean = false;
  @State showSettings: boolean = false;
  @State importTrigger: number = 0;
  @State pendingDelete: string = '';
  private filesDir: string = this.getUIContext().getHostContext()!.filesDir;
  private statTimer: number = -1;

  aboutToAppear(): void {
    this.refresh();
    this.statTimer = setInterval(() => {
      this.refreshStatus();
    }, 2000);
  }

  aboutToDisappear(): void {
    if (this.statTimer >= 0) {
      clearInterval(this.statTimer);
      this.statTimer = -1;
    }
  }

  onPageShow(): void {
    this.pendingDelete = '';
    this.refresh();
  }

  private onDiskChanged(): void {
    this.refresh();
  }

  private refreshStatus(): void {
    try {
      this.running = guest.terminalRunning();
      this.sleeping = guest.terminalSleeping();
    } catch (_) {
      this.running = false;
      this.sleeping = false;
    }
    try {
      const total = statfs.getTotalSizeSync(this.filesDir);
      const free = statfs.getFreeSizeSync(this.filesDir);
      const used = total > free ? total - free : 0;
      this.storageTotal = total;
      this.storageUsed = used;
      this.storageUsedPercent = total > 0 ? Math.round(used * 100 / total) : 0;
    } catch (_) {
      this.storageTotal = 0;
      this.storageUsed = 0;
      this.storageUsedPercent = 0;
    }
  }

  private refresh(): void {
    try {
      const names = fileIo.listFileSync(this.filesDir);
      const list: VmEntry[] = [];
      for (const name of names) {
        if (!VM_FILE_RE.test(name)) continue;
        if (name.endsWith('.android') && !guest.hasAndroidLinux()) continue;
        let dataBytes: number = 0;
        let diskBytes: number = 0;
        try {
          const dataPath = this.filesDir + '/' + name + '.userdata';
          if (fileIo.accessSync(dataPath)) dataBytes = fileIo.statSync(dataPath).size;
        } catch (_) {
          dataBytes = 0;
        }
        try {
          diskBytes = fileIo.statSync(this.filesDir + '/' + name).size;
        } catch (_) {
          diskBytes = 0;
        }
        list.push({
          fileName: name,
          displayName: vmDisplayName(name),
          android: name.endsWith('.android'),
          userdataBytes: dataBytes,
          diskBytes: diskBytes
        });
      }
      this.vms = list;
    } catch (err) {
      this.message = '读取虚拟机列表失败：' + (err as BusinessError).message;
    }
    this.refreshStatus();
  }

  private formatGiB(bytes: number): string {
    return bytes > 0 ? (bytes / 1073741824).toFixed(1) + ' GiB' : '0 GiB';
  }

  private formatMibText(mib: number): string {
    if (mib <= 0) return '—';
    return mib >= 1024 ? (mib / 1024).toFixed(1) + ' GiB' : mib + ' MiB';
  }

  private formatBytes(bytes: number): string {
    if (bytes >= 1073741824) return (bytes / 1073741824).toFixed(2) + ' GiB';
    if (bytes >= 1048576) return (bytes / 1048576).toFixed(0) + ' MiB';
    if (bytes >= 1024) return (bytes / 1024).toFixed(0) + ' KiB';
    return bytes + ' B';
  }

  private freeStorage(): number {
    return this.storageTotal > this.storageUsed ? this.storageTotal - this.storageUsed : 0;
  }

  private statusText(): string {
    if (!this.running) return '状态良好';
    return this.sleeping ? '已暂停' : '运行中';
  }

  private statusColor(): string {
    if (this.running && this.sleeping) return this.palette.warning;
    return HEALTH_COLOR;
  }

  private requestImport(): void {
    this.importTrigger = this.importTrigger + 1;
  }

  private goBootPage(): void {
    try {
      this.getUIContext().getRouter().pushUrl({ url: 'pages/UmlBoot' });
    } catch (err) {
      this.message = '打开虚拟机画面失败：' + (err as BusinessError).message;
    }
  }

  private startVm(entry: VmEntry): void {
    this.pendingDelete = '';
    this.nextDisk = entry.fileName;
    this.goBootPage();
  }

  private tapDelete(entry: VmEntry): void {
    if (this.pendingDelete === entry.fileName) {
      this.removeVm(entry);
    } else {
      this.pendingDelete = entry.fileName;
      this.message = '再次点击「确认删除」以删除 ' + entry.displayName;
    }
  }

  private removeVm(entry: VmEntry): void {
    try {
      const disk = this.filesDir + '/' + entry.fileName;
      const data = disk + '.userdata';
      if (fileIo.accessSync(data)) fileIo.unlinkSync(data);
      if (fileIo.accessSync(disk)) fileIo.unlinkSync(disk);
      if (this.nextDisk === entry.fileName) this.nextDisk = '';
      this.pendingDelete = '';
      this.message = '已删除虚拟机 ' + entry.displayName;
      this.refresh();
    } catch (err) {
      this.message = '删除失败：' + (err as BusinessError).message;
    }
  }

  private toggleSleep(): void {
    if (guest.terminalSleeping()) {
      guest.terminalWake();
      this.message = '已恢复虚拟机运行';
    } else {
      guest.terminalMemoryPressure(true);
      this.message = '已请求暂停虚拟机（内存压力挂起）';
    }
    this.refreshStatus();
  }

  private topMenu(): MenuElement[] {
    return [
      { value: '＋ 导入 ROM 包', action: () => { this.requestImport(); } },
      { value: '打开虚拟机画面', action: () => { this.goBootPage(); } },
      { value: '刷新宿主资源', action: () => { this.refresh(); this.message = '已刷新宿主资源与虚拟机列表'; } },
      { value: '外观与主题', action: () => { this.showSettings = true; } }
    ];
  }

  private vmMenu(entry: VmEntry): MenuElement[] {
    return [
      { value: '设为默认启动盘', action: () => {
        this.nextDisk = entry.fileName;
        this.message = '已将 ' + entry.displayName + ' 设为默认启动盘';
      } },
      { value: '启动虚拟机', action: () => { this.startVm(entry); } },
      { value: '删除虚拟机', action: () => { this.tapDelete(entry); } }
    ];
  }

  @Builder
  detailLine(label: string, value: string) {
    Row() {
      Text(label).fontSize(12).fontColor(this.palette.muted)
      Blank()
      Text(value).fontSize(12).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
    }.width('100%')
  }

  @Builder
  metaChip(label: string, value: string) {
    Row({ space: 4 }) {
      Text(label).fontSize(10).fontColor(this.palette.muted)
      Text(value).fontSize(11).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
    }
    .padding({ left: 9, right: 9, top: 5, bottom: 5 })
    .borderRadius(8)
    .backgroundColor(this.palette.raised)
  }

  @Builder
  capabilityRow(title: string, desc: string, ready: boolean) {
    Row({ space: 10 }) {
      Circle().width(6).height(6).fill(ready ? HEALTH_COLOR : this.palette.muted)
      Column({ space: 2 }) {
        Text(title).fontSize(13).fontColor(this.palette.foreground)
        Text(desc).fontSize(11).fontColor(this.palette.muted)
      }.layoutWeight(1).alignItems(HorizontalAlign.Start)
      Text(ready ? '可用' : '规划中')
        .fontSize(10)
        .fontColor(ready ? HEALTH_COLOR : this.palette.muted)
        .padding({ left: 8, right: 8, top: 3, bottom: 3 })
        .borderRadius(999)
        .backgroundColor(this.palette.raised)
    }.width('100%')
  }

  @Builder
  hostCard() {
    Column({ space: 12 }) {
      Row() {
        Column({ space: 3 }) {
          Text('宿主资源').fontSize(17).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
          Text('决定能同时跑几个虚拟机').fontSize(11).fontColor(this.palette.muted)
        }.alignItems(HorizontalAlign.Start).layoutWeight(1)
        Row({ space: 5 }) {
          Circle().width(6).height(6).fill(this.statusColor())
          Text(this.statusText()).fontSize(11).fontColor(this.palette.secondary)
        }
        .padding({ left: 10, right: 10, top: 5, bottom: 5 })
        .borderRadius(999)
        .backgroundColor(this.palette.raised)
        .onClick(() => {
          if (this.running) this.toggleSleep();
        })
      }.width('100%').alignItems(VerticalAlign.Center)

      Row({ space: 14 }) {
        Stack({ alignContent: Alignment.Center }) {
          Progress({ value: this.storageUsedPercent, total: 100, type: ProgressType.Ring })
            .width(76).height(76)
            .color(this.palette.accent)
            .backgroundColor(this.palette.raised)
            .style({ strokeWidth: 6 })
          Column({ space: -1 }) {
            Text(this.storageUsedPercent.toString() + '%')
              .fontSize(17).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
            Text('已用').fontSize(9).fontColor(this.palette.muted)
          }.alignItems(HorizontalAlign.Center)
        }.width(78).height(78)

        Column({ space: 10 }) {
          Row() {
            Text('可用存储').fontSize(12).fontColor(this.palette.muted)
            Blank()
            Text(this.formatGiB(this.freeStorage()) + ' / ' + this.formatGiB(this.storageTotal))
              .fontSize(13).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
          }.width('100%')
          Row({ space: 10 }) {
            Column({ space: 2 }) {
              Text('Guest 预算').fontSize(10).fontColor(this.palette.muted)
              Text(this.formatMibText(guest.terminalMaxRam())).fontSize(13).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
            }.alignItems(HorizontalAlign.Start).layoutWeight(1)
            Column({ space: 2 }) {
              Text('并发 Worker').fontSize(10).fontColor(this.palette.muted)
              Text((this.running ? '1' : '0') + ' / 4').fontSize(13).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
            }.alignItems(HorizontalAlign.Start).layoutWeight(1)
            Column({ space: 2 }) {
              Text('vCPU 上限').fontSize(10).fontColor(this.palette.muted)
              Text(guest.terminalMaxCpus().toString() + ' 核').fontSize(13).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
            }.alignItems(HorizontalAlign.Start).layoutWeight(1)
          }.width('100%')
        }.layoutWeight(1).alignItems(HorizontalAlign.Start)
      }.width('100%').alignItems(VerticalAlign.Center)

      Divider().color(this.palette.border).strokeWidth(0.5)

      Row() {
        Text(this.showDetail ? '收起虚拟内存与 vCPU 明细' : '展开虚拟内存与 vCPU 明细')
          .fontSize(12).fontColor(this.palette.secondary)
        Blank()
        Image($r('app.media.ic_chevron'))
          .width(18).height(18)
          .fillColor(this.palette.secondary)
          .rotate({ angle: this.showDetail ? 180 : 0 })
      }
      .width('100%')
      .padding({ top: 2, bottom: 2 })
      .onClick(() => {
        this.showDetail = !this.showDetail;
      })

      if (this.showDetail) {
        Column({ space: 9 }) {
          this.detailLine('可用内存预算', this.formatMibText(guest.terminalMaxRam()))
          this.detailLine('最大 vCPU', guest.terminalMaxCpus().toString() + ' 核')
          this.detailLine('并发 Worker 上限', (this.running ? '1' : '0') + ' / 4')
          this.detailLine('可用存储', this.formatGiB(this.freeStorage()))
          this.detailLine('图形后端', guest.hasUml() ? 'Virgl / Venus（已内嵌）' : '未加载')
          this.detailLine('Android 后端', guest.hasAndroidLinux() ? 'UML 内核 + EROFS/ext4' : '未注入')
        }.width('100%').padding(12).borderRadius(12).backgroundColor(this.palette.raised)
      }
    }
    .width('100%').padding(16).borderRadius(22)
    .backgroundColor(this.palette.surface)
    .border({ width: 1, color: this.palette.border })
  }

  @Builder
  emptyState() {
    Column({ space: 12 }) {
      Stack({ alignContent: Alignment.Center }) {
        Image($r('app.media.ic_android')).width(34).height(34).fillColor(this.palette.accent)
      }
      .width(68).height(68).borderRadius(22)
      .backgroundColor(this.palette.raised)
      .border({ width: 1, color: this.palette.border })

      Text('还没有虚拟机').fontSize(17).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
      Text('请先导入一个虚拟机，支持 OTA 卡刷包（ZIP / payload.bin）、GSI 的 system.img 或整包 ROM.zip。')
        .fontSize(12).fontColor(this.palette.muted).textAlign(TextAlign.Center).lineHeight(19)
        .constraintSize({ maxWidth: 286 })

      Button() {
        Row({ space: 6 }) {
          Image($r('app.media.ic_plus')).width(16).height(16).fillColor(this.palette.onAccent)
          Text('导入 ROM').fontSize(14).fontWeight(FontWeight.Medium).fontColor(this.palette.onAccent)
        }
      }
      .height(42).padding({ left: 20, right: 20 }).borderRadius(12)
      .backgroundColor(this.palette.accent)
      .onClick(() => {
        this.requestImport();
      })
    }
    .width('100%').padding({ top: 26, bottom: 26, left: 16, right: 16 }).borderRadius(22)
    .backgroundColor(this.palette.surface)
    .border({ width: 1, color: this.palette.border, style: BorderStyle.Dashed })
    .alignItems(HorizontalAlign.Center)
  }

  @Builder
  vmCard(entry: VmEntry) {
    Column({ space: 11 }) {
      Row({ space: 12 }) {
        Stack({ alignContent: Alignment.Center }) {
          Image(entry.android ? $r('app.media.ic_android') : $r('app.media.ic_terminal'))
            .width(30).height(30)
            .fillColor(this.nextDisk === entry.fileName ? this.palette.accent : this.palette.secondary)
        }
        .width(56).height(56).borderRadius(16)
        .backgroundColor(this.palette.raised)
        .border({ width: 1, color: this.nextDisk === entry.fileName ? this.palette.accent : this.palette.border })

        Column({ space: 6 }) {
          Text(entry.displayName)
            .fontSize(16).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
            .maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis })
          Row({ space: 6 }) {
            Text(entry.android ? 'Android GSI' : 'Linux')
              .fontSize(10).fontColor(this.palette.accent)
              .padding({ left: 7, right: 7, top: 3, bottom: 3 })
              .borderRadius(6).backgroundColor(this.palette.raised)
            if (this.nextDisk === entry.fileName) {
              Text(this.running ? (this.sleeping ? '已暂停' : '运行中') : '下次启动')
                .fontSize(10)
                .fontColor(this.palette.selectedText)
                .padding({ left: 7, right: 7, top: 3, bottom: 3 })
                .borderRadius(6).backgroundColor(this.palette.selected)
            }
          }
        }.layoutWeight(1).alignItems(HorizontalAlign.Start)

        Button() {
          Image($r('app.media.ic_more')).width(18).height(18).fillColor(this.palette.secondary)
        }
        .width(34).height(34).borderRadius(10).padding(0)
        .backgroundColor(this.palette.raised)
        .bindMenu(this.vmMenu(entry))
      }.width('100%').alignItems(VerticalAlign.Center)

      Row({ space: 8 }) {
        this.metaChip('系统盘', this.formatBytes(entry.diskBytes))
        this.metaChip('数据盘', entry.userdataBytes > 0 ? this.formatBytes(entry.userdataBytes) : '未初始化')
      }.width('100%')

      Row({ space: 8 }) {
        Button() {
          Row({ space: 6 }) {
            Image((this.running && this.nextDisk === entry.fileName && !this.sleeping) ?
              $r('app.media.ic_pause') : $r('app.media.ic_play'))
              .width(16).height(16).fillColor(this.palette.onAccent)
            Text(this.running && this.nextDisk === entry.fileName ? (this.sleeping ? '已暂停' : '打开画面') : '启动')
              .fontSize(14).fontWeight(FontWeight.Medium).fontColor(this.palette.onAccent)
          }
        }
        .layoutWeight(1).height(42).borderRadius(12).padding(0)
        .backgroundColor(this.palette.accent)
        .onClick(() => {
          if (this.running && this.nextDisk === entry.fileName) {
            this.goBootPage();
          } else {
            this.startVm(entry);
          }
        })

        Button() {
          if (this.pendingDelete === entry.fileName) {
            Text('确认删除').fontSize(12).fontWeight(FontWeight.Medium).fontColor(DANGER_COLOR)
          } else {
            Image($r('app.media.ic_trash')).width(18).height(18).fillColor(this.palette.secondary)
          }
        }
        .width(this.pendingDelete === entry.fileName ? 82 : 44)
        .height(42).borderRadius(12).padding(0)
        .backgroundColor(this.pendingDelete === entry.fileName ? '#22F87171' : this.palette.raised)
        .onClick(() => {
          this.tapDelete(entry);
        })
      }.width('100%')
    }
    .width('100%').padding(14).borderRadius(20)
    .backgroundColor(this.palette.surface)
    .border({ width: 1, color: this.nextDisk === entry.fileName ? this.palette.accent : this.palette.border })
  }

  @Builder
  capabilityCard() {
    Column({ space: 12 }) {
      Row({ space: 10 }) {
        Stack({ alignContent: Alignment.Center }) {
          Image($r('app.media.ic_chip')).width(20).height(20).fillColor(this.palette.accent)
        }.width(36).height(36).borderRadius(11).backgroundColor(this.palette.raised)
        Column({ space: 2 }) {
          Text('设备映射与调试').fontSize(15).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
          Text('AndVM 风格能力面板 · 当前 HAP 实际支持情况').fontSize(11).fontColor(this.palette.muted)
        }.layoutWeight(1).alignItems(HorizontalAlign.Start)
      }.width('100%')
      this.capabilityRow('图形显示', 'Virgl / Venus 硬件渲染链路', true)
      this.capabilityRow('定位与麦克风', '由 HarmoSail 宿主接收器按需转发', true)
      this.capabilityRow('休眠与恢复', '内存压力挂起 / 唤醒并保留现场', true)
      this.capabilityRow('ADB 5555 · 九项设备映射 · 悬浮窗', '后续版本扩展', false)
    }
    .width('100%').padding(16).borderRadius(22)
    .backgroundColor(this.palette.surface)
    .border({ width: 1, color: this.palette.border })
  }

  build() {
    Stack({ alignContent: Alignment.BottomEnd }) {
      Scroll() {
        Column({ space: 14 }) {
          Row({ space: 10 }) {
            Stack({ alignContent: Alignment.Center }) {
              Image($r('app.media.ic_android')).width(26).height(26).fillColor(this.palette.onAccent)
            }
            .width(44).height(44).borderRadius(14).backgroundColor(this.palette.accent)

            Column({ space: 2 }) {
              Text('AndVM').fontSize(24).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
              Text('Android 通用内核 GSI 虚拟机').fontSize(11).fontColor(this.palette.muted)
            }.layoutWeight(1).alignItems(HorizontalAlign.Start)

            Button() {
              Image($r('app.media.ic_grid')).width(19).height(19).fillColor(this.palette.foreground)
            }
            .width(38).height(38).borderRadius(19).padding(0)
            .backgroundColor(this.palette.raised)
            .border({ width: 1, color: this.palette.border })
            .bindMenu(this.topMenu())

            Button() {
              Image($r('app.media.ic_tune')).width(19).height(19).fillColor(this.palette.foreground)
            }
            .width(38).height(38).borderRadius(19).padding(0)
            .backgroundColor(this.palette.raised)
            .border({ width: 1, color: this.palette.border })
            .onClick(() => {
              this.showSettings = true;
            })
          }.width('100%').alignItems(VerticalAlign.Center)

          this.hostCard()

          Row() {
            Text('虚拟机').fontSize(17).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
            Text(this.vms.length.toString())
              .fontSize(11).fontColor(this.palette.accent)
              .padding({ left: 8, right: 8, top: 3, bottom: 3 })
              .borderRadius(999).backgroundColor(this.palette.raised)
              .margin({ left: 8 })
            Blank()
            if (this.vms.length > 0) {
              Row({ space: 5 }) {
                Image($r('app.media.ic_plus')).width(14).height(14).fillColor(this.palette.foreground)
                Text('新建').fontSize(12).fontColor(this.palette.foreground)
              }
              .padding({ left: 10, right: 10, top: 6, bottom: 6 })
              .borderRadius(10).backgroundColor(this.palette.raised)
              .onClick(() => {
                this.requestImport();
              })
            }
          }.width('100%').alignItems(VerticalAlign.Center)

          if (this.vms.length === 0) {
            this.emptyState()
          } else {
            ForEach(this.vms, (entry: VmEntry) => {
              this.vmCard(entry)
            }, (entry: VmEntry): string => entry.fileName + '|' + (this.nextDisk === entry.fileName ? '1' : '0') + '|' +
              (this.running ? '1' : '0') + '|' + (this.pendingDelete === entry.fileName ? '1' : '0'))
          }

          StarterSelector({ filesDir: this.filesDir, homeStyle: true, importTrigger: this.importTrigger })

          this.capabilityCard()

          if (this.message) {
            Row({ space: 8 }) {
              Circle().width(6).height(6).fill(this.palette.accent)
              Text(this.message).fontSize(12).fontColor(this.palette.secondary).layoutWeight(1)
            }
            .width('100%').padding(12).borderRadius(14).backgroundColor(this.palette.raised)
          }
        }
        .width('100%')
        .padding({ left: 16, right: 16, top: 12, bottom: 110 })
      }
      .width('100%').height('100%').scrollBar(BarState.Off)

      Button() {
        Image($r('app.media.ic_plus')).width(24).height(24).fillColor(this.palette.onAccent)
      }
      .id('andvm-fab').width(56).height(56).borderRadius(28).padding(0)
      .backgroundColor(this.palette.accent)
      .shadow({ radius: 18, color: '#55000000', offsetX: 0, offsetY: 6 })
      .margin({ right: 18, bottom: 22 })
      .onClick(() => {
        this.requestImport();
      })

      if (this.showSettings) {
        Stack({ alignContent: Alignment.Bottom }) {
          Column().width('100%').height('100%').backgroundColor('#99000000').onClick(() => {
            this.showSettings = false;
          })
          Column({ space: 8 }) {
            Row() {
              Text('外观与主题').fontSize(18).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
              Blank()
              Button('完成').fontSize(13).height(34).borderRadius(10)
                .backgroundColor(this.palette.accent).fontColor(this.palette.onAccent)
                .onClick(() => {
                  this.showSettings = false;
                })
            }.width('100%').alignItems(VerticalAlign.Center)
            Scroll() {
              Column() {
                AppearanceSettings()
              }.width('100%').padding({ bottom: 16 })
            }.layoutWeight(1).scrollBar(BarState.Off)
          }
          .width('100%').height('78%')
          .padding({ left: 16, right: 16, top: 16 })
          .backgroundColor(this.palette.surface)
          .borderRadius({ topLeft: 24, topRight: 24 })
        }.width('100%').height('100%')
      }
    }
    .width('100%').height('100%')
    .backgroundColor(this.palette.background)
  }
}
