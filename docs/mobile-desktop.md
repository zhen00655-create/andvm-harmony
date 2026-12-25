# Mobile Linux desktop and DeepSeek Harness

HarmoSail replaces Plasma with its own desktop client running inside Debian.
The Wayland client draws a landscape wallpaper, desktop icons and taskbar; a restricted Weston
shell protocol lists, activates and closes Linux windows. ArkUI displays the
result and supplies touch, mouse and keyboard input. It does not draw the desktop.

The client uses EGL/OpenGL ES for geometry and compositing. Text glyph textures
are cached after Pango rasterization; scrolling does not rasterize and upload an
entire desktop image. Mesa virgl forwards drawing through the existing virtual
GPU. The actual renderer must be checked on each host: a GLES context alone does
not establish hardware acceleration.

## Using the desktop

1. Start Debian in Terminal. Neither Weston nor the desktop client starts yet.
2. Select **Desktop** to start the Linux desktop. Its Files, Editor and Terminal
   entries open the built-in file browser, Mousepad and foot in the same Debian home directory.
3. Use the taskbar’s desktop icon to reveal the wallpaper, or its window icon to select a running window.
   Closing a task asks the application to close, allowing its unsaved-file prompt.
4. Select HarmoSail's **Terminal** tab to return to the native terminal. Switching
   views keeps the compositor and Linux application processes alive.

Top-level windows initially maximize above the bottom panel. The window overview offers
**Float** and **Max** to switch window modes. Application title bars move floating
windows; resizing via window borders uses the pointer mode. Dialogs retain their
application layout. Mouse/touch modes and the HarmonyOS keyboard use the existing
display input controls. This lightweight shell does not include Plasma widgets.

## Existing installations

App updates retain the current Debian writable disk. Before starting Linux, the
app verifies and atomically replaces an outdated bundled read-only system image
while keeping the writable overlay untouched. The release menu does not
expose Alpine, historical Plasma images or imported test disk selection. Existing
experimental systems are not automatically deleted on other users' devices.
Fresh images preinstall the desktop and its applications; no APT operation is
needed when opening Desktop. The legacy build product identifier remains
`debian-13-plasma-wayland`, but current images contain no Plasma.

The signed payload supplies version-matched Weston 14.0.2 DRM and desktop shell
modules at boot. The DRM module follows the virtual monitor's preferred mode;
the shell resizes its background, panel and maximized applications without restarting
them. The Debian vendor modules remain untouched. Patches and upstream copyright
notices remain under `third_party/weston/` and in the installed image.

## Harness in the system browser

Fresh images include official `@deepseek-ai/dsh` 0.2.2-rc.5 with locked dependencies
and system Node.js. On an existing disk, after upgrading HarmoSail, install the
same version without rebuilding the disk:

```sh
/run/harmosail/install-dsh
```

This step needs network access and writes to `~/.local/share/harmosail/harness`.
Use `~/.local/bin/dsh` for that installation. On a fresh image, use `dsh`:

```sh
dsh web --no-open --host 10.0.2.15 --port 8080 --public-url http://127.0.0.1:8080 --trusted-host 127.0.0.1:8080
```

Keep the command running and open the launch URL printed by DSH in the phone's
system browser. The command advertises the forwarded loopback address and admits
that exact browser authority. DSH rejects wildcard bind addresses such as `0.0.0.0`. Do not publish the URL or include it in
screenshots. Configure your own model credentials in DSH; the image contains none.
Port 8080 must be free. HarmoSail forwards that port only on the host loopback
interface while Debian is running. Use the system floating window when sustained
foreground visibility is needed; a recent-apps lock does not guarantee execution.

## Verification boundaries

ArkTS compilation, PTY protocol tests and image package checks are separate from
graphical runtime validation. The cloud fixture boots the production UML kernel
with a clean Debian disk and Virgl device (the runner renders on host software
Mesa), checks on-demand startup, captures real scanout content,
sends HID keyboard input and opens the forwarded Harness page in a host browser.
Use `arm64-uml.yml` for a complete clean build and `linux-desktop-client.yml`
for the standalone Debian ARM64 client. The integration fixture remains in
`scripts/ci-mobile-desktop.sh` for development against an extracted matching SDK.
See the [build guide](build.md) for encrypted delivery and the
[verification procedures](verification.md) for end-to-end device checks.
Keep detailed runtime evidence local; the recipient private key stays on the
signing machine.

