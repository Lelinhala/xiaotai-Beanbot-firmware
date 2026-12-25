# Beanbot 开发记录

最后更新：2026-12-25

给后续接手 Beanbot 的开发者/AI：先看这份记录，再改实时遥控或机器人驱动，能少踩很多坑。它不是上游 XiaoTai 的正式文档；上游架构仍看 [docs/README.md](README.md)。

## 基线与定制范围

- 基线：`tangeai/xiaotai-esp32` 0.5.5 本地副本，ESP-IDF 5.5.5。
- 定制板型/产品：`boards/waveshare/esp32-s3-cam`、`products/xiaotai-ws-s3-cam`。
- 硬件：微雪 ESP32-S3-CAM + PCA9685（0x41）+ 双轮电机 + 舵机（CH15）+ VL6180X（0x29）。
- 原有机器人接口：MCP `robot_move` / `robot_head` / `robot_stop` / `robot_distance` 和串口 `AT+PCA`、`AT+TOF`。
- 之后加入：官方实时查看方向盘控车、K4/K5/K6 舵机按键、前进悬崖保护、README 和展示素材。
- `docs/功能/实时查看方向键控制.md` 是面向使用者的协议/行为说明；[机器人硬件与接线.md](机器人硬件与接线.md) 是接线和地址速查。

## 分层与调用链

```text
官方小程序/网页播放器
  │ TiRTC command 0x00018004（JSON）
  ▼
sdk/modules/xiaotai_mod_stream/src/stream.c
  │ on_command → 已注册的 control hooks
  ▼
apps/xiaotai_app_companion/src/with_stream.c
  │ 校验字段/序号/心跳；550 ms 应用超时；回执 0x00018005
  ▼ 弱符号（robot_hold.h）
boards/waveshare/esp32-s3-cam/robot.hpp
  │ worker task（ws_robot）持有 gate，操作 PCA9685 / VL6180X
  ▼
PCA9685 CH13/14（左轮）、CH12/11（右轮）、CH15（舵机）；VL6180X I²C 0x29
```

关键点：

1. `stream` 只提供通用 `xiaotai_stream_control_hooks_t`（profile / command / ended），不在 SDK 里写轮子、舵机或板型逻辑。
2. `with_stream.c` 在 `init` 里检查全部弱钩子（hold_start/refresh/stop、servo_get/set）存在后才注册 hooks；没有机器人板时上游 companion 行为不变。
3. 实时会话的 `finish()` 会同步调 `ended` 钩子，应用取消定时器并停轮。`on_command` 只把当前 generation 的命令转给应用。
4. 播放器协议接受：`dpad_up/down/left/right` 的 `hold_start`/`hold_ping`/`hold_stop`，`center` 的 `click`，以及 `k4/k5/k6` 的 `click`。`k1..k3,k7` 明确拒绝。

## `with_stream.c` 状态机

- `robot_controls` 静态状态：当前 generation、当前唯一活动方向、最近序号 `last_seq[12]`、截止时间、活动键的 field/value/req_id、应用定时器。
- `TTL = 550 ms`；播放器每 250 ms ping。有效 ping 只续截止时间，**成功续期不回执**；启动/停车/错误才回执。
- 序号按“连接 + 控制键”追踪；`seq <= last_seq` 丢弃。先更新序号再做动作，保证“迟到的 start 不能在 stop 后重启”；断线/换 generation 清零。
- 同一时刻只允许一个方向；不同方向 start 返回忙，不切换、不叠加。
- 超时/板级续期失败时取消定时器、清状态、调用板级 stop，并回执 `ok=false active=false`。
- 档案例：`default_collapsed=false`；中心为「停车」；K4/K5/K6 为 `servo/left|right|center` 的 click；K1~K3、K7 隐藏。修改映射要同步这份 profile JSON，否则官方播放器发的字段和固件对不上。
- 舵机逻辑：`ROBOT_SERVO_STEP=5`，`ROBOT_SERVO_MIN=0`、`ROBOT_SERVO_MAX=70`、`ROBOT_SERVO_CENTER=35`。角度由板级 `ws_robot_servo_get/set` 维护；K4 减、K5 加、K6 回中。按住方向键时 app 直接拒绝舵机键。连续点击交给板级排队，最终停最新目标。

