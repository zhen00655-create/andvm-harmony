import { AppPalette, makePalette } from '../theme/Appearance';
import { LengthMetrics } from '@kit.ArkUI';
import { BusinessError } from '@kit.BasicServicesKit';
import { fileIo, picker } from '@kit.CoreFileKit';
import { taskpool, util } from '@kit.ArkTS';
import guest from 'libharmosail.so';

@Concurrent
function decompress(sourceFd: number, outputFd: number): void {
  guest.decompressStarter(sourceFd, outputFd);
}

function delay(ms: number): Promise<void> {
  return new Promise<void>((resolve: () => void) => {
    setTimeout(() => {
      resolve();
    }, ms);
  });
}

PersistentStorage.persistProp<string>('umlBootDisk', '');
let checkedPendingImports: boolean = false;

function readAt(fd: number, offset: number, size: number): DataView {
  const bytes = new ArrayBuffer(size);
  fileIo.lseek(fd, offset, fileIo.WhenceType.SEEK_SET);
  if (fileIo.readSync(fd, bytes) !== size) {
    throw new Error('镜像数据不完整');
  }
  return new DataView(bytes);
}

function lba(view: DataView, offset: number): number {
  return view.getUint32(offset, true) + view.getUint32(offset + 4, true) * 4294967296;
}

function verifyStarter(fd: number, erofs: boolean): void {
  const size = fileIo.statSync(fd).size;
  if (erofs) {
    if (size < 4096 || size % 512 !== 0 || readAt(fd, 1024, 4).getUint32(0, true) !== 0xe0f5e1e2) {
      throw new Error('EROFS 超级块无效');
    }
    return;
  }
  const header = readAt(fd, 512, 92);
  if (size % 512 !== 0 || header.getUint32(0) !== 0x45464920 || header.getUint32(4) !== 0x50415254) {
    throw new Error('需要使用 512 字节扇区的原始 GPT 镜像');
  }
  const table = lba(header, 72) * 512;
  if (table < 1024 || table + 128 > size || header.getUint32(84, true) < 128) {
    throw new Error('GPT 分区表超出镜像范围');
  }
  const part = readAt(fd, table, 128);
  const start = lba(part, 32) * 512;
  const end = (lba(part, 40) + 1) * 512;
  if (start <= table || start + 2048 > end || end > size ||
    readAt(fd, start + 1024 + 56, 2).getUint16(0, true) !== 0xef53) {
    throw new Error('第一分区需要包含 ext4 根文件系统');
  }
}

function verifyAndroidGsi(fd: number): void {
  const size = fileIo.statSync(fd).size;
  if (size < 4096 || size % 512 !== 0) {
    throw new Error('GSI 镜像大小或扇区对齐无效');
  }
  // EROFS superblock at offset 1024, or raw ext4 superblock at 1024 + 56.
  const erofsMagic = readAt(fd, 1024, 4).getUint32(0, true) === 0xe0f5e1e2;
  const ext4Magic = readAt(fd, 1024 + 56, 2).getUint16(0, true) === 0xef53;
  if (erofsMagic || ext4Magic) return;
  // GPT image: locate the Android system partition by GPT name (init_boot/recovery may come first).
  const header = readAt(fd, 512, 92);
  if (header.getUint32(0) !== 0x45464920 || header.getUint32(4) !== 0x50415254) {
    throw new Error('需要原始 GSI system.img（EROFS/ext4）或 GPT 系统镜像');
  }
  const table = lba(header, 72) * 512;
  const count = Math.min(header.getUint32(80, true), 128);
  const entrySize = header.getUint32(84, true);
  if (table < 1024 || table + count * entrySize > size || entrySize < 128) {
    throw new Error('GPT 分区表超出镜像范围');
  }
  const decoder = util.TextDecoder.create('utf-16le');
  let start = -1;
  let fallback = -1;
  for (let i = 0; i < count; i++) {
    const entry = readAt(fd, table + i * entrySize, 128);
    const bytes = new Uint8Array(entry.buffer, entry.byteOffset + 56, 72);
    let end = 72;
    for (let j = 0; j + 1 < 72; j += 2) {
      if (bytes[j] === 0 && bytes[j + 1] === 0) {
        end = j;
        break;
      }
    }
    if (end === 0) continue;
    const nameBytes = new Uint8Array(end);
    for (let j = 0; j < end; j++) nameBytes[j] = bytes[j];
    const name = decoder.decodeToString(nameBytes);
    if (name !== 'system' && name !== 'system_ext' && name !== 'product' &&
      name !== 'vendor' && name !== 'odm') continue;
    const first = lba(entry, 32) * 512;
    const last = (lba(entry, 40) + 1) * 512;
    if (first <= table || last > size || last <= first) continue;
    if (name === 'system') start = first;
    if (fallback < 0) fallback = first;
  }
  if (start < 0) start = fallback;
  if (start < 0) {
    throw new Error('GPT 缺少 system / vendor / product 等 Android 分区');
  }
  const partErofs = readAt(fd, start + 1024, 4).getUint32(0, true) === 0xe0f5e1e2;
  const partExt4 = readAt(fd, start + 1024 + 56, 2).getUint16(0, true) === 0xef53;
  if (!partErofs && !partExt4) {
    throw new Error('Android 系统分区未包含 EROFS/ext4 文件系统');
  }
}