These checks do not replace HarmonyOS touch, IME or fold-transition tests. Earlier
Plasma screenshots and measurements do not validate the replacement desktop.

## 中文说明

新版桌面运行在 Debian 中，自绘风景壁纸、桌面图标、任务栏和独立文件窗口，替代 Plasma。
启动终端不会启动图形环境；点击「桌面」才启动 Weston 和 Linux 桌面进程。
可打开文件管理器、编辑器和图形终端，返回首页、切换和关闭运行中的窗口。
切回鸿蒙终端不结束图形应用，两个视图共享 Debian 文件和进程。

设置首页的「App 设置」分组下，直接进入「外观设置」选择模式与配色。「系统」包含 Linux 版本、预装软件、
网络、性能与资源。CPU、内存和可写空间在下次启动生效；磁盘只扩容不缩小。
发行菜单不再提供测试启动盘切换，也不会自动删除其他用户的旧磁盘。

Harness 只预装官方 CLI，由用户在终端启动，通过手机浏览器访问；不嵌入 WebView。
云端验收与真机验收分开，触控、输入法和实际折叠切换不能只由云端结果代替。

「网络」页提供 SSH 开关，填写连接电脑的 OpenSSH 公钥后，通过手机地址的 2222 端口
以 `debian` 用户登录。旧系统盘需先安装 `openssh-server`。「权限」页控制当前 Debian
用户的桌面截图授权。这两个开关在 Linux 启动时默认关闭。

窗口化跟随开启时的视图：桌面显示桌面，终端显示所选会话的实时输出，且不会启动图形环境。
终端小窗输入需返回 App；完整交互也可使用鸿蒙系统小窗。「反馈与建议」打开项目 GitHub Issues。

桌面会自动发现 `~/.local/share/applications/` 和系统应用目录中的 `.desktop` 文件，
显示名称与图标，并按启动项运行应用；新增和删除后自动刷新。可参照下方示例注册自行开发的
Linux 图形应用。HTML/React 应用仍需浏览器或 Web 运行环境来显示窗口。

## Remote access and desktop capture

Settings → Network provides an opt-in SSH service. Paste the connecting machine's
OpenSSH public key, then enable SSH. The application opens IPv4 TCP port 2222 on
the phone and forwards it to Debian port 22. Use the displayed `ssh -p 2222`
command from a reachable network. Authentication is public-key only as `debian`;
root and password login are disabled. Disabling the switch stops the dedicated
service and its connections and removes the listener. SSH defaults to off at
Linux startup. Host keys are generated in the writable guest on first use, never
included in the distributed image. Existing older system images need
`sudo apt install openssh-server` before using the switch.

Settings → Permissions controls Linux desktop capture for the current Debian
user, including `weston-screenshooter` and DSH. Weston checks a host-controlled,
read-only proc flag for every new capture request. Capture defaults to off;
revoking it does not delete previously captured files. This enables neither the
Weston debug protocol nor capture of other HarmonyOS applications.

Application window mode follows the view where it is opened: desktop mode shows
the Linux desktop; terminal mode shows live output from the selected PTY without
starting Weston. Return to the app to type, or use the HarmonyOS system floating
window for the full interactive application. Window visibility does not guarantee
unlimited background execution.

## Adding applications to the desktop

The desktop discovers standard `.desktop` application entries under
`~/.local/share/applications/` and the system XDG application directories.
Entries refresh automatically while the desktop is running. User entries take
precedence over system entries with the same desktop-file ID. GIO handles
localized names, `Exec` argument expansion, `Path`, `TryExec`, `Hidden`,
`NoDisplay`, `OnlyShowIn` and `NotShowIn`. Icons may use theme names or absolute
image paths; missing icons use a generic application symbol. The app grid scrolls
when entries exceed the available screen height. `Terminal=true` applications
use the configured terminal launcher (foot by default).

For example, save `~/.local/share/applications/my-calculator.desktop`:

```ini
[Desktop Entry]
Type=Application
Name=My Calculator
Name[zh_CN]=我的计算器
Exec=python3 /home/debian/calculator/main.py
Path=/home/debian/calculator
Icon=accessories-calculator
Terminal=false
```

Create the application directory and install its runtime dependencies first.
Use absolute paths: desktop entries do not expand `~` or shell variables.
Scanning an entry never executes it; clicking its icon launches it. An explicit
shell command in `Exec` is still a command chosen by the application's author.
This registers ordinary Linux GUI applications; an HTML/React app still needs a
browser or an installed Web runtime to display a window.
