# Beanbot · 基于 XiaoTai 的微雪 ESP32-S3-CAM 双轮机器人固件

**Beanbot** 是一个基于 [小钛 XiaoTai](https://github.com/tangeai/xiaotai-esp32) `0.5.5` 的微雪 ESP32-S3-CAM 双轮机器人：把官方小程序/网页「实时查看」的按键接到 **PCA9685 双轮底盘、舵机和 VL6180X** 上，同时保留小钛原有的 AI 对话、微信通话、设备对讲、多人对讲和实时音视频能力。

> **Beanbot 硬件、结构、建模与制作资料**：[嘉立创开源广场 · Beanbot](https://oshwhub.com/lemike/project_vxvbpzqm?jlc_vid=QQBdX1MHRQRXA1VWQQRWVVECQAJfAVNQElNeUQUDFQUxVlNfT1BWUVReQVdcUzsOAxUeFF5JWAYHEwwTFU8NCAlJKAkaExQVTU5BCBcOAAkbBUoFGAxRDQlbHxQMSQMF)

**B 站视频介绍：**

- [给 Beanbot 换上“小钛 AI”大脑：能实时视频聊天、能看家、还能打微信电话！](https://www.bilibili.com/video/BV1hQSWzbEMv/?share_source=copy_web&vd_source=151ee6dc700bf2d0f10c973bc7d154bd)
- [给小智AI造一个身体！从零手搓智能桌面机器人 Beanbot](https://www.bilibili.com/video/BV1TACkzWEgv/?share_source=copy_web&vd_source=151ee6dc700bf2d0f10c973bc7d154bd)

<p align="center">
  <img src="docs/assets/beanbot/Beanbot渲染图.png" alt="Beanbot 渲染图：白色圆润外壳、前置摄像头、表情屏和双轮底盘" width="760">
</p>
<p align="center"><sub>Beanbot 渲染图</sub></p>

> 这是一个面向个人机器人原型的实验性分支，不是探鸽官方固件。当前只对 **微雪 ESP32-S3-CAM + PCA9685 底盘 + 舵机 + VL6180X** 这套硬件做定制；其它板型和上游功能未逐一实测。

## 这个项目能做什么

| 能力 | 说明 |
| --- | --- |
| 实时查看控车 | 小钛官方小程序或网页播放器打开「实时」后，**按住**方向盘前进、后退、左转、右转，**松开立即停车**；点中间「停车」可手动停车 |
| 舵机控制 | K4「舵机左」每次 −5°，K5「舵机右」每次 +5°，K6「回中」回到 35°；角度限制在 **0～70°** |
| 悬崖保护 | 实时遥控**仅前进**在启动前和运动中读取 VL6180X：有效距离 **>190 mm**，或超量程/无效读数时拒绝启动/保护性停车；后退、左转、右转不设距离限制 |
| AI / MCP 工具 | `robot_move`（定时前进/后退/左转/右转）、`robot_head`（舵机角度 0～70）、`robot_stop`、`robot_distance` |
| 串口调试 | `AT+TOF`、`AT+PCA [STOP｜L F｜L B｜R F｜R B｜SERVO 0..70]` 等 |
| 上游小钛功能 | AI 语音对话、微信通话、设备对讲、多人房间、实时查看、摄像头、AI 视觉、环境信息等（以本产品配置为准） |

更详细的按键协议、回执、状态机和安全边界见 [实时查看方向键与舵机控制](docs/功能/实时查看方向键控制.md)。

## Beanbot 实机与功能演示

<p align="center">
  <img src="docs/assets/beanbot/Beanbot实物图.png" alt="Beanbot 实物图：3D 打印白色外壳、亮起的前置屏幕、摄像头与双轮底盘" width="480">
</p>
<p align="center"><sub>Beanbot 实物图</sub></p>

| 基本交互 | 视觉功能 |
| :---: | :---: |
| <img src="docs/assets/beanbot/基本交互.gif" alt="Beanbot 基本交互演示" width="360"> | <img src="docs/assets/beanbot/视觉功能.gif" alt="Beanbot 视觉功能演示" width="360"> |
| 基本交互 | 视觉功能 |
| **远程遥控示意** | **通话展示** |
| <img src="docs/assets/beanbot/远程遥控示意.gif" alt="Beanbot 远程遥控示意" width="360"> | <img src="docs/assets/beanbot/通话展示.gif" alt="Beanbot 通话展示" width="400"> |
| 远程遥控示意 | 通话展示 |

<p align="center">
  <img src="docs/assets/beanbot/避障功能.gif" alt="Beanbot 避障功能演示" width="760">
</p>
<p align="center"><sub>避障功能</sub></p>

> 以上 Beanbot 渲染图、实物图和 GIF 为项目作者提供的开源展示素材；部分素材可能来自不同开发阶段，具体功能与参数以本仓库代码和实机为准。

## 实时查看按键

进入实时查看后界面默认展开按键。如果没有看到新按钮，或以前在「自定义」里保存过布局，请在 **自定义 → 恢复设备默认**，然后重新进入实时页面。

<p align="center">
  <img src="docs/assets/beanbot/远程遥控界面.png" alt="Beanbot 官方小程序实时查看界面：方向盘、停车、舵机左、舵机右和回中" width="360">
</p>
<p align="center"><sub>Beanbot 的「实时查看」遥控界面：方向盘、停车，以及 K4/K5/K6 对应的舵机左、舵机右和回中。</sub></p>

| 控件 | 操作 | 行为 |
| --- | --- | --- |
| ▲ 上 | 按住 | 前进；启动前/运动中 VL6180X 读数 >190 mm、超量程或无效时保护性停止 |
| ▼ 下 | 按住 | 后退 |
| ◀ 左 | 按住 | 左转 |
| ▶ 右 | 按住 | 右转 |
| 中间「停车」 | 点击 | 立即停止实时移动 |
| K4「舵机左」 | 点击 | 舵机角度 −5°，最低 0° |
| K5「舵机右」 | 点击 | 舵机角度 +5°，最高 70° |
| K6「回中」 | 点击 | 舵机回到中间 35° |

- 方向盘、K4、K5、K6 已映射；**K1～K3、K7 隐藏**，不参与控制。
- 按住方向键期间按 K4/K5/K6 会提示「请先松开方向键」；先松开再调舵机，等舵机约 0.5 秒的动作结束后再开车。
- 连续点击 K4/K5 时，板级会按最新目标角度排队执行；0°/70° 到限位后会提示，不再继续增加。
- 实时控制使用官方播放器硬件控制协议：`0x00018004` 下行 JSON，`0x00018005` 可选回执。需要小钛服务端支持 `profiles.stream.controls`。

## 安全边界（请先阅读）

1. **实时遥控只有前进有悬崖保护。** 前进启动前和运动中读取 VL6180X：有效读数 **>190 mm**，或**超量程/无有效读数（悬空时通常表现为 `valid=0`）**，都会拒绝启动或保护性停车。有效距离 ≤190 mm 不会触发悬崖判断；后退、左转、右转完全不读 VL6180X，也没有 25 mm 下限等其它距离限制。
2. **MCP 的 `robot_move` 仍沿用上游的距离联锁**（启动前/运动中要求 VL6180X 在 25～190 mm），它和实时遥控是两条独立路径。`robot_distance` 仍可用于读距离。
3. 实时方向键靠播放器心跳保活：按住时每 250 ms 续期，应用和板级都在 550 ms 未续期时自主停车；会话断开、播放器关闭、Wi‑Fi/平台掉线或会话被抢占时也会停车。它不能替代人工急停或物理断电。
4. 这套代码不提供后方/侧方防撞、防跌落或速度闭环。请在安全场地、有人看护的情况下测试，第一次测试先让车轮悬空。
5. **电机和舵机必须使用能承受堵转/启动电流的独立电源，并与主控共地。** 不要直接从 ESP32 的 3.3 V 或 USB 口给舵机供电；舵机向上转或堵转时电流会明显增大，电源不足可能造成重启、掉线或通话中断。具体接线和排查顺序见 [机器人硬件与接线](docs/机器人硬件与接线.md)。

## 硬件一览

| 部件 | 本固件使用的配置 |
| --- | --- |
| 主控 / 摄像头 / 屏幕 | 微雪 ESP32-S3-CAM：ESP32-S3（16 MB Flash）、OV2640 DVP 摄像头、128×64 SH1106 I²C OLED |
| 电机驱动 | PCA9685，I²C 地址 `0x41`（不是常见的 `0x40`） |
| 测距 | VL6180X，I²C 地址 `0x29` |
| 执行机构 | 左/右直流减速电机各一路（PCA9685 CH13/14 与 CH12/11）；舵机接 CH15 |
| 音频 | ES7210 麦克风 ADC `0x40`、ES8311 扬声器 DAC `0x18` |
| 其它 I²C | SH1106 `0x3c`、CH32V003 扩展器 `0x24`；I²C 为 GPIO8=SDA、GPIO7=SCL |

PCA9685 的四种轮子方向定义、舵机通道/脉宽、TOF 安全阈值和供电注意事项整理在 [机器人硬件与接线](docs/机器人硬件与接线.md)。

## 快速开始

### 1. 准备环境

- 安装 **ESP-IDF 5.5.5**（本工程按 5.5 线维护，`scripts/build.py --idf 5.5` 会核对版本）。
- 准备能传数据的 USB 线，连接微雪 ESP32-S3-CAM；确认它出现在设备管理器中的一个 USB 串口（例如 `COM18`，以你的电脑为准）。
- 使用 Linux、macOS 或 WSL 时按常规 source `export.sh` / `export.ps1`；Windows 可在 ESP-IDF PowerShell/CMD 环境执行下方命令。
- 首次构建会按产品锁自动下载并校验 TiRTC 包和组件；需要能访问 GitHub 与乐鑫组件仓库。更完整的首次编译说明见 [第一次编译](docs/第一次编译.md)。

### 2. 编译

在仓库根目录执行：

```sh
python scripts/build.py waveshare/esp32-s3-cam --idf 5.5
```

成功后会生成：

```text
build/xiaotai-ws-s3-cam/sdk-firmware-idf5.5/
├── bootloader/bootloader.bin
├── partition_table/partition-table.bin
├── xiaotai_ws_s3_cam.bin
├── flash_args
└── build-record.json
```

其中 `flash_args` 里三个镜像的地址为 `0x0`、`0x8000`、`0x10000`；烧录布局要求 **16 MB Flash**。

### 3. 烧录

第一次烧录前请先按自己的方式完整备份原 Flash；如果只是更新本工程固件且分区表一致，一般只需写 `0x10000` 的 `xiaotai_ws_s3_cam.bin`。

**全量烧录（在构建目录执行，把 `COMx` 换成实际串口）：**

```sh
cd build/xiaotai-ws-s3-cam/sdk-firmware-idf5.5
python -m esptool --chip esp32s3 -p COMx -b 460800 write_flash @flash_args
```

如果 `esptool` 版本只接受下划线子命令，把 `write_flash` 写作 `write-flash` 即可。烧录完成后设备会重启，启动日志会打印固件版本/ELF 校验前缀；也可以发 `AT+VERSION` 或 `AT+STATUS` 查看当前版本。

> 本仓库的构建产物（`build/`、`sdkconfig`、`*.bin` 等）已被 `.gitignore` 排除，源码仓库不携带编译产物和个人配网/绑定信息。

### 4. 配网、绑定与开始使用

1. 按官方小钛[快速开始](docs/快速开始.md)或[使用说明](docs/使用说明.md)给设备配网并绑定。
2. 在「小钛」小程序或 [小钛控制台](https://xiaotai.chat/devices) 进入设备「实时查看」。
3. 如果看不到「停车」或 K4/K5/K6，先在播放器「自定义」里恢复设备默认，重新进入实时页面。
4. 确认车轮和舵机周围无人无障碍；先悬空确认方向与松手停车，再落地测试。

## 控制接口

### AI 对话中的 MCP 设备工具

工具在 AI 对话会话中注册；实现位于 `apps/xiaotai_app_companion/src/robot_tools.h`，底层通过 `boards/waveshare/esp32-s3-cam/robot.hpp` 的同一个搬运门控串行执行。

| 工具 | 参数 | 行为 |
| --- | --- | --- |
| `robot_move` | `direction`: `forward` / `backward` / `left` / `right`；`duration_ms`: 100～3000，省略为 2500 | 定时移动；**保留原 VL6180X 25～190 mm 联锁和距离异常停车** |
| `robot_head` | `angle`: 0～70 的整数 | 舵机转到指定角度，保持约 500 ms 后关输出；成功后同步最近舵机角度 |
| `robot_stop` | 无 | 停车并关闭 PCA9685 输出 |
| `robot_distance` | 无 | 读取 VL6180X 距离，返回 `mm` 和 `blocked` |

实时查看与 AI 对话互斥；实时方向键按住时，MCP 移动/舵机/测距工具会返回 `busy`，需要先停车。反过来，AI 的定时移动或舵机动作未结束时，方向键可能返回无法启动。

### 串口 AT 命令

AT 控制台在 USB 串口上默认开放。完整词表见 [AT 指令](docs/AT指令.md)（由构建生成）。

| 命令 | 用途 |
| --- | --- |
| `AT+PCA` | 查看 PCA9685 是否就绪、通道对应关系 |
| `AT+PCA STOP` | 关闭轮子和舵机全部输出 |
| `AT+PCA SERVO 35` | 舵机转到 0～70 中的指定角度（会同步给 K4/K5 的相对步进基准） |
| `AT+PCA L F` / `L B` / `R F` / `R B` | 单轮点动测试（会先做 TOF 安全判断） |
| `AT+TOF` | 读当前 VL6180X 距离和是否 blocked |
| `AT+VERSION` / `AT+STATUS` / `AT+LOG 0` | 查版本、运行状态、最近事件日志 |

## 代码结构

| 路径 | 内容 |
| --- | --- |
| `boards/waveshare/esp32-s3-cam/robot.hpp` | 板级机器人控制器：公共门控、MCP 定时运动、实时持续运动、舵机角度与目标队列、前进悬崖保护 |
| `boards/waveshare/esp32-s3-cam/pca9685.hpp`、`pca_console.hpp` | PCA9685 驱动、通道映射、舵机/点动、`AT+PCA` 控制台 |
| `boards/waveshare/esp32-s3-cam/vl6180x.hpp`、`peripherals.hpp` | VL6180X 驱动、OLED/扩展器/电源等板级外设 |
| `apps/xiaotai_app_companion/src/with_stream.c` | 实时查看应用侧：控制命令校验、序号过滤、按住/超时、回执、controls 档案、K4/K5/K6 舵机逻辑 |
| `apps/xiaotai_app_companion/src/robot_hold.h`、`robot_tools.h` | 应用与板级之间的弱符号接口、AI 对话的 MCP 工具注册与轮询 |
| `sdk/modules/xiaotai_mod_stream/` | 实时查看基础模块：链路命令路由、结束回调、controls 配置写入设备档案 |
| `products/xiaotai-ws-s3-cam/product.json` | 本产品选用的应用、模块、参数与板型 |
| `docs/功能/实时查看方向键控制.md` | 实时协议、状态机、安全边界、代码位置与测试说明 |
| `docs/机器人硬件与接线.md` | 引脚、I²C 地址、PCA9685 通道、舵机与 TOF 行为、供电排查 |
| `docs/`、`sdk/`、`tests/`、`scripts/` | 上游小钛的完整文档、SDK、测试与构建工具；本定制集中在上述机器人相关文件中 |

## 开发与测试

接手或修改机器人相关代码前，建议先读 [Beanbot 开发记录](docs/Beanbot开发记录.md)：里面记录了实时控制/舵机/TOF 的调用链、状态机、门控约束、踩过的坑和排障入口。

本机使用 **ESP-IDF 5.5.5** 编译通过（目标 `esp32s3`、16 MB Flash）。在改动核心逻辑或准备提交前，建议在 Linux/WSL 中运行相关主机测试：

```sh
python3 tests/sdk/run.py xiaotai_mod_stream --skip-dependency-tests --jobs 8
python3 tests/sdk/run.py xiaotai_app_companion --skip-dependency-tests --jobs 8
```

- `xiaotai_mod_stream` 的 `mod_stream_control_hooks` 覆盖实时命令路由、音视频+controls 文档拼接、会话结束回调。
- `xiaotai_app_companion` 的 `app_companion_stream_controls` 覆盖按住/续期/松开、550 ms 超时、重复/乱序序号、断线停车，以及 K4/K5 每步 5°、0°/70° 限位、K6 回中、方向键占用时拒绝、舵机忙拒绝。
- 板级悬崖判断、PCA9685 舵机/电机驱动没有主机测试替身，需要在实机安全环境验证。

## 已知限制与排障

- **仅验证本定制板型**：`waveshare/esp32-s3-cam` + `xiaotai-ws-s3-cam`。其它上游板型没有适配本项目的实时控制钩子；它们仍按上游代码工作，不代表本 README 的功能适用。
- **播放器按键显示依赖服务端和布局**：小钛服务端需要支持 `profiles.stream.controls`；如果设备曾保存主人自定义布局，服务端会用主人布局覆盖设备默认上报。恢复设备默认可解决「看不到新按钮/方向键不是按住」。
- **角度方向是软件约定**：0° 定义为左、70° 定义为右、35° 为中间；若实际舵机安装方向相反，交换 K4/K5 的映射或调整机械安装。范围 0～70° 是原舵机驱动的标定范围，并不等价于舵机规格书的 0～180°。
- **TOF 是单点测距**：悬崖判断依赖传感器朝前下方的安装角度和地面反射；超量程、无目标或测距失败在前进时都按悬崖处理并停车，这是有意的前进保护策略。后退/转向没有 TOF 保护；不要在无人看护或真实悬崖边运行。
- **电源先于软件排查**：如果舵机动作时出现重启、掉线或通话中断，先检查舵机供电、地线、电池压降和共地；可用独立大电流 5 V 电源给舵机供电，再把负极与主板共地。不能只凭日志或现象把它们归因于电机代码。
- **固件未经硬件全场景验收**：尤其是不同电池电压、舵机负载、地面摩擦和悬崖传感器安装高度下，动作和阈值需实机确认。

## 上游、致谢与许可

- 上游固件：[tangeai/xiaotai-esp32](https://github.com/tangeai/xiaotai-esp32)（本工程基线为 0.5.5 的本地副本）。原项目的 SDK 架构、组件和板级文档仍保留在仓库中；上游英文 README（不含本定制说明）见 [README.en.md](README.en.md)，完整文档索引见 [docs/README.md](docs/README.md)。
- 实时查看硬件控制协议参考：[tangeai/xiaotai-server](https://github.com/tangeai/xiaotai-server) 的 `thing-connect/device-h5-live.md`「硬件控制」章节；`profiles.stream.controls` 和 `0x00018004` / `0x00018005` 的设计来自该协议。
- 本项目沿用上游 **MIT License**，原始版权声明及第三方许可见 [LICENSE](LICENSE)、[THIRD_PARTY.md](THIRD_PARTY.md)。新增的机器人控制代码同样以 MIT 许可提供。
- Beanbot 渲染图、实物图、演示 GIF 和官方小程序截图由项目作者提供，仅用于展示本项目。