function label(name: string): string {
  return name.length > 0 ? name.slice('harmosail-vm-'.length + 36 + 1).replace(/\.(img|erofs|android)$/, '') : '默认启动盘';
}

@Component
export struct StarterSelector {
  @StorageLink('appPalette') palette: AppPalette = makePalette('blue', true);
  @Prop bootDisk: string = '';
  @Prop beforeBoot: boolean = false;
  @Prop filesDir: string;
  @Prop @Watch('onImportTrigger') importTrigger: number = 0;
  @Prop homeStyle: boolean = false;
  @StorageLink('umlBootDisk') nextDisk: string = '';
  @State choices: string[] = [];
  @State message: string = '';
  @State importing: boolean = false;
  @State otaImporting: boolean = false;

  onImportTrigger(): void {
    if (this.importTrigger > 0 && !this.importing) {
      this.importRom();
    }
  }

  aboutToAppear(): void {
    try {
      const names = fileIo.listFileSync(this.filesDir);
      this.choices = names.filter((s: string): boolean => (!s.endsWith('.android') || guest.hasAndroidLinux()) && /^harmosail-vm-[a-zA-Z0-9_.-]+\.(img|erofs|android)$/.test(s));
      // An application killed during decompression cannot run the finally
      // block. Only clear unpublished files on the first view in this process.
      if (!checkedPendingImports) {
        checkedPendingImports = true;
        names.filter((s: string) => /^harmosail-vm-[a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12}-[a-zA-Z0-9_.-]+\.(img|erofs|android)\.part$/.test(s))
          .forEach((s: string) => fileIo.unlinkSync(this.filesDir + '/' + s));
      }
    } catch (error) {
      this.message = '读取启动盘列表失败，' + (error as Error).message;
    }
  }