## `robot.hpp` 门控与两个运动路径

`gate` 位：bit0=有操作持有门控，bit1=stop 保留/禁止新操作，bit2=取消 AI 作业，bit3=AT Lease。`Interrupted()` 检查 bit1/2。任何 I²C 动作都要在 worker 或 AT Lease 下持有 gate。

### 原 MCP：`ws_robot_submit()` → `Execute()` → `Travel()` / `Head` / `Distance`

- `robot_move`: `Travel()` 定时 100~3000 ms，且**保留上游 VL6180X 25~190 mm 联锁**（启动前与全程读，异常/超范围会被 blocked/停车）。这是 MCP 路径，不要和实时路径混。
- `robot_head`: 调 `drive.Servo(angle)`，保持约 500 ms 后关输出；成功会同步 `servoAngle`。
- `robot_stop`: 通过 stop worker 关闭输出。

### 实时：`ws_robot_hold_start/refresh/stop()` → `Hold()`

- 方向参数 0 前、1 后、2 左、3 右（映射见硬件文档）；`durationMs` 实际存 550 ms TTL。
- `Hold()` 在方向键操作中**只对前进（argument==0）读 VL6180X**。每次读 `tof.Sample()`：
  - `err == XIAOTAI_OK && mm > 190` → 悬崖；
  - `err != XIAOTAI_OK`（超量程、无目标、悬空时常见 `valid=0`，以及读失败）→ 也按悬崖处理；
  - 有效 `mm <= 190` → 继续。
  - 后退、左/右完全不读 TOF，不设最小距离门槛；不要给它们加回 `Allowed()`。
- **血的教训**：VL6180X 悬空时通常不是返回一个有效的大数字，而是 `valid=0`（RangeStatus 非 0）。只判断 `mm>190` 会导致“拿起来照样前进”。修复在 `kCliffStopMm` 附近；后续重构 `Hold()` 必须保留对错误码的悬崖判断。
- 应用层 550 ms 定时器与板级 `liveDeadlineUs` 是两道独立看门狗：应用卡住时 worker 也会停；板级 `LiveStopping()` 同时检查 `liveCancel`、`Interrupted()`、截止时间。
- `ws_robot_hold_stop()` 只置 `liveCancel=true`、deadline=0；worker 在 `Wait`/循环里尽快看到后 `drive.Stop()` 并清 `liveActive`。不要在 owner 回调里直接操作 PCA9685。

### 舵机目标队列（实时 K 键快速连点）

- 状态：`servoAngle`（最近目标/当前基准）、`servoNextAngle`、`servoLive`、`servoQueued`、`servoQueueLock`（很短的自旋锁）。
- `ws_robot_servo_set(angle)`：
  1. 如果 `gate==1` 且 `servoLive`（当前正在实时舵机动作），在锁内把目标写给 `servoNextAngle`、置 `servoQueued`、更新 `servoAngle`，返回 true；
  2. 否则 CAS 拿 gate，初始化 `Op::Head`、参数 angle，置 `servoLive=true`，通知 worker。
- `Execute()` 的 Head 分支循环：`drive.Servo(argument)` → 成功后看 `servoQueued` 是否又有新目标；有就把 `argument` 换成最新目标继续，没有就清 `servoLive` 退出。MCP 的 `robot_head`/AT 不会进入 `servoLive` 的排队状态。
- 不要改回“只检查 `live_servo` 后把 `servoAngle=argument` 覆盖”的写法：实时快速连点时，worker 的中间到达角度不能盖掉 setter 已接受的最新目标，否则会丢步。
- `pca_console.hpp` 的 `AT+PCA SERVO` 成功后会直接更新 `servoAngle`（仅在 ESP_PLATFORM 分支）。如果新增其它直接调用 `drive.Servo` 的路径，也要同步这个基准。
- 舵机与方向键不是并发控制的：方向键按住时 app 拒绝 K 键；舵机一次动作 500 ms 内 gate 被占，方向键 start 会失败（返回无法启动），这是当前有意的简单互斥。

## 构建、烧录与测试

