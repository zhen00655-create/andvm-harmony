"""Public descriptions paired as English and Simplified Chinese."""
FEATURES = [('Debian, ready to use',
  '打开就是 Debian',
  'The full development build includes Debian 13, system-wide Node.js, npm and official DeepSeek Harness. '
  'Start in Terminal; the graphical desktop stays off until you open it.',
  '完整版开发构建内置 Debian 13、系统级 Node.js、npm 和官方 DeepSeek Harness。先进入终端，点击「桌面」才启动图形环境。'),
 ('A Linux desktop, drawn on the GPU',
  '由 GPU 绘制的 Linux 桌面',
  'A Wayland client inside Debian draws the wallpaper, shortcuts, taskbar and Files window with EGL/OpenGL '
  'ES and Virgl. Weston manages Linux application windows; standard .desktop entries add application icons.',
  'Debian 中的 Wayland 客户端通过 EGL/OpenGL ES 和 Virgl 绘制壁纸、图标、任务栏和文件窗口，Weston 管理 Linux 应用窗口；标准 .desktop 文件可添加应用图标。'),
 ('One system, multiple terminals',
  '同一个系统，多个终端',
  'Open the side button to create, rename, close and switch independent PTY shells in a bottom sheet. '
  'Terminal and Desktop share Debian files, processes and networking; switching views keeps the running '
  'session.',
  '通过侧边按钮打开底部会话面板，新建、重命名、关闭和切换独立 PTY 终端。终端和桌面共享 Debian 文件、进程与网络，切换视图保留运行中的会话。'),
 ('Windows on a folding phone',
  '折叠手机上的应用窗口',
  'Maximize or restore windows, drag their title bars, and resize borders in mouse mode. The Pura X Max '
  'inner and cover displays use physical-pixel modes; maximized windows follow folding without restarting '
  'the desktop.',
  '窗口可最大化、还原、拖动标题栏，并在鼠标模式下拖动边缘缩放。Pura X Max 内外屏使用物理像素分辨率，最大化窗口随折叠调整，桌面进程不必重启。'),
 ('Add your Linux applications',
  '添加自己的 Linux 应用',
  'Install standard .desktop entries in the user or system applications directory. The desktop discovers names '
  'and icons, launches applications, and refreshes when entries change. Web applications still need a browser or runtime.',
  '将标准 .desktop 文件放入用户或系统应用目录，桌面即可发现应用名称和图标、启动应用，并随文件变更刷新。Web 应用仍需浏览器或相应运行环境。'),
 ('Window mode follows your view',
  '窗口化跟随当前视图',
  'Open picture-in-picture from Terminal to watch the selected terminal’s live output without starting Weston. '
  'Return to the app to type. From Desktop, window mode shows the Linux desktop.',
  '在终端开启画中画，即可查看当前终端的实时输出，无需启动 Weston；输入时返回应用。在桌面开启窗口化，则显示 Linux 桌面。'),
 ('SSH access you control',
  '按需开启 SSH 访问',
  'Enable SSH in Network settings and add your public key to connect as the Debian user through port 2222. '
  'Check the displayed host fingerprint. Access starts disabled; turning it off also disconnects active SSH sessions.',
  '在「网络」设置中添加公钥并开启 SSH，通过 2222 端口以 Debian 用户连接，可核对页面显示的主机指纹。每次启动 Linux 默认关闭；关闭开关也会断开已有 SSH 会话。'),
 ('Desktop capture by permission',
  '桌面截图由你授权',
  'Allow Linux desktop capture in Permissions settings for the current session. Capture is disabled by default '
  'and blocked again when permission is revoked. This permission does not expose other HarmonyOS applications.',
  '在「权限」设置中授权当前会话的 Linux 桌面截图，默认关闭，撤销后再次禁止截图。此权限不开放其他鸿蒙应用的画面。'),
 ('Touch, trackpad and the host keyboard',
  '触摸、鼠标与鸿蒙键盘',
  'Use direct touch or a trackpad: tap to click, double-tap and hold to drag, and long press for a right '
  'click. The HarmonyOS keyboard and shortcut row work in Linux apps. Opening the keyboard keeps the guest '
  'display mode unchanged.',
  '可直接触摸，也可用鼠标模式滑动指针：轻点左键、双击后按住拖动、长按右键。Linux 应用可使用鸿蒙键盘和快捷键，弹出键盘不改变来宾分辨率。'),
 ('A terminal with color',
  '带配色的终端',
  'Type after the shell prompt, scroll output, and copy text. ANSI foregrounds, backgrounds and bold text '
  'are preserved. Ctrl, Tab, arrows and Return share a compact shortcut row.',
  '在 shell 提示符后输入，滚动查看输出并复制文本。保留 ANSI 前景色、背景色和粗体，Ctrl、Tab、方向键和回车收在紧凑的一行。'),
 ('Choose your appearance',
  '选择外观',
  'App Settings → Appearance offers System, Light and Dark modes, plus Green, Blue, Purple and Graphite '
  'palettes. Blue is the default; preferences survive reopening the app.',
  '「App 设置 → 外观设置」提供跟随系统、浅色和深色模式，以及绿、蓝、紫、石墨配色，默认蓝色。重开应用后保留选择。'),
 ('Your tools and files stay with you',
  '工具与文件保留在磁盘上',
  'Fresh images include curl, Git, SSH, Python and common shell tools. The writable disk starts at 2 GiB and '
  'can grow to 4 or 8 GiB. Updates retain the writable data while validating the bundled read-only system '
  'image.',
  '新镜像预装 curl、Git、SSH、Python 等常用工具。可写盘默认 2 GiB，可扩展为 4 或 8 GiB。升级保留可写数据，并校验随包只读系统。'),
 ('Use the phone browser',
  '使用手机浏览器',
  'Run a local web service in Debian and reach forwarded port 8080 at 127.0.0.1 on the phone. Start the '
  'preinstalled official DSH from the terminal and open its authenticated launch URL in the system browser. '
  'Chromium is no longer bundled.',
  '在 Debian 启动本地 Web 服务，通过手机的 127.0.0.1 访问转发的 8080 端口。预装的官方 DSH 从终端启动，在系统浏览器打开带认证的启动地址。镜像不再预装 Chromium。'),
 ('Native kernel, translated userspace',
  '原生内核与用户态翻译',
  'The phone executes the ARM64 UML kernel natively. Debian applications use the complete Kernarium '
  'ARM64 engine and software MMU, without a mixed-backend fallback or AOT. Arbitrary Debian programs '
  'do not execute at native speed.',
  '手机原生执行 ARM64 UML 内核。Debian 应用统一使用完整 Kernarium ARM64 执行器和软件 MMU，没有混合后端回退，不启用 AOT；并非所有程序都按原生速度执行。'),
 ('Background guidance and resources',
  '后台引导与资源设置',
  'Choose one or two vCPUs and a memory limit. Background settings explain the system floating window, '
  'picture-in-picture and recent-apps lock. HarmonyOS still controls background execution; a lock is not an '
  'unlimited runtime grant.',
  '可选择单核或双核及内存上限。后台子页提供系统小窗、画中画和多任务卡片锁定引导；后台执行仍由鸿蒙管理，锁定卡片不代表无限运行授权。')]

