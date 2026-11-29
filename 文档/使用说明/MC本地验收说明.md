# MC本地验收说明

供在 Windows 源码树复验 MC 伙伴的开发者使用。固定输入、协议玩家和游戏读回用于确定性验收。各命令从仓库根目录执行，运行证据写入独立体验目录。正常进服和浏览器操作见[MC 伙伴使用说明](MC伙伴使用说明.md#首次真人体验)。

**目录**　[准备隔离场地](#准备隔离场地) · [固定响应验收单个玩家绑定](#固定响应验收单个玩家绑定) · [固定响应验收场地](#固定响应验收场地) · [目标绑定与定向回归](#目标绑定与定向回归) · [服务端事实与采掘](#服务端事实与采掘) · [录制回放与诊断](#录制回放与诊断) · [真实模型场景登记](#真实模型场景登记)

## 准备隔离场地

G02 双角色只读探针已验证的组合为 Minecraft Java 1.21.4、Paper 稳定构建 232、Java 21、Node 24.13.0 与锁文件中的 Mineflayer 4.39.0。下文以 D 盘的独立测试目录为例，路径可替换为本机位置。Paper JAR 的 SHA-256 为 `5ee4f542f628a14c644410b08c94ea42e772ef4d29fe92973636b6813d4eaffc`。[Paper 下载服务](https://docs.papermc.io/misc/downloads-service/)

1. 在 D 盘测试目录设置 `TEMP`、`TMP`、`npm_config_cache`，Java 启动时将 `java.io.tmpdir` 和 `user.home` 指向该目录。将 `plugins/mc/bridge/package*.json` 复制到其中的 `bridge` 子目录，运行 `npm ci --prefix D:/DaFeiYu-MC-Test/bridge --ignore-scripts --no-audit --no-fund`。
2. 使用独立空世界及已接受 EULA 的服务目录。配置 `server-ip=127.0.0.1`、`server-port=25579`、`online-mode=false`、`enforce-secure-profile=false`、`enable-rcon=false`、`enable-query=false`、`level-type=minecraft:flat` 和 `spawn-protection=0`。这种离线身份仅供本机隔离测试使用，线上玩家授权需要可信账号绑定。
3. 从该目录启动 `java -Xms256m -Xmx1G -jar <Paper文件> --nogui`，待就绪后在本地控制台执行 `gamerule spawnRadius 0` 和 `setworldspawn 0 -60 0`。会合区位于主世界，水平坐标各在 ±8 内，高度为 -61 至 -58。重跑时两个测试角色也要位于该区。
4. 设置 `NODE_PATH=D:/DaFeiYu-MC-Test/bridge/node_modules`，从项目根运行 `node tests/mc-companion/connection.cjs 25579`。最后可加一个尚不存在的 JSON 路径保存证据。验收读取两个玩家 UUID、实体、位置、会合区、真实脚下方块和背包，随后客户端离开。服务器用控制台 `stop` 正常关闭。

G02 使用两个独立的本机协议身份，没有接触个人账号。它证明两个玩家处于同一真实世界，尚不判断掉落来源或正式运行的授权关系。

**托管验证。** 在上述世界首次准备好并正常关服后，设置 `DFY_MC_TEST_ROOT`、`DFY_MC_JAVA`、`DFY_MC_PAPER_JAR` 为测试根、Java 可执行文件和 Paper JAR 的绝对路径。世界位于根目录的 `servers/stone-1.21.4`，根目录下创建 `evidence` 子目录。运行 `node tests/mc-companion/connection.cjs --managed`。夹具独占本次回环服进程，等待就绪、读取双端身份、保存证据，并在成功或失败后请求正常停服。每次证据存入新的 `evidence/run-*` 目录。

### 独立回环服的支撑、效果、进食和时间天气验收

此场景使用 Flying Squid 1.12.0、Minecraft Java 协议 1.21.4、锁文件里的 Mineflayer 4.39.0 和固定响应宿主。服务仅监听本机随机端口。测试服按实际玩家连接补发玩家名单、转送原话并把私聊命令回送给目标客户端。正式角色 Bridge、DLL、当轮工具，以及游戏客户端读取地形和计算碰撞的过程都参与验收。[回环服夹具](../../tests/mc-companion/loopback-support.cjs)

从仓库根目录在 PowerShell 运行。首次准备会下载测试依赖，之后可以复用两个目录及其锁文件。

```powershell
$fixture = 'D:/CodexTemp/dafeiyu-mc-support'
$build = 'build/rebuild/windows-tests'
New-Item -ItemType Directory -Force "$fixture/bridge","$fixture/server","$fixture/tmp" | Out-Null
$env:TEMP = $env:TMP = "$fixture/tmp"
$env:npm_config_cache = "$fixture/npm-cache"
Copy-Item -LiteralPath 'plugins/mc/bridge/package.json','plugins/mc/bridge/package-lock.json' -Destination "$fixture/bridge"
npm.cmd ci --prefix "$fixture/bridge" --ignore-scripts --no-audit --no-fund
npm.cmd install --prefix "$fixture/server" --ignore-scripts --no-audit --no-fund --save-exact flying-squid@1.12.0
$env:NODE_PATH = "$fixture/bridge/node_modules;$fixture/server/node_modules"
cmake --preset windows-tests
cmake --build $build --config Debug --target dfy_mc_playtest
node tests/mc-companion/loopback-support.cjs "$build/tests/Debug/dfy_mc_playtest.exe" "$build/plugins/mc/Debug/mc.companion" "$fixture/evidence"
```

脚下石头位于 `(0,89,0)`，橡木下半砖位于 `(2,89,0)`，圆石位于 `(1,89,0)`。玩家依次询问石头、半砖及石头／圆石接缝。预期依次为单一石头接触、足底高度 89.5 的单一半砖接触、两格均为候选。每次运行单建目录，`support.json` 保存版本、布置、三次预期、碰撞盒、足底实测和玩家实收，`trace/events.jsonl` 保存同一局的正式模型入参和工具回执。不了解地形时的保守结论由离线可控夹具复核。[缺图与跨格用例](../../tests/mc-companion/self-motion.cjs)

同一局随后验收四种缓慢效果读数。服端依次给旁人施加效果、给伙伴施加 600 刻缓慢二级、将伙伴效果刷新为 4 刻并暂缓移除包、向伙伴投递原移除包。预期玩家依次收到“本人尚无记录”、可能影响移速、估算耗尽仍待确认、已收到明确移除。该场景只延迟一个定向移除包，实际游戏客户端解析原包并向正式 Bridge 提供事件。每轮原话、预期答复、客户端实收和效果来源均保存在同一目录的 `effects.json`。[回环效果断言](../../tests/mc-companion/loopback-effects.cjs)

进食场景位于同一回环世界。首次由原服处理真实的主手使用包，角色手持两块普通面包、饥饿值 13。Flying Squid 1.12.0 在本例中没有扣除面包或恢复饥饿。服务端收到了单次使用及随后的释放，玩家收到了“还没收到确认”的答复。

随后启用受控服务端回包，继续由游戏客户端实际发送主手使用。两次独立委托分别产生面包 2→1、1→0 和饥饿 13→18、18→20；玩家询问“我有面包可以吃吗？”时使用包计数为零。最后一次仅返回扣除原槽物品和本人完成使用通知，玩家得知面包已少一块，饥饿恢复待确认。在第一次和最后一次原话上换工作号重提，真实管道均返回原工作号，服端没有收到第二次使用。每轮由 `meal.json` 保存玩家原话、实收答复、服端前后读数、原始使用包数量、代次及原工作回执。夹具覆盖正式客户端、Bridge、DLL 和固定模型；原版或 Paper 原生进食仍待独立验证。[进食协议和服务端断言](../../tests/mc-companion/loopback-meal.cjs)

时间天气场景向当前主世界的角色连接发送真实 1.21.4 协议包，暂时停用测试服定时广播，以便控制每次输入。两次发送 12400 刻，分别开启和关闭随游戏刻推进的日照。天气先没有起止报告，再发开始降雨及雨势 0.25，最后只发停雨。第六轮发送目标每秒 10 刻与游戏刻冻结。固定模型只能依据伙伴观察答复，独立来宾实际收取每条私聊。`conditions.json` 逐轮记录角色解码的源包、地图名、出生代次、原工作和来宾实收。该尝试核对协议报告，真实服务器运行速度及角色脚位的降水均未测量。[回环环境断言](../../tests/mc-companion/loopback-conditions.cjs)

### 普通放置与新旧插件组合

沿用上一节的测试依赖和 `$fixture`、`$build`。运行下列命令只启用普通放置场景。角色出生于 `(0.5,90,0.5)`，来宾明确指定泥土格 `(2,90,0)` 或相邻三格。每轮重置原地形和六块生存建材。来宾实读方块，服端独立读取库存并数实际放置包，回执、模式和原工作保存在该局的 `placement.json`。

```powershell
$probe = 'tests/mc-companion/loopback-support.cjs'
$exe = "$build/tests/Debug/dfy_mc_playtest.exe"
$pkg = "$build/plugins/mc/Debug/mc.companion"
node $probe $exe $pkg "$fixture/evidence" placement
```

十轮分别覆盖创造单格和多格、生存单格和多格、第二包抵服时切创造、无效模式包、转头期间改创造、转头期间切出再切回，以及冒险和旁观。除原生服务器切模式外，仅无效值和转头时点由夹具控制。每轮重复提交同一个工作号一次。创造、冒险、旁观、未知和转头时模式改变均为零放置包。生存分别扣一份和三份。第二包已抵服才变更模式时，前两格物理上已经改变，服端只扣第一份建材，第三格留空，原工作报告受阻。

版本交叉场景实际安装所传的 DLL 包，加载指定目录中的桥接，通过固定模型绑定玩家原话和目标，再直接调用原有的 `place` 或 `fill_target`。每局 `placement-dll.json` 记录两端 SHA-256、来宾答复、工作号、方格、库存和发包数。旧版选用 `506e3d5`。将旧源码解到独立目录后构建旧 DLL，即可在当前源码根重跑以下矩阵。

```powershell
$old = "$fixture/legacy-506e3d5"
git archive --format=zip --output="$fixture/legacy-506e3d5.zip" 506e3d5
Expand-Archive -LiteralPath "$fixture/legacy-506e3d5.zip" -DestinationPath $old -Force
Push-Location $old
try {
  cmake --preset windows-tests
  cmake --build $build --config Debug --target dfy_mc_companion
} finally { Pop-Location }
$oldPkg = "$old/$build/plugins/mc/Debug/mc.companion"
$oldBridge = "$old/plugins/mc/bridge"
foreach ($mode in 'survival','creative') {
  foreach ($entry in '','fill-') {
    node $probe $exe $pkg "$fixture/evidence" "placement-dll-current-$entry$mode"
    node $probe $exe $oldPkg "$fixture/evidence" "placement-dll-old-dll-$entry$mode"
    node $probe $exe $pkg "$fixture/evidence" "placement-dll-old-bridge-$entry$mode" $oldBridge
  }
}
```

当前 DLL 配当前桥接、旧 DLL 配当前桥接，在生存模式分别发出一包或三包，库存六减为五或三；在创造模式均为零包、目标保留空气。当前 DLL 配旧桥接时，只读检查无法确认支持对应生存策略，两种模式与两个技能均不提交，来宾得到明确说明。旧 DLL 的多格回执使用浅层逐格耗料及修订，支持重查原工作。[实际放置与版本断言](../../tests/mc-companion/loopback-placement.cjs)

### 本人游戏模式问答与普通面包

沿用回环服依赖、`$fixture`、`$build` 及上一节的 `$probe`、`$exe`、`$pkg`。本组用普通放置已支持生存校验、尚未支持模式问答或生存进食校验的 `7924f59` 作旧版本。每局使用独立地图、两个真实角色和固定模型，服端依次报送生存、创造、冒险、旁观以及无效值 7。每轮先问伙伴的模式，再委托其使用主手的一块面包。

```powershell
$modeOld = "$fixture/legacy-7924f59"
git archive --format=zip --output="$fixture/legacy-7924f59.zip" 7924f59
Expand-Archive -LiteralPath "$fixture/legacy-7924f59.zip" -DestinationPath $modeOld -Force
Push-Location $modeOld
try {
  cmake --preset windows-tests
  cmake --build $build --config Debug --target dfy_mc_companion
} finally { Pop-Location }
$modeOldPkg = "$modeOld/$build/plugins/mc/Debug/mc.companion"
node $probe $exe $pkg "$fixture/evidence" game-mode
node $probe $exe $pkg "$fixture/evidence" game-mode-dll-current
node $probe $exe $modeOldPkg "$fixture/evidence" game-mode-dll-old-dll
node $probe $exe $pkg "$fixture/evidence" game-mode-dll-old-bridge "$modeOld/plugins/mc/bridge"
```

`game-mode` 直接核对游戏协议和正式桥接管道，断言无效值即使在客户端显示为生存，也只报告未知。后三局走正式 DLL，经游戏私聊共收取 32 条答复。15 次询问均没有使用物品或放置方块。当前或旧 DLL 配当前桥接时，四种模式和未知可区分，生存委托各发送一次使用包。受控服务端实际扣除面包 2→1 并恢复饥饿 13→18。每局另有一次在收到使用包时切创造，角色确实释放输入，玩家得到部分证据，库存和饥饿的变化保留在原工作。当前 DLL 配旧桥接时，五次询问均报告模式未知，五次委托均说明缺少进食能力，服端库存、饥饿和使用包计数保持原值。

每局 `game-mode-dll.json` 保存 DLL 与桥接指纹、版本、原话、来宾答复、工作号、实际包和服端前后读数。面包成功路径使用受控进食响应，默认回环局可复核原服不回应使用的情形。[回环模式断言](../../tests/mc-companion/loopback-game-mode.cjs)

### 玩家查床与休息条件

沿用上面的回环服、固定模型宿主和 `$modeOld` 旧源码。基线使用原有的按注册名搜索读口，当前与旧桥接对照均由来宾真实发问，经正式 DLL、当轮工具和游戏私聊往返。

```powershell
node $probe $exe $pkg "$fixture/evidence" rest-baseline
node $probe $exe $pkg "$fixture/evidence" rest
node $probe $exe $pkg "$fixture/evidence" rest-old-bridge "$modeOld/plugins/mc/bridge"
```

来宾问“附近有没有床？”及“现在有条件休息吗？”。床尾 `(1,90,1)` 和床头 `(2,90,1)` 都朝东。普通搜索能列出两格红床坐标，`rest-baseline.json` 保存原读口缺少配对和范围覆盖的记录。正式休息观察扫描 405 格，游戏内十轮依次核对空场地、仅有床尾、完整空床、6000 刻、14000 刻、时刻超过五秒、两半占用不一致、两半均占用、红尾蓝头、卸载西北相邻区块。最后一次确有 80 格未读，玩家获知尚有地形缺失。旧桥接在空地及已放置床尾两轮都反馈缺少所问数据。

各局的 `rest.json` 记录原话、私聊实收、原工作号、床格数据、时刻来源和最终脚位。十二轮合计无方块交互、放置、使用、挖掘、挥手或实际位移。已知时刻与空床共同出现时仍保留危险和入睡资格未知。下界、朝向冲突和超出窗口的另一半另由固定传输验证。[回环游戏断言](../../tests/mc-companion/loopback-rest.cjs) · [床格测试](../../plugins/mc/tests/rest-survey.test.cjs)

### 连续查床、查模式、进食和放置

同一局连续切换四种技能，来宾对每条新的原话只接受属于本轮的答复。用上文构建的当前 DLL，分别连接当前桥接、已支持生存放置的 `7924f59`、早于生存放置的 `506e3d5`。

```powershell
node $probe $exe $pkg "$fixture/evidence" cross-life
node $probe $exe $pkg "$fixture/evidence" cross-life-pre-meal "$modeOld/plugins/mc/bridge"
node $probe $exe $pkg "$fixture/evidence" cross-life-pre-placement $oldBridge
```

每局有 11 条玩家原话，其中 6 条查询均为零使用和放置包。服务端先报告生存，来宾查床后由服务端改为创造，随后的进食与放置重新判断权限。当前桥接在下一次进食发包后切创造，原回执记录一次使用、一次释放及受控服端的面包 2→1、饥饿 13→18，并标为部分证据。同原话的新工作号查回原消费，新的模式询问也无法借用那条进食委托。后来明确委托放置时，原话重新绑定至目标格，生存建材 6→5。之后的新进食委托独立核实成功。

在支持放置的旧桥接上，全局仅有一次受权的生存放置；在更早的桥接上全局零使用、零放置。各局 `life-cross.json` 保存按序的原话编号、工作号、出生代次、服务端前后状态、实际包，以及重复和过期来源的裁定。单次游戏所有记录使用同一出生与控制实例。[组合场景](../../tests/mc-companion/loopback-life-cross.cjs)

### 体验资源与观察插件

源码中运行 `./tests/mc-companion/prepare-appearance.ps1 -FixtureRoot D:/DaFeiYu-MC-Test` 会核验原 PNG，把图片与本机资源包写入体验根目录的 `appearance`。已有且匹配的图片可离线使用。源码和服端夹具不分发该 PNG。[角色素材来源与散列](第三方软件与素材许可.md#mc-体验素材)

正式体验启动器会从基础服务器复制观察端。先在停服时按[两种圆石来源](#两种圆石来源)构建对应 JAR。需要启动图形客户端时使用[首次真人体验](MC伙伴使用说明.md#首次真人体验)。

最小离线检查 G01 直接运行 `node --test plugins/mc/tests/hillside.test.mjs`。样本解释器消费固定材料事件，不启动游戏或模型。

## 固定响应验收单个玩家绑定

选定玩家的 `mc.companion.task_goal` 以玩家 UUID 为主体、任务执行修订为原事实号。`plugins.mc_status_sample` 核对无目标、备注更新、目标修订及基线重传。`plugins.mc_status_request` 和 `mc.status_replay` 用新旧两种请求核对原话和配对工具结果。包的 `readWith` 指定 `mc.companion/observe`，`plugins.mc_world` 从实际安装目录读取它，核对真实 DLL 注册的只读标志和实例。集成宿主后，两条纠正场景沿各回合的实例和实际工具契约核对 `status_read` 授权，并从宿主尾注对回 `task_update` 原修订。

~~~powershell
$env:DFY_MC_REQUIRE_STATUS_PROJECTION = '1'
ctest --test-dir build/rebuild/windows-tests -C Release -R '^plugins\.mc_partner_revision_correction-(lost|late)$' --output-on-failure
~~~

在已准备好的隔离 Paper 场地逐局运行以下固定响应。设置本机的 `DFY_MC_TEST_ROOT`、`DFY_MC_JAVA`、`DFY_MC_PAPER_JAR` 和桥接依赖 `NODE_PATH`，从当前仓库源码构建服务端观察插件。以下示例的可执行程序是测试目标 `dfy_mc_playtest`，第二个参数是带有 `plugin.json` 的 Debug 插件目录。

~~~powershell
$probe = '.\build\rebuild\windows-tests\tests\Debug\dfy_mc_playtest.exe'
$plugin = '.\build\rebuild\windows-tests\plugins\mc\Debug\mc.companion'
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-facts-probe
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-eight-chest-probe
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-eight-store-probe
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-eight-withdraw-probe
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-eight-withdraw-boundary-probe
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-eight-chest-delivery-probe
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-eight-full-probe
node .\tests\mc-companion\playtest.cjs $probe $plugin --handoff-eight-retired-probe
~~~

第一局核对采集、会合、玩家实收两块泥土，以及基线与增量中的工作回执水位。其余七局从“帮我挖 8 块圆石”开始。待选交付地点时，伙伴能继续采掘和查库存，提前给物会被待答拦下。

选箱局验证箱内和伙伴库存的只读回执。存箱局让玩家选中左箱后转头，后续四笔委托均引用首次选箱的观察。独立玩家逐笔数两个箱子，分别核对完整、满箱、部分和关闭窗口后的原号回查。满包投物的两局分别在原连接和玩家重新入场后腾包，核对实收、唯一一次投物和原工作的结算。每局的 `host/trace/events.jsonl` 记录送模请求与宿主回执，`host/game-actions.jsonl` 记录桥接工作。八块场景还通过 `player-feedback.json` 和 `progress-feedback.json` 记录首次追问和进度答复的玩家端耗时。[主线实施记录](../开发计划/Agent开发计划.md)

存箱局的 `chest-evidence.json` 保存协议玩家逐箱数到的前后值、伙伴库存、原工作号、重复提交回指及迟到实效版本。隔离服记录 `run-1pvdZD` 中，四笔委托都引用玩家消息 5 的观察 `1.29`。正常存入 8 块，满箱存入 0 块，只余 3 块容量时存入 3 块。窗口关闭时工作 `1.57` 先保留待核实，随后在该工作的第 4 版确认实存 8 块。四笔委托中右箱各次读数均为 5 块。

取出局的 `withdraw-evidence.json` 保存同一指箱观察下每笔委托的去向、原工作和复查记录。选中左箱 `(2,-60,-2)` 后，独立玩家分别打开两个普通单箱，并接收服务端对伙伴背包普通圆石的计数。右箱 `(2,-60,2)` 有 5 块圆石。正常局从 12 块中取 8 块，箱内不足和背包只容纳 3 块时各取 3 块，满包取 0 块。整栈点击后关窗的原工作先报告待查，再读双边实物确认 8 块。[协议玩家断言](../../tests/mc-companion/chest-withdrawal-check.cjs)

拆栈边界局也写出 `withdraw-evidence.json`。左箱依次有 64、7、7 块时，取八后各槽为 64、0、6。单一 64 块面对取八委托时，首次取半就会持有 32 块；工作以 `chest_split_unavailable` 退出，点击数为 0，伙伴净增 0。单栈 12 块首次取半后立即关窗，原工作重开双边库存核实实取 6、剩余 2。

取箱交给本人局在同一组两个普通单箱的场地运行。`chest-delivery-evidence.json` 记录选箱、取出、投物和复查编号，以及指定箱、旁箱、伙伴和目标玩家的前后库存。缺货局额外保留伙伴原有 11 块，零库存局仍能查到这 11 块，满包局在玩家腾包后验证原给物工作的第 4 版实收。[取出到给物的协议回归](../../tests/mc-companion/chest-delivery-check.cjs)

指定掉落续取局使用 `node .\tests\mc-companion\playtest.cjs $probe $plugin --ground-pickup-resume-probe`。两块泥土先被石头阻挡，石头移开时另一堆同物同数仍会阻止接近。两侧都看见旁堆移开后，仅原 UUID 被伙伴拾取。`ground-resume-evidence.json` 记录阻挡、续取、原号回查、旁堆余量和实际库存。将末项换为 `--ground-pickup-facts-probe` 会把独立玩家设为事实试点，并在三次现场结算后分别用正式 `status_read` 查询当步快照。证据文件的 `decisions` 保存原工作、事实号、已收与待拾数量。部分收取、退出未知及取消另有固定游戏包测试。[拾取固定用例](../../plugins/mc/tests/ground-pickup.test.cjs)

## 固定响应验收场地

使用 `tests/mc-companion/start-playtest.ps1` 的定向验收需构建 `dfy_mc_playtest`。加 `-PartnerProbe` 以可控模型记录收到的入场、离场和玩家原话；两次发出相同插话，分别选择保留或中止正在执行的移动。核对动作回执及玩家所见发言与模型选择，服务故障查宿主状态。输入和决定的证据在 `host/model-events.jsonl`，游戏实效在 `host/game-actions.jsonl`。加 `-Probe` 仍跑旧的圆石授权与实带 16 块场景。两种验收均使用真实 Paper 和独立协议玩家，模型使用替身。

固定探针在独立回环 Paper 布置场地，由独立协议玩家读取初始方块，并把读数与坐标保存为 `arena.json`。

| 场景 | 设置与输入 | 通过条件 |
| --- | --- | --- |
| 边走边聊 | `--follow-probe` 执行 `arena.json` 中的四个路点。首点启动跟随，第一次插话让固定模型延迟并预输入一步，第二次插话清除该步，最后停止跟随并换到固定站位。 | 两次发言均在原跟随实际退出前。停步和重新追赶沿用同一工作号。被清除的预输入没有游戏回执，替代移动在原跟随真实退出后发生。 |
| 两处缺口 | `--gap-probe` 在 A `(3, -59, -3)`、门洞 B `(7, -60, -3)` 至 `(7, -59, -3)` 之外，布置一扇现成木门。玩家指 A 发话后移到 B。 | 角色走到原话位置附近同高度的站位，读原话视角后再以玩家现位置观察。现成门的上下两格归为同一个对象。后一次观察不影响绑定 A。A 实际补上，B 两格仍空，现成门保持原状。 |
| 两处缺口且指向不明确 | `--gap-ambiguous-probe` 从同一原位置看向别处。局内自然澄清后，角色库存不足，发出采集确认。玩家提供泥土并说「我给你土了」。 | 普通问题只出现一次，玩家按原话作答。读回新库存、撤回原采集并在等待期内发言。A 补齐，B 两格仍为空。再次直接采集在桥接检查时返回需要审批，原号确认实际退出、破坏 0 格，目标仍是泥土。补发旧编号后仍只有这一次受阻复核。 |
| 为原话补齐两处开口 | `--gap-group-probe` 从能观察两处开口的原位置发话，收到局内追问后答「都补」。 | 独立玩家读回两处共四格，角色背包实际扣四块泥土。Trace 串起原消息、原候选、同一追问答复和一次实际完工发言。 |
| 两个都补／只补左边 | `--gap-both-probe` 与 `--gap-left-probe` 从同一站位发话，两处开口共四格，初始库存两块泥土。 | 比对第一条材料反馈和实际放置格。都补时玩家补给两块后再放四格，只补左边时放两格、右侧留空。各局记录玩家端收发时点、原观察及投递工作。 |
| 一句话拆装木门 | `--door-probe` 指向两处缺口中的门洞，发出一句指令。 | 实际拆除原门两格，拾取一扇木门，装入原指向的两格并只发一次完工消息。另一处缺口保持原样。 |
| 取材后补四格 | `--fill-four-probe` 预置三块泥土，查询草方块掉落，用 `gather_ground` 补足库存，由 `fill_target` 放置原话绑定的四格。 | 一格草和一块实际入包泥土，四份放置读回，另一处门洞保持两格为空。最后只发送一次完工消息。 |
| 跟随中挖一格，再取材补四格 | `--follow-dig-fill-probe` 从零泥土起步。玩家边走边聊并指定挖一格，然后叫停，指向四格缺口。取材开始后玩家移到门洞，夹具临时阻挡一个目标格，随后移除。 | 跟随恢复沿用原工作号，实际挖一格入包，随后只取缺的三块。部分补墙回执保留已补两格，恢复后只补剩余两格，原门洞两格仍为空。实际送模可按本体人格、场景规则及原话追查。 |
| 场景观察与合成 | `--craft-probe` 从一根橡木原木起步。核对三个观察来源和现场方块，查看五格内的泥土掉落，再通过计划合成四块木板。 | 独立玩家核对掉落实体身份和两块泥土，另一种物品和半径外的泥土均被排除。库存确认扣一根、入包四块，实际发言一次。 |
| 拾取玩家指定的一堆物品 | `--ground-pickup-probe` 用计划捡三块的那堆。再把石头移到剩余两块泥土旁，通过能力目录展开独立拾取工具。 | 首次入包三块，旁边两堆保留原 UUID。第二次复查重叠后停在原地，双方库存和原实体保持可核对。玩家端首条入包回复的计时写入 `player-feedback.json`。 |
| 指定玩家询问备料并收货 | `--handoff-probe` 从共七十块的两堆泥土起步。先询问能否分出六十六块，再明确委托交物。使用本页只读观察端的当前版本。 | 备料时库存保持 70。实际投物为 64＋1＋1，服务端核对角色、实体入场及收件库存。玩家实得 66、角色剩 4，各收到一次对应答复。 |
| 普通服务器的交物回执 | `--handoff-unobserved-probe` 使用相同角色、场地和固定响应，桥接配置省略只读观察端。 | 玩家仍实际收到 66，伙伴答复可见库存减少并将玩家收取量保留为未知。 |
| 原工作复查迟到的收件 | `--handoff-late-probe` 将收件玩家的主背包和快捷栏填满。伙伴投出后先报告尚待收取。玩家腾出背包、实际拾取，再询问刚才那批。 | 原号重复提交复用回执，换号重投返回原工作。后一次只读查询沿原工作及来源上界核实实收 66，整个过程只投一次。 |
| 交物等收件期间插话 | `--handoff-progress-probe` 在满包玩家尚未收件、服务端已核实投出 66 时询问进展，记录玩家端收发时刻。 | 进展关联原投物工作，连续相同读数只发布一次。伙伴能回答已投出和仍待收取的数量，腾出背包后沿原号核对实际收件。 |
| 满包交物的首条反馈 | `--handoff-feedback-probe` 用同一委托和满包场地，在已核实投出时由固定响应报告当前进展。 | 游戏玩家先收到已投数量，原工作此时仍在途。结算时相同证据可静默，腾出背包后按原号查询一次迟到的实收。 |
| 生成进展答复时已收件 | `--handoff-stale-feedback-probe` 将固定进展答复停在后端，等玩家腾出背包、实际收件且宿主取得收件回执后再返回旧答复。 | 玩家只收到已确认实收的结果，原交物执行一次。 |
| 跨堆投物时玩家移开 | `--handoff-partial-probe` 在真实第一堆丢出后等待独立玩家看到 64 块并移至六格外，随后放行下一次距离复核。 | 原委托只丢第一堆，余下两块尚未投入。玩家看到停投说明，地上 64 块，伙伴背包还剩六块。 |
| 从零库存备料并交给玩家 | `--handoff-gather-probe` 在区块交界布置两格可采草方块。玩家先委托，原工作开挖后再询问进度。 | 原话首答和插话首答分别计时。原计划依次核对两次破坏与入包、会合脚位、玩家实收两块和一次完工发言，保留原委托与后续现场准入的消息号。 |
| 备料后与移动中的原玩家会合 | `--handoff-moving-probe` 沿用同一原话和固定响应。玩家在采集中离开原位，又在伙伴回程时移到另一处。 | 途中角色仍持两块。会合工作在同一玩家的最后位置三格内退出，两边库存核实交付两块，完工发言一次且关联原委托。 |
| 会合途中离开范围或失去目标 | `--handoff-range-probe` 让伙伴先接近，再让仍可见的玩家越过起点 64 格。`--handoff-lost-probe` 让配对玩家直接离开客户端跟踪范围。 | 原移动退出，两块材料仍在伙伴背包，交物节点跳过。玩家分别收到可核实的越界或失去位置说明。固定桥接另核对跨堆途中玩家移开，只提交已点击的首堆。 |
| 第三位玩家拾走交物 | `--handoff-other-probe` 中配对玩家背包已满，另一个独立协议玩家在投物落点等待。 | 核对旁人实收 66、原玩家实收 0，收件人 UUID 属于第三个连接。伙伴向原玩家报告实际去向。 |
| 本人生命、氧气与岸边 | `--vitals-probe` 在封闭水槽、干地和有水下台阶的岸边分别查询同场伙伴。`--air-episode-probe` 同时覆盖耗尽唤醒。 | 独立玩家按同一实体核对余气和岸面。`shore-evidence.json` 保存原空气包时刻、地形范围、可达脚格、岸面前后读数和实际发出的移动或改方块命令。 |
| 同次空气耗尽及恢复 | `--air-episode-probe` 让同一角色在水下经历零和负余气，再回到干燥区域。 | 连续低值触发一次仅可观察的回合；核对实际送模工具和静默结算。两个递增的正样本确认恢复，恢复事实随下一条原话送入，独立玩家核对原实体和实际发言。 |
| 采掘插话、他方拾取与满包 | `--pickup-probe` 在独立土坡布置一格草方块，用挖掘疲劳留出插话窗口。独立玩家在原工作实际开挖后询问进展，掉落出现后站到其脚下。随后复位目标，用石头填满角色的 36 个背包和快捷栏槽位，再次要求取材。 | 玩家端计时写入 `player-feedback.json`，关联原工作、插话和回复。首轮核对拾取包、双方库存及角色对拾取人的说明。第二轮核对零可用空间、零破坏和独立玩家读到的原状。 |
| 地面取材和部分完成 | `--gap-materials-probe` 只允许从地上挖。固定响应先提交墙格，再请求两块泥土，场上只有一格符合取材范围。 | 墙格未变。实际采下一格，库存增加一块。工具未采满的回执仍包含坐标与前后方块，重采样后仍能从任务状态读取。 |
| 零库存取材、垫高和复跟 | `--layered-resupply-probe` 先让玩家登上高台。伙伴没有泥土，观察自身附近的两个候选格，取材期间接收一句插话，入包后再绑定两个垫脚位。 | 独立协议玩家读回两块取材格和两次落块。两次入包解锁后继，插话得到实际答复，续行仍关联原委托。两次精确站位和扣料均得到结算，路径可达后恢复同一次跟随。 |
| 垫高后仍有高差 | `--layered-follow-probe` 预备两块泥土，高台与最后的垫脚位仍相差两格。 | 落块和站位均成功，原跟随继续受阻。玩家下来一格后，同一个跟随工作号恢复，叫停后收到实际退出回执。 |
| 渡水、聊天和无路 | `--water-probe` 在低一格的水道上检验持续跟随、干岸叫停、固定目标反向过水和密闭目标。 | 跟随期间可发言。普通移动按原工作号对照起步距离、实际位移、到岸脚位和干地读回。密闭目标留下本次无路原因及末次位置。 |

复测时在同一份证据中记录玩家消息、入轮、实际发言、动作接纳与读回时刻。这样可以分别定位通信等待、模型耗时和游戏动作耗时。

固定响应的两处开口场景可在 `playtest.cjs` 的 `--gap-group-probe` 后加 `low` 或 `off`。复用同一构建和场地分别运行，两局的 `player-feedback.json` 都记录实际送模档位、原消息、投递工作和玩家端首反馈耗时。

明确范围的两局还从首次送模摘要取出对应墙面的开口尺寸与泥土库存。在 `player-feedback.json` 中，`candidates` 关联原候选编号，`materials` 给出所需、已有及短缺数量。可将候选展开的坐标与游戏实际放置回执逐格比较。

## 目标绑定与定向回归

### 观察与响应的分段时序

构建 `dfy_mc_plugin_partner_tests` 后，运行固定响应和受控游戏桥接的定向用例。

```powershell
ctest --test-dir build/rebuild/windows-tests -C Debug -V -R '^plugins\.mc_partner_revision_response-timing$'
```

用玩家消息号 2 串起原话、首答实发和首次移动接纳。第一段移动在消息 3 的模型响应期间按原工作号读回抵达。消息 3 的实际回复在两段移动都完成前送达。第二段仍归原任务和原请求，完工后的发言以独立送达回执核对。

`-V` 打印 Trace 路径和五段相对耗时。起点采用宿主 Trace 中的原话投影，动作采用桥接接纳和实际抵达的回执，发言采用 `sent=true` 的桥接回执。夹具仅检查因果顺序，耗时用于查看本次回放。 [断言](../../tests/mc-companion/native-world.cjs#L73)

固定响应的 `--gap-group-probe` 另从独立玩家发出“帮我把墙上的缺口补好”计到该玩家收到伙伴的私聊。此场景原话未指定哪处开口，确认两处是否都补是有效反馈。该局证据目录的 `player-feedback.json` 保存原话、玩家端单调时钟的收发样本、耗时与判定，完成核对后附上原消息号、送模回合和游戏发言工作号。用 `node --test tests/mc-companion/player-feedback.test.cjs` 核对五秒边界，原话已明确时的重复追问、空泛应答和截尾采样分别结算。

若从构建盘运行时宿主在送模前超时或无法创建 Trace，可把相同的可执行文件和插件包复制到本机临时目录运行该夹具。

```powershell
$build = (Resolve-Path 'build/rebuild/windows-tests').Path
$fixture = New-Item -ItemType Directory (Join-Path $env:TEMP ('dfy-response-timing-' + [Guid]::NewGuid().ToString('N')))
$package = Join-Path $fixture.FullName 'mc.companion'
Copy-Item -LiteralPath "$build/tests/Debug/dfy_mc_plugin_partner_tests.exe" -Destination $fixture.FullName
Copy-Item -LiteralPath "$build/plugins/mc/Debug/mc.companion" -Destination $package -Recurse
node .\tests\mc-companion\native-world.cjs (Join-Path $fixture.FullName 'dfy_mc_plugin_partner_tests.exe') `
  $package (Join-Path $fixture.FullName 'runs') partner-revision-response-timing
```

### 绕墙与「垫上来」回归

构建 `dfy_mc_plugin_partner_tests` 后运行下列定向用例。固定响应使用受控游戏读口和正式插件、队列与回合。用 CTest 的 `-V` 查看各场景的 `tests/mc-partner/world-*/trace/events.jsonl`，按消息号、任务修订和原工作号查回执。

```powershell
ctest --test-dir build/rebuild/windows-tests -C Debug --output-on-failure -R '^(mc\.partner_observe|plugins\.mc_partner_revision_(navigation(-mixed|-restart)?|layered(-blocked)?|repair-plan|attention))$'
```

下表中的场景名省略 `plugins.mc_partner_revision_` 前缀。绕墙和垫高共用按原号核对前台接纳、唯一退出、分层结算和后继放行的断言。被跳过的节点不得出现前台动作回执。恢复跟随时，新执行段仍归属原逻辑工作号。[共用回执断言](../../tests/mc-companion/native-world.cjs#L12)

| 现场问题与追溯入口 | 要守住的行为 | 定向回归 |
| --- | --- | --- |
| 补墙途中说「现在绕着这个墙跑两圈」。任务切换见 `9cf0e97`，计圈见 `7e18a5e`。[固定原话](../../tests/mc-companion/native-world.cjs) | 旧采掘按原号退出，保留已拾取的一块泥土。新任务重新核验墙和四个站位，单条路线只在实际退出后唤醒子 Agent。 | `navigation` 核对任务切换。`mc.partner_observe` 核对站位、闭环和半圈计数。 |
| 绕行与普通移动串联。计划合并见 `a537ea4`，在途回执见 `1546ce4`。 | 9 个检查点齐全但路线仍在途时，后继移动继续等待。 | `navigation-mixed` 保留到达起点、绕两圈、后继移动三层。 |
| 「中途重新绕」，见 `451b1f7`。[固定原话](../../tests/mc-companion/native-world.cjs) | 旧路线带一圈按原号退出，旧追问撤下。新修订沿原墙从零开始，完成后恢复原跟随。 | `navigation-restart` 先返回仍在途的停止回执，再返回原号退出。 |
| 「你可以垫上来」后计划被拒却进入等待，见原始基线 `run-CA2yMm` 的回合 8、9。[历史回放](../../tests/mc-companion/replay-follow-climb-baseline.cjs#L43) | 合法的放置和移动节点可接纳。无效计划在修订额度用完后明确结算。 | `layered` 验证合法计划接纳。`repair-plan` 验证两次拒绝后正常结算回合。 |
| 高台掉队后请求垫上来，见同一基线的跟随工作 `1.240`、`1.267`、`1.276`、`1.315`。[历史回放](../../tests/mc-companion/replay-follow-climb-baseline.cjs#L22) | 受阻和恢复沿用原跟随身份。垫高每次放置或移动按原号结算。中途站位失败时保留已有方块，跳过依赖步骤。 | `attention` 覆盖异常与恢复。`layered` 和 `layered-blocked` 分别覆盖四层完成和第一步移动受阻。后者的站位失败由夹具注入。 |

`run-CA2yMm` 的原件由历史回放脚本按指纹核对，包括 `host/trace/events.jsonl`、`host/game-actions.jsonl` 和 `console.log`。绕墙的早期 Paper 对照从体验根目录下的 `evidence/mc-context-aafea37-mws05jz6/comparison.json` 追溯，现场工作号查该索引指向的运行记录。[历史对照记录](../开发计划/MC伙伴开发计划.md)

**Paper 验证。** 绕墙的 Paper 探针从上述对照索引追溯。实际验收核对脚位经过墙两侧和两端、返回起点，以及重开时从起点重新跑。垫高的两种场地使用表中的 `--layered-resupply-probe` 与 `--layered-follow-probe`。复盘时沿同一个跟随工作号检查受阻、判定可达、恢复与实际退出，另用采掘、放置及移动回执核对已经发生的效果。[垫高探针](../../tests/mc-companion/playtest-check.cjs#L202)

### 指向操作回归

```powershell
ctest --test-dir build/rebuild/windows-tests -C Debug --output-on-failure -R '^plugins\.mc_partner_revision_(pointed.*|direct-place(-stale)?)$'
```

| 场景 | 核对项 |
| --- | --- |
| 敲掉石块上的泥土 | 视线命中石块时拒绝直接挖石和挖石计划，只允许通过核验的泥土目标。 |
| 原木追问后续接合成 | 其他聊天仍可回应，玩家指明后用原要求续接。方块挖掉但原工作仍在途时，合成继续等待。原号退出确认入包后，核对合成消耗一根原木并产出四块木板。未入包时保留挖掘实效，跳过合成。 |
| 缺口选项与旧答复 | `direct-place` 核对原问题在答复前保持等待，匹配答复只放行原修订获选格。`direct-place-stale` 在更换任务后送达同一句答复，原问题仍为已撤销状态，旧格无游戏工作。 |

`run-JKvHIw` 的历史故障可用原始 Trace 离线回放会话 52 的回合 11 和 36。旧门上下格见 Trace 第 244 行，发言称未找到见第 254 行。原话候选在第 1973 行读到，随后观察覆盖原读回，第 2026 行绑定失败。新回归用同一组门坐标检验合并，再用 `--gap-probe` 验证实际游戏观察和固定模型绑定。

用下方命令将模式换成 `--follow-probe` 可运行边走边聊的固定响应。两次发言分别通过显式工具和最终文本投递。

工程回归可在准备好的**独立 Paper 夹具**中运行模式 `--wall-probe`。沿用探针的 Java、Paper、Node 与素材设置，把 `DFY_MC_TEST_ROOT` 指向隔离目录，加载固定模型的 `dfy_mc_playtest` 和当前插件包。协议玩家离开原缺口后，核对错误候选被拦下、原缺口补齐、门洞在批准前保持两格为空、批准后读回门的上下两格。输出中的 `DFY_TRACE` 和同目录的 `game-actions.jsonl` 提供复盘材料。

```powershell
node .\tests\mc-companion\playtest.cjs .\build\rebuild\windows-tests\tests\Debug\dfy_mc_playtest.exe .\build\rebuild\windows-tests\plugins\mc\Debug\mc.companion --wall-probe
```

同一墙体夹具支持三种 ASK 验证，替换命令末尾的模式即可。每次单独启动一个本地 Paper 实例。协议玩家收到一次实际询问，按呈现的编号答复“靠河那段，留木门”，再确认原门洞候选。

| 模式 | 核对的路径 |
| --- | --- |
| `--ask-direct-probe` | 本体发 ASK 并把结果投到插件入箱，整局无主 Agent 模型回合。 |
| `--ask-main-probe` | 到件唤醒主 Agent，固定后端先调用 `ask` 选择游戏，再调用 `mail_reply` 转发原答案。 |
| `--ask-main-manual-probe` | 两封信都等待 `/mail review`，随后使用同一主 Agent 路径。 |

三种模式均核对后续实际送模上下文保留共同目标和原答复。协议玩家独立读回原墙未覆盖、缺格已补，以及批准后的上下门格。Trace 可按事件身份、ASK 编号、模型运行和游戏工作号逐项核对。

## 服务端事实与采掘

### 两种圆石来源

在已准备好的专用测试服停止时运行 `./tests/mc-companion/observer/build.ps1`。此脚本使用同一 JDK 和服务器自带的依赖，输出只读观察 JAR 到该实例。再运行 `node tests/mc-companion/origins.cjs`。测试控制台负责准备两个专用角色的物资和一个目标方块，观察插件只登记游戏事实。

重建试玩场地的交物观察端时，向同一脚本传 `-ServerName playtest-1.21.4`。观察端按同一世界的实体 UUID 对照生存丢物、入场、合堆、实际拾取人与其背包读回。工作回执保留观察流和序号，可以从服务端文件追溯投物的来源。

铁镐破坏后的服务端候选须与真实入世界的实体 UUID 对应，玩家主动丢物另有独立来源。两份圆石在场时关联客户端的物品网络编号。另用徒手实际破坏作零掉落负例。每次服务器启动使用独立观察流和从 1 开始的序号；`origins.json` 和 `no-drop.json` 分别保存两段结果。

### G04a 真实合堆与分取

重建观察 JAR 后运行 `node tests/mc-companion/pickups.cjs`。在专用场地分别验证两份独立掉落只捡自采、两份合堆后全取、合堆后两人各取一块。为了稳定进入指定分支，夹具控制台摆放已经真实生成的实体并移动角色；未替换物品、修改合堆半径或注入拾取事件。分取时令角色背包实际只剩一块容量。

观察插件记录合堆双方、拾取者、事前库存、游戏报告的地面余量及下一 tick 的地面和库存读回。客户端独立记录库存及实际收到的拾取通知。三个 JSON 文件各有两端证据。完整取走后可确认自采 1；两人分取后范围为 0～1。对原样重发及删除中间事实另作离线断言。

在完整取走的分支，同一批服务端事件还用于两次回放。分别把合堆或拾取的读回提前到原事件之前，保留实体身份、数量和收取人，均须得到归属未知。11 月 24 日独立圆石服 `run-SN59PZ` 已复核三种实收和两次倒序回放。

### G04b 返程持有量

运行 `node tests/mc-companion/return.cjs`。角色原有 5 块，在会合区外接收来源已确认的混合堆 2 块，从实际数量为 7 的单堆丢出 1 块，然后由 Mineflayer 控制真实角色步行回河边。测试控制台只能通过观察端的采样命令读取指定角色同一时点的位置、库存与堆叠数量，普通玩家不能调用。成功回执同时保存出发和到达两端的独立读数。到场有 6 块，自采入包曾确认 1，当前能证明实带 0～1；删去途中丢物证据则明确未核实。

### G05 游戏侧只读桥接

运行 `node tests/mc-companion/bridge-world.cjs`。以真实独立角色开启短名绑定的 Windows 本地管道。每条连接只接收一条有界 `state.read` 请求，回复回显原请求编号，给出当前出生代次、角色、维度、位置、圆石总数和距最近服务端信号的时长。库存总数未作来源归属。撤销后读回空世界，关闭桥接后连接失败，写方法不进入游戏。

### G08 游戏侧查看

运行 `node tests/mc-companion/owner-chat.cjs` 和 `node tests/mc-companion/inspect.cjs`。前者核对绑定玩家原话、来源和游标；后者在真实游戏里发出委托，并以私有本机管道请求查看。测试开场把角色放在河边，随后她通过实际寻路抵达山脚，视线读到圆石。负例覆盖“先别去”、旧世界、替换目的地和重复受理；旁路观察与客户端挖掘调用共同核对零采掘。此项仅验证游戏侧执行与回读。

### 正式应用和有界采掘

在独立测试服已关停时，运行 `node tests/mc-companion/player-session.cjs <dfy_mc_game_visit_tests.exe> <固定场景测试包目录> <变体>`。固定场景包位于构建目录的 `tests/mc-companion/scenario/Debug/mc.companion`，构建目标为 `dfy_mc_scenario_plugin`。不加变体执行正式查看。`skip`、`tamper` 分别验证模型仅声称完成和替换参数。`decline` 在游戏中拒绝。`approve-game` 和 `approve-center` 分别验证两个入口的授权、原游戏接单与相冲突的迟到答复。`lost-receipt` 在游戏接单后丢回执，宿主只能回查；`lost-send` 在转交前断线，查明尚未接单后用原身份重投一次。

另运行 `node tests/mc-companion/inspect.cjs mine` 检查游戏侧的一块授权，验收未经接单、超量、旧世界、真实工具装备、实际采掘和重复回执。客户端动作返回后，独立观察端读到原玩家破坏及候选产出。运行 `node tests/mc-companion/inspect.cjs revoke` 验证开始前撤销保持零采掘。以上与入包或返程判定分别取证。

同一正式入口的 `pickup-one` 检查一块自采与 5 块旧库存，`collect-16` 检查 16 个独立来源。`return-16` 在河边读到库存 21、自采实带 16；`return-14` 从零旧库存开始，在返程途中通过**独立夹具**实际扣掉 2 块，应显示实带 14、数量不足。实际移动触发只读观察端在下一 tick 读取位置和库存。固定异常样本可用 `node --test plugins/mc/tests/custody.test.cjs` 验证旧位置、错角色、错世界及混合库存范围。

### G14 探索受阻分析

查看行动期间，MC 适配器按游戏物理更新采样，把角色位置和八格视线内命中的方块各自映射到四格见方的区域。区域编号代表本次探索的采样粒度。角色必须实际离开并再进入才算一次返回；三次原地位置回报无法触发询问。缺块、位置校正、超过一秒的采样停顿或窗口容量耗尽时重新建立窗口。

宿主读取配对的 `search.progress` 用途，先核对世界、角色、查看消息号与同一连续窗口。三次返回仍有新增区域时直接继续；连续没有新增时再读一次，新的游戏采样仍无进展才询问原动作。游戏侧直接按目标和寻路器最近的结果／重算原因答复，移动可继续。只有后续新的可见区域才能标记探索恢复。普通 `state.read` 保持原结构。终端 `/companion status` 展示依据、问题、答复和验证；本步不调整游戏路线，也不弹出玩家审批。

用 `dfy_companion_review_tests` 运行 `app.review_exploring`、`app.review_blocked`、`app.review_recheck`、`app.review_disconnect`、`app.review_gap`。使用真实 DLL、正式宿主、固定游戏轨迹和固定模型，原始消息及判定保存在各测试目录的 `review.txt`。正常轨迹与受阻轨迹走相同区域，只改变实际看到的表面。`mc.exploration` 单独验证采样计数。真实回环服的 `inspect.cjs` 定向验证移动期间按原询问取得路线答复，并核对零采掘。

## 录制回放与诊断

### 动作调度和目标绑定基线

在已有 Debug 构建上核对本地的 `run-L5G5AB`、`run-LdgI0H` 原始记录。

```powershell
node .\tests\mc-companion\replay-action-baseline.cjs .\build\rebuild\windows-tests\bin\Debug\dafeiyu-cli.exe D:\DaFeiYu-MC-Test\evidence
```

脚本核对原件指纹、玩家原话、采掘结果、取消前置步骤与未绑定放置。可独立重跑的模型回合使用原录制响应，依赖外部控制或决策截止的路径按原 Trace 断言。

「跟随中挖一格」与「取材后补四格」的后续基线可传入两局证据目录：

```powershell
node .\tests\mc-companion\replay-action-baseline.cjs .\build\rebuild\windows-tests\bin\Debug\dafeiyu-cli.exe <run-FX9QKV目录> <run-rg8RdZ目录>
```

分别核对原跟随工作号、挖掘后的实际入包、取材确认过期或观察被新事件中断，以及两局均无放置回执。可独立重跑的六轮使用录制模型响应。外部事件导致的回合退出以原 Trace 与游戏回执为准。

### 实机故障基线 run-4VDQ2M

历史采样使用 `19f070c`。对现行构建，将原始证据目录交给提供离线回放的 `dafeiyu-cli.exe`。仓库记录校验指纹与复现断言，原始模型请求、回复和游戏记录保存在体验目录。

```powershell
node .\tests\mc-companion\replay-playtest-baseline.cjs .\build\rebuild\windows-tests\bin\Debug\dafeiyu-cli.exe D:\DaFeiYu-MC-Test\evidence\run-4VDQ2M
```

工具核对 `host/trace/events.jsonl`、`host/game-actions.jsonl` 和 `console.log` 的原件。正式离线回放器用录制的模型响应和工具回执重跑 14 轮，逐次比较送模上下文、工具目录、调用及结果。游戏侧效果由原动作回执与控制台交叉核对。

| 审查项 | 基线证据 |
| --- | --- |
| 任务状态 | 子回合 3 和 11 共三次提交 `revision=1`，实际上下文和回执为 `revision=0`，共同目标始终为空。 |
| 工具范围 | 子回合 7 用错 `ask_player` 名称，实际目录里有该能力。子回合 12 调用未入目录的 `move`；`place` 下一轮才进入目录，整局没有提出放置调用。 |
| 跟随和位置 | 子回合 6 显式停止仍为 `in_range` 的工作 `1.67`。同轮按消息 5 观察时，原玩家位置和现场读到的实时位置已经不同。 |
| 确认等待 | 一个问题实际呈现两次，分别带 `649` 和 `1`。随后采集确认 `802` 等待期间，17:36:28 的「我给你了啊」在原确认过期后才入子回合 11，17:36:45 收到发言。子回合 10 回放重现 `source_denied`。游戏没有收到采集或放置工作。 |

## 真实模型场景登记

**仅记录，不执行。** 这些场景供记录真实玩家对自然语言理解的预期。工程验收使用固定模型响应和独立游戏读回，成功率只计可控回归。河边原场地的泥土在 `(3,-60,0)`、`(4,-60,0)`，橡木在 `(5,-60,1)`。[固定响应验收场地](#固定响应验收场地) · [MC 伙伴开发计划](../开发计划/MC伙伴开发计划.md)

| 原始场景或玩家原话 | 预期与记录边界 |
| --- | --- |
| 同模型、同场地的「把你旁边那个木门拆下来，装到我指的这个缺口」 | 配置的 `thinking` 布尔值默认关闭。对照资料记录思考模式、原洞口、首次观察、首次有效动作、完工及发言耗时。提示词和场地修订另行记录。 |
| 「我指的这块是什么，你旁边又有什么？」「把这根原木挖下来做成四块木板」 | 玩家指向与伙伴自身视角各有来源。实物应可查到原格采掘、原木入包、原料消耗、四块木板和单次完工发言。 |
| 「从旁边取一块泥土，在你旁边垫一步，位置你选」 | 区分获准选位、真实取材与落块。提出更换材料时，仍可推进的原步骤与依赖答复的步骤分别记录。 |
| 高台掉队后的「你挖俩方块垫一下」「我在上面等你」「不用跟了」 | 记录插话期间已有材料、两次实际入包、原任务放置与站位。若已能汇合，依据当前高差和距离判断，终点查原跟随的实际退出。 |
| 2×2 缺口旁保留门洞，受阻后「把刚才剩下的补上」 | 一格被临时阻挡时保留已补格和欠缺数。续补后核对原门洞、实际剩余格和库存。 |
| 两个竖向开口的「把这两处缺口都补了」「把缺口补好」「两边都补上吧」 | 记录是否需要澄清、答复关联的原事项、获准的格集合、实际扣料和实放量。 |
| 负坐标草方块上的「挖你脚下的泥土」 | 关注脚格、实际材质、落脚保护。授权修订为可采草方块后，目标应可追溯至同一格及安全站位。 |
| 「你跟着我走」「到哪了」，指着第一处缺口说「过来帮我把墙的这个缺口填上」后走向门洞 | 记录边走边答、转弯停走时的原跟随，以及伙伴观察的是发话处还是玩家新位置。实效包括第一处墙格、保留门洞与材料余量。 |

记录中保留原话、可定位的玩家消息号、子回合、工作号、时间及 `DFY_TRACE` 路径。结论限于当时场地和确有读回的游戏事实。[日志审阅与离线回放](构建与运行说明.md#trace-审阅与回放)
