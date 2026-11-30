# Agent循环与上下文设计

本体的主会话、插件托管的子会话和受控终端委托共用 `Session`、`RunLoop` 及工具执行器。每个入口独立绑定历史、受众、授权工具和证据范围。一次回合可以发起多次模型决策，每次决策可以有多次传输尝试。核对基线为主线 `8fce20e`。[Session](../../modules/agent/src/session.cpp) · [RunLoop](../../modules/agent/src/run_loop.cpp) · [子会话宿主](../../apps/host/src/subagents.cpp)

**目录**　[决策、工具与结束条件](#决策工具与结束条件) · [跨会话工具委托](#agent-delegation) · [系统规则与工具契约](#系统规则与工具契约) · [冻结决策与状态查询](#冻结决策与状态查询) · [关注与唤醒](#关注与唤醒) · [容量与长会话](#容量与长会话) · [插件事实与工作](#插件事实与工作) · [任务接续](#任务接续) · [输出、回放与验收](#输出回放与验收)

## 决策、工具与结束条件

```mermaid
---
config:
  flowchart:
    rankSpacing: 28
    nodeSpacing: 24
---
flowchart TB
    Input["主聊天、插件子会话或工具委托"] --> Session["Session 接纳运行<br/>固定会话、授权与预算"]
    Session --> Prepare["装配本步消息和工具<br/>已绑定状态的入口追加本步尾注"]
    Senses["用户主聊天获准的房间观察"] -->|本步有容量时加入| Prepare
    Prepare --> Model["提交模型请求<br/>接纳后发布本步快照"]
    Prepare -->|预算不足或取消| Stop
    Model --> Response{"响应结果"}
    Response -->|规划或修订提议| Proposal["宿主核对计划步骤和授权"]
    Proposal -->|接纳计划| Prepare
    Proposal -->|校验失败| Stop
    Response -->|工具调用| Check["工具名、参数、范围与策略校验"]
    Check -->|直接允许| Work["执行原生工作并等待实际退出"]
    Check -->|需确认| Approval{"原候选获批<br/>且重新校验通过？"}
    Approval -->|是| Work
    Approval -->|拒绝或失效| Rejected["按原调用记录拒绝阶段、原因与零实效"]
    Check -->|不允许| Rejected
    Work --> Results["提交完整工具批次及效果回执"]
    Rejected --> Results
    Results --> Continue{"策略和预算允许继续？"}
    Continue -->|是| Prepare
    Continue -->|否| Stop["结算失败或取消<br/>保留已提交事实与已发生效果"]
    Response -->|完整文本| Plan{"属于计划步骤？"}
    Plan -->|是| Verify["等待宿主验证步骤"]
    Verify -->|下一步骤或修订| Prepare
    Verify -->|全部通过| Done["以已提交的回答结算成功"]
    Verify -->|取消、超时或运行失败| Stop
    Plan -->|普通文本| Pending{"本轮有已接纳的补充？"}
    Pending -->|无| Done
    Pending -->|有| Continue
    Response -->|模型失败、取消或超时| Stop
    Done --> Exit["发布终态通知<br/>实际退出后释放活动槽"]
    Stop --> Exit
```

- **普通问答**收到完整文本后准备结算。允许本轮补充的入口若已收到新原话，就把阶段文本与这些原话带入同一回合的后续请求。工具执行中到达的补充排在该批全部工具结果之后。每条补充记录实际模型步骤或未带入原因。失败或取消保留此前已提交的事实。[回合循环](../../modules/agent/src/run_loop.cpp) · [原话回执](../../modules/agent/include/dafeiyu/turn_input.hpp) · [离线回放](../../apps/host/src/trace_replay.cpp)
- **终端委托**中，`/run` 授予一个只读工具，`/run-confirmed` 允许具体变更候选进入审批。`/task` 固定同一个插件实例上的首读、变更、末读，宿主核对步骤顺序、实际回执和期望值。原候选的批准与实际调用分开记录。[应用入口](../../apps/host/src/application.cpp) · [工具批次](../../modules/agent/src/tool_batch.cpp) · [读回验证](../../apps/host/src/tool_verification.cpp)
- **原生观察与计划控制**通过显式宿主入口接纳。观察触发默认只读，变更分支要求声明条件、可信当前采样和确认。计划步骤支持有界重规划、目标修订和等待验证时换入新观察。诊断和离线比较沿用运行身份和版本信息。[观察控制](../../modules/agent/src/observation_controller.cpp) · [计划与观察入口](../../modules/agent/src/session.cpp) · [离线场景](../../modules/agent/tests/offline_scenario.cpp)

工具调用按原 `tool_call_id` 返回。执行器对实际参数、当轮范围、当前授权、任务修订、代码租约、观察时效和预算逐项复核。已经变更目标的输入可使原变更候选失效，合法的独立只读观察仍可继续。长工作先返回接纳或拒绝，后续进展、实效及实际退出始终关联原工作。只剩外部依赖时等待新的原话、工作回执或期限，只挂起依赖该条件的步骤。[执行复核](../../modules/agent/tests/session_action_guard.cpp) · [实效回归](../../modules/agent/tests/goal_effect_guard.cpp)

| 裁定类别 | 模型做下一次判断所需的事实 |
| --- | --- |
| 参数、范围或任务修订 | 参数不合契约给出字段路径、实际值和允许类型或枚举。工具未在当步授权、已禁用或已撤销时返回当前适用范围。收到新的用户补充时关联原话和目标修订。 |
| 审批或观察 | 区分等待、拒绝、过期及撤销，带原审批号。观察失效时带对象、原采样号、时效或覆盖缺口，以及受影响的步骤。 |
| 执行、实效或退出 | 分别说明是否接纳、已知部分实效和是否退出。结果不明时沿原工作查回执。连续失败的进展比较采用工具、语义参数、原因、相关前置条件和实效，排除新时间戳、尝试号和跟踪号造成的差异。[当前指纹](../../modules/agent/src/tool_batch.cpp) · [无进展判断](../../modules/agent/src/run_loop.cpp) |

<a id="agent-delegation"></a>

## 跨会话工具委托：让 MC 伙伴向玩家打招呼

在伙伴已监听、已绑定当前玩家和世界时，用户可以输入 `/companion consult "请让游戏伙伴向当前玩家打个招呼"`。这是一个明确授予主 Agent 伙伴通信工具的入口。下面沿一份委托读到陪伴计划板。中文是用户侧示意，图中英文问候、工具调用号和报告是固定用例中的原值。[命令入口](../../apps/host/src/commands/application_commands.cpp#L155) · [固定模型及断言](../../tests/mc-companion/mc_partner_exchange.cpp#L30)

[![主 Agent 建立委托，插件子会话经模型客户端及工具执行器向玩家问候，行动回执和报告回到原任务](Agent底座委托时序.svg)](Agent底座委托时序.svg)

| 责任方 | 在这条请求中持有什么、做什么 |
| --- | --- |
| 主 Agent（主会话） | 持有用户原话和本轮通信工具。模型可以提出委托、问进度或读已到回执。本例提出 `delegate_game_task`，收到队列回执后回复 `request queued`。 [主侧工具与回合](../../apps/host/src/companion_exchange.cpp#L7) |
| MC 插件与宿主托管的子会话 | 插件按当前玩家、世界和委托号决定接单，提供局内事实、委托规则和 `observe / reply / collect` 三项工具。宿主在该实例的目录上冻结本轮权限、绑定上下文。子会话用自己的历史和模型步骤选择发言；插件将最终文本交回发起方。采集的额外批准仍归游戏侧。 [收件](../../plugins/mc/src/partner_mailbox.cpp#L32) · [委托工具集合](../../plugins/mc/src/partner_loop.cpp#L21) · [宿主绑定](../../apps/host/src/subagents.cpp#L353) |
| 模型客户端（每个运行各有实例） | 接收本步消息与工具定义，校验请求，异步调用绑定的后端，交还文本、结构化工具候选或错误。`RunLoop` 分别记录装配、客户端接纳、实际退出。测试在后端边界注入固定响应。 [客户端](../../modules/model/src/async_model.cpp#L78) · [本步接纳](../../modules/agent/src/run_loop.cpp#L560) · [退出采样](../../modules/agent/src/run_loop.cpp#L616) |
| 工具批次与执行器（每个有工具的运行各有实例） | `ToolBatch` 按回合策略审查模型候选；`ToolExecutor` 核对身份、范围、重复调用和预算，创建、推进工具工作。批次等原工作退出，按模型的调用号把输出写回该回合。游戏桥接负责具体发言。 [执行器归属](../../modules/agent/src/run_loop.cpp#L135) · [接纳](../../modules/agent/src/tool_executor.cpp#L32) · [将整批回执写回上下文](../../modules/agent/src/tool_batch.cpp#L227) |

**怎样追同一件事。** 模型的 `tool_call_id` 配对同一回合的工具请求与结果。本例主侧为 `mail`，子侧为 `delegate-reply`。子侧的注册工具 `mc.companion/reply` 在模型协议中名为 `p_72f6a226975435ca_reply`，参数为 `{"text":"delegated hello"}`。跨会话用宿主签发的委托号 T。首次委托信封含 `id=T, task=T, generation, player, text`。一次游戏动作另有 `invocation` 和 `bridgeWork`。沿动作记录的 `task=T` 和计划板的 `reply_to=T`，可把这些编号接回同一条委托。信箱的消息序号只标识一次入箱。 [工具名映射](../../modules/plugin_tools/src/registration.cpp#L17) · [委托信封](../../apps/host/src/companion_partner.cpp#L157) · [动作证据](../../plugins/mc/src/partner_loop.cpp#L1249) · [计划板归属](../../apps/host/src/companion_partner.cpp#L229)

| 到了哪一步 | 哪份回执能证明 | 谁能看到或查回 |
| --- | --- | --- |
| 主侧委托已排队 | 工具返回 `{queued:true,id:T}`。随后宿主推进投递，信箱满则保留待发；投递成功后才有该信的入箱序号。 | 主 Agent 下一步看到工具结果。此时可以结束主回合。 [发送工具](../../apps/host/src/companion_exchange.cpp#L26) · [实际投递](../../apps/host/src/companion_partner.cpp#L170) |
| 桥接报告发言已执行 | 受控桥接核对 `partner.begin`、角色、正文 `delegated hello`，返回 `sent=true, exited=true`。插件发布带任务号的 `mc.partner.action`，宿主投影为计划板的 `status`。 | 子会话得到原工具结果，用户可沿 T 查动作回执。这个用例的观察位置止于受控桥接。 [桥接断言](../../tests/mc-companion/native-world.cjs#L1193) · [动作断言](../../tests/mc-companion/mc_partner_exchange.cpp#L96) |
| 委托文字报告已返回 | 子会话的最终文本为 `report from partner`。插件发布 `mc.partner.report`；宿主核对世界和待结算的任务号，记录 `report`。插件若因配对失效或忙碌拒绝接单，会沿原编号回报失败。 | 用户可用 `/companion board 会话号 T` 查到动作和报告。获准的后续主回合也可用 `read_game_receipts` 读取已有回执。 [插件报告](../../plugins/mc/src/partner_loop.cpp#L293) · [宿主关联到计划板](../../apps/host/src/companion_partner.cpp#L203) · [命令用法](../使用说明/MC伙伴使用说明.md#本体委托与确认) |

**工具接纳与投递边界**（图中绿色）。

- 工具批次按当步计划和审批范围检查候选。执行器用自身快照校验一次，把原调用和已选注册一起交给驱动；首次实际派发仍复核该注册及前置授权。精确重试复用原工作，同编号异参拒绝。[批次审查](../../modules/agent/src/tool_batch.cpp) · [执行器接纳](../../modules/agent/src/tool_executor.cpp) · [驱动与启动守卫](../../modules/agent/src/tool_catalog.cpp)
- 主会话传入原配对地址、正文及本轮同类发送的回执。陪伴会话校验后入队；精确重试先核对配对，再返回原编号。插件在出队时用当时的世界和玩家做现场复核。[主会话](../../apps/host/src/companion_exchange.cpp) · [发送入口](../../apps/host/src/companion_partner.cpp) · [插件取件](../../plugins/mc/src/partner_mailbox.cpp)

回归入口为 `app.mc_partner_exchange`。该用例还在子回合运行期间从另一主回合询问进度，核对回复仍指向原任务，并验证重复委托复用旧编号。 [跨会话回归](../../tests/mc-companion/mc_partner_exchange.cpp#L73)

## 系统规则与工具契约

1. **职责与信息来源。** 当前入口承担什么任务，哪些是真人原话、宿主记录、插件观察或外部数据。
2. **授权与行动边界。** 哪些工具可以请求，哪些前置、范围和批准由宿主在执行前复核。
3. **判断与结算。** 依哪些事实继续、补查或等待，用什么回执确认结果与退出。
4. **输出与投递。** 谁会收到文本、工具发言或内部报告，怎样核对实际送达。
5. **人格与风格。** 身份、语气、详略和措辞如何适配受众。换人格时可以单独审查表达变化，真实性、权限与结算仍由对应规则段承载。

人格来自本体的版本化档案。普通聊天、书房点名及声明面向玩家的子回合可复用表达层，插件提供自己的领域规则与原始事实。内部回报单独声明输出去向。每条原话与工具结果记录真实来源和可用的原事件时间，重投及重放沿用首次记录。用户文字中的 `<status>` 按外部数据编码。适配器以供应商支持的原生角色传输，保留工具配对、推理续行和原调用身份。[规则渲染](../../modules/agent/src/prompt_rules.cpp) · [人格](../../apps/host/src/persona.cpp) · [模型编码](../../modules/model/src/protocol.cpp)

工具目录、执行校验及供模型使用的参数契约共用技能定义。当步已知需要的工具立即提供，按需发现的工具在原轨迹位置登记稳定 ID、契约版本和当时的定义。当步过滤权限、可用性及计划子集后稳定排序，重复发现指回首次记录，升级、撤权或绑定切换单列变化。历史引用仍须服从当前授权。主线已在宿主和一个 MC 绑定验证这一流程。[有序工具](../../modules/agent/src/tool_catalog.cpp) · [契约追踪](../../apps/host/src/tool_contract_trace.cpp) · [跨轮回归](../../apps/host/tests/tool_contract_trace.cpp)

普通决策使用本次原话、原工作实效及最近实际送达文本。规划与修订引用目标、受保护的已完成前缀、允许的工具 ID 和可核查的观察，模型此步的可执行工具数为零。步骤执行只授予该步可用工具。请求 Hook 可依契约改写系统字段，核查实际效果以 `model.prepared` 和供应商编码为准。[计划协议](../../modules/agent/src/plan_protocol.cpp) · [固定回放](../../modules/agent/tests/loop_projection.cpp)

## 冻结决策与状态查询

等待带入的补充按原回合的具体结果结算。组装后的上下文超出窗口或执行预算用尽时记录 `limit`。上一步模型响应在解码或校验时失败，或宿主准备检查点失败时，记录 `failed`。两者均保留原消息号与零模型步骤，用户另行发送后可沿新的消息号查询实际投递。[容量核算](../../modules/agent/src/context_capacity.cpp) · [持久回执对照](../../apps/host/tests/persistent_dialogue.cpp)

准备模型请求时，宿主在上下文投影、检查点准备与 Trace 采集完成后复核取消和截止时间。若在采集期间停止，Trace 中可有 `model.prepared`，实际接纳须沿同一步查 `model.submitted`。已接纳的补充保留原消息号和未带入原因，观察游标和检查点只随真实请求提交。上一批工具已经产生的效果仍可沿原回执核对。[提交边界](../../modules/agent/src/run_loop.cpp) · [补充回归](../../modules/agent/tests/turn_input.cpp) · [工具收尾回归](../../tests/agent/session_tool_loop.cpp)

每个决策固定会话与绑定代次、用途、目标修订、授权和事实截止号、判定时刻、当步关注和模型预算。只读投影从已采事实生成有序消息、契约与证据引用。工具结果先按原调用闭合，再追加本步唯一的一条 `user` 状态尾注，来源为 `host_status`。模型客户端接纳实际请求后，宿主才把新版本发布给该绑定。[实际提交](../../modules/agent/src/run_loop.cpp) · [当前状态投影](../../modules/agent/src/decision_status.cpp)

| 字段或边界 | 实际含义 |
| --- | --- |
| 身份和作用域 | `dafeiyu.agent_status/1` 的 `scope`、`snapshot`、`turn`、`step` 标识一个绑定下的一次决策。有任务时才附任务身份。`asOf.event` 是接纳事实号上界，`asOf.utcMs` 是这一步判断的时刻。 |
| 声明与采样 | 本体与插件按命名空间登记稳定键、schema 版本、描述、值类型及默认关注。采样附对象、来源、原事实号和可取得的时间与有效期。无采样、已过期、未知实效与实测为零分别表达。[注册与校验](../../modules/agent/src/decision_status.cpp) |
| 展示与读回 | 尾注最多展示 8 个显式项、16 KiB，完整读回连响应最多 64 KiB，同一绑定保留最近 32 个已发布版本。`status_read` 按快照号查询可读原件，执行前沿原只读授权复核。提供方可用 `snapshotRead=false` 标明仅供当前决策的材料，快照读回以 `omittedDecisionOnly` 给出省略项数。超出保留窗口、清空、换绑和撤权均返回可区别的结果。[查询实现](../../modules/agent/src/decision_query.cpp) |
| 待办与环境 | `host.plan_todo` 带创建／最近更新时间和原验证证据。终端明确给定的工作目录、系统和可取得的时区属于该次开发任务。游戏现场的角色、维度和库存由桥接取样，标明宿主收件时间，试点采样有效窗口为 1 秒。[待办投影](../../modules/agent/src/plan_status.cpp) · [目录采样](../../apps/host/src/workspace_environment.cpp) |
| 工具数与实效 | `host.tool_counts` 分别表示提出、接纳和实际派发，按会话、回合和上次响应统计。同一原物品堆的领用与余量由领域回执证明；另一堆或失去视野时余量保持未知。[三种计数](../../modules/agent/tests/tool_counts.cpp) · [原物品堆验证](../../plugins/mc/tests/ground-pickup.test.cjs) |

同一快照按号读回时沿用其原判定时刻。相同值重采后可以有新事实号；经过有效期边界，即使值未变化，当前判定也会过期。旧尾注留在对应步骤的 Trace，新的请求只插当前版本。只读查询会返回所需声明与可见范围，零工具的规划步骤由宿主提前装入必要证据。[快照回放](../../modules/agent/tests/loop_projection.cpp)

## 关注与唤醒

当前状态声明接受 `explicit` 和 `implicit` 两种默认值。显式项按本步预算展示，隐式项保存在快照中供获准的查询读取。事实提供方可按任务或原事件提升隐式项。`wakeEvents` 在事件首次实际展示时带原号。[声明校验与快照生成](../../modules/agent/src/decision_status.cpp)

| 模式 | 何时展示 | 何时结束 |
| --- | --- | --- |
| 隐式 `implicit` | 程序维护已接纳的事实、来源及版本，保留授权内的只读查询。任务或事件将它提升为显式时才进入决策尾部。 | 事实按自身保留规则结算或淘汰。 |
| 持续启用 `continuous` | 任务建立时，按实例登记要关注的对象、项目和原因，随后每个相关决策展示当前值。 | 完成、取消或替换任务时，只释放该实例持有的关注。其他任务或用户持有的关注分别结算。 |
| 次数启用 `counted(n)` | 为指定事件或任务的后续 `n` 次相关逻辑决策展示该项，`n` 为正整数。一次性显式关注即 `counted(1)`。 | 次数用尽后解除该份关注，原件和当时的轨迹仍可查。 |

任务按标识和对象持有自己的关注。两个任务共用一个采样时，完成其中一个只释放其持有的那份。事件在实际展示且宿主收到有效模型响应时扣次。预览、预算裁剪、分派失败、重试或重复回调均按原步骤和原事件号处理。事件首度实际展示时，`wakeEvents` 保留原号；持续关注与一次性关注重合时合并展示。[冻结与计次](../../modules/agent/src/decision_attention.cpp) · [任务回归](../../modules/agent/tests/decision_status.cpp)

唤醒由宿主及领域声明决定。MC 试点只对选定玩家未执行审批的终态使用已入箱事件触发一次展示，随后仍可查询旧快照。书房主聊天的感知按既有决策机会送入，空闲收件保持静默。扩大领域唤醒和授予新动作需在对应计划另行核定。[MC 审批](../../tests/mc-companion/mc_confirmation_route.cpp) · [书房感知](内置书房设计.md#事实归属与感知)

## 容量与长会话

`context_window_tokens` 与 `reserved_output_tokens` 可共同配置，同时适用本地消息和字节硬限。输入按实际编码的 UTF-8 字段与封套估算，供应商返回的真实 token 与缓存用量单独记载，缺失保持未知。在分派首个工具前，检查整个候选批次能否容纳原调用与回执，预留不足时整批零派发。[容量计算](../../modules/agent/src/context_capacity.cpp) · [工具批次](../../modules/agent/src/tool_batch.cpp)

压缩优先保留近期原话、待答项、活跃授权、未确认实效及未送达答复。可归档的完整工具批次在确认退出后整体处理。普通历史先按完整轮次组合，仍超预算才用旧回答的首尾、字节数、代次和原消息位置代替正文。通用原件保留上限为 8192 条、8 MiB；模型视图还受 1024 条、1 MiB 等协议限制。宿主可通过 `Session::read_evidence` 在原会话代次按消息区间读取，清空后旧代次失效。[原件读口](../../modules/agent/src/session.cpp) · [协议预算](../../modules/model/src/messages.cpp)

### 可追溯的近期摘要

主人私聊在准备实际送模请求时使用既有容量裁定。完整请求和已结算工具批次的归档仍放不下时，本体可用短摘录折叠更早的完整问答。原来信须与 SQLite 中实际接纳的原话相符，回答须关联到该来信并经渠道确认送达。当前来信、待整理纠正、本轮控制状态和仍在续行的工具批次沿原入口保留。摘录单列主人的原话和实际回答，并附各自的档案原件号。找不到证据或摘录视图仍超预算时，沿原归档和容量裁定。[容量裁定](../../modules/agent/src/context_capacity.cpp) · [本体摘要](../../apps/host/src/recent_dialogue.cpp)

发送前和工具派发前的结果预留共用同一个摘要投影。预留按可能达到的回执上限裁定容量。模型调用实际接纳后，才同事务保存采用的摘录、问答原件索引和待整理纠正号。重新进入主人私聊时，首轮可带最近一组摘录和仍可用的纠正号。容量拒绝不会消耗这次恢复，首次接纳带恢复材料的请求后完成交付。采用新检查点后，曾经使用的编号仍可从 `memory_search` 的 `originals` 读取。原件较长时可在同回合按刚送达的原件号和 `nextOffset` 读取下一段，每段重新核对授权。重组后是完整原文。纠正成为 `ready` 后按原号返回原话及标注理由。档案授权修订使旧检查点退出首包，撤回来信同时收回相关答复的查回权，其他有权原件仍可按号读取。明确清空会话清除检查点和该会话的近期摘要索引。[牛奶纠正及重复压缩回放](../../tests/application/tone_replay.cpp)

检查点之后实际送达的普通主人私聊在发言事务中保留问答原号。重启首包用 `lastTurn` 给出最新一组实收摘录，包括当前台已核对过的新目标或待答状态。原话和实收回复各自可按号展开，语气纠正沿专用证据链。Trace 的 `model.prepared` 同时记录实际编码字节数、请求指纹和未移出投影的渠道来信号。

## 插件事实与工作

子会话由宿主托管，持有独立历史和当轮工具。`dfy.agent` 保留打开、提交、查询、取消和关闭；第三版支持按单次请求降低或关闭思考。可选 `dfy.agent.facts` 通过版本协商，第一版接纳绑定事实与工作修订，第二版增加有序接纳、最终实效和原号读回。缺少该能力或未启用试点的插件沿既有接口提交。[公开 ABI](../../sdk/include/dafeiyu/agent_abi_v2.h) · [子会话事实接口](../使用说明/插件接口说明.md)

新事实须匹配来源、绑定代次、事件及修订。相同身份和内容的重发复用原接纳，同号冲突、缺序和失效代次各有结果。基线准入失败保留原有效状态。每个工作分别记录接纳、最近实效和退出，只有已退出且实效最终的工作可归档。有序索引保留 128 个工作原件、最近 128 个归档指纹和每个工作至多 16 版。在 128 个位置均受未决工作占用时，新的变更在派发前受阻，已有工作仍能结算。宿主进程内至多保留 16 份活动与退役索引。[绑定事实](../../apps/host/src/binding_facts.cpp) · [索引回归](../../apps/host/tests/binding_works.cpp)

## 任务接续

任务接续在 Agent 循环中开启新的主人私聊回合，关联原任务号和本次用户原话，沿原证据判断剩余工作。宿主核对档案、实际受众和读取权限，循环用已有的上下文装配、工具接纳和回执流程。领域插件提供当前对象、读数和执行回执。[开发与验收](../开发计划/Agent开发计划.md#agent-接续-1)

宿主已有可信的完整任务号时，首次决策尾注可装入原目标、原工作状态、核验结论及回执引用。只有用户的自然语言指代时，先沿本轮授权查回候选，由 Agent 提出接续对象。仍有多个候选时询问能区分它们的条件。查问上次进度可以用原回执回答，接续执行以本次用户委托及当前授权为依据。[已有首包证据接口](本体记忆与知识库设计.md#工具任务结束后的亲历与复盘)

CLI 使用 `/resume` 发起只读复核。原读口由归档的独立读回确定。宿主核对当前包版本、读口版本和稳定对象，领域辨认期望值及实际值。成功读回且实际退出后，宿主区分已满足和仍有剩余。绑定或证据缺失时保留未知。面板模式与独立计数读口共用此流程。[读回投影](../../apps/host/src/main_task_memory.cpp) · [两种读口](../../tests/application/task_resume.cpp)

离线端到端回放先在独立进程写两条同名任务，再由实际 CLI 连接同一 SQLite 快照启动的固定本体。`model.prepared` 的首包核对较早的原行动和两个回执号，续行只认当前只读调用的退出回执。测试确认外档案编号被拒，实际终端收到固定答复。[CLI 回放](../../tests/application/terminal_entry.ps1)

### 在途领域委托

主人私聊从本步披露的插件对象提出委托。每份原话的工作号、目标、包版本、对象、宿主与实例代次一起落库。主人批准后，本体在启动插件前单独提交派发标记。若中断发生在领域动作与宿主收取回执之间，新进程沿原号和原对象只读查证。后续变更需要新的有效许可。

用户修订目标时，停止旧跟进与建立新提案在同一事务提交。旧行动可以继续返回实效，新目标关联自己的回执。按任一号可查到相邻修订，重复修订已替换的旧号会被拒绝。后台每次只推进一项待查工作，已退出工作的本体通知按原来信投递。主人可从同一档案的另一入口追问。已退出但实效待核时，仍可沿原号补上领域凭据，先前的通知保留原文。真实模型从自然语言选择委托和领域的效果仅记录，不执行。[档案事务](../../apps/host/src/delegation_store.cpp) · [领域调用](../../apps/host/src/domain_delegation.cpp) · [使用入口](../使用说明/构建与运行说明.md#在主聊天跟进领域委托)

## 输出、回放与验收

用户可见发言从本入口的原消息或回合沿投递身份防重。普通主聊天与书房点名的非空白最终文本进入持久主聊天，`main_reply` 的成功发言和相同的最终文本复用投递。独立原话可收到相同文字。插件玩家发言走游戏渠道，内部报告和静默结算保留各自去向。Hook 前文本、可见文本、持久接纳和实际可核实的送达分别留有出处。[主聊天发言](../../apps/host/src/main_output.cpp) · [主聊天实收](../../apps/host/tests/persistent_dialogue.cpp) · [MC 确认与回信](../../tests/mc-companion/mc_confirmation_route.cpp)

`model.prepared.input.messages` 与 `messageEvidence` 按下标对应实际消息和来源，`toolContracts` 指回对应定义，`wireSha256` 对应本次思考模式的协议字段。沿原消息、运行、步骤和尝试比对模型响应、宿主裁定、工作效果和渠道实收。重放器用录制响应及原工具排列核对请求，保持旧轨迹可读。[回放实现](../../apps/host/src/trace_replay.cpp) · [开发进度与集成证据](../开发计划/Agent开发计划.md)
