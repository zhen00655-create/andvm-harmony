# HarmoSail / 鸿舟

**HarmoSail is inspired by imxieyi’s [Kernarium](https://github.com/imxieyi/Kernarium) and uses parts of its implementation.** It runs a real ARM64 User-Mode Linux kernel inside a signed HarmonyOS app, with Debian, multiple terminals and a GPU-rendered Linux desktop.

**English** · [简体中文](README.zh-CN.md) · [Website](https://harmosail.garychang.cn/) · [Changelog](CHANGELOG.md)

Open Terminal to start working in Debian 13. Select Desktop when you need graphical applications: Weston and the Linux desktop start on demand. Both views share files, processes and networking. A fresh full installation includes the desktop components; opening the terminal does not start them.

## Download · 0.1.1

**[Download from Huawei AppGallery](https://appgallery.huawei.com/app/detail?id=cn.garychang.harmonsail)** — listed as 「鸿舟」. The project name is HarmoSail / 鸿舟.

Version **0.1.1** includes Debian 13, multiple terminals, the on-demand Linux desktop, public-key SSH controls and standard `.desktop` application entries. Terminal picture-in-picture shows live output without starting the desktop; return to the app for input.

- Read the offline privacy policy before first use or after policy updates. Consent must be saved before entering the app; Settings → About → Privacy Policy lets you review it or withdraw consent and exit.
- Location and microphone access require user action and system authorization. Declining them does not block ordinary terminal or desktop use.

[Full 0.1.1 release notes](CHANGELOG.md) · [Privacy policy (Chinese)](https://harmosail.garychang.cn/privacy.html)

## On the Pura X Max

| Unfolded · Linux desktop | Cover screen · Terminal |
| :---: | :---: |
| [<img src="website/assets/pura-inner-desktop-phone.png" width="450" alt="GPU Linux desktop with a floating Files window on Pura X Max">](website/assets/pura-inner-desktop.jpg) | [<img src="website/assets/pura-cover-terminal-phone.png" width="215" alt="Debian terminal showing ARM64, Node.js and npm versions">](website/assets/pura-cover-terminal.jpg) |
| Wallpaper, shortcuts, taskbar and a movable, resizable Files window. | System-installed Node.js and npm, ANSI colors and compact shortcuts. |

| Terminal sessions | Appearance |
| :---: | :---: |
| [<img src="website/assets/pura-cover-sessions-phone.png" width="215" alt="Two terminals in the bottom session sheet">](website/assets/pura-cover-sessions.jpg) | [<img src="website/assets/pura-cover-appearance-phone.png" width="215" alt="Appearance settings with four palettes and dark mode">](website/assets/pura-cover-appearance.jpg) |

Application views captured on Pura X Max. Select an image for a closer look.

## What you can do

| Area | Current features |
| --- | --- |
| Terminal | Independent PTY sessions with create, rename, close and switch actions in a bottom sheet. Inline input, ANSI foreground/background colors and bold, scrollback, copy, UTF-8 and host-keyboard shortcuts. |
| Linux desktop | A Linux Wayland client renders wallpaper, shortcuts, a taskbar and its own Files window through EGL/OpenGL ES. Weston manages application windows. This runs inside Debian; ArkUI displays the output and handles input. |
| Windows and input | Float or maximize windows, drag their title bars and resize their borders. Choose direct touch or trackpad-style mouse input. In mouse mode, tap to click, double-tap and hold to drag, or long-press for right click. Use the HarmonyOS keyboard with Esc, Tab, arrows and Ctrl shortcuts. |
| Foldable screens | Render at physical display resolution; opening the keyboard does not change the Linux display mode. Pura X Max inner/cover switching preserves the running desktop and maximized Files window. |
| Appearance and settings | App Settings → Appearance provides System, Light and Dark modes and Green, Blue, Purple and Graphite palettes, with Blue as the default. Separate pages cover resources, Linux version, networking, preinstalled software, background operation and licenses. |
| Storage and resources | A read-only Debian system with a persistent writable overlay, initially 2 GiB and expandable to 4 or 8 GiB. CPU and memory limits are configurable. In-place upgrades retain user data. |
| Networking | A virtual network provides guest internet access. Host loopback port 8080 forwards to Debian, so the phone browser can open local services without a bundled Chromium. |

### Mobile terminal

The terminal in this source tree updates the Linux PTY dimensions when the available space or font size changes. Prompts can use the full row before input wraps. Adjust the font under App Settings → Appearance. Tap the number to restore the default.

- Tap the input line or tap the terminal while it follows the cursor to reopen the phone keyboard. Your draft and caret position are preserved. Scrolling through history, selecting text and swiping through pages keep the keyboard hidden.
- Open App Settings → 键盘快捷键 to choose small, medium or large keys. The default row contains Ctrl, Ctrl+C, Tab, four arrows and Enter. Drag available keys into the preview, drag to reorder or tap to add and remove. The terminal fits up to 16 shortcuts on one row when space allows. Narrower windows wrap after eight keys. The built-in keyboard defaults to Compact (精简). Full (完整) adds a PC-style layout with dedicated function and navigation keys. Auto (自动) uses Full when the keyboard has at least 600 vp of width. These settings are saved locally.
- Add the keyboard icon with two arrows to switch between the built-in keyboard and the system IME. The shortcut bar and built-in keyboard use system haptic feedback. Input mode (行输入), collapse (收起), modifiers, combinations, function keys and shell symbols are optional. Tap Ctrl, Alt or Shift before another key, double-tap to lock and tap again to release. Long-press Ctrl for common combinations and Esc.
- Line mode keeps a local draft until submission. Switching to the alternate screen in Vim or Nano selects live input automatically. You can also switch manually. Enable mouse reporting in the program for taps and scrolling, for example with `:set mouse=a` in Vim or `nano -m`. The page-key swipe fallback for full-screen programs without mouse reporting can be disabled in Appearance.
- Use the system back gesture or the optional 收起 key to hide the keyboard and shortcuts while keeping the draft, caret and modifiers. Swipes initially scroll the local view. Long-press text and drag either handle to select across scrollback and the active screen. 回到光标 scrolls to the local end. Tap the keyboard icon on the right to resume typing.
- In programs that support page keys, including Codex, tap 收起 → 滑动翻页. Swipe down for earlier output or up for later output. Tap or hold the up and down chevrons to send PgUp and PgDn. The down arrow with a bar sends Ctrl+End. Tap 选字 or use the system back gesture to resume local selection. On the alternate screen you can only select the text currently displayed.

### Included software

The full image includes **Node.js 26.14.0**, **npm 11.21.3** and official **DeepSeek Harness 0.2.2-rc.5** with pinned dependencies. Node is installed system-wide, without nvm; npm defaults to `https://registry.npmmirror.com`.

Also included: Python 3, curl, Git, the OpenSSH client, jq, nano, less, iproute2, ping, unzip, Bash completion and CA certificates. The graphical environment includes Weston, the Linux desktop and Files client, foot and Mousepad. KDE Plasma and Chromium are no longer part of the default image.

### Use the phone browser

For a local HTTP server, run this in the directory you want to serve:

```sh
python3 -m http.server 8080 --bind 10.0.2.15
```

Open `http://127.0.0.1:8080` in the phone browser. To use the preinstalled Harness instead, stop any service already using port 8080, then run:

```sh
dsh web --no-open --host 10.0.2.15 --port 8080 \
  --public-url http://127.0.0.1:8080 --trusted-host 127.0.0.1:8080
```

Open the authenticated launch URL printed by DSH. Keep its temporary token private and configure your own model credentials. Harness runs in Debian and is operated from the terminal; it has no embedded WebView or automatic service manager.

### Upgrades and background operation

Upgrading retains the writable disk. Development builds verify and update the bundled read-only system. Older disks missing desktop components can install them online without rebuilding user data. Existing installations can add the CLI tools after upgrading:

```sh
sudo apt-get update && xargs -a /run/harmosail/cli-packages sudo apt-get install -y --no-install-recommends
```

The existing-disk Harness installer is `/run/harmosail/install-dsh` and requires internet access. See the [upgrade and browser guide](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/mobile-desktop.md).

HarmoSail requests background execution time and keeps Debian runnable when you switch apps. HarmonyOS may still freeze or terminate it. The Background page explains system floating windows, provides an Open window action and shows runtime status. A visible system window can help keep a browser session running; locking the recent-apps card reduces clearing but does not grant unlimited execution. Switching views preserves live sessions; killing the app does not preserve running shell processes.

## Execution and current limits

The phone CPU executes the **UML kernel natively**. Debian user programs use the **complete Kernarium ARM64 execution engine** and its software MMU. The development app ships one userspace backend, without a mixed-engine fallback or AOT. This improves ordinary Node command startup and npm installation; cold starts can still be slow, and arbitrary Linux applications do not execute at native speed.

The Linux desktop uses Virgl GPU rendering, cached text textures and physical-pixel display modes. Node/npm and Harness cold starts can still be slow. Folding with oversized floating windows may require manually adjusting their size or position; broader application compatibility remains in development.

[Architecture](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/architecture.md) · [Desktop and browser guide](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/mobile-desktop.md) · [Current roadmap](https://harmosail.garychang.cn/roadmap.html)

## Build and run

```sh
git clone https://github.com/GaryChangCN/HarmoSail.git
cd HarmoSail
```

Use your fork's **GitHub Actions ARM64 runner** to build the full unsigned HAP with `phone_hap=true`. Sign locally with DevEco's tools and a profile for your own device; signing credentials stay on your computer. The bundle name is `cn.garychang.harmonsail`. Allow room for the HAP, extracted system and writable disk. The 2 GiB setting is writable capacity, not the total installation size.

[Full build and signing guide](docs/build.md) · [Sources and redistribution conditions](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/third-party.md)

For host tests, install Python 3, CMake and a C/C++ compiler:

```sh
python3 scripts/prepare-image.py
cmake -S . -B .work/host -DCMAKE_BUILD_TYPE=Release
cmake --build .work/host --parallel
ctest --test-dir .work/host --output-on-failure
```

## Project guide

| Directory | Contents |
| --- | --- |
| `entry/`, `AppScope/` | ArkUI views, app resources and the N-API bridge |
| `native/` | Guest lifecycle, storage, terminal, graphics and Linux desktop client |
| `kernel/uml/` | Kernel patches, userspace execution, host interfaces and root filesystem tools |
| `scripts/`, `tests/`, `.github/workflows/` | Builds, device checks and automated tests |
| `third_party/` | Pinned sources, licenses and notices |
| `website/` | Bilingual GitHub Pages content and reviewed screenshots |

[Contributing](CONTRIBUTING.md) · [Issues](https://github.com/GaryChangCN/HarmoSail/issues)

HarmoSail additions default to GPL-2.0-only. Upstream files keep their attribution, notices and individual licenses; complete binaries remain subject to third-party redistribution conditions. [License](LICENSE) · [Fixed Kernarium revision](https://github.com/imxieyi/Kernarium/tree/9bda5e83127a1d56970eabe15f68be02083cfc22)
