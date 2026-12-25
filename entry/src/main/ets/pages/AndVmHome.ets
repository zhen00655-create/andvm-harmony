import { AppPalette, makePalette } from '../theme/Appearance';
import { fileIo, statfs } from '@kit.CoreFileKit';
import { BusinessError } from '@kit.BasicServicesKit';
import guest from 'libharmosail.so';
import { StarterSelector } from '../components/StarterSelector';

interface VmEntry {
  fileName: string;
  displayName: string;
  android: boolean;
  userdataBytes: number;
}

const VM_FILE_RE: RegExp = /^harmosail-vm-[a-zA-Z0-9_.-]+\.(img|erofs|android)$/;

function vmDisplayName(fileName: string): string {
  const raw = fileName.replace(/^harmosail-vm-/, '').replace(/\.(img|erofs|android)$/, '');
  const marker = raw.indexOf('-');
  return marker > 0 ? raw.slice(marker + 1) : raw;
}

@Entry
@Component
struct AndVmHome {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @StorageLink('umlBootDisk') nextDisk: string = '';
  @State vms: VmEntry[] = [];
  @State message: string = '';
  @State running: boolean = false;
  @State sleeping: boolean = false;
  private filesDir: string = this.getUIContext().getHostContext()!.filesDir;

  aboutToAppear(): void {
    this.refresh();
  }

  private refresh(): void {
    try {
      const names = fileIo.listFileSync(this.filesDir);
      const list: VmEntry[] = [];
      for (const name of names) {
        if (!VM_FILE_RE.test(name)) continue;
        if (name.endsWith('.android') && !guest.hasAndroidLinux()) continue;
        let dataBytes: number = 0;
        try {
          const dataPath = this.filesDir + '/' + name + '.userdata';
          if (fileIo.accessSync(dataPath)) dataBytes = fileIo.statSync(dataPath).size;
        } catch (_) {
          dataBytes = 0;
        }
        list.push({
          fileName: name,
          displayName: vmDisplayName(name),
          android: name.endsWith('.android'),
          userdataBytes: dataBytes
        });
      }
      this.vms = list;
      this.running = guest.terminalRunning();
      this.sleeping = guest.terminalSleeping();
    } catch (err) {
      this.message = '读取虚拟机列表失败：' + (err as BusinessError).message;
    }
  }

  private removeVm(entry: VmEntry): void {
    try {
      const disk = this.filesDir + '/' + entry.fileName;
      const data = disk + '.userdata';
      if (fileIo.accessSync(data)) fileIo.unlinkSync(data);
      if (fileIo.accessSync(disk)) fileIo.unlinkSync(disk);
      if (this.nextDisk === entry.fileName) this.nextDisk = '';
      this.message = '已删除虚拟机 ' + entry.displayName;
      this.refresh();
    } catch (err) {
      this.message = '删除失败：' + (err as BusinessError).message;
    }
  }

