// SPDX-License-Identifier: GPL-2.0-only
import { common, ConfigurationConstant } from '@kit.AbilityKit';
import { window } from '@kit.ArkUI';
import { preferences } from '@kit.ArkData';
import { hilog } from '@kit.PerformanceAnalysisKit';

export function initializeAppearance(context: common.UIAbilityContext): void {
  const saved = preferences.getPreferencesSync(context, { name: 'harmosail-appearance' });
  const mode = String(saved.getSync('mode', 'system'));
  const accent = String(saved.getSync('accent', 'blue'));
  AppStorage.setOrCreate<string>('appearanceMode', ['system', 'light', 'dark'].includes(mode) ? mode : 'system');
  AppStorage.setOrCreate<string>('appearanceAccent', ['green', 'blue', 'purple', 'graphite'].includes(accent) ? accent : 'blue');
  refreshAppearance(context, context.config.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK);
}

export class AppPalette {
  dark: boolean = true;
  background: string = '#151E1C';
  canvas: string = '#101815';
  surface: string = '#1C2823';
  raised: string = '#26352E';
  selected: string = '#345644';
  foreground: string = '#EDF7F1';
  secondary: string = '#B8C9BF';
  muted: string = '#A6B8AE';
  accent: string = '#97E5BF';
  onAccent: string = '#12271D';
  selectedText: string = '#D9F8E6';
  border: string = '#35443E';
  warning: string = '#E0C494';
  overlay: string = '#EB151E1C';
}

export function makePalette(accent: string, dark: boolean): AppPalette {
  const p = new AppPalette();
  p.dark = dark;
  if (accent === 'blue') {
    p.background = '#151C27'; p.canvas = '#101722'; p.surface = '#1C2634'; p.raised = '#263449';
    p.selected = '#304E73'; p.accent = '#A5CAFF'; p.onAccent = '#142A48'; p.selectedText = '#DFEDFF';
    p.border = '#37485F';
  } else if (accent === 'purple') {
    p.background = '#201A27'; p.canvas = '#191420'; p.surface = '#2A2233'; p.raised = '#382C44';
    p.selected = '#59416C'; p.accent = '#D9B8F5'; p.onAccent = '#352044'; p.selectedText = '#F1DFFF';
    p.border = '#4A3C56';
  } else if (accent === 'graphite') {
    p.background = '#1B1C1F'; p.canvas = '#121315'; p.surface = '#25262A'; p.raised = '#303237';
    p.selected = '#4B4E56'; p.accent = '#D0D3DA'; p.onAccent = '#24262B'; p.selectedText = '#F2F3F6';
    p.border = '#42454C';
  }
  if (accent !== 'green') {
    p.foreground = '#F0F1F5'; p.secondary = '#C2C5CF'; p.muted = '#ADB2BE';
  }
  if (!dark) {
    p.background = '#F5F7F6'; p.canvas = '#FFFFFF'; p.surface = '#FAFCFB'; p.raised = '#E9EFEB';
    p.foreground = '#19251F'; p.secondary = '#3D5146'; p.muted = '#53675B'; p.border = '#CDD8D1';
    p.selected = '#D4ECDD'; p.selectedText = '#174A2D'; p.accent = '#246341'; p.onAccent = '#FFFFFF';
    p.warning = '#785619';
    if (accent === 'blue') {
      p.background = '#F4F7FC'; p.surface = '#FAFCFF'; p.raised = '#E8EEF7'; p.selected = '#D6E5FA';
      p.accent = '#285A96'; p.selectedText = '#183F70'; p.border = '#CCD8E8';
    } else if (accent === 'purple') {
      p.background = '#F8F5FB'; p.surface = '#FDFAFF'; p.raised = '#F0E9F6'; p.selected = '#E9D9F4';
      p.accent = '#714493'; p.selectedText = '#512B70'; p.border = '#DDD0E7';
    } else if (accent === 'graphite') {
      p.background = '#F5F5F6'; p.surface = '#FCFCFD'; p.raised = '#EBECEF'; p.selected = '#DCDEE4';
      p.accent = '#50545E'; p.selectedText = '#30343D'; p.border = '#D2D5DC';
    }
    if (accent !== 'green') { p.foreground = '#1F2430'; p.secondary = '#454F61'; p.muted = '#5C6676'; }
  }
  p.overlay = '#EB' + p.background.substring(1);
  return p;
}

export function refreshAppearance(context: common.UIAbilityContext, systemDark: boolean): void {
  const mode = AppStorage.get<string>('appearanceMode') ?? 'system';
  const accent = AppStorage.get<string>('appearanceAccent') ?? 'blue';
  const palette = makePalette(accent, mode === 'dark' || (mode === 'system' && systemDark));
  AppStorage.setOrCreate<AppPalette>('appPalette', palette);
  window.getLastWindow(context).then((main: window.Window) => {
    main.setWindowBackgroundColor(palette.background);
    main.setWindowSystemBarProperties({ statusBarColor: '#00000000', statusBarContentColor: palette.foreground,
      navigationBarColor: '#00000000', navigationBarContentColor: palette.foreground }).catch(() => {});
  }).catch(() => {});
}

export function applyAppearance(context: common.UIAbilityContext): void {
  const mode = AppStorage.get<string>('appearanceMode') ?? 'system';
  const saved = preferences.getPreferencesSync(context, { name: 'harmosail-appearance' });
  saved.putSync('mode', mode);
  saved.putSync('accent', AppStorage.get<string>('appearanceAccent') ?? 'blue');
  saved.flush().catch((error: Error) => {
    hilog.warn(0x1001, 'HarmoSail', 'Failed to save appearance: %{public}s', error.message);
  });
  context.getApplicationContext().setColorMode(mode === 'dark' ? ConfigurationConstant.ColorMode.COLOR_MODE_DARK :
    (mode === 'light' ? ConfigurationConstant.ColorMode.COLOR_MODE_LIGHT : ConfigurationConstant.ColorMode.COLOR_MODE_NOT_SET));
  refreshAppearance(context, context.config.colorMode === ConfigurationConstant.ColorMode.COLOR_MODE_DARK);
}
