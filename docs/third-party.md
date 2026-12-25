# 第三方来源

| 工件 | 版本与来源 |
| --- | --- |
| 完整 ARM64 用户态执行器、软件 MMU 和 Virtio 设备 | 固定于 Kernarium `9bda5e83127a1d56970eabe15f68be02083cfc22`，许可证保存在 `third_party/kernarium/LICENSE` 并随原生 HAP 打包。许可证文件 SHA-256 为 `77dc7854b1bdc02d96ab5e531e1023482c94dc4a24d28637e2d3d26554b33346`。[固定源码](https://github.com/imxieyi/Kernarium/tree/9bda5e83127a1d56970eabe15f68be02083cfc22/darwin) |
| mini-rv32ima 解释器、64 MiB 设备树 | [cnlohr/mini-rv32ima 固定提交](https://github.com/cnlohr/mini-rv32ima/tree/84858f58cb41899705e2ff2d6ee3b2d5c0795bfe/mini-rv32ima)。原始文件和 MIT 许可证位于 `third_party/mini-rv32ima/`。 |
| Linux 6.1.14 + Buildroot 用户空间 | [上游预构建镜像](https://github.com/cnlohr/mini-rv32ima-images/tree/7da8c6e486b7d510426b5c2283cd338abcf04eb7/images)。文件名为 `linux-6.1.14-rv32nommu-cnl-1.zip`。校验和固定在 `scripts/prepare-image.py`。Linux、BusyBox 等组成部分分别保留各自许可。 |
| ARM64 UML 内核和上游适配 | [Linux stable 固定提交](https://github.com/gregkh/linux/tree/f45ed76d6791cf72ff1265ee93511175bbbc2f18)、[Kernarium 补丁集](https://github.com/imxieyi/Kernarium/tree/9bda5e83127a1d56970eabe15f68be02083cfc22/kernel)。 |
| ARM64 初始 ramdisk 的静态 BusyBox | [BusyBox 1.36.1 源码](https://busybox.net/downloads/busybox-1.36.1.tar.bz2)。源码 SHA-256 在 `scripts/build-uml-rootfs.sh` 中固定。 |
| 网络后端 | [libslirp 4.9.7](https://gitlab.freedesktop.org/slirp/libslirp/-/tree/ce12dcddf710a71dc0de6450ec95edbadf8e9f66)，采用与上游 Kernarium 相同的提交和补丁序列；额外适配鸿蒙 NetManager DNS。源归档校验值见 `scripts/build-uml-network.sh`。 |
| 网络后端依赖 | [GLib 2.80.5](https://download.gnome.org/sources/glib/2.80/)、[PCRE2 10.44](https://github.com/PCRE2Project/pcre2/releases/tag/pcre2-10.44)、[libffi 3.4.6](https://github.com/libffi/libffi/releases/tag/v3.4.6)、[proxy-libintl 0.4](https://github.com/frida/proxy-libintl/tree/c03e1a74b17fa7ec467e110130775409e4828a4c)。鸿蒙目标构建和校验值见 `scripts/build-ohos-glib.sh`。 |
| ARM64 发行版根盘 | Alpine 3.24.2 aarch64 官方 minirootfs，源归档 SHA-256 为 `9bf70a7f18ea44094cbb5f70c58f9af129c8214745743db0e68e5502cc2ce773`，对应 Kernarium starter 的固定输入。包清单在 Actions 的 `full/alpine-packages.txt`，发行版内附公钥和证书库。下载源见 [Alpine aarch64 归档](https://dl-cdn.alpinelinux.org/alpine/v3.24/releases/aarch64/)。 |
| ext4 离线扩容 | 从 e2fsprogs 1.47.3 源码编译静态 ARM64 `dumpe2fs`、`e2fsck` 和 `resize2fs`，归档 SHA-256 为 `857e6ef800feaa2bb4578fbc810214be5d3c88b072ea53c5384733a965737329`。来宾内的 `/run/harmosail/e2fsprogs-NOTICE` 收录上游许可说明。[上游源码与校验和](https://www.kernel.org/pub/linux/kernel/people/tytso/e2fsprogs/v1.47.3/) |

开发版使用完整 Kernarium 非 JIT 用户态执行器和静态软件 MMU，固定为上表同一提交。`native/kernarium-full/` 适配 POSIX 文件后备内存、线程锁和鸿蒙 C++ 标准库；保留上游执行器及汇编处理函数的版权与许可。HAP 只包含这套用户态后端，AOT 暂不启用。随包声明按实际组件打包。

## Debian 桌面根盘

新开发版复用固定 Kernarium 的 Debian 13 根盘构建流程，用 Weston、XWayland、foot、Mousepad、Thunar 替代 Plasma 桌面软件包，并安装 `kernel/uml/rootfs/plasma/cli-packages` 列出的 Debian 软件包。APT 通过发行版签名索引校验下载的软件包。工作流记录根盘 SHA-256 和各包的版本清单；本地打包会校验根盘、清单以及所有必备包。各包的许可证随发行版保存在 `/usr/share/doc/<包名>/copyright`。

## 移动终端

终端使用 libvterm 0.3.3 解析来宾串口的控制序列。发布归档 SHA-256 为 `09156f43dd2128bd347cbeebe50d9a571d32c64e0cf18d211197946aff7226e0`。上游源码及 MIT 许可证保存在 `third_party/libvterm/`，HAP 包含许可证及字符宽度实现的署名。[上游源码归档](https://www.leonerd.org.uk/code/libvterm/libvterm-0.3.3.tar.gz)

本地调整 `screen.c` 和 `state.c` 的尺寸变更逻辑。首行已经是续行时从屏幕边界开始重排，过长行的开头进入历史，末尾保留在屏幕上。备用屏打开时独立维护主屏历史与保存的光标，缩小窗口后恢复到有效单元格。在 `vterm.h` 和 `state.c` 中提供只读的待换行状态查询，供移动端定位本地草稿。

## Zstandard 磁盘导入

HarmoSail 使用固定上游 Kernarium 在 `dependencies/manifest.tsv` 中指定的 Zstandard 1.5.7，提交为 `f8745da6ff1ad1e7bab384bd1f9d742439278e99`。在该提交的 `build/single_file_libs` 目录运行 `sh create_single_file_decoder.sh` 可复现 `third_party/zstd/zstddeclib.c`，SHA-256 为 `5eb38abe0a7eea13674b312a006df72002d4192f0f0b4d09e6f03fb927a1f3d0`。同目录的 `zstd.h` 和 `zstd_errors.h` 来自上游 `lib/`，解码器采用随附的 BSD 许可证。[Zstandard 源码](https://github.com/facebook/zstd/tree/f8745da6ff1ad1e7bab384bd1f9d742439278e99)

## 公开工件的范围

仓库收录源码、补丁、许可证和宿主测试所需的小型合成夹具。RV32 预构建镜像通过固定哈希从上游获取。ARM64 SDK、含发行版的磁盘和签名 HAP 均由开发者在构建时生成。

Linux 内核和 Kernarium 组件保留各自的 GPL 许可与文件版权。完整开发包及 SDK 继续通过构建者提供的证书加密交付，公开流程不上传明文根盘、内核或 HAP。再次分发前仍需核对全部实际组件的许可、提供适用的对应源代码及构建脚本，并保留第三方通知；发行版每个软件包适用各自许可。仓库中未打入当前 HAP 的历史测试依赖，其原始许可证仍随对应源码保留。

Plasma 显示适配器使用 KDE 的输出管理协议，由 Ubuntu 的 plasma-wayland-protocols 与 wayland-scanner 在构建时生成绑定。生成的绑定遵循协议文件中的许可声明。程序动态使用来宾自带的 libwayland-client。协议包的版权文件随初始 ramdisk 保存。[KDE 协议源码](https://invent.kde.org/libraries/plasma-wayland-protocols)

完整版 Debian 镜像使用 Node.js 官方 Linux ARM64 发行包，包含随附的 npm、完整 LICENSE 和第三方声明，安装在 `/usr/local/lib/nodejs`。构建脚本固定发行版本并校验压缩包 SHA-256。[Node.js 官方发行文件](https://nodejs.org/dist/v26.14.0/)

## DeepSeek Harness

预装官方 `@deepseek-ai/dsh` 0.2.2-rc.5，顶层 MIT 许可证保存在 `third_party/dsh/LICENSE-DSH`。`third_party/dsh/package-lock.json` 固定依赖版本、官方下载地址及 SHA-512；构建使用 `npm ci`。安装后的 `/opt/harmosail/harness/DEPENDENCIES.json` 记录实际安装包的版本、许可、来源和校验值，`THIRD-PARTY-NOTICES.txt` 汇集包内的声明及嵌套许可证目录。原包内的声明和源码链接也保留在 node_modules 中。HAP「关于」可读取 Harness 顶层许可证。

Harness 的 MIT 许可不替代其原生、WASM 和其他依赖各自的许可。软件包中存在 LGPL、MPL 等组件，分发其二进制时仍需核对相应源码、修改和重新链接要求。当前仅按上述范围公开源码，完整组合二进制不作为公开 Release 提供。

### Mobile compositor adaptation

Weston 14.0.2 is obtained from Debian's upstream source archive, SHA-256
`b47216b3530da76d02a3a1acbf1846a9cd41d24caa86448f9c46f78f20b6e0ac`.
`third_party/weston/COPYING` preserves its MIT license; `preferred-mode.patch`
adds opt-in virtual-output mode changes. `scripts/build-mobile-weston.sh` builds
only the DRM module against Debian's matching libweston-14-0 14.0.2-1.
The image includes the license and patch in `/usr/local/share/harmosail/`, and
initramfs supplies them with the module in `/run/harmosail/`. The distribution's
original backend is retained. This does not change the repository's restrictions
on distributing the combined kernel and application binaries.

The HarmoSail Linux desktop client is GPL-2.0-only. Its Weston shell adaptation is provided as `third_party/weston/mobile-shell.patch` under the upstream Weston license; the original Weston copyright notices remain included. It uses Wayland, EGL/OpenGL ES, Cairo and Pango from Debian (Cairo/Pango rasterize cached text textures), with their corresponding package notices in `/usr/share/doc`.

Weston 的 `capture-permission.patch` 使用上游截图授权接口检查宿主控制的授权状态，不启用通用调试协议。OpenSSH 服务端来自 Debian 签名软件源，许可证随系统保存在 `/usr/share/doc/openssh-server/copyright`；发行镜像不包含 SSH 主机私钥或用户公钥。

应用入口使用 Debian 的 GLib/GIO DesktopAppInfo 与 GTK 图标主题 API，图标由 GdkPixbuf（含 librsvg 的 SVG 加载器）解码并缓存为 GPU 纹理；`Terminal=true` 通过 Debian 的 xdg-terminal-exec 选择终端。对应许可证随 Debian 软件包提供。
