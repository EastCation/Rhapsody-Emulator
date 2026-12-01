简体中文 | [English](README.en.md)

# PowerMac Emulator

PowerMac Emulator 是一个面向 Power Macintosh / PowerPC Mac 的实验性模拟器前端，
提供 Qt6 图形界面、虚拟机管理器、Rhapsody 专用启动器和 Windows x64 发布版。

> 本模拟器基于 [DingusPPC](https://github.com/dingusdev/dingusppc) 的 PowerPC
> Macintosh 模拟引擎二次重建；本项目与 DingusPPC 官方项目无隶属关系。

本仓库不包含任何 Apple ROM、Mac OS 安装介质、磁盘镜像或游戏/软件镜像。运行模拟器
需要用户自行提供合法取得的 ROM 与系统安装介质。

## 可执行文件

- `PowerMacEmulator.exe`：通用模拟器，适用于 Mac OS 8 / 9 和常规配置。
- `RhapsodyEmulator.exe`：Rhapsody 专用启动器。DR1 使用 PM8500 + Curio SCSI，
  DR2 使用 G3 + IDE。
- `PowerMacVMManager.exe`：虚拟机管理器，可在 VM 设置中切换是否调用
  `RhapsodyEmulator.exe`。

## Rhapsody DR1 快速开始

1. 在 VM 管理器中新建虚拟机，勾选 **Rhapsody DR1**，CD 与硬盘都选 Curio SCSI。
2. 把 VM 目录里的 `powermac.ini` 拖到 `RhapsodyEmulator.exe` 或已打开的模拟器窗口。
3. 首次启动会自动按住 C 从安装光盘引导。进入 Mac OS 后，Rhapsody Loader 会写出
   `nvram.bin`。
4. 按住 **Caps Lock**（键盘或工具栏按钮）并重启，模拟器会自动修复 Loader 写入的
   `scsi-int` 路径/别名，随后进入 Mach 内核和 Rhapsody 安装器。

`nvram/nvram.bin` 是 Loader 写出的参考 NVRAM，可直接放进 VM 目录使用；模拟器每次
启动都会自动把它修复到当前 SCSI 总线。也可以不提供它，让首次启动重新生成。

## 当前可以实现的功能

- **平台**：Windows x64（Release 由 GitHub Actions 构建）
- **机型**：Power Macintosh 8500 / 9500 / 8600 / 9600，Beige G3 桌面版/塔式版
- **CPU**：PowerPC 604 / 604e / 750（G3）
- **内存**：可配置内存大小，支持动态 VHD 稀疏磁盘
- **显示**：
  - TNT 机型板载 Control 视频
  - ATI Rage GT / Rage Pro 视频
  - Qt 原生窗口渲染，支持画面缩放、全屏和分辨率切换
  - ATI Rage 硬件光标（G3）
- **存储**：
  - TNT 内置/外置 SCSI（Curio、MESH）
  - G3 IDE（ATA/ATAPI）
  - 动态 VHD 硬盘镜像
  - CD-ROM 镜像：ISO、BIN/CUE、CCD/IMG、MDS/MDF
  - 第二 CD-ROM 光驱
  - G3 第二 IDE 硬盘（可用于 BootX 磁盘）
  - 软盘镜像和运行时热插拔
- **网络**：
  - DEC 21140（Tulip）PCI 以太网控制器，带 Open Firmware FCode ROM
  - 内置 Rust 用户态 Slirp（10.0.2.0/24、DHCP、DNS、TCP/UDP NAT）
  - 静态链接，无需额外的 libslirp/glib DLL
- **声音**：
  - AWACS / Screamer 系统声音
  - CD-DA 音乐 CD 播放（独立 cubeb 音频流）
  - Mac OS 8/9 提示音与系统声音
- **输入**：
  - 键盘、鼠标
  - 自动/手动鼠标捕获
  - Caps Lock 锁存和状态指示
- **系统**：
  - Mac OS 8.x
  - Mac OS 9.x
  - Rhapsody DR1（PM8500 + Curio SCSI，`RhapsodyEmulator.exe` 自动修复 NVRAM）
  - Rhapsody DR2（通过 `RhapsodyEmulator.exe` 使用 G3 + IDE 配置）
- **界面**：
  - Qt 菜单栏、工具栏、状态栏
  - 虚拟机管理器：新建/编辑/启动 VM
  - VM 设置中的 **Rhapsody mode** 开关
  - 运行时切换 CD、暂停/恢复、重启、退出
  - 可选的 ImGui 备用前端

## Rhapsody 模式

在虚拟机管理器中编辑 VM，勾选 **Use RhapsodyEmulator (G3 / IDE profile)**。
启动该 VM 时，管理器会调用同目录下的 `RhapsodyEmulator.exe`。

`RhapsodyEmulator.exe` 会自动执行以下配置：

- **Rhapsody DR2**：机型 Beige G3（`pmg3dt`），CPU PowerPC 750，硬盘挂
  `Ide0:0`，光驱挂 `Ide1:0`。VM 设置中的“SCSI 硬盘/CD”字段会被重新解释为
  IDE 设备，DR2 需要 G3 ROM。
- **Rhapsody DR1**：机型 PM8500（`pm8500`），CPU 604，光盘与硬盘都挂在 Curio
  SCSI（`/bandit/gc/53c94`）。由于 DR1 的 Loader 只为 `scsi-int`（MESH）写启动
  变量，模拟器会在每次启动时自动把 `devalias` 和 `boot-device` / `boot-file`
  改写到 Curio 总线，并强制启用板载 MACE 网卡（否则 Mach 内核会卡在寄存器轮询）。

DR1 首次启动若没有 `nvram.bin`，会自动按住 C 从安装光盘引导；进入 Mac OS 后
按住 **Caps Lock** 重启，即可让 `bootr` 进入 Mach 内核和安装器。

## 当前不能做到 / 已知问题

- **Rhapsody DR1 的 MESH 光驱路径仍不可用**
  - MESH（`scsi-int`）上挂光盘会出现 `ignoring xfer_data() in phase 5`，
    因此 DR1 的 CD 与硬盘请使用 Curio。模拟器已经自动把启动变量改写到 Curio。
  - DR1 安装器偶尔会提示 Real Time Clock 时间异常，不影响安装，但建议在
    VM 设置中把时钟设到 1997 年左右。
- **Mac OS X Server 1.0 还不能完整启动**
  - Server 1.0 需要额外的 BootX 磁盘和 Open Firmware
    `boot-device` / `boot-file` 启动变量；当前前端只支持一个 IDE 硬盘。
- **G3 MESH/SCSI 不可用**
  - 会出现 `ScsiMesh` 重复设备或 DBDMA `LOAD_QUAD` 错误。
  - G3 请使用 IDE/ATAPI 路径；`RhapsodyEmulator.exe` 已自动映射到 IDE。
- **网络仍在调试**
  - DEC 21140（Tulip）和 Rust Slirp 后端已接入，但 Mac OS 9 下的 DHCP、浏览和互联网访问尚未完全验证。
- **音频输入/麦克风未实现**
- **串口、ADB 设备热插拔、部分 Open Firmware 功能仍不完整**
- **Release 目前只提供 Windows x64**
  - Linux/macOS 可以尝试源码构建，但 CI 未提供对应发布包。
- **不提供 ROM 或系统镜像**
  - 仓库中的 `roms/`、`vms/`、`test-isos/` 均被忽略，不会上传。

## 构建（Windows x64）

需要：

- Visual Studio 2022/2026，含“使用 C++ 的桌面开发”
- CMake 3.16+
- Rust stable（`cargo` 在 `PATH` 中，用于编译 `rust/slirp`）
- Qt 6（Widgets）
- 仓库自带的 SDL2（`thirdparty/SDL2`）和 cubeb（`thirdparty/cubeb`）

```bat
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 ^
      -DCMAKE_PREFIX_PATH=I:/Qt/6.12.0/msvc2022_64
cmake --build build --config Release --parallel
```

生成文件：

```text
build\bin\PowerMacEmulator.exe
build\bin\RhapsodyEmulator.exe
build\bin\PowerMacVMManager.exe
build\bin\SDL2.dll
build\bin\Qt6*.dll
build\bin\platforms\...
```

如果未找到 Qt6，CMake 会回退到 SDL/ImGui 前端；但正式 Release 使用 Qt6。

## 运行

1. 启动 `PowerMacVMManager.exe`。
2. 选择或新建 VM 目录，设置机型、CPU、内存、ROM、硬盘和安装光盘。
3. 普通 Mac OS 8/9 保持 **Rhapsody mode** 未勾选。
4. Rhapsody DR2 勾选 **Rhapsody mode**，并使用 G3 ROM。
5. Rhapsody DR1 也勾选 **Rhapsody mode**，但机型选 PM8500 + 604，光盘和硬盘都选
   Curio SCSI，ROM 用 PM8500 的 ROM。
6. 选择 VM 并点击 **Start**。

也可以直接启动：

```bat
PowerMacEmulator.exe --run --config <powermac.ini> -b <ROM>
RhapsodyEmulator.exe --run --config <powermac.ini> -b <G3-ROM>
```

ROM、系统盘和 CD 镜像需要用户自行准备，不能随仓库分发。

## GitHub Actions Release

工作流：`.github/workflows/release.yml`

- 推送到 `main` / 创建 PR：构建 Windows x64 并上传构建产物。
- 推送 `v*` 标签：构建并创建 GitHub Release，附带
  `RhapsodyEmulator-Windows-x64.zip` 和独立的 `nvram.bin`。
- 也可以手动触发 `workflow_dispatch`（只上传构建产物，不创建 Release）。

发布包包含通用模拟器、Rhapsody 专用模拟器、虚拟机管理器、Qt 运行库、SDL2、
`nvram/` 参考 NVRAM 和许可证/说明文件。

## 许可证

本项目基于 DingusPPC 引擎二次开发，整体按 **GNU General Public License v3.0**
发布。原始 DingusPPC 代码及其作者版权声明保留在源文件中；完整许可证见
[`LICENSE`](LICENSE)。
