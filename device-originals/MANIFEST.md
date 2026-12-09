# 设备原始镜像清单（MSM8905 / GL24A71）

本目录用于把散落在 `workspace/`、WSL `~`、`device_specific/` 里的设备原始文件集中保存一份。

**规则：本目录内全部是拷贝，源文件一律原地保留、未删除、未修改。**
整理时间 2026-12-07。所有 SHA-256 为整理后重新计算的值。

## 目录结构

```
device-originals/
├── MANIFEST.md                  本清单
├── original-boot.img            boot 分区整块镜像（32 MiB）
├── original-qcdt.bin            原厂 QCDT（dt 表）
├── devinfo_full.bin             devinfo 分区整块镜像（内容全 0）
├── gl24a71-mp.dtb               从原厂 boot 镜像里取出的 GL24A71 MP 设备树
├── rawprogram0-gl24a71-v2.xml   Firehose 写分区记录（248 B，重要证据）
└── _other-device-mt6765/        另一台 MediaTek MT6765 设备的文件（非本机，勿混用）
```

## 一、确认属于本机的原件

| 文件 | 大小 (B) | SHA-256 | 是什么 | 判定依据 |
| --- | ---: | --- | --- | --- |
| `original-boot.img` | 33,554,432 | `2836DB93D9CF6157874876BF18E9BFE2CC997E9163058F068814AEF61FF94065` | `boot` 分区整块 dump（32 MiB = 65,536 sectors） | 头 `ANDROID!`；`kernel_addr=0x80008000`、`tags_addr=0x80000100`、`page_size=2048`；cmdline 含 `androidboot.bootdevice=7824900.sdhci`、`console=ttyHSL0` |
| `original-qcdt.bin` | 6,987,776 | `D9D3C8727E06AA0B9513E97FACD72ED5712DB59C60001BB6EBF890575A9A19AB` | 原厂 QCDT 设备树表 | 头 `QCDT`；大小**正好等于** `original-boot.img` 头部 offset `0x28` 的 `dt_size` = 6,987,776 |
| `devinfo_full.bin` | 1,048,576 | `30E14955EBF1352266DC2FF8067E68104607E750ABB9D3B36582B8AF909FCB58` | `devinfo` 分区整块 dump | 1 MiB，**内容全为 0x00** |
| `gl24a71-mp.dtb` | 152,489 | `3DD71D39B0FD2C929E5449DF2AB068D389F6AA0115081DE752EE029775A29C9A` | GL24A71 MP 设备树 | `dtc` 解析：`model = "Qualcomm Technologies, Inc. MSM8905-PM8909 512MB MTP GL24A71 MP"`，`compatible = qcom,msm8909-mtp / qcom,msm8909 / qcom,mtp` |
| `rawprogram0-gl24a71-v2.xml` | 248 | `582864C441CEBA6AA07E1FBA73CD5175BE71A3ABA4468C0B2374BEECB493735A` | Firehose 写分区记录 | 见下节 |

补充核对：`gl24a71-mp.dtb` 与仓库内 `MSM8905Pkg/Devices/gl24a71.dtb` 的 SHA-256 **完全相同**，即 `PORTING-EVIDENCE.md` 说的"逐字节副本"成立。

### `rawprogram0-gl24a71-v2.xml` 的内容（关键证据）

```xml
<program SECTOR_SIZE_IN_BYTES="512" file_sector_offset="0"
         filename="gl24a71-uefi-v2.img" label="boot"
         num_partition_sectors="15704" physical_partition_number="0"
         start_sector="396384" />
```

- 只写了**一个**分区：`boot`。
- 写入长度 15,704 × 512 = **8,040,448 B**，正好等于 `gl24a71-uefi-v2.img` 的大小。
- `start_sector=396384` → eMMC 字节偏移 202,948,608。
- 说明这条路径是**通过 EDL/Firehose 把 UEFI 镜像直接写进 `boot` 分区**，不是 `fastboot boot` 到内存。
- 也说明 `boot` 分区容量 ≥ 32 MiB（dump 是 32 MiB），XML 只是按镜像实际长度写，不写满整分区。

## 二、非本机的文件（已隔离）

`_other-device-mt6765/` 下的文件**不是 GL24A71 的备份**，是另一台 MediaTek MT6765 设备留下的。原判定证据：

