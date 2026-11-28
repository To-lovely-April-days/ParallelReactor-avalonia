# 模块报告 · cmd / api（命令层、远程控制开关、全部 HTTP + WebSocket 端点、reactord 组装）

> **2026-11-29 更新（helm-remote-control）**：控制租约整套删除，改成 TC-2 那套——TCP 不鉴权（没有令牌 / 角色 / 网段白名单），传输照旧 TLS；
> 写命令只看触屏「允许远程控制」开关（缺省关，关着一律 `403 REMOTE_CONTROL_OFF`，含停止类）；`/control/**` → `410 GONE`；
> 快照 / hello 新对象 `remote`；客户端名走 `X-Client-Name`（百分号编码）。协议以 `doc/接口契约-新增.md` §3.20 为准，本文 §1–§5、§7–§9 已按新模型改写，
> 其余是 2026-11-26 的原始记录。全量用例 2026-11-29：**526 个，0 失败**（546 → 526：删掉令牌 / 角色 / 租约 / 白名单用例 32 个，新增远程控制相关用例 12 个，另有十几个用例按新模型改写）。

2026-11-26 · 命名空间 `reactor::cmd`、`reactor::api` · 目录 `src/cmd/`、`src/api/`、`tests/cmd/`、`tests/api/`，另改了 `apps/reactord/main.cpp`、
`src/store/program_library.*`（内置模板 upsert）、`src/store/settings.*`（界面偏好 6 项）、`src/ctl/ctl_builtin_templates.*`（种模板改用 upsert）。

`make -C tools/build -j8 test`：全量 **514 个用例，0 失败**（`cmd_` 23 个、`api_` 9 个是本阶段新增；`api_` 连跑 5 次稳定），编译无警告。
`src/cmd/*.cpp`、`src/api/*.cpp` 另用 `-Wall -Wextra -Wpedantic -Wshadow` 单独查过，无警告（macOS clang）。GCC 9.4 / aarch64 没实测。

---

## 1. 文件

| 文件 | 内容 | C# 出处 |
|---|---|---|
| `cmd/cmd_source.hpp` | `Source`（本地 / 远程；远程 = 对端地址 + X-Client-Name，`label()`「远程（HTLab Helm · 实验室电脑 @ 192.168.1.20）」）、`started_by_of`、`CommandPolicy::strict` | `CommandSource.cs`、`CommandPolicy.cs` |
| `cmd/cmd_remote.*` | `RemoteControl`：「允许远程控制」开关的原子镜像 + 「PC 控制中」标记（60 s）；`ActionClass` / `Exposure` 枚举（2026-11-29 取代 `cmd_arbiter.*` / `cmd_lease.*`） | — |
| `cmd/cmd_util.*` | 128 位随机 hex、GUID、客户端名清洗 | `ClientNames.cs` |
| `cmd/cmd_commands.hpp`、`cmd_commands.cpp`、`cmd_commands_ch.cpp` | `Commands`：每个命令的准入（`admit`）→ 守卫 → 执行，结果 `ctl::OpResult`（码 + 中文） | `OperatorCommands.*.cs`、`MainViewModel.ComputePreRun`、`RunSelection.cs` |
| `api/api_service.*` | `ApiService`：组装、写命令公共管线（含远程控制开关）、`remote` 对象、WS 中枢线程、各 DTO | `Endpoints.Write.cs CommandAsync`、`CommandResults.cs`、`WsHub.cs`、`HmiApiSources.cs` |
| `api/api_util.*` | 正文解析（注释 + 尾逗号）、参数绑定（文案照抄）、写命令信封、C# 顺序的错误体 | `Endpoints.Write.cs` 参数部分、`ApiErrors.cs` |
| `api/api_routes.hpp` | 路由分文件登记的内部头、`on_control<T>()`（在控制线程上算并等结果） | — |
| `api/api_routes_read.cpp` | 只读端点、文件下载、遥测流、泄漏测试、会话 GET | `Endpoints.cs`、`Endpoints.Sessions.cs` |
| `api/api_routes_write.cpp` | 现有写端点 | `Endpoints.Write.cs`、`Endpoints.Sessions.cs`、`HmiRemoteCommands.cs` |
| `api/api_routes_control.cpp` | 已退役的 `/control`、`/control/**`：任何方法 410 `GONE`（说明指向开关） | — |
| `api/api_routes_local.cpp` | 契约 §3.1–3.7、§3.12：PATCH 设置、档位、到位范围 / 防超调、手动阀控、全部确认、语言、程序库、容积标定、重启服务 | 新增 |
| `api/api_extras.cpp` | 契约 §2.1–2.3 快照 / progress / 报警扩展、修订号、§3.8 `/runs`、§3.9 `/trend`、§3.11 采样、§3.13 通讯测试、§3.16 `/storage`、§3.17 `/users` | 新增 |
| `api/api_runs.*` | `RunsBook`：运行记录（程序运行 + 泄漏测试），`<data>/runs/<id>.json` | 新增 |
| `api/api_routes_system.cpp` | 契约 §3.14 网络（nmcli）、§3.15 U 盘 / 导出 | 新增 |
| `api/api_system.*` | `run_process`（fork + execve，不经 shell，超时 SIGKILL）、NTP 探测、nmcli 输出解析、U 盘挂载点 | `HmiApiSources.ProbeClockSynced` |
| `tests/cmd/test_cmd_remote.cpp` | 开关缺省关 / 切换清标记、标记 60 s 过期与最新者、并发、来源标签、客户端名清洗、随机 id | 新写（取代 `test_cmd_lease.cpp`） |
| `tests/cmd/test_cmd_guards.cpp` | 命令守卫 / 错误码 / 文案（不起线程的核心上直接调） | 新写 |
| `tests/api/api_test_util.hpp`、`test_api_server.cpp` | 进程内起完整后台 + 真 socket 的集成测试 | 参考 `ApiHostIntegrationTests`、`ApiWriteIntegrationTests` |

