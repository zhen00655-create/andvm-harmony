import { fileIo, statfs } from '@kit.CoreFileKit';
import BuildProfile from 'BuildProfile';

export function startSpaceNotice(filesDir: string, cacheDir: string, disk: string): string {
  const firstAndroidBoot = disk.endsWith('.android') && !fileIo.accessSync(filesDir + '/' + disk + '.userdata');
  const neededMiB = firstAndroidBoot ? 3072 : 1536;
  let available = statfs.getFreeSizeSync(filesDir);
  // The debug harness can lower the reading without filling the device.
  if (BuildProfile.DEBUG && AppStorage.get<boolean>('umlTestStartSpace') === true) {
    const fixture = cacheDir + '/harmosail-test-free-space-mib';
    if (fileIo.accessSync(fixture)) {
      const value = fileIo.readTextSync(fixture, { length: 16 }).trim();
      if (/^[0-9]{1,9}$/.test(value)) {
        available = Math.min(available, Number(value) * 1048576);
      }
    }
  }
  if (available >= neededMiB * 1048576) return '';
  const reason = firstAndroidBoot ? '首次启动 Android' : '启动来宾';
  return reason + '需要 ' + (neededMiB / 1024).toString() + ' GiB 可用空间。手机当前可用 ' +
    Math.floor(available / 1048576).toString() + ' MiB。请释放空间后重试。';
}