ROADMAP = [('Application startup performance',
  '应用启动性能',
  'Continue improving Node/npm and DSH startup with the complete Kernarium engine; dependency loading, '
  'interpretation and I/O can still make cold starts slow.',
  '继续改善完整 Kernarium 后端上的 Node/npm 和 DSH 启动速度；依赖加载、解释执行和 I/O 仍可能导致冷启动较慢。'),
 ('More window and fold cases',
  '更多窗口与折叠场景',
  'Improve floating-window placement when folding, especially for windows larger than the new display. '
  'Extend adaptation to more Linux applications and devices.',
  '完善折叠时的浮动窗口位置调整，特别是窗口大于新屏幕的情况，并扩展更多 Linux 应用和机型的适配。'),
 ('Session lifetime',
  '会话生命周期',
  'Switching views keeps live processes. Restoring running processes after the app or system terminates them '
  'requires additional lifecycle and snapshot work.',
  '切换视图保留运行中的进程。应用或系统结束进程后恢复原进程，需要进一步的生命周期和快照工作。'),
 ('Compatibility and graphics',
  '兼容性与图形',
  'Improve host-keyboard, GPU, audio and application compatibility. Userspace JIT and Wine/Proton are not '
  'shipping features. Android work remains deferred while Linux is developed.',
  '改善宿主键盘、GPU、音频和应用兼容性。用户态 JIT、Wine／Proton 尚非可用发行功能；当前聚焦 Linux，Android 暂缓。')]