---

## 2. 端点表

入口：两边 = TCP + Unix；本地 = 只在 Unix（TCP 上 404「没有这个端点」）。类：C 控制 / S 停止 / R 记录（只用于审计和本地守卫）。
**TCP 上的写命令不分类别，一律要触屏「允许远程控制」开着，关着 403 `REMOTE_CONTROL_OFF`**；GET 不要任何凭据。幂等：必 = 缺键 428。
执行：「控制线程」= 投递 `ControlCore::post`；「接口线程」= 线程安全的纯逻辑直接在工作线程上做。

### 2.1 现有 GET（不要凭据）

| 路径 | 入口 | 数据来源 |
|---|---|---|
| `/health` | 两边（不限流） | — |
| `/device` | 两边 | hardware.json + 快照（另加 `io` 接线，契约 §3.13） |
| `/snapshot` | 两边 | `ctl::to_json` + 契约 §2.1 扩展 |
| `/preflight` | 两边（2/s） | 控制线程 `Commands::preflight` |
| `/device/comm` | 两边 | 快照 + `ApiStats` + EventStore（另加 `pollSec / offlineAfter / modules`） |
| `/channels`、`/channels/{id}`、`/channels/{id}/program/run` | 两边 | 快照（`/channels/{id}` 带曲线） |
| `/pid` | 两边 | 快照设置副本 + 自整定快照（另加 `controller`、`tune*`） |
| `/events?afterSeq&limit` | 两边 | `EventStore::query`（`{seqEpoch, eventSeqHead, afterSeq, count, more, items}`） |
| `/alarms?state=` | 两边 | 控制线程报警表（2 s 内不回就用快照副本），每项加契约 §2.3 字段 |
| `/settings` | 两边 | 快照设置副本（另加 `ui / program / storage / language / values / bandBounds`） |
| `/program-schema` | 两边 | `program_schema::build`，按设置 revision 缓存 |
| `/files?type=`、`/files/{type}/{name}` | 两边（下载并发 2） | `history_files` / `safe_path` + `net::file_response`（Range、弱 ETag、304） |
| `/telemetry?from&to` | 两边（下载） | `write_range` → chunked 流 |
| `/leak-tests`、`/leak-tests/{runId}`、`…/data.csv`、`…/summary.csv` | 两边 | `leak/` 文件（列表另加 `channels / pass / note`） |
| `/sessions`、`/sessions/current`、`/sessions/{id}` | 两边 | `SessionBook` + manifest 文件 |
| `/control`、`/control/**` | 两边 | 已退役：410 `GONE` |

