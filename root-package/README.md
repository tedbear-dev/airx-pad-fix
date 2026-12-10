# AirXPadFix —— AIR X 掌机手柄桥接工具

把 MANGMI AIR X 掌机的**机身手柄**变成索尼官方 Remote Play 能识别的**真 DualShock 4**，让你用手柄串流玩 PS5，而不用买额外手柄、也不用改官方 App。

> 当前包版本：2026-12-10 修复版 · 二进制 MD5 `db3dc80f843b063a2d6fb270d17d0141` · 默认 `mode=ds4`

---

## 一、为什么会有这个东西

### 1. 起因：官方 Remote Play 认不了机身手柄

AIR X 是 Android 14 掌机，机身自带手柄（内核节点 `AIR X Controller`，VID/PID `4001:0428`）。你想用它串流 PS5，但装上索尼官方 **PS Remote Play**（v9.5.0）后发现：**App 根本不认这个手柄**。它只列 DualSense / DualShock 4，并要求去蓝牙设置里配对索尼手柄。

原来的 AirXPadFix 用 uinput 把机身键伪装成 **Xbox 360 手柄**（`045e:028e`）。这招对 Chiaki、PS Play、大部分游戏都好使，但**官方 Remote Play 不认 Xbox 手柄**——它只按自己的白名单识别索尼手柄。

### 2. 走过的弯路（为什么最终选了现在的方案）

| 尝试过的方案 | 结果 | 卡在哪 |
|---|---|---|
| 现有 Xbox 360 代理 | ❌ 官方 RP 不认 | 045e 不在官方白名单 |
| 改 VID/PID 伪装成 DualSense | ❌ 大概率失败 | 按键映射对不上 + 无 hidraw + 过不了蓝牙配对流程 |
| 反编译修改官方 App | ❌ 不划算 | 判定逻辑在 stripped native 库里，重签名会破坏登录校验，每次更新失效 |
| 骗过"手柄检测"让 App 放行 | ❌ 同上 | 要骗的那道墙正是最难改的 native 层 |
| **UHID 造真 DS4（本方案）** | ✅ 成功 | — |

关键差别在于：前面几种都是在**骗 Android 的输入层**（造一个假 evdev 节点），而这个方案是**骗到 HID 层**——用内核的 UHID 接口造一个真正的 HID 设备，让内核自带的 `hid-sony` 驱动接管。这样生成的是**真 evdev + hidraw 节点**，VID/PID 是 `054c:09cc`（DS4 v2），和插了一根真 DS4 手柄在系统里没有区别。

### 3. 这台设备恰好具备条件

实测设备的内核（5.15.148-android13）这几个开关都是打开的：

- `CONFIG_UHID=y` —— 能用 UHID 造虚拟 HID 设备
- `CONFIG_HID_SONY=y` —— 内核自带 DS4 驱动
- `CONFIG_HID_PLAYSTATION=y` —— 也有 DualSense 驱动
- `/dev/uhid` 存在，且 adb shell 已在 `uhid` 用户组 —— root 守护进程可直接打开

这几个条件同时满足，是这条路能走通的前提。

### 4. 实证过程（不是纸上推演）

1. **最小 PoC**：先写一个只造 DS4 空设备、不接按键的程序。第一次 probe 失败（`failed to claim input`），查内核源码定位到 hid-sony 强制读 feature report 0x02 校准数据，且只校验首字节 = 0x02。补上后立刻成功：`Wireless Controller` 节点 + hidraw1 生成，Android 认出 `vendor=0x054c product=0x09cc`。
2. **端到端验证**：在设备连上 PS5 + 网络（ZeroTier 组网）后启动 PoC，进入串流画面，向虚拟 DS4 注入摇杆和按键——**画面里的角色真的动了**。证明官方 Remote Play 的 native 层接受 USB 类型的虚拟 DS4，不需要蓝牙配对、不需要真手柄。
3. **集成成工具**：把 PoC 的逻辑并进 AirXPadFix，新增 `ds4` 模式，复用原有的节点隐藏/恢复和休眠唤醒机制。
4. **修复实测问题**：你反馈 X/Y 反、RT/LT 反、RT 数值错——查内核 DS4 报告布局逐一修复（详见第五节）。

---

## 二、三种模式怎么选

配置只有 `mode` 一个关键项，三种取值（大小写不敏感）：

| 模式 | 实现方式 | 官方 Remote Play | Chiaki / PSPlay | 典型用途 |
|---|---|---|---|---|
| `ds4` | UHID 虚拟 DualShock 4（`054c:09cc`） | ✅ **认** | ✅ 认 | 想用官方 App 串流 PS5 |
| `xbox` | uinput 虚拟 Xbox 360（`045e:028e`） | ❌ 不认 | ✅ 认 | 用第三方串流 / 玩 Android 游戏 |
| `classic` | 原始节点轮换，不造虚拟手柄 | — | — | 只想用系统原生手柄 |

