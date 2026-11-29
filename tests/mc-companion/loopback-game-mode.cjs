const assert = require('node:assert/strict');
const { randomUUID, createHash } = require('node:crypto');
const { once } = require('node:events');
const { setTimeout: delay } = require('node:timers/promises');
const fs = require('node:fs');
const path = require('node:path');
const { query } = require('./bridge-world.cjs');
const { until } = require('./players.cjs');

// 复核游戏原始模式/无效值经客户端解析后的表现，并分别从正式只读及进食管道测量实际操作。
// 步骤：建立原玩家和原工作 → 逐次切换游戏状态 → 玩家询问及明确委托 → 比较源包、回执和使用包计数。
async function checkGameMode(server,actor,bot,guest,config,root) {
  const Item = require('prismarine-item')(server.registry), slot = 36+actor.heldItemSlot;
  actor.inventory.updateSlot(slot,new Item(server.registry.itemsByName.bread.id,2));
  actor.updateFood(13);
  await until(() => bot.heldItem?.name === 'bread' && bot.food === 13,'伙伴收到初始面包和饥饿值');
  const generation = (await query(config.channel,{id:'world',version:1,method:'state.read'})).state.generation;
  const controller = randomUUID().replaceAll('-',''), base = {version:1,key:config.bridgeKey};
  let cursor = 0, uses = 0;
  const used = () => ++uses;
  const listen = () => query(config.channel,{...base,id:'listen',method:'partner.listen',controller,generation,after:cursor});
  // 确认实际来宾发出原话，再沿同一工作号等到本次读取或进食退出。
  async function invoke(question,skill,args) {
    const incoming = once(bot._client,'playerChat',{signal:AbortSignal.timeout(3000)});
    guest.chat(question); await incoming;
    const batch = (await listen()).inbox;
    cursor = batch.latest;
    assert.equal(batch.messages.find(m => m.sequence === cursor).text,question);
    const id = randomUUID(), context = {generation,controller,order:cursor};
    const check = method => query(config.channel,{...base,method,id,context,skill,arguments:args ?? {sourceMessage:cursor}});
    let action = (await check('partner.begin')).action;
    const end = performance.now()+7000;
    while (!action.exited && performance.now()<end) { await delay(80); action = (await check('partner.read')).action; }
    assert.ok(action.exited);
    return {question,work:id,order:cursor,result:action.result};
  }
  actor._client.on('use_item',used);
  const rounds = [];
  try {
    assert.equal((await listen()).inbox.execution.state,'ready');
    for (const [value,expected] of [[0,'survival'],[1,'creative'],[2,'adventure'],[7,'unknown']]) {
      const arrived = once(bot._client,'game_state_change',{signal:AbortSignal.timeout(3000)});
      if (value === 7) actor._client.write('game_state_change',{reason:'change_game_mode',gameMode:7});
      else actor.setGameMode(value);
      await arrived;
      const first = uses;
      const observed = await invoke('你现在是什么游戏模式？','observe',{mode:'world_conditions'});
      const observationUses = uses-first;
      const meal = value ? await invoke('请你自己吃一个面包','eat_bread') : null;
      rounds.push({value,expected,clientMode:bot.game.gameMode,observationUses,uses:uses-first,
        currentMode:observed.result.gameMode ?? null,observeWork:observed.work,meal,food:actor.food,stock:actor.inventory.slots[slot]?.count ?? 0});
      fs.writeFileSync(path.join(root,'game-mode.json'),JSON.stringify({version:bot.version,rounds},null,2));
    }
    for (const row of rounds) {
      assert.equal(row.currentMode?.value,row.expected);
      assert.equal(row.observationUses,0);
      assert.equal(row.uses,0);
      if (row.meal) assert.deepEqual([row.meal.result.meal.state,row.stock,row.food],['not_attempted',2,13]);
    }
  } finally { actor._client.removeListener('use_item',used); }
}