### 2.2 现有写端点

| 方法 路径 | 类 | 幂等 | （原角色，已取消） | 命令（控制线程，除注明） |
|---|---|---|---|---|
| POST `/estop` | S | | estop 位 | `estop` → `request_stop_all(stopStir=true)`，202，不锁存 |
| POST `/stop-all` `{stopStir?}` | S | | operator 或 estop | `stop_all` → `request_stop_all` |
| POST `/run` | C | 必 | operator | `run(false)` |
| POST `/channels/{id}/enable` | C | | | `enable_channel` |
| POST `/channels/{id}/start` `{tempC?}` | C | | | `start_channel`（启用 + 加热） |
| POST `/channels/{id}/stop`、`/disable` | S | | | `stop_channel` → `ControlCore::stop_channel` |
| POST `/channels/copy-config` `{from, to?}` | C | 必 | | `copy_channel_config`（另带到位范围 / 防超调 / 升温方式） |
| PUT `/channels/{id}/volume` `{ml}` | C | | | `set_volume` |
| POST `/channels/{id}/gas-counter/reset` | C | | | `reset_gas_counter` |
| POST `/channels/{id}/heat/start` `{tempC?}` | C | | | `start_heat` |
| POST `/channels/{id}/heat/stop` | S | | | `stop_heat`（被程序占用 = 中止程序） |
| PUT `/channels/{id}/temperature/setpoint` `{tempC}` | C | | | `set_setpoint` → `retarget` |
| PUT `/channels/{id}/temperature/mode` `{spMode}` | C | | | `set_sp_mode` |
| PUT `/channels/{id}/profile` `{segments[]}` | C | | | `replace_profile` → `set_profile` |
| POST `…/profile/start` / `…/profile/stop` | C / S | | | `start_profile` / `stop_profile` |
| PUT `/channels/{id}/pid/{band}` `{p,i,d}` | C | | **admin** | `set_pid` |
| POST / DELETE `/channels/{id}/autotune` | C / S | | | `Autotune::start / cancel` |
| PUT `/stir` `{on?, rpm?}` | 只有 `{on:false}` 是 S | | | `set_stir`（rpm 先于 on） |
| PUT `/channels/{id}/valve`、`/gas/inlets/{inert\|A\|B}`、`/gas/vent` `{open}` | 开 C / 关 S | | | `set_reactor_valve / set_gas_inlet / set_vent` → `write_valves` |
| POST `/leak-tests` / DELETE `/leak-tests/current` | C / S | 必 / | | `LeakTest::start / abort(strict)` |
| PUT `/channels/{id}/program` `{steps, name?, sourceId?}` | C | | | `ProgramEngine::replace_program` |
| POST / DELETE `/channels/{id}/program/run` `{sessionId?}` | C / S | 必 / | | `run(startedBy)` / `abort` |
| POST `/channels/{id}/program/copy` `{to}` | C | 必 | | `copy_program(strict)` |
| POST `/alarms/{id}/ack` | R | | | `ack_alarm` |
| POST `/sessions` / DELETE `/sessions/current` / POST `…/markers` | R | 必 / / 必 | | `begin_session / end_session / add_marker` |
| ~~POST `/control/request`、`/control/heartbeat`、`/control/release`~~ | | | | 2026-11-29 删除 → 410 `GONE` |

### 2.3 新增端点（`doc/接口契约-新增.md` + 设计文档 §5.4）