**当前包默认 `mode=ds4`。**

> 配置里保留了一个旧的 `xbox_proxy` 开关，只在**没有写 `mode` 这一行**时才用作兼容推断（`true`→xbox，`false`→classic）。写了 `mode` 就以 `mode` 为准。`mode` 值写错会告警并回落到 `xbox`。

---

## 三、快速上手

### 安装（首次）

把 ZIP 解压，得到的 5 个顶层脚本（`AirXPadFix-start.sh` 等）和 `AirXPadFix/` 目录，一起放进设备的 `/sdcard/Download/`。然后以 root 执行：

```sh
sh /sdcard/Download/AirXPadFix/install.sh
```

安装脚本会检查文件完整性，并把文件复制到 `/sdcard/Download/AirXPadFix/`。

### 启动（本次升级只需这一步）

设备上已经装过的话，直接换掉 `airxpadfixd` 二进制和 `config.conf`，然后：

```sh
sh /sdcard/Download/AirXPadFix/stop.sh        # 停掉旧进程（如果在跑）
grep '^mode' /sdcard/Download/AirXPadFix/config.conf    # 确认 mode=ds4
sh /sdcard/Download/AirXPadFix/start.sh       # 启动
sh /sdcard/Download/AirXPadFix/status.sh      # 查看状态
```

`status.sh` 显示 `mode: ds4` 即生效。此时系统会多出一个 `Wireless Controller`（`054c:09cc`）——主手柄 + Touchpad + Motion Sensors 三个节点，和真 DS4 一样。之后打开官方 Remote Play，连上 PS5 就能用机身键操作了。

### 切换模式

```sh
# 切到 Xbox 代理（给 Chiaki / PSPlay 用）
sed -i 's/^mode=.*/mode=xbox/' /sdcard/Download/AirXPadFix/config.conf
sh /sdcard/Download/AirXPadFix/stop.sh
sh /sdcard/Download/AirXPadFix/start.sh

# 切回 DS4
sed -i 's/^mode=.*/mode=ds4/' /sdcard/Download/AirXPadFix/config.conf
sh /sdcard/Download/AirXPadFix/stop.sh
sh /sdcard/Download/AirXPadFix/start.sh
```

### 卸载

```sh
sh /sdcard/Download/AirXPadFix/uninstall.sh
```

卸载会先停服务、恢复原始手柄节点，确认没有残留恢复元数据后才删除文件。如果节点恢复失败会**中止卸载**并报错，避免把手柄弄丢。

---

## 四、键位映射（ds4 模式）

| AIR X 机身键 | DS4 对应 | 说明 |
|---|---|---|
| A 键 (BTN_SOUTH) | × Cross | |
| B 键 (BTN_EAST) | ○ Circle | |
| **上方键**（Y 丝印，BTN_WEST） | △ Triangle | 已按这台机器对调，见下方说明 |
| **左方键**（X 丝印，BTN_NORTH） | □ Square | 同上 |
| L1 / R1 | L1 / R1 | 肩键 |
| LT / RT（模拟扳机） | L2 / R2 | 模拟量 0–255 |
| SELECT / START | Share / Options | |
| MODE | PS 键 | |
| 左/右摇杆、十字键 | 原样映射 | |
| 返回键 (KEY_BACK) | 独立 companion 设备 | 系统返回功能不受影响 |

> **为什么 X/Y 是对调的**：这台机器换过键帽，现在是 Xbox 布局（Y 在上、X 在左），但固件上报的仍是原布局的方位键码——`BTN_WEST` 实际到了上面的键、`BTN_NORTH` 到了左面的键。所以做了对调：**按上面的键出 △，按左面的键出 □**。A/B 键未反馈异常，保持原样。

---

## 五、目录结构与脚本说明

```
/sdcard/Download/
├── AirXPadFix-start.sh      # 顶层快捷入口 → start.sh
├── AirXPadFix-stop.sh       # → stop.sh
├── AirXPadFix-restart.sh    # 先 stop 再 start
├── AirXPadFix-status.sh     # → status.sh
├── AirXPadFix-uninstall.sh  # → uninstall.sh
└── AirXPadFix/
    ├── airxpadfixd          # 守护进程二进制（arm64）
    ├── config.conf          # 配置文件（mode 在这里改）
    ├── start.sh             # 启动：先 recover 节点，再把二进制复制到 /dev tmpfs 运行
    ├── stop.sh              # 停止：优雅退出 + 恢复节点 + 清理运行时
    ├── status.sh            # 状态：进程 pid / mode / 被隐藏节点 / 最近日志
    ├── restart.sh           # 重启
    ├── install.sh           # 安装
    ├── uninstall.sh         # 卸载（带安全检查）
    ├── recover.sh           # 恢复被隐藏的输入节点（崩溃自愈）
    ├── probe.sh             # 探测输入设备名称/能力，用于校准 config
    ├── state/               # 运行时状态：pid、mode、节点快照、日志
    └── README.md            # 本文档（详细说明）
```

