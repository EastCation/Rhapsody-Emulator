# Rhapsody DR1 参考 NVRAM

`nvram.bin` 是 Rhapsody DR1 安装光盘上的 Loader 写出的 Open Firmware NVRAM，
包含 `bootr` 定义和 `&SI` 脚本。

## 用法

把 `nvram.bin` 复制到虚拟机目录（和 `powermac.ini` 放在一起），然后启动 VM。
模拟器在每次启动时会自动：

- 把 `devalias scsi-int scsi` 改为 `devalias scsi-int /bandit/gc/53c94`；
- 把 `boot-device` / `boot-file` 中的 `scsi-int/...` 改为 `scsi/...`。

这样 Open Firmware 才能在实际承载光盘和硬盘的 Curio SCSI 总线上找到设备。

也可以不使用这个文件：全新的 VM 第一次启动时会自动按住 C 从光盘引导，
Loader 运行后会自行生成一份同样的 NVRAM。

## 注意

这个文件不包含 Apple ROM 或系统安装介质，只有 NVRAM 变量。
`input-device` / `output-device` 为 `ttya`，便于串口诊断；正常图形界面使用
不受影响。