| 方法 路径 | 入口 | 类 | 幂等 | 说明 |
|---|---|---|---|---|
| ~~POST `/control/requests/{id}/grant`、`/deny`、`/control/take-back`~~ | | | | 2026-11-29 删除 → 410 `GONE` |
| PATCH `/settings` `{revision, values{点路径: 值}}` | 本地 | R | | 全有或全无；`result {revision, changed[]}`；含 `remote.allowRemoteControl`（只有这里能改开关） |
| PUT `/pid/bands` `{lowMidC, midHighC, revision?}` | 本地 | C | | 整定中 409 `AUTOTUNE_ACTIVE` |
| PUT `/channels/{id}/temperature/band` `{bandC}`、`…/anti-overshoot` `{on}` | 两边 | C | | 存 `<data>/channel-prefs.json` |
| GET `/channels/{id}/program` | 两边 | — | | 运行中 = 下发副本，否则草稿 |
| PUT `/gas/manual` `{on}` | 本地 | 开 C / 关 S | | 关时顺手全关阀 |
| POST `/alarms/ack-all` | 两边 | R | | `result {acked}` |
| PUT `/system/language` `{code}` | 本地 | R | | 线上短码，存储 `zh-CN` |
| POST `/system/restart` | 本地 | S | | 主循环退出（systemd 重新拉起） |
| GET / POST / PUT / DELETE `/library/programs[/{id}]`、`/library/templates[/{id}]` | 两边 | R | POST 必 | `modified / by` 服务端填；冲突 / 重名 / 只读 / 满 |
| POST `/library/import` `{source:"usb"}` | 本地 | R | 必 | U 盘根目录 `library.json` / `templates.json` |
| GET `/runs?limit`、`/runs/{id}`，PUT `/runs/{id}/note` | 两边 | R | | 见 §6 |
| GET `/trend?from&to&stepMs` | 两边 | — | | 24 h 内存环 + 每日 CSV |
| GET `/leak-tests/current/samples` | 两边 | — | | 测量阶段每 10 s 一点 |
| POST `/calib` `{channel, waterMl?}` / POST `/calib/continue` / DELETE `/calib/current` / GET `/calib` | 本地 | C / C / S / — | POST 必 | `CALIB_RUNNING`、`CALIB_NOT_WAITING` |
| POST `/device/comm/{module}/test`、`…/reconnect` | 本地 | R / C | | test = 真读一笔并计时 |
| GET `/network`；PUT `/network/wifi`；POST `…/wifi/scan`、`…/wifi/connect`、`…/wifi/disconnect`；DELETE `…/wifi/saved/{ssid}`；PUT `/network/ip` | 本地 | R | | nmcli，scan / connect 202 |
| GET `/usb`；POST `/export` | 本地 | R | export 必 | 202，结果走 `export.done / failed` 事件 |
| GET `/storage`、`/users` | 本地 | — | | |

新错误码都按「未列出 → 409」：`REVISION_CONFLICT`、`NAME_CONFLICT`、`READ_ONLY`、`LIBRARY_FULL`、`USB_NOT_PRESENT`、`EXPORT_BUSY`、`CALIB_RUNNING`、`CALIB_NOT_WAITING`、`NETWORK_BUSY`；
另有 `REMOTE_CONTROL_OFF` → 403、`GONE` → 410（2026-11-29）。

---

## 3. 写命令公共管线（`ApiService::command`，顺序照 C# CommandAsync）

0. 来源：本地 = 触屏；远程 = 对端 IP + `X-Client-Name`（百分号解码 + `sanitize_client_name`，≤ 64 字符；没有头再看查询参数 `client`）。
1. 远程控制开关（2026-11-29，取代角色 + 租约）：TCP 且开关关 → 403 `REMOTE_CONTROL_OFF`，不分类别（含 `/estop`、停止类）。同一地址的这类拒绝每分钟只审计一条（其余 `opEventSeq` 0）。本地直接过。
2. 正文：空 = 无正文；`//`、`/* */` 注释和尾逗号照收；不是对象 / 解析不了 → 400（文案照抄）。
3. 幂等：键 ≤128；按「来源 + 键」隔离（触屏 = local，电脑 = ip:地址）；`acquire` 处理重放（`Idempotent-Replay: true`，原样回放）/ 不同正文 409 / 进行中等 5 s；必填缺键 428。
4. 命令层 `admit` 兜底再判一次：远程 + LocalOnly / Reset → `NOT_EXPOSED`；远程 + 开关关 → `REMOTE_CONTROL_OFF`；本地永远放行（不再有 `MODE_REMOTE`）。
5. 参数绑定（400 / 404 `CHANNEL_NOT_FOUND`，可带 `detail.key`）。
6. 执行：投递控制线程；5 s 没开始 → 撤销，503 `UI_THREAD_TIMEOUT`；开始了 5 s 没跑完同步头 → 504 `OUTCOME_UNKNOWN`；同步头完成后等硬件尾部 2 s，没回来 → 202 + `HW_UNCONFIRMED`，
   最终结果再记 `op.<action>.result`、推第二条 `opEvent`（同 opId）、那时才回填幂等表。