| 文件 | 大小 (B) | SHA-256 | 判定 |
| --- | ---: | --- | --- |
| `boot.img` | 33,554,432 | `3A6AFFC910F16BC93A6BA16E63DAEF7FB9D5B683D45D4384566921D6DEAD26D7` | `ANDROID!`，`kernel_addr=0x40080000`、`tags_addr=0x47880000`、`hdr_version=1`、`ramdisk_size=0`、cmdline `bootopt=64S3,32N2,64N2 buildvariant=user` → **MTK 平台** |
| `lk-verified.img` | 710,320 | `4D2DF3B7B42C84A2DF54BB5A9E6D899434A0FD52E10F6C5772F00A47AB8040D6` | `strings` 命中 `MT6765` ×6、`mt6765` ×12、`MT6762` ×15、`MT6795` ×1 → **MTK LK** |
| `dtbo-verified.img` | 8,388,608 | `DBCB734C931AFAD259DCEA2D983C619792FD8CC97376004F9F141A98ED2A6A37` | 头 `d7b7ab1e`（DTBO 表），条目里全是 `mediatek,*` |
| `dtbo-0.dtb` | 47,561 | `9C4B491D43CE357F04C96D0924F87C98176C350818CA2EB5DEFBBFC353C0928B` | 同上，`compatible = mediatek,...` |
| `dtbo-0.dts` | 55,006 | `F896E9C79B854CFCDD34202E47527F804F227728203B0D2314FC64AA9E64F194` | 上一项的反编译文本 |
| `kernel_dtb` | 101,338 | `14266A8192ACB50B212B91E007FA3F00D2F009FC6AFAFA6FEADB479E560E4237` | `model = "MT6765"`、`compatible = "mediatek,MT6765"` |
| `kernel` | 2,097,264 | `B46793B4F84E287D74AA784D8B996009DC54C75F4A2D9D6A26E64FD113085BEC` | 与 `kernel_dtb` 同批解出（09-22 16:09/16:10） |
| `dtb` | 22,483 | `51E7E061863F6A31FFF553C347B7E9DDB96AB2B6760166DA07B50C5C650750F1` | `dtc` 无法解析出 model，同批 MTK 提取物 |
| `base.dts` | 126,512 | `026D3F497F59AFF445ED649CA510F86AC2B795FD5FA644B3152BD351D3D56D81` | 同批 MTK 源 dts |

**重要**：这意味着此前被当成"设备原始备份"的 `lk-verified.img` / `dtbo-verified.img` / `boot.img` **都不是 GL24A71 的**。不要拿它们去刷本机。

## 三、明确缺失的（决定救援上限）

本目录**没有**、本地其他位置也**没有**的：

1. **`aboot` / lk 分区原始镜像（GL24A71）** — 没有备份。若 `aboot` 被写坏，本地无法恢复，必须找原厂固件。
2. **`dtbo` 分区原始镜像（GL24A71）** — 没有（WSL 里那个 8 MiB 是 MTK 的）。
3. **分区表 / GPT / 全盘 eMMC dump** — 没有。分区偏移目前只有 `boot` 的 `start_sector=396384` 这一条。
4. **`persist`、`modemst1`、`modemst2`、`fsg`、`fsc`、`ssd`** — 没有。这几块若被写坏会丢 IMEI / 传感器校准，且**无法从别处重建**。
5. **`system` / `vendor` / `modem` / `userdata`** — 没有。

## 四、能直接用的恢复映射

| 分区 | 可用的原始文件 | 备注 |
| --- | --- | --- |
| `boot` | `original-boot.img` | 32 MiB 整块，直接按整分区写回最稳妥；写入时 `num_partition_sectors=65536` |
| `devinfo` | `devinfo_full.bin` | 内容全 0，等于把该分区清空；写回不会让板级信息变好，只会保持一致 |
| boot 内嵌 QCDT | `original-qcdt.bin` | 已经包含在 `original-boot.img` 里，单独刷一般不需要 |

## 五、备注

- `devinfo` 全 0 正好解释了 `PORTING-EVIDENCE.md` 里"exact active board ID was not present in the extracted devinfo partition"。
- 本目录约 39.8 MiB（含隔离区共约 82.8 MiB）。如果要给仓库建 git，建议把 `device-originals/` 加进 `.gitignore`，避免二进制进版本库。