```sh
# 在仓库根目录、已进入 ESP-IDF 5.5.5 环境
python scripts/build.py waveshare/esp32-s3-cam --idf 5.5

# 主机测试（Linux/WSL）
python3 tests/sdk/run.py xiaotai_mod_stream --skip-dependency-tests --jobs 8
python3 tests/sdk/run.py xiaotai_app_companion --skip-dependency-tests --jobs 8
```

- 主机测试 `mod_stream_control_hooks`、`app_companion_stream_controls` 用替身覆盖协议/状态机（含 K4/K5 步进、限位、回中、超时、乱序）；它们**不覆盖**板级 `Hold()`、TOF 真实读数、PCA9685 I²C/舵机时序。
- 实机烧录：工作区任务会先构建再备份整片 Flash 并写入；只更新应用可在确认 bootloader/分区表没变后：
  `python -m esptool --chip esp32s3 -p COMx -b 460800 write_flash --flash_mode dio --flash_size 16MB --flash_freq 80m 0x10000 build/xiaotai-ws-s3-cam/sdk-firmware-idf5.5/xiaotai_ws_s3_cam.bin`
- 应用分区更新不动 NVS，所以 Wi-Fi/绑定通常保留；整片备份脚本在 `examples/.../XiaoTai-WS-S3-CAM/backup_flash.py`。
- 最后一次带悬崖错误码修复的构建 ELF 前 8 位：`9351afd6`（2026-12-25）。以后重新编译哈希会变，**以 `AT+VERSION` / `AT+BUILD` 实际显示为准**。

## 排障速查

- 小程序一直「正在连接设备」：先看 `AT+STATUS` 的 `STREAM` / `STREAM-VIDEO` / `VIDEO-UP` / `peer_video`。只有 `link_open` 不够，要视频上行 running 且 `peer_video=1` 才算媒体已通。`playout.no_stream` 表示会话起来了但播放端没订阅到流。刚刷完机/重启时点开也会看到正在连接，等设备上线后重进即可；手机 VPN 也可能干扰。
- 实时会话突然结束：查 `AT+LOG 0` 的 `stream ended` reason、`call/wechat` 事件和 `uptime_ms`。`link_end=-40008` 是查看端关闭；若被微信来电抢占会看到 `stream revoked` + `wechat incoming`，属正常优先级行为。
- `AT+TOF` 返回 `ERROR: BUSY`：说明 `gate` 正被机器人操作占用（按住方向键、舵机动作 500 ms 或 MCP 工具进行中）；松手/等完再读。
- 舵机动作时偶发通话结束/掉线（用户曾反馈）：先查供电（舵机独立 5V、共地、电池压降、储能电容）和串口 brownout/重启标记，再查软件；当时 `AT+STATUS` 显示 uptime 连续、没有重启证据，不要直接归因给固件。相关背景见 README「已知限制与排障」。
- 当前仓库自带的 `check_structure.py` / `check_sdk_layers.py` 有先前定制留下的历史告警；不要为了这次功能顺手重构整个上游。`tests/verify_build.py` 对这套本地工程报过「Missing SDK-native app_main or generated product source」，不代表构建失败；以实际 `scripts/build.py` 成功和 `build-record.json`/ELF 为准。

## 修改约定（给下一位）

1. 先明确改哪条运动路径：实时遥控别误改 MCP 的 25~190 mm；MCP 也别跟着去掉联锁。
2. 加任何机器人操作都走 `gate` + `ws_robot` worker；不要从定时器/事件回调里直接调 `drive.*`。
3. 改舵机范围/步长只改 `with_stream.c` 的 `ROBOT_SERVO_*` 与 `pca9685.hpp` 的限幅，并保 `pca_console` 的 0~70 检查一致；默认 K4 减、K5 加、K6 35°。
4. 改 `profiles.stream.controls` 的按键/值/模式时，必须同时改 `with_stream.c` 的命令校验、`docs/功能/实时查看方向键控制.md` 和主机测试 `stream_test.c` 的 profile 断言；官方播放器只发它拿到的配置。
5. 改实时协议先跑上面的两个 host 测试，再编译；涉及 `Hold()`/舵机/TOF/电源的改动必须实机验证（车轮悬空、安全场地），主机测试证明不了硬件时序。
6. 上传前检查 `.gitignore`，不要提交 `build/`、`sdkconfig`、`.vscode/`、`.codex-backups/`、固件 `.bin`、备份文件或个人设备标识。