7. 审计 `op.<action>`（其 seq = `opEventSeq`；本机命令标题「触屏命令」、source = local；远程 client = 名字或地址，message 带「名字（ip 地址）」）→ 信封 → WS `opEvent` → 幂等完成。前段被拒同样审计，且撤销自己新建的幂等条目。
8. 远程写命令的 HTTP 状态是 2xx（含 202 accepted / `HW_UNCONFIRMED`）→ `RemoteControl::note_accepted_write(名字, 地址, now)`，即快照的「PC 控制中」。被拒的不记。
- 信封字段顺序同 C#：`{ok, opId, status, result, warnings, opEventSeq}` / `{ok:false, opId, error{code, message, detail}, opEventSeq}`；GET 的错误体 `{ok:false, error{code, message, detail}}`（`detail` 为 null 时也写出）。
- WiFi 连接的正文含密码：`redact_body`，审计里只写「（正文含密码，不记录）」，结果事件只写 SSID。

---

## 4. WebSocket `/api/v1/ws`

| type | 方向 | 内容 |
|---|---|---|
| `hello` | S→C 首条 | apiVersion、serverTime、clockSynced、bootId、simulated、seqEpoch、eventSeqHead、telemetrySeqHead、control（= mode）、**remote**、eventRingSize |
| `telemetry` | S→C 每周期 | 快照 + 契约 §2.1 扩展 + `remote`（`mode` 按现在重算）；连上时立即补发当前帧 |
| `progress` | S→C 每周期 | 契约 §2.2 整份；只发给订阅了 `progress` 的连接 |
| `event` / `alarm` | S→C | EventRecord；AlarmDto + 契约 §2.3 字段 |
| ~~`control`~~ | | 2026-11-29 删除（没有租约了） |
| `opEvent` | S→C | 每条写命令结局（含本机命令，source = local） |
| `notice` | S→C 只发本机连接 | 控制核心的提示（C# Toast） |
| `gap` / `subscribed` / `resynced` / `pong` / `error` | S→C | 同 C# |
| `subscribe {topics, resumeAfterEventSeq?, seqEpoch?}`、`unsubscribe`、`resync {afterSeq}`、`ping`、`hb`（忽略） | C→S | 同 C#；topics 多一个 `progress` |

客户端名：升级请求的 `X-Client-Name` 头或查询参数 `?client=`（都是百分号编码的 UTF-8），记在连接上，进 `remote.clients`。

扇出：快照 / 事件 / 报警 / 控制消息都只做入队，由一个中枢线程每条序列化一次再 `ws_broadcast`（遥测、progress 走 50 帧丢旧队列，其余走 2000 条事件队列，满了 1008）。
事件存储的订阅回调在存储锁内，所以不直接碰服务器，避免和 I/O 线程的审计钩子互锁。

---

## 5. 远程控制（2026-11-29，取代租约 / 控制权）

- 开关：`AppSettings::allow_remote_control`（settings.json `AllowRemoteControl`，缺省 false，读到非布尔按 false）。`ApiService` 构造时把它装进
  `RemoteControl` 的原子镜像；之后只有 `Commands::patch_settings` 发现它变了才更新镜像（同时记 `control.remoteAllowed` 事件、关掉时清标记）。
  `PATCH /settings` 是本地专用路由，所以 TCP 上没有任何路径能改它。
- 判定：`ApiService::command` 第 1 步（I/O 工作线程读原子量），`Commands::admit` 兜底（控制线程）。被拒的写命令什么都不改。
- 「PC 控制中」：`RemoteControl::note_accepted_write` 只在 2xx 时调；`controller(now)` 60 s 窗口；`remote_json()` 每次序列化时按现在算（快照 `mode` 也按它重算），
  `clients` = 服务器上已就绪（`WsSession::ready()`）且不是本地的 WS 连接。