CHANGES = [('2026-12-08',
  '0.1.1 · Available on Huawei AppGallery',
  '0.1.1 · 华为应用市场下载',
  'HarmoSail / 鸿舟 is available on Huawei AppGallery under the name 鸿舟. This release includes Debian 13, '
  'multiple terminals, the on-demand Linux desktop, SSH controls and .desktop application entries. '
  'Read the offline privacy policy before first use or after policy updates; view it or withdraw consent in Settings → About. '
  'Location and microphone access remain opt-in, and declining them does not block ordinary terminal or desktop use.',
  'HarmoSail / 鸿舟现可通过华为应用市场下载，市场内名称为「鸿舟」。此版本包含 Debian 13、多会话终端、按需启动的 Linux 桌面、SSH 控制和 .desktop 应用入口。'
  '首次使用或政策更新后阅读离线隐私政策，可在「设置 → 关于鸿舟」查看或撤回同意。定位与麦克风由用户主动授权，拒绝不影响普通终端和桌面使用。', ''),
 ('2026-12-06',
  'SSH and desktop capture controls',
  'SSH 与桌面截图授权',
  'Add public-key SSH access with connection instructions and a host fingerprint, plus a separate desktop capture '
  'permission. Both start disabled. Turning SSH off also terminates existing sessions; revoking capture blocks subsequent requests.',
  '设置中新增公钥 SSH 访问、连接说明与主机指纹，以及独立的桌面截图授权，两项启动时均默认关闭。关闭 SSH 会断开已有连接；撤销截图授权后禁止后续截图。', ''),
 ('2026-12-06',
  'Terminal window mode and application entries',
  '终端窗口化与应用入口',
  'Terminal picture-in-picture follows live output without starting the graphical desktop; return to the app for input. '
  'Discover and launch standard .desktop applications with their icons, and refresh entries as they change.',
  '终端画中画显示实时输出，不再为终端窗口化启动图形桌面，输入时返回应用。桌面支持标准 .desktop 应用的图标显示、启动和动态刷新。', ''),
 ('2026-12-06',
  'Settings polish and rendering compatibility',
  '设置细节与图形兼容性',
  'Add a GitHub Issues feedback link and a compact Settings back control. Restrict unsupported Virgl persistent '
  'buffer mapping capabilities to prevent black desktop rendering on affected hosts.',
  '增加 GitHub Issues 反馈入口，统一设置返回控件的紧凑样式。限制 Virgl 不支持的持久缓冲区映射能力，修复受影响宿主上的桌面黑屏。', ''),
 ('2026-12-05',
  'Complete Kernarium by default',
  '默认使用完整 Kernarium',
  'Use one complete Kernarium ARM64 userspace engine while retaining UML and Debian. Remove the mixed-backend '
  'switch and libraries. Reduce waiting for original Node commands, npm installation and DSH Web startup; '
  'cold starts can still take time. This backend does not enable AOT.',
  '保留 UML 与 Debian，用户态统一使用完整 Kernarium，移除混合后端切换与库。减少原版 Node 命令、npm 安装和 DSH Web 启动等待；冷启动仍可能较慢。此后端不启用 AOT。', ''),
 ('2026-12-05', 'Blue appearance and adaptive branding', '蓝色外观与明暗标识',
  'Default to the existing Blue app palette and use it on the website. Keep the black-background launcher icon; '
  'use transparent sail marks matched to light and dark surfaces. Align the session-restart notice with the app theme.',
  'App 默认使用现有蓝色配色，官网同步蓝色。启动图标保留黑底，页面标识按明暗背景使用透明底黑白帆船；会话重启提示统一为应用主题样式。', ''),
('2026-12-05',
  'GPU desktop and Linux windows',
  'GPU 桌面与 Linux 窗口',
  'Replace Plasma with an on-demand Wayland desktop in Debian: GPU wallpaper, icons, taskbar and a '
  'separate Files window. Add window switching, maximize/restore, title-bar dragging and '
  'mouse-mode edge resizing.',
  '以 Debian 内按需启动的 Wayland 桌面替代 Plasma：GPU 壁纸、图标、任务栏和独立文件窗口。支持窗口切换、最大化／还原、标题栏拖动与鼠标模式边缘缩放。',
  ''),
 ('2026-12-05',
  'Physical-pixel display and fold stability',
  '物理像素显示与折叠稳定性',
  'Render at the physical display size with scale-aware text textures. Correct 8-bit and packed '
  '10-bit buffer accounting to avoid false GPU allocation failures during output changes.',
  '按物理显示尺寸绘制，文字纹理随缩放适配。修正 8 位和打包 10 位缓冲区计费，避免切屏时错误拒绝图形资源分配。',
  ''),
 ('2026-12-05',
  'Terminal sessions and appearance',
  '多终端与外观设置',
  'Add independent PTY sessions in a bottom sheet, persistent color and light/dark preferences, '
  'and a direct App Settings → Appearance entry. Organize Linux version, installed software, '
  'network and resource settings into pages.',
  '增加底部半屏面板中的独立 PTY 会话、持久化配色与深浅模式，以及「App 设置 → 外观设置」直接入口。Linux 版本、预装软件、网络和资源设置分别归入子页面。',
  ''),
 ('2026-12-05',
  'Bundled tools and persistent storage',
  '预装工具与持久化存储',
  'Ship system Node.js 26.14.0, npm 11.21.3 with npmmirror, and official DSH 0.2.2-rc.5. Use the '
  'phone browser instead of bundling Chromium. Keep writable data through system updates and '
  'offer 2/4/8 GiB storage sizes.',
  '内置系统级 Node.js 26.14.0、默认使用 npmmirror 的 npm 11.21.3 和官方 DSH 0.2.2-rc.5。使用手机浏览器，不再预装 '
  'Chromium。更新系统时保留可写数据，提供 2／4／8 GiB 存储选项。',
  '')]
