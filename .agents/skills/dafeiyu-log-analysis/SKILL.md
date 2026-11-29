---
name: dafeiyu-log-analysis
description: 分析大肥鱼已有的软件日志、Agent Trace 和 MC 行动回执。用于按原提交、消息、回合、工作或时间查原始记录，核对主聊天入轮、存储补写、重启恢复与回复实写、行动次数、实效和执行耗时。
---

# 大肥鱼日志分析

先确认开发者问的是哪次事件、哪个时间窗，以及要数候选、接纳、派发还是已产生的效果。使用指定日志或归档的本地副本。报告中给出查过的来源、确认的结论、能定位的文件与物理行，以及会改变结论的证据缺口。

## 选择现有入口

- **只有时间或组件。** 用 `dafeiyu-cli --log-query` 从指定软件日志目录或独立段筛选。查跟随时用完整功能类型 `plugin.mc.companion`、事件 `action.accepted` 和字段 `content.action=follow`，先用带时区的时间窗找到候选。保留文件名和物理行，`seq` 在各写入实例内解释。旧格式的 `component` 表示本体、窗口或终端。字段是否存在按实际版本核对。结合 `droppedBefore`、缺段或截尾说明可见范围。[查询示例与筛选项](../../../文档/使用说明/构建与运行说明.md#查询开发者日志)
- **知道回合或要查等待。** 从软件原行取得 `instance`、`session`、`turn`，用 `--log-turn` 附带原 Trace 文件联查。先看整轮的提议和裁定，再用 `--work` 聚焦一次工作。只有旧 Trace 时可用 `--review-trace FILE` 列回合，再按 `SESSION RUN` 独立审阅。按原文件的会话、步骤、尝试、调用号定位物理行。查模型耗时分别取提交、开始和结束。比较两个时钟前先确认端点。查请求大小可追加 `--sizes`。[终端审阅](../../../文档/使用说明/构建与运行说明.md#trace-审阅与回放)
- **涉及 MC 行动或玩家实收。** 用 MC 查看器选取宿主 Trace 和同局回执，点原行核实。区分候选、宿主工具接纳、MC 行动接纳、游戏读回与玩家渠道确认。跟随续段沿用原逻辑工作。同参新委托可另有工作。没有对应的行动层事件时，报告目前能证明到哪一层。[查看器](../../../文档/使用说明/MC轨迹查看器说明.md) · [行动计数](../../../文档/设计/开发者日志设计.md#跨日志查证)

区分当步可修正的候选、终结委托的原因和已动手的未决效果。等级和行动范围按[开发计划](../../../文档/开发计划/开发者日志开发计划.md#mc-行动与拒绝的默认记录)解释，先核对对应行动的接入进度。

## 按原工作查行动

用 `--log-query DIR --type plugin.mc.companion --instance HOST --pluginInstance N --work WORK` 拉取该工作的全部等级。统计接纳只数 `action.accepted`。队列号、暂停续段、停止请求和重复读回各有自己的含义。审批未通过或后继步骤被清空时，可有一条带原调用身份的拒绝记录，接纳数为零。

- 移动与走访核对到达位置及观察，路线核对完成圈数和检查点。采掘分开读破坏格数、自己取得的物品和库存变化。旧采掘回执给出的拾取上下界要原样报告。
- 放置与填充分开读新放、原有和受阻的格数。合成分开读已消耗、已产出和剩余。对附带拾取要求的计划节点，`action.settled` 可报告方块已拆而拾取条件仍未满足。
- 拾取读 `inventory.verifiedPickup`。进食读 `inventory.meal` 及手槽、库存、饥饿值的前后读数。存箱读最新 `deposit.verified` 的 `stored`、`remaining`，看到 `deposit.pending` 时，按该行给出的上界报告待核数量。独立交物按自己的工作号读 `handoff.*`。
- `action.stop_requested` 表示请求已发出。`action.finished` 给出已核实的退出状态，同时有 `action.effect_pending` 时，引用已证实的部分和缺少的读数。`action.exit_unconfirmed` 表示退出仍待核。`action.unavailable`、`action.fault` 和 `action.recovered` 分别定位降级、契约校验失败和恢复。迟到回执沿用原工作，读最新状态时放开原时间窗。[正式查询及字段](../../../文档/使用说明/构建与运行说明.md#按原工作查询-mc-行动)

## 查取箱到玩家实收

1. 用 `--log-query` 按时间、物品和 `content.action=withdraw_item` 找原工作。取回它的 `instance`、`pluginInstance` 和 `work`，再按前两项及 `content.withdrawalWork=原工作号` 查整条链。第二次查询放开原时间窗，以便看到跨回合或迟到回执。[可运行命令与字段](../../../文档/使用说明/构建与运行说明.md#查取箱与交付玩家的数量)
2. 取箱读 `withdrawal.verified` 的 `withdrawn` 和 `remaining`。只有 `withdrawal.pending` 时报告实取待核及上界 `limit`。交物按各自原工作取最新累计快照，分别报告玩家实收 `recipientPicked`、其他实体实收 `otherPicked`、已提交待确认 `pending`、尚未提交 `notSubmitted`。
3. 引用取箱和交物两边的文件、物理行及原工作号。区分已核实的零和缺少回执；拾取来源不可读时，把实收写作“目前证实的数量”，同时给出待核数。有 Warn 后再有新快照时说明数量何时转为已证。同工作多次读回只取最新值。要解释当轮为什么拒绝或改选工具，再查相应 Turn。

## 查主聊天原提交

用正式 CLI 的 `--type chat.main --field content.source=desktop --field "content.submission=$submission"` 查桌面原提交，普通终端用 `terminal`。按 `input.stored` 计首次落库，`input.reused` 引用已有原件，`input.refused` 给出本次拒绝。业务裁定读 `input.admission`。`queued` 只给等待目标，`accepted` 的公共 session、turn 才是实际启动；追加等待看 `waiting`，实际送模看 `submitted` 和 modelStep。核对实例、原消息号及日志覆盖后再下结论。[查询示例](../../../文档/使用说明/构建与运行说明.md#按原提交查询主聊天)

回复先读 `turn.settled` 的 `state`、`disposition`。用 `reply.committed` 的 `delivery` 和 `channelMessage` 确认实际写入。显式发言可能早于结算，同文 `reply.reused` 沿原投递计一次。写入为 `pending` 或 `unverified` 时分别说明待补写或待核；补查迟到结果时放开时间窗。跨启动核对 `content.conversation` 和持久消息号；恢复出的 `queued` 行若带 `paused=true`，沿用原队列项。追加已送模时，后续答复的原件可能变为该追加，沿最初入轮行的 `instance/session/turn` 查全轮，再按回复的 `message` 说明具体回复了哪条输入。

## 查主聊天存储恢复

1. 沿原提交取档案会话、持久消息号和适用的投递号。跨启动放开 `--instance` 和原时间窗，以 `recovery.*` 行的本次实例、`priorInstance`、`fromState` 核对恢复边界。
2. 按原件及 `operation` 配对 `storage.pending` 与 `storage.repaired`。回执中待写的 `accepted` 表示已有业务裁定，补写该裁定只计一次入轮。首次插入失败后沿同号重投查 `input.stored`。
3. `paused` 只证实原队列项已重建。实际入轮数从 `input.admission/accepted` 读取。`unknown` 表示新实例保留待核且停止重放。分别检查旧实例已证的入轮、按原投递号可见的 `reply.committed` 和渠道消息号。缺成功端点时只报告已证数量及证据缺口。[查询命令与字段](../../../文档/使用说明/构建与运行说明.md#查主聊天存储故障与重启恢复)

## 组织结论

问“昨晚跟了几次”，先给时间窗、插件实例和已确认的独立工作数。问“为什么这轮提出两次”，从对应尝试逐项查候选及裁定。跨文件局部编号相同或时间相近时，仍需启动实例、原消息或其他明确关联证据。日志缺尾或 Trace 关闭时，用“可见记录中确认了几次”描述范围。

问“哪一步慢”，列明起止事件、时钟、单位及原行。等待模型退出、等待游戏效果、等待玩家实收各自计量。端点不全时保留已知时刻。报告文件及物理行号时沿用命令输出的 `file`、`line`；先核对末尾摘要中的覆盖范围和 `traceStatus`。