**为什么二进制要复制到 `/dev/airxpadfix/` 运行**：`/sdcard` 通常是 `noexec` 挂载，不能直接执行。start.sh 把二进制复制到 `/dev` 的 tmpfs 再启动，配置和日志仍留在 Download 里，这样重启后能恢复。

---

## 六、注意事项与已知边界

1. **需要 root**：所有脚本都要求 root（节点隐藏/恢复、打开 `/dev/uhid` 都需要）。通过设备的 root 脚本执行器运行。
2. **不要同时跑两个手柄伪装**：ds4 / xbox 模式都要独占物理手柄节点。本工具同一时间只运行一个守护进程，切换请用 `stop.sh` + `start.sh`，不要手动并行启动。
3. **触摸板 / 陀螺仪不提供**：AIR X 机身没有这些硬件，虚拟 DS4 也不模拟它们。Remote Play 的基本操作不依赖这些。
4. **手柄震动不回传**：DS4 的震动走 HID output report，而 AIR X 的机身震动是另一套独立 API（之前实测 `navigator.vibrate()` 走的是系统震动通道）。本版忽略 `UHID_OUTPUT`，所以游戏里的震动反馈不会传到机身。这是已知限制，不是故障。
5. **官方 App 更新**：本方案基于 Remote Play v9.5.0 实证。索尼更新 App 后理论上可能改变手柄识别逻辑；如遇更新后失效，先确认系统里 `Wireless Controller` 节点还在（说明桥接本身正常），再判断是否 App 侧变化。
6. **休眠唤醒**：复用原 AirXPadFix 的 inotify 机制监听 `/dev/input`，节点变化时自动重新同步。若休眠唤醒后手柄没反应，先试 `restart.sh`。
7. **崩溃自愈**：start.sh 启动前会自动跑 `recover.sh`，把上次崩溃遗留的隐藏节点恢复。如果恢复失败会拒绝启动并报错，避免手柄不可用。
8. **卸载的安全检查**：如果有节点处于隐藏状态（恢复元数据还在），卸载会主动中止——这是保护机制，不是 bug。先 `stop.sh` 正常停止再卸载。

---

## 七、故障排查

| 现象 | 排查 |
|---|---|
| `status.sh` 显示 not running | 看 `state/airxpadfix.log` 末尾的错误；确认以 root 执行 |
| 显示 running 但游戏里按键没反应 | 确认 `mode: ds4`；确认 `dumpsys input \| grep 054c` 有 `Wireless Controller` |
| 官方 RP 里没有手柄 | 节点存在但 App 不认时，先确认 RP 版本；本方案经 v9.5.0 实测有效 |
| 休眠唤醒后手柄失效 | `sh AirXPadFix-restart.sh` |
| 手柄整体消失 / 系统认不到手柄 | `sh /sdcard/Download/AirXPadFix/recover.sh`，再 `restart.sh` |
| X/Y 或扳机方向不对 | 本版已修复并实测正常；如仍有偏差，说明具体哪个键出来什么，针对性调整映射表 |
| 想确认虚拟手柄真的在 | `dumpsys input \| grep -i vendor` 应见 `vendor=0x054c`；`getevent -il` 应见 `Wireless Controller` |

---

## 八、技术原理速览（给想深究的人）

```
AIR X 机身手柄 (4001:0428, evdev)
        │  EVIOCGRAB 独占 + EVIOCGABS 读量程
        ▼
按键/轴 → DS4 USB input report (id=0x01, 64 字节)
        │  UHID_INPUT2 上报
        ▼
内核 UHID → hid-sony 驱动接管 → 生成 evdev + hidraw
        │  系统识别为 Wireless Controller (054c:09cc)
        ▼
官方 Remote Play 通过标准 InputDevice API 读到 → 串流到 PS5
```

几个关键点：

- **校准报告 0x02**：hid-sony 在 probe 时强制读 DS4 的校准 feature report，唯一硬校验是首字节 = report number。PoC 阶段就是栽在这里，补上后立刻 probe 成功。
- **DS4 USB 报告布局**：byte1–4 左右摇杆、byte5 面键+十字键、byte6 肩键+扳机数字位、byte7 PS 键+帧计数器、byte8 L2 模拟、byte9 R2 模拟。本版扳机和帧计数器的修复就是按这个布局做的。
- **动态量程**：摇杆/扳机用量程归一化到 DS4 的 0–255，不写死数值，换设备也能用。
- **互斥**：ds4 模式会隐藏物理手柄原始节点和虚拟节点，避免系统看到两个手柄打架；停止时按快照恢复（含属主、权限、SELinux 标签）。

详细研发记录见归档盘 `06_工作日志/2026-12-10.md`。