  private restart(): void {
    try {
      const context = this.getUIContext().getHostContext()!;
      context.getApplicationContext().restartApp({
        bundleName: context.applicationInfo.name,
        abilityName: 'EntryAbility'
      });
    } catch (err) {
      this.message = '重启失败：' + (err as BusinessError).message;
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
    this.refresh();
  }

  private formatMib(bytes: number): string {
    return (bytes / 1048576).toFixed(0) + ' MiB';
  }

  build() {
    Scroll() {
      Column({ space: 12 }) {
      Row() {
        Column({ space: 4 }) {
          Text('AndVM 鸿蒙版')
            .fontSize(22).fontWeight(FontWeight.Bold).fontColor(this.palette.foreground)
          Text('Android 通用内核 GSI 虚拟机 · HarmonyOS 原生 HAP')
            .fontSize(12).fontColor(this.palette.muted)
        }.alignItems(HorizontalAlign.Start).layoutWeight(1)
        Text(this.running ? (this.sleeping ? '已暂停' : '运行中') : '已就绪')
          .fontSize(13).fontColor(this.palette.accent)
      }.width('100%')

      Column({ space: 8 }) {
        Text('宿主资源').fontSize(15).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
        Row({ space: 12 }) {
          Column({ space: 2 }) {
            Text('CPU 上限').fontSize(11).fontColor(this.palette.muted)
            Text(guest.terminalMaxCpus().toString() + ' 核').fontSize(15).fontColor(this.palette.foreground)
          }.layoutWeight(1)
          Column({ space: 2 }) {
            Text('Guest 内存预算').fontSize(11).fontColor(this.palette.muted)
            Text(this.formatMib(guest.terminalMaxRam() * 1048576)).fontSize(15).fontColor(this.palette.foreground)
          }.layoutWeight(1)
          Column({ space: 2 }) {
            Text('可用存储').fontSize(11).fontColor(this.palette.muted)
            Text((statfs.getFreeSizeSync(this.filesDir) / 1073741824).toFixed(1) + ' GiB')
              .fontSize(15).fontColor(this.palette.foreground)
          }.layoutWeight(1)
        }.width('100%')
        Text('并发 Worker：0 / 4（单实例原生 UML 内核 + Kernarium ARM64 执行器）')
          .fontSize(11).fontColor(this.palette.muted)
      }.width('100%').padding(14).backgroundColor(this.palette.raised).borderRadius(12)

      Column({ space: 10 }) {
        Text('虚拟机（' + this.vms.length + '）')
          .fontSize(15).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
        if (this.vms.length === 0) {
          Text('还没有 ROM。请点击下方「ROM 包 → 导入 ROM 包」选择 OTA 卡刷包（.zip / payload.bin）或完整系统盘镜像（.img / .erofs / .zst）。')
            .fontSize(12).fontColor(this.palette.muted).width('100%')
        } else {
          ForEach(this.vms, (entry: VmEntry) => {
            Row({ space: 10 }) {
              Column({ space: 3 }) {
                Text(entry.displayName).fontSize(13).fontColor(this.palette.foreground)
                Text((entry.android ? 'Android GSI' : 'Linux') + ' · 数据盘 ' +
                  this.formatMib(entry.userdataBytes) + (this.nextDisk === entry.fileName ? ' · 已选为下次启动' : ''))
                  .fontSize(11).fontColor(this.palette.muted)
              }.layoutWeight(1).alignItems(HorizontalAlign.Start)
              Button('启动').fontSize(12).height(32).backgroundColor(this.palette.accent)
                .fontColor(this.palette.onAccent)
                .onClick(() => {
                  this.nextDisk = entry.fileName;
                  this.restart();
                })
              Button('删除').fontSize(12).height(32).backgroundColor(this.palette.raised)
                .fontColor(this.palette.foreground)
                .onClick(() => this.removeVm(entry))
            }.width('100%').padding(10).backgroundColor(this.palette.canvas).borderRadius(10)
          }, (entry: VmEntry) => entry.fileName)
        }
        StarterSelector({ filesDir: this.filesDir })
      }.width('100%').padding(14).backgroundColor(this.palette.raised).borderRadius(12)

      Row({ space: 8 }) {
        Button('进入 Android 桌面')
          .layoutWeight(1).fontSize(13).backgroundColor(this.palette.accent).fontColor(this.palette.onAccent)
          .onClick(() => this.getUIContext().getRouter().pushUrl({ url: 'pages/UmlBoot' }))
        Button(this.sleeping ? '恢复运行' : '暂停快照')
          .layoutWeight(1).fontSize(13).backgroundColor(this.palette.raised).fontColor(this.palette.foreground)
          .onClick(() => this.toggleSleep())
      }.width('100%')

      Column({ space: 6 }) {
        Text('设备映射与调试').fontSize(14).fontWeight(FontWeight.Medium).fontColor(this.palette.foreground)
        Text('定位与麦克风：由 HarmoSail 宿主接收器按需转发；网络：SLiRP 虚拟以太网与宿主回环端口转发。')
          .fontSize(11).fontColor(this.palette.muted).width('100%')
        Text('待扩展：ADB 5555 直连、九项设备映射、可缩放悬浮窗、Recovery/Magisk/OTA 与快照回滚。')
          .fontSize(11).fontColor(this.palette.secondary).width('100%')
      }.width('100%').padding(14).backgroundColor(this.palette.raised).borderRadius(12)

      if (this.message.length > 0) {
        Text(this.message).fontSize(12).fontColor(this.palette.secondary).width('100%')
      }
    }
      .padding(14)
      .width('100%')
    }
    .width('100%')
    .height('100%')
    .backgroundColor(this.palette.background)
  }
}