- 删掉的：`ControlArbiter`（模式 / 持有者 / 判定表）、`ControlLease`（申请 / 允许 / 拒绝 / 超时 / 冷却 / 心跳 / 宽限 / 收回）、1 s 计时线程（`stop_ticker`）、
  `onRemoteLost`（keep / stopHeat / estop：只在心跳丢失、租约作废时才触发，没有租约就没有意义）、`control.*` 迁移事件和 WS `control` 消息。
  `/control/**` 统一 410 `GONE`。PC 断网时设备照常运行，什么都不停。

---

## 6. 契约里需要额外说明的实现

- **revs**：`settings` = 设置 revision；`programs / library / runs / network / usb` 在对应命令或程序结束时 +1；`leak / calib / pid` 按快照内容签名变化 +1（泄漏每个测量点也 +1）；
  `files / usb` 每 5 s 列一次目录比较；`users / device` 恒 0。
- **progress**：`steps / plan` 来自下发时冻结的步骤（运行中）或最近一次 PUT 的草稿（`draft.editedNotSent`）；计划时长用 `step_duration`，计划温度 / 压力按 heat / press / vent 拐点；
  `stepFraction` 按计划起止估；`waitedSec` 只在排队时给 0（引擎不报等待时长）；自整定没有回读周期数：`cycle / cycles` = 0，进度按 30 min 估。
- **报警扩展**：`tier` = 控制核心的 uiLevel；`quantity` 按条件键（`op:/opv:/oph:/pd:` 压力、`ot:/ht:` 温度）；`value / setpoint / limit / range*` 取当前快照；`did / next` 按键类型的固定中文句子。
- **/runs**：中枢线程每帧看 `program_runs[]`，同时开始（≤10 s）的几路合成一次；结束时取吸气量 / 温度算 avg / RSD / 温差；超压 / 超温（按结束原因）填 `abort`；步骤用时来自 `on_step`。
  泄漏测试的运行直接读 `leak/*-summary.json`。重启前没结束的运行开机时标为「服务重启 · 中断」。
- **/trend**：内存环存最近 24 h（每周期一点，约 7 MB）；更早的读每日遥测 CSV 的 `RVn_PV(℃) / 压力(psi) / 吸气量(mmol)` 列。
- **设置**：点路径键 ↔ `SettingKey` 的表在 `api_routes_local.cpp`；`ui.*`、`storage.retentionDays` 进了 store 的 `AppSettings`（settings.json 新键 `UiPressureUnit` 等，类型不对按默认，不让整个文件读不了）；
  数据保留每 6 h 清一次过期的 `telemetry-* / events-*` 每日 CSV。
- **语言**：线上短码（zh / en / ja / ko / de / fr / es / ru），存储里 zh 存 `zh-CN`；读出时 `zh-CN → zh`、`en-US → en`。
- **程序库**：`modified`（本地时间 `yyyy-MM-ddTHH:mm:ss`）/ `by`（本机「触屏」，远程 = X-Client-Name，没报用对端地址）一律服务端填；store 的「已有同名模板」→ `NAME_CONFLICT`，「内置模板不能改 / 删」→ `READ_ONLY`；
  程序上限 50 个（`LIBRARY_FULL`）；`usedBy` 按各路 PUT 时给的 `sourceId` 算；每次改动记 `library.*` 事件。
- **store 修补**：`ProgramLibrary::upsert_builtin(kind, body, &status)`（只给服务用：不存在 → 新建；内容去掉 modified / by 后不同 → 覆盖、revision + 1；同 id 的用户条目不覆盖），
  `ctl::builtin_templates::seed` 改用它，`SeedResult` 加 `updated`。原有用例不变全绿。

---

## 7. 和 C# 不一样的地方

