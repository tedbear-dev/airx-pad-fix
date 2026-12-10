# AirXPadFix DS4 模式使用说明

## 这是什么

在原 AirXPadFix 里新增了 `ds4` 桥接模式：把 AIR X 机身手柄通过 UHID 伪装成**真 DualShock 4**（054c:09cc, USB 总线），内核 `hid-sony` 驱动接管，生成 evdev + hidraw 节点。**索尼官方 PS Remote Play 已实证可识别并用机身键操作 PS5**。

同一套代码/脚本，用 `config.conf` 的 `mode` 切换，不影响原有 Xbox 代理模式。

## 设备已就位

- 二进制：`/sdcard/Download/AirXPadFix/airxpadfixd`（MD5 `db3dc80f843b063a2d6fb270d17d0141`，**2026-12-10 修复版**：X/Y 对调、扳机字节、帧计数器）
- 配置：`/sdcard/Download/AirXPadFix/config.conf`（当前 `mode=ds4`）
- 脚本未改：start.sh / stop.sh / status.sh / restart.sh / uninstall.sh 沿用原有

## 启动步骤（你自己执行）

```sh
# 1. 先停掉当前旧版守护进程（如果还在跑 proxy 模式）
sh /sdcard/Download/AirXPadFix/stop.sh

# 2. 确认 config 是 ds4（已是默认）
grep '^mode' /sdcard/Download/AirXPadFix/config.conf    # 应显示 mode=ds4

# 3. 启动新守护进程
sh /sdcard/Download/AirXPadFix/start.sh

# 4. 查看状态，确认 mode 显示 ds4
sh /sdcard/Download/AirXPadFix/status.sh
```

`status.sh` 里 `mode: ds4` 表示桥接已生效。此时系统里应出现 `Wireless Controller`（vendor 054c product 09cc）节点。

## 切回 Xbox 代理模式

编辑配置把 `mode` 改成 `xbox`，再 `stop.sh` + `start.sh`：

```sh
sed -i 's/^mode=.*/mode=xbox/' /sdcard/Download/AirXPadFix/config.conf
sh /sdcard/Download/AirXPadFix/stop.sh
sh /sdcard/Download/AirXPadFix/start.sh
```

## 键位映射（ds4 模式）

| AIR X 物理键 | DS4 按键 |
|---|---|
| A (BTN_SOUTH) | Cross (×) |
| B (BTN_EAST) | Circle (○) |
| 上方面键 (BTN_WEST) | Triangle (△) |
| 左方面键 (BTN_NORTH) | Square (□) |
| L1/R1 | 同位肩键 |
| LT (ABS_BRAKE) / RT (ABS_GAS) | L2 (byte8) / R2 (byte9) |

> **X/Y 对调说明**：这台设备换过键帽为 Xbox 布局（Y 上、X 左），但固件上报的仍是原布局方位键码——`BTN_WEST` 到了上面的键、`BTN_NORTH` 到了左面的键。故 DS4 面键位做了对调：按上方 (Y 丝印) 出 △，按左方 (X 丝印) 出 □。
| SELECT / START | Share / Options |
| MODE | PS 键 |
| 左/右摇杆、十字键 | 原样映射 |
| 返回键 (KEY_BACK) | 独立 companion 设备保留，系统返回不受影响 |

## 技术要点

- 摇杆用 `EVIOCGABS` 读取物理量程动态归一化到 DS4 的 0–255，中位 128。
- `UHID_GET_REPORT` 校准报告 0x02 首字节回填 report number（hid-sony 的唯一硬校验）。
- UHID 与物理手柄 fd 同在一条 poll 循环，校准应答和按键上报不丢事件。
- `UHID_OUTPUT`（震动/LED）本版忽略——机身震动是独立 API，与手柄震动通道不同。
- 休眠唤醒复用原 AirXPadFix 的 inotify 节点恢复机制。

## 已知边界

- 触摸板、陀螺仪等 DS4 专属能力本版不提供（AIR X 机身也没有），Remote Play 基本操作不依赖。
- 未来的手柄震动回传需另接机身马达通道，非本版范围。
