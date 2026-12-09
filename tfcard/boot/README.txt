内核文件放这里（GRUB 从本分区读取）：

  zImage          ARM32 内核（mainline）
  gl24a71.dtb     mainline MSM8905/GL24A71 设备树   ← 还没写，是当前阻塞点
  initrd.img      可选

对应 grub.cfg 里的命令：

  linux      /boot/zImage console=ttyHSL0,115200n8 earlycon ...
  devicetree /boot/gl24a71.dtb
  initrd     /boot/initrd.img

注意：ARM32 内核没有 EFI stub，不能直接由 UEFI 加载，必须经过 GRUB 之类的
bootloader 按 ARM Linux boot protocol 跳转。
