# HarmoSail / 鸿舟

**HarmoSail（鸿舟）受 imxieyi 的 [Kernarium](https://github.com/imxieyi/Kernarium) 启发，并使用其部分实现。** 在签名鸿蒙应用里运行真正的 ARM64 User-Mode Linux 内核，提供 Debian、多会话终端和 GPU 绘制的 Linux 桌面。

[English](README.md) · **简体中文** · [官网](https://harmosail.garychang.cn/zh/) · [更新记录](CHANGELOG.md)

打开终端即可使用 Debian 13；需要图形应用时，点击「桌面」再启动 Weston 和 Linux 桌面。两个视图共享文件、进程和网络。全新安装的完整版已包含桌面组件，进入终端不会顺带启动图形环境。

## 下载 · 0.1.1

**[前往华为应用市场下载](https://appgallery.huawei.com/app/detail?id=cn.garychang.harmonsail)** — 应用市场内名称为「鸿舟」，项目对外名称为 HarmoSail / 鸿舟。

**0.1.1** 包含 Debian 13、多会话终端、按需启动的 Linux 桌面、公钥 SSH 控制和标准 `.desktop` 应用入口。终端画中画可显示实时输出，无需启动桌面，输入时返回应用。

- 首次使用或政策更新后阅读离线隐私政策，成功保存同意后才进入应用；可在「设置 → 关于鸿舟 → 隐私政策」查看政策或撤回同意并退出。
- 定位与麦克风需由用户主动开启并获得系统授权，拒绝不影响普通终端和桌面使用。

[完整 0.1.1 更新记录](CHANGELOG.md) · [隐私政策](https://harmosail.garychang.cn/zh/privacy.html)

## Pura X Max 真机画面

| 展开内屏 · Linux 桌面 | 合拢外屏 · 终端 |
| :---: | :---: |
| [<img src="website/assets/pura-inner-desktop-phone.png" width="450" alt="Pura X Max 内屏的 GPU 桌面与浮动文件窗口">](website/assets/pura-inner-desktop.jpg) | [<img src="website/assets/pura-cover-terminal-phone.png" width="215" alt="Debian 终端显示 ARM64、Node.js 和 npm 版本">](website/assets/pura-cover-terminal.jpg) |
| 壁纸、快捷方式、任务栏，以及可移动和调整大小的文件窗口。 | 系统预装 Node.js 和 npm，保留 ANSI 颜色与紧凑快捷键。 |

| 终端会话 | 外观设置 |
| :---: | :---: |
| [<img src="website/assets/pura-cover-sessions-phone.png" width="215" alt="底部会话面板中的两个终端">](website/assets/pura-cover-sessions.jpg) | [<img src="website/assets/pura-cover-appearance-phone.png" width="215" alt="外观设置的四种配色与深色模式">](website/assets/pura-cover-appearance.jpg) |

画面来自 Pura X Max 上的应用。点击图片可查看大图。

## 功能

| 模块 | 当前开发版 |
| --- | --- |
| 终端 | 独立 PTY 会话，通过底部面板新建、重命名、关闭和切换。支持行内输入、ANSI 前景色／背景色／粗体、历史滚动、复制、UTF-8 与鸿蒙键盘快捷键。 |
| Linux 桌面 | Linux Wayland 客户端通过 EGL/OpenGL ES 绘制壁纸、快捷方式、任务栏和自有文件窗口，Weston 管理应用窗口。桌面运行在 Debian 内，ArkUI 负责显示和输入。 |
| 窗口与输入 | 支持浮动、最大化、拖动标题栏和调整窗口边缘。可选直接触摸或触控板式鼠标操作：轻点左键、双击后按住拖动、长按右键。鸿蒙键盘配合 Esc、Tab、方向键和 Ctrl 组合键。 |
| 折叠屏 | 按实际显示像素绘制，键盘弹出不切换 Linux 分辨率。Pura X Max 内外屏切换保留运行中的桌面与最大化文件窗口。 |
| 外观与设置 | 独立的「App 设置 → 外观设置」，支持跟随系统、浅色、深色及绿、蓝、紫、石墨配色（默认蓝色）。资源、Linux 版本、网络、预装软件、后台运行和开源许可各有相应页面。 |
| 存储与资源 | 只读 Debian 系统搭配持久化可写盘，默认 2 GiB，可扩到 4 或 8 GiB；可调整 CPU 和内存限制。覆盖升级保留用户数据。 |
| 网络 | 虚拟网卡提供来宾联网。手机本地回环端口 8080 转发到 Debian，使用手机浏览器打开本地服务，无需预装 Chromium。 |

### 移动终端

当前源码中的终端按可用空间和字号同步 Linux 终端的行列数。提示符会用满当前行，输入超出可用列数时再换行。在「App 设置 → 外观设置」可调整终端字号，点击数字恢复默认值。

- 轻点输入行，或在跟随光标时轻点终端，即可唤起手机输入法。收起后再轻点可从原位置续写草稿。翻阅历史、长按选字和滑动翻页时不会自动弹出键盘。
- 在「App 设置 → 键盘快捷键」中选择小、中、大三档按键大小。默认一行包含 Ctrl、Ctrl+C、Tab、四个方向键和回车。长按备选键拖到上方即可添加，拖动已选键可排序，轻点可添加或移除。最多添加 16 个快捷键。终端宽度足够时排成一行，放不下时按每行 8 个排列。虚拟键盘默认「精简」，「完整」提供电脑式布局和独立的功能键、导航键。「自动」在键盘可用宽度达到 600 vp 时使用完整布局。以上设置保存在本机。
- 添加键盘双向箭头图标，点按即可在系统输入法和虚拟键盘之间切换。快捷键和虚拟键盘提供系统轻触反馈。可选「行输入」「收起」、修饰键、组合键、功能键和常用符号。轻点 Ctrl、Alt 或 Shift 后输入字母或点击方向键，双击锁定，再点一次解除。长按 Ctrl 可打开常用组合键和 Esc 菜单。
- 「行输入」保留本地草稿，回车提交。Vim 和 Nano 等程序切换到备用屏时自动使用「实时」输入，也可点击模式键手动切换。应用开启终端鼠标后支持点按定位和滑动，例如在 Vim 执行 `:set mouse=a`，或使用 `nano -m`。没有启用鼠标的全屏应用可通过滑动发送翻页键，外观设置可以关闭这一行为。
- 使用系统返回手势或点已添加的「收起」隐藏键盘和快捷栏，保留草稿、插入位置和修饰键。此时滑动只浏览本地记录。长按文字，拖动任一端的手柄，可以连续选择历史记录和当前屏幕的输出。「回到光标」滚到本地末尾。点工具栏右侧的键盘图标可恢复输入。
- 在 Codex 等支持翻页键的程序里，点「收起」→「滑动翻页」。下滑看上页，上滑看下页，也可以点按或按住工具栏中间的上、下箭头。手势和按钮会向当前程序发送 PgUp 或 PgDn，带横线的向下箭头发送 Ctrl+End。点「选字」或使用系统返回手势恢复本地阅读。全屏程序中只能选取当前已显示的内容。

### 预装软件

完整版预装 **Node.js 26.14.0**、**npm 11.21.3** 和锁定依赖的官方 **DeepSeek Harness 0.2.2-rc.5**。Node 是系统安装，不依赖 nvm；npm 默认使用 `https://registry.npmmirror.com`。

同时包含 Python 3、curl、Git、OpenSSH 客户端、jq、nano、less、iproute2、ping、unzip、Bash 补全和 CA 证书。图形环境包含 Weston、Linux 桌面及文件客户端、foot 和 Mousepad。默认镜像已不再包含 KDE Plasma 和 Chromium。

### 用手机浏览器访问

在需要提供 HTTP 服务的目录执行：

```sh
python3 -m http.server 8080 --bind 10.0.2.15
```

用手机浏览器打开 `http://127.0.0.1:8080`。若要使用预装的 Harness，先停止占用 8080 的其他服务，再运行：

```sh
dsh web --no-open --host 10.0.2.15 --port 8080 \
  --public-url http://127.0.0.1:8080 --trusted-host 127.0.0.1:8080
```

打开 DSH 输出的带认证启动链接，保管好其中的临时令牌，自行配置模型凭据。Harness 在 Debian 内运行，由终端启动，没有内嵌 WebView 或自动服务管理器。

### 升级与后台运行

覆盖升级保留可写盘。开发版校验并更新随包只读系统。旧盘缺少桌面组件时可联网补装，不重建用户数据。老用户升级后可补齐命令行工具：

```sh
sudo apt-get update && xargs -a /run/harmosail/cli-packages sudo apt-get install -y --no-install-recommends
```

已有盘的 Harness 安装入口为 `/run/harmosail/install-dsh`，需要联网。详见[升级与浏览器使用指南](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/mobile-desktop.md)。

切后台时 HarmoSail 申请系统运行时间并让 Debian 保持可运行，但鸿蒙仍可能冻结或回收应用。「后台运行」页面包含系统小窗引导、开启窗口化按钮及运行状态。保持系统小窗可见有助于持续使用浏览器服务；锁定多任务卡片可以减少清理，不等于无限后台运行。切换视图会保留活跃会话，应用进程被杀后不会保留正在执行的 shell 进程。

## 运行原理与当前限制

手机 CPU **原生执行 UML 内核**。Debian 用户程序统一使用**完整 Kernarium ARM64 执行器**及其软件 MMU。开发版只包含这一套用户态后端，没有混合后端回退，也不启用 AOT。普通 Node 命令启动和 npm 安装等待有所减少；冷启动仍可能较慢，不能理解为任意 Linux 程序都能原生速度运行。

Linux 桌面通过 Virgl 使用 GPU，采用文字纹理缓存和物理像素显示模式。Node/npm 和 Harness 冷启动仍可能较慢；折叠时，超出屏幕的浮动窗口可能需要手动调整大小或位置，更多应用的兼容性也在持续完善。

[架构说明](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/architecture.md) · [桌面与浏览器使用指南](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/mobile-desktop.md) · [当前路线图](https://harmosail.garychang.cn/zh/roadmap.html)

## 第一次构建

```sh
git clone https://github.com/GaryChangCN/HarmoSail.git
cd HarmoSail
```

在自己的 fork 中使用 **GitHub Actions ARM64 runner**，开启 `phone_hap=true` 构建完整未签名 HAP，再在本机用 DevEco 工具和匹配设备的 profile 签名，签名凭据只保存在本机。包名为 `cn.garychang.harmonsail`。请为安装包、解压后的系统和可写盘预留空间；2 GiB 是可写容量，不是应用总占用。

[完整版构建与签名指南](docs/build.md) · [第三方来源与再分发条件](https://github.com/GaryChangCN/HarmoSail/blob/main/docs/third-party.md)

使用 Python 3、CMake 和 C/C++ 编译器运行宿主测试：

```sh
python3 scripts/prepare-image.py
cmake -S . -B .work/host -DCMAKE_BUILD_TYPE=Release
cmake --build .work/host --parallel
ctest --test-dir .work/host --output-on-failure
```

## 工程导航

| 目录 | 内容 |
| --- | --- |
| `entry/`、`AppScope/` | ArkUI 页面、应用资源与 N-API 接口 |
| `native/` | 来宾生命周期、磁盘、终端、图形与 Linux 桌面客户端 |
| `kernel/uml/` | 内核补丁、用户态执行、宿主接口和根文件系统工具 |
| `scripts/`、`tests/`、`.github/workflows/` | 构建、设备工具和自动化测试 |
| `third_party/` | 固定的依赖、许可证与署名 |
| `website/` | 双语 GitHub Pages 页面和审查过的截图 |

[贡献指南](CONTRIBUTING.md) · [问题反馈](https://github.com/GaryChangCN/HarmoSail/issues)

HarmoSail 新增代码默认采用 GPL-2.0-only，上游文件保留原作者、声明及各自许可证；组合二进制仍受第三方再分发条件限制。[许可证](LICENSE) · [所用 Kernarium 版本](https://github.com/imxieyi/Kernarium/tree/9bda5e83127a1d56970eabe15f68be02083cfc22)