// 让真实来宾询问本人模式并明确委托进食，同时验收新旧 DLL、桥接、原始包及服端库存。
// 步骤：控制服端人物模式 → 核对只读问答 → 单独发送进食命令 → 对照原工作、使用次数、库存和饥饿。
async function checkGameModeDll(server,actor,bot,ask,root,pkg,scenario,alternateBridge) {
  const {modes,answers,unknown,first,other,eat} = require('./game-mode-scenes.cjs');
  const Item = require('prismarine-item')(server.registry), bread = server.registry.itemsByName.bread.id;
  const slot = 36+actor.heldItemSlot, legacyBridge = scenario === 'game-mode-dll-old-bridge';
  const packets = [], rounds = [];
  let stage = '';
  const stock = () => ({count:actor.inventory.slots[slot]?.count ?? 0,food:actor.food});
  // Flying Squid 缺少进食规则；只有收到伙伴实际使用包后才由受控服务端发出扣量、完成与饥饿包。
  function onUse({hand,sequence}) {
    packets.push({name:'use_item',hand,sequence});
    if (!['stable','switch'].includes(stage)) return;
    assert.equal(hand,0);
    const before = stock();
    if (stage === 'switch') actor.setGameMode(1);
    setTimeout(() => {
      actor.inventory.updateSlot(slot,before.count > 1 ? new Item(bread,before.count-1) : null);
      actor._client.write('entity_status',{entityId:actor.id,entityStatus:9});
      actor.updateFood(Math.min(20,before.food+5));
    },80);
  }
  const onBlock = () => packets.push({name:'block_place'});
  const onRelease = ({status}) => { if (status === 5) packets.push({name:'release'}); };
  // 等正式客户端收到指定模式包和原始测试物资，其中无效 7 会被 Mineflayer 显示成生存。
  async function prepare(value) {
    const arrived = once(bot._client,'game_state_change',{signal:AbortSignal.timeout(3000)});
    if (value === 7) actor._client.write('game_state_change',{reason:'change_game_mode',gameMode:value});
    else actor.setGameMode(value);
    await arrived;
    actor.inventory.updateSlot(slot,new Item(bread,2));
    actor.updateFood(13);
    await until(() => bot.heldItem?.name === 'bread' && bot.heldItem.count === 2 && bot.food === 13,'游戏伙伴收到模式、面包与饥饿');
    assert.equal(bot.game.gameMode,modes[value] ?? 'survival');
  }
  // 同时检查玩家实收和原工作信箱，统计服务端真正收到的包，并记录实际库存与饥饿。
  async function check(question,answer,skill,useCount,reason) {
    const before = stock(), start = packets.length;
    const turn = await ask(question,answer);
    const after = stock(), wire = packets.slice(start);
    const messages = fs.readFileSync(path.join(root,'trace','events.jsonl'),'utf8').trim().split('\n').map(JSON.parse);
    const action = messages.find(e => e.kind === 'mail.received' && e.category === 'mc.partner.action' && e.body.order === turn.order && e.body.skill === skill);
    assert.ok(action?.body.bridgeWork);
    const result = action.body.result;
    if (reason) assert.equal(result.reasonCode,reason);
    assert.equal(wire.filter(p => p.name === 'use_item').length,useCount);
    assert.equal(wire.some(p => p.name === 'block_place'),false);
    assert.deepEqual(after,useCount ? {count:before.count-1,food:Math.min(before.food+5,20)} : before);
    rounds.push({...turn,stage,work:action.body.bridgeWork,result,wire,before,after});
    return result;
  }
  actor._client.on('use_item',onUse);
  actor._client.on('block_place',onBlock);
  actor._client.on('block_dig',onRelease);
  try {
    for (const value of [0,1,2,3,7]) {
      await prepare(value);
      stage = 'query';
      const observed = await check(value%2 ? other:first,legacyBridge ? unknown:answers[value] ?? unknown,'observe',0);
      if (legacyBridge) assert.equal(observed.gameMode,undefined);
      else assert.equal(observed.gameMode.value,modes[value] ?? 'unknown');
      stage = value === 0 && !legacyBridge ? 'stable' : 'denied';
      const answer = legacyBridge ? '当前桥接没有确认支持生存进食，我没有使用面包。' : value === 0 ?
        '吃了一块面包，主手库存和饥饿值都核对过了。' : value === 7 ? '还没有可信的本人模式读数，我没有使用面包。':'我当前不在生存模式，没有使用面包。';
      const reason = legacyBridge ? 'meal_policy_unavailable':value === 0 ? null:value === 7 ? 'bread_mode_unknown':'bread_requires_survival';
      const meal = await check(eat,answer,'eat_bread',stage === 'stable' ? 1:0,reason);
      assert.equal(meal.status,stage === 'stable' ? 'done':'blocked');
      if (meal.meal) assert.equal(meal.meal.state,stage === 'stable' ? 'verified':'not_attempted');
    }
    if (!legacyBridge) {
      await prepare(0);
      stage = 'switch';
      const interrupted = await check(eat,'进食期间游戏模式变过，已经使用了一次，还不能确认吃成。','eat_bread',1,'bread_unconfirmed');
      assert.deepEqual([interrupted.status,interrupted.meal.state,interrupted.meal.startMode.value,interrupted.meal.endMode.value],
        ['blocked','partial','survival','creative']);
      assert.deepEqual([interrupted.meal.handAfter,interrupted.meal.stockAfter,interrupted.meal.foodAfter,interrupted.meal.useFinished],[1,1,18,true]);
      assert.equal(rounds.at(-1).wire.filter(p => p.name === 'release').length,1);
    }
    const sha = file => createHash('sha256').update(fs.readFileSync(file)).digest('hex');
    const bridgeDir = alternateBridge ?? path.join(__dirname,'../../plugins/mc/bridge');
    fs.writeFileSync(path.join(root,'game-mode-dll.json'),JSON.stringify({scenario,version:bot.version,node:process.version,
      server:require('flying-squid/package.json').version,client:require('mineflayer/package.json').version,
      dll:sha(path.resolve(pkg,'dfy_mc_companion.dll')),bridge:sha(path.resolve(bridgeDir,'eat-bread.cjs')),rounds},null,2));
  } finally {
    actor._client.removeListener('use_item',onUse);
    actor._client.removeListener('block_place',onBlock);
    actor._client.removeListener('block_dig',onRelease);
  }
}

module.exports = {checkGameMode,checkGameModeDll};