  private async importRom(): Promise<void> {
    if (this.importing) return;
    this.importing = true;
    this.message = '';
    let temporary = '';
    try {
      const dialog = new picker.DocumentViewPicker(this.getUIContext().getHostContext()!);
      const files = await dialog.select({
        maxSelectNumber: 1,
        fileSuffixFilters: ['Android ROM 包|.zip,.ozip,.bin,.img,.erofs,.zst']
      });
      if (files.length === 0) return;
      const filename = decodeURIComponent(files[0].split('/').pop() ?? 'system.img');
      if (/\.(zip|ozip|bin)$/i.test(filename)) {
        const stem = filename.replace(/\.(zip|ozip|bin)$/i, '')
          .replace(/[^A-Za-z0-9_.-]+/g, '-').slice(0, 60) || 'ROM';
        const name = 'harmosail-vm-' + util.generateRandomUUID() + '-' + stem + '.android';
        temporary = this.filesDir + '/' + name + '.part';
        this.otaImporting = true;
        this.message = '正在分析 ROM 包';
        try {
          const source = await fileIo.open(files[0], fileIo.OpenMode.READ_ONLY);
          try {
            const destination = await fileIo.open(temporary, fileIo.OpenMode.CREATE | fileIo.OpenMode.READ_WRITE);
            try {
              guest.importRomStart(source.fd, destination.fd);
              while (true) {
                const status = guest.importRomStatus();
                if (status.stage) {
                  this.message = status.running && status.percent > 0 ?
                    status.stage + ' · ' + status.percent + '%' : status.stage;
                }
                if (!status.running) {
                  if (status.done && status.ok) break;
                  throw new Error(status.cancelled ? '已取消导入' : (status.message || 'ROM 包导入失败'));
                }
                await delay(400);
              }
              await fileIo.fsync(destination.fd);
            } finally {
              await fileIo.close(destination);
            }
          } finally {
            await fileIo.close(source);
          }
        } finally {
          this.otaImporting = false;
        }
        this.message = '正在校验生成的系统盘';
        const check = await fileIo.open(temporary, fileIo.OpenMode.READ_ONLY);
        try {
          verifyAndroidGsi(check.fd);
        } finally {
          await fileIo.close(check);
        }
        await fileIo.rename(temporary, this.filesDir + '/' + name);
        temporary = '';
        this.choices = [...this.choices, name];
        this.nextDisk = name;
        this.message = guest.hasAndroidLinux() ?
          ('ROM 已导入：' + label(name) + '，重启 AndVM 鸿蒙版后启动') :
          ('ROM 已导入：' + label(name) + '；但 libharmosail_android.so 尚未注入，当前无法开机');
        return;
      }
      const compressed = /\.zst$/i.test(filename);
      const unpacked = filename.replace(/\.zst$/i, '');
      if (!/\.(img|erofs|android)$/i.test(unpacked)) {
        this.message = '仅支持裸 GSI 镜像（.img / .erofs / .zst）；OTA ZIP / payload.bin 需先提取 system.img';
        return;
      }
      const stem = unpacked.replace(/\.(img|erofs|android)$/i, '')
        .replace(/[^A-Za-z0-9_.-]+/g, '-').slice(0, 75);
      const name = 'harmosail-vm-' + util.generateRandomUUID() + '-' + (stem || 'GSI') + '.android';
      temporary = this.filesDir + '/' + name + '.part';
      const source = await fileIo.open(files[0], fileIo.OpenMode.READ_ONLY);
      try {
        if (compressed) {
          this.message = '正在解压 ROM 镜像';
          const destination = await fileIo.open(temporary, fileIo.OpenMode.CREATE | fileIo.OpenMode.WRITE_ONLY);
          try {
            await taskpool.execute(decompress, source.fd, destination.fd);
          } finally {
            await fileIo.close(destination);
          }
        } else {
          verifyAndroidGsi(source.fd);
          this.message = '正在复制 ROM 镜像';
          fileIo.lseek(source.fd, 0, fileIo.WhenceType.SEEK_SET);
          await fileIo.copyFile(source.fd, temporary);
        }
      } finally {
        await fileIo.close(source);
      }
      const copy = await fileIo.open(temporary, fileIo.OpenMode.READ_WRITE);
      try {
        this.message = '正在校验 Android GSI 镜像';
        verifyAndroidGsi(copy.fd);
        await fileIo.fsync(copy.fd);
      } finally {
        await fileIo.close(copy);
      }
      await fileIo.rename(temporary, this.filesDir + '/' + name);
      temporary = '';
      this.choices = [...this.choices, name];
      this.nextDisk = name;
      this.message = guest.hasAndroidLinux() ?
        ('ROM 已导入：' + label(name) + '，可在虚拟机卡片中点击启动') :
        ('ROM 已导入：' + label(name) + '；但 libharmosail_android.so 尚未注入，当前无法开机');
    } catch (error) {
      const message = (error as BusinessError).code === 13900025 ?
        '手机存储空间不足，请释放空间后重新导入' : (error as Error).message;
      this.message = '导入失败，' + message;
    } finally {
      this.importing = false;
      try {
        if (temporary && fileIo.accessSync(temporary)) await fileIo.unlink(temporary);
      } catch (error) {
        this.message += '；临时文件清理失败，' + (error as Error).message;
      }
    }
  }

