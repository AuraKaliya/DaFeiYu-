const assert = require('node:assert/strict');
const { randomUUID } = require('node:crypto');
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

module.exports = {checkGameMode};
