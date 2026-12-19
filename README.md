# ePass Next 关机充电

## 已弃用，由 BMC 接管




`charge-init` 是 D1s 关机充电时的 Linux PID 1。普通开机保留 `init=/preinit`。
充电界面直接用 DRM/KMS 和 C 绘图，无需启动主程序、挂载数据卷或读取用户配置。

## 启动约定

1. C3 在关机插线或充电期间请求查看电量时给 D1s 上电。仅为本次 BMC NAND 启动，
   在 bootinfo 的 `extracmd` 末尾、任何 `--` 之前追加独立参数 `init=/sbin/charge-init`。
   没有其他附加参数时，该行完整写作 `extracmd=init=/sbin/charge-init`。
   保留 `platform`、`model`、其他启动参数和原有 Logo 资产。修改 bootinfo 后需用
   同一份内容重新生成 eGON 校验和与启动缓存。不要写入持久设置。
2. Buildroot 的 `package/srgnboot/0001-srgnboot-keep-display-dark-for-charge-init.patch`
   根据最后一个 `init=` 判断充电启动。它跳过 BIOS、Logo 和 C8 交接，保持 PG4 为低，
   仅在传给 Linux 的内存设备树中将背光默认值置 0。BMC 会收到
   `boot-screen-unavailable`，充电唤醒应独立于普通按键开机的松键取消流程。
3. 内核挂载只读 rootfs 和 devtmpfs，执行 `/sbin/charge-init`。程序挂载 sysfs，
   从 `/dev/dri/card*` 中寻找 720×1280 DSI 屏，在双缓冲中绘制完整的 XRGB8888 首帧，
   设置模式并等待两个垂直消隐，再把 `/sys/class/backlight/backlight/brightness` 写为 5。
   后续用 page flip 交换缓冲区。只在成功显示后确认 BMC 的 `boot_ready`。
   若一直无法显示，4 秒后保持背光关闭并在准备关机时完成握手。
4. 电源键由 PG7 的 gpio-keys 上报为 `BUS_HOST` 的 `KEY_0`。连续按住 1.5 秒，
   程序先禁用正在扫描充电画面的 VI0 图层，等待一次垂直消隐，并按屏幕时序
   确保交接至少间隔一帧，再释放 DRM master，卸载临时 sysfs 并直接
   `exec /preinit`。交接时保持 CRTC 和 DSI 工作，主程序
   提交首帧前屏幕短暂显示黑底。若禁用失败或等帧超时（250 ms），程序记录错误并
   继续启动系统。原有 `/preinit` 负责数据卷、overlay、pivot_root 和启动
   `/sbin/init`。交接沿用同一个内核和 PID 1，无需复位 D1s。C3 也沿用本次
   `boot_epoch`，已经确认的 READY 不会再次独立检查主界面是否启动成功。

此项目实现 D1s 侧。C3 的插线唤醒、短按重新上电及单次参数注入需要在 BMC 固件中配套实现。
发布前先确认只读 rootfs 中有程序、动态加载器、libdrm 和 `/preinit`，再启用注入。
首级由 BMC 固件内嵌，单独替换 Linux 程序无法抑制首级画面。

## 电量和超时

- 从 `/sys/class/power_supply/epass-bmc/` 读取 `capacity` 和 `status`。
  首次数据暂缺时通常等待最多 2.25 秒，已按住电源键时提前显示。
  电量无效显示 `--%`。只有 `Charging` 状态每秒发射 3 个小球，每个小球有不同的
  横向初速度，向圆心加速，在接触处压缩消失。充满或暂停充电时保持静态读数。
- 首帧亮起后计时 10 秒。短按松开重新计时，按住期间优先判定长按。
  连续检测到 `Discharging` 满 2.5 秒才按拔线处理，避免单次采样波动触发关机。
  `Full`、`Not charging` 和读取失败均不按拔线处理。
- 超时或拔线后先关背光，确认本轮 `boot_epoch` 和 READY，再用
  `RB_POWER_OFF` 通过内核的 ePass BMC 驱动请求断电。BMC 暂不可用时重试握手，
  同时保留长按进入系统的能力。充电电流和电池保护由板上充电系统负责。

## 构建与测试

按以下相对布局放置项目。

```text
workspace/
├── buildroot-next/
└── packages/
    └── charge-init/
```

在已配置的 Buildroot 目录运行以下命令。新版 `epass_next_defconfig` 默认启用
`BR2_PACKAGE_CHARGE_INIT`。旧配置需要先打开该选项。

```sh
make -j8 charge-init
# 修改本目录的源文件后重新同步
make -j8 charge-init-rebuild
```

安装目标是 `output/target/sbin/charge-init`。更新首级补丁时，已有旧版构建缓存的
构建树需要先运行 `make -j8 srgnboot-dirclean`，再单独运行 `make -j8 srgnboot`。
这些命令不打包 rootfs 或 BMC 应用，也不操作硬件。

在本目录用 Linux 主机做测试。需要 C 编译器、pkg-config 和含
`drmModeCloseFB` 的 libdrm 开发头文件。视频预览另需带 libx264 的 FFmpeg。

```sh
make -j8 check
make -j8 preview
```

测试用模拟时钟、临时属性文件、替代系统调用和 DRM 事件管道覆盖按键、拔线、
READY、PID 1 交接、背光时序与渲染。预览文件 `build/preview.mp4` 使用实际绘图代码，
示例电量为 68%。直接以普通进程运行 `charge-init` 会拒绝启动。

实机验收时检查插线至亮屏之间是否闪现其他画面、首帧电量是否正确、长按时串口是否
只有一次内核启动、正常开机的 Logo 是否保留，以及超时或拔线后 D1s 是否断电。