1. **没有急停**：`/estop` = 全部停止（含搅拌），202，不锁存、不收回控制权，`ESTOP_ACTIVE` 不再产生；预运行检查去掉「急停」一项；文案里「请按「急停」」改为「请到设备现场确认」。
2. **触屏也走 HTTP 管线**：本机命令同样审计（标题「触屏命令」）、推 opEvent、可带幂等键；C# 的触屏命令不经接口。
3. **手动开关阀经整帧入口**：先按当前阀态拼整帧再 `write_valves`（0.5 s 死区）；不安全的组合（气源 + 排空、两路气源）直接拒绝 `CHANNEL_STATE_INVALID`（C# 手动阀不查 ValveFrame.IsSafe）。
4. **改 PID 不立即写仪表**：存档 + 记来历，如果正是仪表当前生效档就把「生效档」标为未知，下一次写 SP 时按档重写（控制层没有单独写 PID 的入口）；`live` 字段照旧。
5. **UI_THREAD_TIMEOUT / OUTCOME_UNKNOWN** 改指控制线程（5 s 未开始 / 未执行完），正常运行不会出现。
6. **错误体字段顺序**：GET 的错误由 api 层自己写成 C# 的 `{ok, error{code, message, detail:null}}`；网关（401 / 403 IP / 429）仍是 net 模块的 `{error, ok}`（JSON 键序不同，内容相同）。
7. `/settings` 的 `notes.unused` 去掉了 `heatTimeoutMin / pressDeviationPsi`（新后端已实现这两项警告）。
8. `/alarms` 优先读控制线程上的实时报警表（C# 读界面列表），控制线程 2 s 不回才用快照副本。
9. （已删）`POST /control/request` 从本机发 → 400；2026-11-29 起 `/control/**` 一律 410。
10. `GET /channels/{id}/program`、`PATCH /settings` 在 C# 设计稿里有、实现里没有，按契约当新增做。

---

## 8. 测试

| 组 | 用例 | 内容 |
|---|---|---|
| `cmd_remote` | 4 | 开关缺省关、切换返回值、关掉清标记；标记 60 s 过期、最新者覆盖、清除；4 线程并发；来源标签 |
| `cmd_util` | 2 | 客户端名清洗（控制 / 零宽 / 双向符、截断 64、BMP 外、中文名）；随机 id / GUID 格式 |
| `cmd_guards` | 10 | 开关关：远程控制 / 停止 / 全部停止 / estop / 记录类全 `REMOTE_CONTROL_OFF`、触屏照常；开：任何来源直接能写、触屏不被独占；NOT_EXPOSED；开关只能本地改、改后镜像同步 + 清标记；严格守卫只对远程；程序占用 + 停加热中止程序；全部停止 / 停用结果；预运行检查与开始运行；复制配置严格跳过；会话归属 / 标记；PATCH revision / 越界、档位、语言、全部确认；手动阀（远程直开、本机要先开手动阀控、不安全组合） |
| `api_server` | 14 | 不带任何头能读（12 个 GET + WS hello）、Authorization / access_token 被忽略、本机专用 404；开关关：19 个写端点（含 stop-all / estop / stop / disable / heat/stop / 中止 / 暂停 / 继续 / 关阀 / 停搅拌 / 确认 / 程序库）全 403 `REMOTE_CONTROL_OFF`、拒绝不点亮标记、TCP 改不了开关、`/control/**` 410、拒绝审计限频；开关开：不带头能写、标记（无名用地址 / 中文百分号名 / ASCII 原文 / 控制字符去掉 / 截 64）、被拒的写不改标记、触屏同时可写、审计带名字和地址、幂等、60 s 熄灭、关开关立即清、事件、WS telemetry 带 remote、`remote.clients`（`?client=` 中文名、secure）；幂等重放 / 不同正文 / 跨来源、400 / 404 / 422 / 428、注释与尾逗号、信封字段顺序；程序 PUT + 下发 + WS telemetry / progress / opEvent + 跑完 + /runs + 备注 + /trend；5100 条事件后 WS gap / resync / epoch_changed / ping / error、/events 分页；文件下载 Range 206 / 路径穿越 404 / 列表 / 遥测流；**兼容性**：/snapshot 顶层顺序、ChannelSnap 26 个字段、SettingsDto、ProgramSchemaDto（步骤 / 字段键）、Device / Comm / Pid / Control / Sessions / Preflight 字段；契约：PATCH 设置（点路径、冲突、未知键 detail.key、越界 detail.key）、语言、档位、到位范围 / 防超调进快照、手动阀控、全部确认、程序库全流程（428 / revision / 409 currentRevision / 删 / 内置 READ_ONLY / NAME_CONFLICT）、导入导出没插 U 盘、PDF 422、没有 nmcli、users / storage / samples 404 / calib continue / 通讯测试；会话归属与 /estop 兼容 |

