# TF 卡启动（GL24A71 / MSM8905）

这个目录就是"要拷到 TF 卡根目录的内容"。已经验证到：**EDK2 能认出 TF 卡并挂出 FAT 卷（FS0）**，所以剩下的是把引导器放上去。

## 为什么一级引导不可能从卡起

`PBL → SBL1 → aboot` 只会读 eMMC 的 boot 分区，不扫 SD。所以卡上必须由**二级引导**（EDK2，或 lk2nd）来读。本目录走的是 EDK2 路线。

## 目录内容

```
tfcard/
├── EFI/BOOT/BOOTARM.EFI   GRUB 2.06 arm-efi（PE32 / ARM Thumb，约 412 KiB）
├── EFI/BOOT/grub.cfg      菜单与加载命令
└── boot/                  内核相关文件放这里（zImage / gl24a71.dtb / initrd.img）
```

`BOOTARM.EFI` 由 Debian `grub-efi-arm-bin` 2.06 的 `arm-efi` 模块 + host `grub-mkimage` 现场生成，
不是从别处拷来的现成文件。SHA-256 见文末。

## 准备卡

1. TF 卡格式化成 **FAT32**（MBR 分区表即可，EDK2 的 `PartitionDxe` 认 MBR/GPT 都行）。
2. 把本目录的 `EFI/` 和 `boot/` 两个子目录拷到卡根目录（大小写不敏感，但保持原样最稳）。
3. 插卡开机。

## 验证步骤

固件现在会自动找这张卡：`PlatformBootManagerLibMinimal` 在串口版里会先扫描所有 FAT 卷，
找到 `\EFI\BOOT\BOOTARM.EFI` 就直接 `LoadImage` + `StartImage`，**不再经过 UEFI Shell**。
所以插卡开机、串口上应该直接出现 GRUB 菜单。

如果没自动起来，还能在 EDK2 Shell 里手工跑：

```
Shell> map -r
Shell> fs0:
FS0:\> \EFI\BOOT\BOOTARM.EFI
```

如果 GRUB 没起来而是报错，退到 Shell 试：

```
FS0:\> \EFI\BOOT\BOOTARM.EFI -c        # 直接进 grub 命令行
grub> configfile (hd0,1)/EFI/BOOT/grub.cfg
```

## 还缺什么

| 文件 | 状态 |
| --- | --- |
| `boot/zImage` | ❌ 需要交叉编译一个 ARM32 mainline 内核 |
| `boot/gl24a71.dtb` | ❌ **需要写 mainline MSM8905/GL24A71 DTS**（真正的阻塞点） |
| `boot/initrd.img` | 可选 |

这两个都不是卡的问题——卡和文件系统这一段已经跑通了。

## 注意

- GRUB 的字符界面会走 EDK2 的 `ConOut`，也就是你现在 SPI 屏上那个 40×22 的文本输出，显示会比较挤，属正常。
- 若要用串口看 GRUB，把 `grub.cfg` 顶部 `serial` 那三行取消注释即可（模块已编入）。

## 校验

```
BOOTARM.EFI
size   : 421,888 B
sha256 : c73deee11e0861c07c1f6c53219c510abcc9a11510156ff36c458a721af4d2cc
```