  private menu(): MenuElement[] {
    const items: MenuElement[] = [
      { value: '＋ 导入 ROM（OTA ZIP / payload.bin / 镜像）', action: () => { this.importRom(); } }
    ];
    if (this.nextDisk) {
      items.push({ value: '清除下次启动盘', action: () => { this.nextDisk = ''; this.message = ''; } });
    }
    for (const name of this.choices) {
      items.push({ value: '下次启动 ' + label(name), action: () => { this.nextDisk = name; this.message = ''; } });
    }
    return items;
  }

  private restart(): void {
    try {
      this.getUIContext().getRouter().pushUrl({ url: 'pages/UmlBoot' });
    } catch (error) {
      this.message = '打开虚拟机页面失败，' + (error as Error).message;
    }
  }

  build() {
    if (this.homeStyle) {
      Column({ space: 8 }) {
        Row({ space: 8 }) {
          Button() {
            Row({ space: 8 }) {
              Image($r('app.media.ic_plus')).width(20).height(20).fillColor(this.palette.onAccent)
              Text('导入 ROM').fontSize(16).fontWeight(FontWeight.Bold).fontColor(this.palette.onAccent)
              if (this.nextDisk) {
                Text('· ' + label(this.nextDisk)).fontSize(12).fontColor(this.palette.onAccent)
                  .maxLines(1).textOverflow({ overflow: TextOverflow.Ellipsis }).constraintSize({ maxWidth: 130 })
              }
            }
          }
          .id('andvm-import-rom').layoutWeight(1).height(52).borderRadius(16).padding(0)
          .backgroundColor(this.palette.accent).enabled(!this.importing)
          .onClick(() => { this.importRom(); })

          Button() {
            Image($r('app.media.ic_chevron')).width(20).height(20).fillColor(this.palette.foreground)
          }
          .id('andvm-disk-menu').width(52).height(52).borderRadius(16).padding(0)
          .backgroundColor(this.palette.raised)
          .border({ width: 1, color: this.palette.border })
          .enabled(!this.importing).bindMenu(this.menu())
        }.width('100%')

        if (this.otaImporting) {
          Button('取消导入').id('andvm-cancel-rom-import').width('100%').height(40).borderRadius(12)
            .backgroundColor(this.palette.raised).fontColor(this.palette.foreground)
            .onClick(() => { guest.importRomCancel(); })
        }
        Text('支持 OTA 卡刷包（ZIP / payload.bin）与 GSI / EROFS 镜像，右侧按钮可切换默认启动盘')
          .fontSize(11).fontColor(this.palette.muted).width('100%').textAlign(TextAlign.Center)
        if (this.message) {
          Text(this.message).fontSize(12).fontColor(this.palette.secondary).width('100%')
        }
      }.width('100%')
    } else {
      Flex({ wrap: FlexWrap.Wrap, space: { main: LengthMetrics.vp(6), cross: LengthMetrics.vp(6) } }) {
        Button('ROM 包 · ' + label(this.nextDisk)).id('uml-starter').fontSize(14).height(42).borderRadius(9).backgroundColor(this.palette.raised).fontColor(this.palette.foreground)
          .enabled(!this.importing).bindMenu(this.menu())
        if (this.otaImporting) {
          Button('取消导入').id('uml-cancel-rom-import').fontSize(14).height(42).borderRadius(9).backgroundColor(this.palette.raised).fontColor(this.palette.foreground)
            .onClick(() => { guest.importRomCancel(); })
        }
        if (this.beforeBoot || this.nextDisk !== this.bootDisk) {
          Button('启动所选系统').id('uml-restart-system').fontSize(14).height(42).borderRadius(9).backgroundColor(this.palette.accent).fontColor(this.palette.onAccent)
            .enabled(!this.importing).onClick(() => this.restart())
        }
        if (this.message) {
          Text(this.message).fontSize(13).fontColor(this.palette.secondary).width('100%')
        }
      }.width('100%')
    }
  }
}