集成测试的后台：模拟硬件 + 真控制线程（周期 200 ms）+ 真 `net::Server`（127.0.0.1:0 + 临时 Unix socket，TCP 缺省 TLS）；接口层墙钟可拨快（测 60 s 过期）。

---

## 9. 冒烟运行

2026-11-29（helm-remote-control）：`reactord --sim --config cfg --data data --api-config cfg/api.json --socket /tmp/….sock`，api.json 开 TCP 127.0.0.1:18443、`tls: true`，
故意留着旧字段 `tokens: []`、`allowedCidrs: []`：
- 事件「接口配置已修正 · api.json：已忽略旧字段 tokens、allowedCidrs（…）」、「接口已启动 · https://127.0.0.1:18443/api/v1 · … · 不鉴权（写命令看触屏「允许远程控制」）」。
- `curl -k /health`、`/snapshot`（`remote = {allowed:false, controller:null, clients:[]}`、`mode.control = local`）、`/settings`（`remote.allowRemoteControl:false`）都 200，不带任何头。
- 开关关：`POST /stop-all`、`POST …/heat/start`、`POST /estop` → 403 `REMOTE_CONTROL_OFF`（中文提示）；`POST /control/request` → 410 `GONE`；TCP `PATCH /settings` → 404；明文 http → 400 `TLS_REQUIRED`。
- 触屏（`curl --unix-socket`）`PATCH /settings {remote.allowRemoteControl:true}` → 200；TCP `PUT …/temperature/setpoint` 带百分号编码的「HTLab Helm · 实验室电脑」→ 200，
  快照 `remote.controller = {name:"HTLab Helm · 实验室电脑", address:"127.0.0.1", lastWriteAt}`、`mode = {remote, 同名}`；不带头的 `POST /stop-all` → 200。
- 触屏关开关 → `controller` 立即 null，`POST /stop-all` 又是 403；事件里「已允许远程控制」/「已关闭远程控制」、`op.temp.setpoint`（message 带「HTLab Helm · 实验室电脑（ip 127.0.0.1）」）按序落盘；settings.json 里 `AllowRemoteControl` 持久化。

（2026-11-26 的原始冒烟记录基于令牌 + 租约，已过时，见 git 历史。）

---

## 10. 开放问题

1. **部署**：`--hmi-uid` 要填 reactor-hmi 的运行用户（决定记录）；`/run/reactord` 目录由 systemd `RuntimeDirectory=reactord` 建。`/system/restart` 依赖 `Restart=always`。
2. **store 的「同名模板」只按消息文字映射成 `NAME_CONFLICT`**：建议 store 直接返回码（改动很小）。程序（非模板）重名 store 不检查，契约说程序也可能 `NAME_CONFLICT`，现在不会出现。
3. **契约里没法精确给的数**：progress `waitedSec`、自整定 `cycle / cycles / leftSec`（仪表不回读）、`/calib` 的 `stepMinutes`、`vessel*Psi`（标定只公开了快照 points）、`/files` 的 `desc`（只对 `-1` 文件给「表头变了」）、
   `/device/comm` 的 `offlineSince / failStreak`（控制核心的 CommStats 没公开）。都给了 null / 0，需要的话 ctl 加 getter。
4. **导出的 `channels` 过滤没做**（导出全部列）；PDF 不支持（422）。导出在 net 工作线程里做，大文件会占一个线程直到写完。
5. **`/device/comm/{module}/reconnect`**：总线层没有「重开串口」的入口，现在只核对配置并记事件；需要 hw 提供 `Bus::reopen()`。
6. **程序引擎的 `on_step / on_finished` 只有一个回调位**：被 ApiService 占用了，别的模块要用需改成订阅列表。
7. **改 PID 的「立即写仪表」**（§7-4）：如需和 C# 一样立刻生效，ctl 的 TempService 要加 `write_pid(id, band, pid, cb)`。
8. 数据保留只清每日 CSV，不清 `events/*.jsonl`、会话、泄漏结果；清理前不提示。
9. GCC 9.4 / aarch64 未实测；`run_process` 在子进程里只用 dup2 / close / execve（父进程先解析 PATH、拼好环境变量）。
