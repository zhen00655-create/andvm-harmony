import { backgroundTaskManager } from '@kit.BackgroundTasksKit';
import { hilog } from '@kit.PerformanceAnalysisKit';
import { BusinessError } from '@kit.BasicServicesKit';
import guest from 'libharmosail.so';

// Request one system grant per background transition. Expiry releases the grant
// without suspending the guest. HarmonyOS controls subsequent process scheduling.
let requestId: number = -1;
let deadline: number = -1;
let generation: number = 0;
let pipVisible: boolean = false;

export function cancelLinuxBackground(): void {
  generation++;
  if (deadline >= 0) clearTimeout(deadline);
  deadline = -1;
  if (requestId < 0) return;
  const id = requestId;
  requestId = -1;
  try {
    backgroundTaskManager.cancelSuspendDelay(id);
  } catch (err) {
    hilog.warn(0x1001, 'HarmoSail', 'Linux background release: %{public}d', (err as BusinessError).code);
  }
}

export function setLinuxPipVisible(visible: boolean): void {
  if (pipVisible === visible) return;
  pipVisible = visible;
  if (visible) cancelLinuxBackground();
  else if (AppStorage.get<boolean>('umlForeground') === false) {
    beginLinuxBackground(guest.terminalRunning() && !guest.terminalSleeping());
  }
}

export function beginLinuxBackground(runnable: boolean): void {
  cancelLinuxBackground();
  if (!runnable || pipVisible) return;
  const epoch = generation;
  const release = (): void => {
    if (epoch !== generation) return;
    cancelLinuxBackground();
    AppStorage.setOrCreate<string>('linuxBackgroundNotice',
      '本次后台运行授权已结束，后续运行由系统调度。');
  };
  try {
    const grant = backgroundTaskManager.requestSuspendDelay('继续运行 Linux 任务', release);
    requestId = grant.requestId;
    const duration = requestId < 0 ? 0 : Math.max(0, grant.actualDelayTime);
    if (duration === 0) release();
    else {
      deadline = setTimeout(release, duration);
      AppStorage.setOrCreate<string>('linuxBackgroundNotice',
        '上次切到后台时，系统授予 ' + Math.floor(duration / 1000) + ' 秒运行时间。');
    }
    hilog.info(0x1001, 'HarmoSail', 'Linux automatic background grant %{public}d ms', duration);
  } catch (err) {
    cancelLinuxBackground();
    AppStorage.setOrCreate<string>('linuxBackgroundNotice',
      '本次未获后台运行授权（' + (err as BusinessError).code + '），后续运行由系统调度。');
  }
}

export function returnToLinuxForeground(): void {
  cancelLinuxBackground();
  guest.terminalSetBackground(false);
}
