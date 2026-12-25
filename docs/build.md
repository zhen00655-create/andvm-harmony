# Build and run / 构建与真机运行

The default `main` branch contains the complete source. Fork the repository and enable GitHub Actions. Native Linux, graphics and app builds run on `ubuntu-24.04-arm`; device signing stays on your own computer. The app bundle is `cn.garychang.harmonsail`.

默认 `main` 分支包含完整源码。fork 后启用 GitHub Actions，原生构建在 ARM64 runner 运行，本机负责签名和安装。完整 HAP 内置 Debian 与按需启动的桌面，无需手动导入磁盘。

## Receive encrypted artifacts / 接收加密工件

Install GitHub CLI and OpenSSL. Create a local recipient key, separate from HarmonyOS signing credentials. Only the public certificate goes to GitHub:

```sh
mkdir -p .local/transfer .work/cloud
(umask 077 && openssl req -x509 -newkey rsa:3072 -nodes -days 365 \
  -subj /CN=HarmoSail-local-build -keyout .local/transfer/key.pem \
  -out .local/transfer/cert.pem)
recipient=$(openssl x509 -in .local/transfer/cert.pem -outform DER | openssl base64 -A)
gh variable set HARMOSAIL_BUILD_RECIPIENT --body "$recipient"
```

`recipient_certificate` can override the repository variable for a manual build. Build logs, SDKs, root disks and HAPs are encrypted for that recipient and retained for one day. Keep the private key locally. Read [redistribution conditions](third-party.md) before distributing combined binaries.

公开 CI 只展示检查状态，详细日志和构建产物加密交付。接收私钥与鸿蒙签名材料均留在本机。没有配置接收证书时仍可运行源码与内核检查，但不能取回详细记录；完整 HAP 构建需要接收证书。

## Kernel and guest tests / 内核与来宾检查

```sh
gh workflow run arm64-uml.yml --ref main
gh run list --workflow arm64-uml.yml --limit 5
```

The workflow checks out pinned Linux, Kernarium and userspace-engine sources, builds Virgl and UML, and runs guest regressions. Set `RUN_ID` to your completed run:

```sh
gh run download "$RUN_ID" -n harmosail-sdk-sealed -D .work/cloud
openssl cms -decrypt -binary -inform DER -in .work/cloud/uml-sdk.cms \
  -recip .local/transfer/cert.pem -inkey .local/transfer/key.pem -out .work/cloud/sdk.tar.gz
mkdir -p .work/cloud/sdk
tar -xzf .work/cloud/sdk.tar.gz -C .work/cloud/sdk
(cd .work/cloud/sdk && shasum -a 256 -c SHA256SUMS)
```

## Full unsigned HAP / 完整未签名应用

Obtain Linux ARM64 Command Line Tools **26.0.0.865** from Huawei Developer. Store its valid download URL in the Actions secret `HARMOSAIL_PERF_CLI_URL`, using GitHub's secret input or `gh secret set` through standard input. The workflow verifies SHA-256 `1a37d1f867ca47da49df947850d2f0fdaf696bc5b0c277e35249577159a47aed`. Download URLs may expire; update the secret when necessary. The toolchain is not redistributed or cached by this workflow.

从华为开发者官网取得上述工具链的有效下载地址，仅保存到 Actions secret。过期后需更新。运行以下构建会从源码生成内核、鸿蒙图形与网络库、干净 Debian、完整 Kernarium 用户态执行器及未签名 HAP（不含混合后端与 AOT）：

```sh
gh workflow run arm64-uml.yml --ref main -f phone_hap=true
# Set RUN_ID to this completed run.
mkdir -p .work/phone-hap
gh run download "$RUN_ID" -n harmosail-unsigned-hap-sealed -D .work/phone-hap
openssl cms -decrypt -binary -inform DER -in .work/phone-hap/phone-hap.cms \
  -recip .local/transfer/cert.pem -inkey .local/transfer/key.pem \
  -out .work/phone-hap/HarmoSail-unsigned.hap
```

Use DevEco's `hap-sign-tool.jar sign-app` locally with your own certificate and a profile authorizing your device. Never commit signing configuration. If using DevEco's automatic signing, move the generated `app.signingConfigs` array to ignored `.local/debug-signing.json` and restore the project array to `[]`. [Huawei signing guide](https://developer.huawei.com/consumer/en/doc/harmonyos-guides/ide-signing-auto/)

```sh
hdc list targets
hdc -t "$TARGET" install -r .work/phone-hap/HarmoSail-signed.hap
hdc -t "$TARGET" shell aa start -b cn.garychang.harmonsail -a EntryAbility
```

Set `TARGET` to your own device. An upgrade must retain bundle name and signing identity. The writable overlay starts at 2 GiB and can grow to 4/8 GiB. Total installation space also includes the HAP and extracted system. Preserve existing writable disks. The development HAP uses the complete Kernarium engine without AOT.

覆盖安装须保留包名与签名身份。可写层默认 2 GiB，可扩容到 4／8 GiB；安装总占用还包括 HAP 和只读系统。已有用户磁盘的升级方式见[桌面指南](mobile-desktop.md)。

## Release APP / 应用市场发布包

应用市场使用 Release 类型的 `.app`。调试 HAP 不能通过修改扩展名用于发布。发布配置与调试配置分开保存；本流程不会上传应用到市场，也不会在 CI 中使用签名私钥。

### 从干净检出构建

完成前述接收证书和工具链配置后，在包含所需源码改动的提交上运行：

```sh
gh workflow run arm64-uml.yml --ref YOUR_RELEASE_REF -f release_app=true
```

`release_app=true` 已包含完整手机应用构建，不必同时设置 `phone_hap`。工作流重新构建 ARM64 原生库及干净 Debian，校验内核、根盘、随包权限与隐私政策，然后加密交付 APP 和 HAP。所有模块采用 Release 模式；完整组件、政策和版本校验失败时不交付正式工件。不要把本机使用过的磁盘放入安装包。

下载成功运行的加密工件，在本机解密并检查：

```sh
mkdir -p .work/release
gh run download "$RUN_ID" -n harmosail-release-app-sealed -D .work/release
openssl cms -decrypt -binary -inform DER -in .work/release/release-app.cms \
  -recip .local/transfer/cert.pem -inkey .local/transfer/key.pem \
  -out .work/release/HarmoSail.app
python3 scripts/check-release-app.py .work/release/HarmoSail.app
```

检查时使用与 Actions 工件对应的源码检出。检查器核对 Release 标记、包名、版本、设备类型、权限、政策一致性、完整版必需组件和包体大小，并输出 SHA-256；它不替代密码学签名验证、第三方许可核对和应用市场审核。

### 本地发布签名

先在 HarmonyOS 开发者中心创建包名为 `cn.garychang.harmonsail` 的应用，申请发布证书和发布 Profile。使用对应的本地密钥库 `.p12`、证书 `.cer` 和 Profile `.p7b`，不要混用调试材料。

在 DevEco Studio 26.0.0 及以上版本中，把已检查的 APP 放到该工程 `build/outputs/default/`。通过 `Build → Upload Product → Distribute App → Custom` 选择手动签名 `Manually manage signing`，导入发布证书和 Profile。该向导后续的上传属于真实发布操作，应在本机审阅软件包后执行。若需要用命令行离线签名，使用所安装 SDK 的 `hap-sign-tool.jar sign-app`，再用 `verify-app` 核验；参数以该版本工具的帮助为准，密码通过本机安全方式提供，不写入脚本或日志。

本机已按完整构建流程准备好原生库和桌面资源时，可以直接执行：

```sh
scripts/build.sh release-app
```

该命令执行 `assembleApp --mode project -p product=default -p buildMode=release`。仅准备 RV32 测试镜像的普通源码检出缺少完整 ARM64 资源，不能通过发布包检查。开发调试仍使用 `scripts/build.sh`。

若需要在 Hvigor 构建阶段签名，可将 DevEco 生成的 `app.signingConfigs` 数组单独保存为已忽略的 `.local/release-signing.json`；项目内仍保持 `signingConfigs: []`。Release 只读取该文件，Debug 只读取 `.local/debug-signing.json`。签名后重新运行 APP 检查和签名验证，不将 `.app`、签名文件或包含密码的配置提交到仓库。

官方参考：[发布应用与签名](https://developer.huawei.com/consumer/cn/doc/harmonyos-guides/ide-publish-app/)、[软件包要求](https://developer.huawei.com/consumer/cn/doc/App/agc-help-release-app-prepare-0000002306311921/)。

### 隐私政策与权限

`entry/src/main/resources/rawfile/privacy-policy.json` 是应用离线页面与官网 `privacy.html`、`zh/privacy.html` 的共同来源。更新信息处理方式时同步调整正文和版本日期，版本变化后应用会重新展示同意页面。官网仍需按现有 Pages 发布流程部署，源码改动不会自动让线上地址生效。

首次同意前不启动 Linux。拒绝会退出应用；普通终端与桌面不依赖位置、麦克风授权。开发者和联系信息须与上架资料一致，发布检查会拒绝缺失字段和明显占位内容。

| 权限 | 实际用途 | 申请时机 |
| --- | --- | --- |
| INTERNET | Linux 用户态网络、用户配置的软件源与服务 | 系统普通权限；Linux 在阅读同意政策后启动 |
| VIBRATE | 终端快捷键与虚拟键盘的轻触反馈 | 按键时调用系统触感服务 |
| GET_NETWORK_INFO | 宿主当前网络与 DNS 配置 | 网络后端运行时 |
| APPROXIMATELY_LOCATION | Linux GNSS 接收器的大致位置 | 用户开启位置共享时请求，前台且有读者才订阅 |
| LOCATION | Linux GNSS 接收器的精确位置 | 与大致位置一起请求，可仅允许大致位置 |
| MICROPHONE | Linux 录音设备输入 | 用户开启麦克风时请求，仅前台启用 |

桌面截图是应用内对 Linux 桌面的授权，不申请鸿蒙屏幕录制权限。SSH 默认关闭，由用户配置公钥并主动启用。敏感权限的拒绝、撤销、后台切换及首次同意流程按[验收说明](verification.md#隐私与发布包)验证。

## Standalone Debian disk / 独立 Debian 根盘

```sh
gh workflow run debian-starter.yml --ref main
# Set DISK_RUN_ID to this completed run.
mkdir -p .work/starter
gh run download "$DISK_RUN_ID" -n harmosail-starter-sealed -D .work/starter
openssl cms -decrypt -binary -inform DER -in .work/starter/starter.cms \
  -recip .local/transfer/cert.pem -inkey .local/transfer/key.pem -out .work/starter/disk.tar
tar -xf .work/starter/disk.tar -C .work/starter
(cd .work/starter && zstd -dk debian-13-plasma-wayland.img.zst && shasum -a 256 -c SHA256SUMS)
```

The legacy product filename is retained for compatibility; the image contains Weston and the Linux mobile desktop, not Plasma. This standalone disk is for development; the full HAP already includes its matching system.

## Other checks / 其他检查

- `host.yml`: runtime, disk, terminal and input regression tests; runs on pull requests with read-only permissions and no secrets.
- `aot-differential.yml`: ARM64 native-result comparison for interpreter, basic blocks, AOT and mixed dispatch.
- `linux-desktop-client.yml`: compile the GPU desktop against Debian ARM64.
- `pages.yml`: build the bilingual static site and deploy only from `main` using a restricted Pages environment.

See [verification procedures](verification.md). Cloud builds do not replace signed-device UI and GPU testing.
