const assert = require('node:assert/strict');
const { until } = require('./players.cjs');
const { query } = require('./bridge-world.cjs');

// 用普通服端和受控的服端反应分别检验原始使用、玩家物品及饥饿，所有读写均走回环协议。
// 步骤：布置两块主手面包 → 观测未补包的原生结果 → 核对两次独立饥饿恢复、非委托及部分证据。
async function checkMeal(server, actor, bot, config, ask) {
  const Item = require('prismarine-item')(server.registry);
  const bread = server.registry.itemsByName.bread.id, slot = 36+actor.heldItemSlot;
  const packets = [], rounds = [];
  let mode = 'native';
  // 单独读取服端原槽与饥饿，不从客户端业务回执复制验收数字。
  const reading = () => ({count:actor.inventory.slots[slot]?.count ?? 0,food:actor.food});
  // 固定服端仅在标记的场景回应主手实际使用，未启用时保持 Flying Squid 的原生处理。
  function onUse({hand,sequence}) {
    packets.push({packet:'use_item',mode,hand,sequence});
    if (mode === 'native') return;
    assert.equal(hand,0);
    const before = reading();
    assert.equal(actor.inventory.slots[slot]?.name,'bread');
    const complete = mode === 'fixed_complete' || mode === 'fixed_player_slot';
    const direct = mode === 'fixed_player_slot';
    setTimeout(() => {
      const write = actor._client.write;
      // 对照同一版本支持的两种库存包。服端原槽照常扣量，只替换发往本人的槽同步编码。
      if (direct) actor._client.write = function(name,packet) {
        if (name === 'set_slot' && packet.windowId === 0 && packet.slot === slot)
          return write.call(this,'set_player_inventory',{slotId:actor.heldItemSlot,contents:packet.item});
        return write.call(this,name,packet);
      };
      try { actor.inventory.updateSlot(slot,before.count > 1 ? new Item(bread,before.count-1) : null); }
      finally { actor._client.write = write; }
      actor._client.write('entity_status',{entityId:actor.id,entityStatus:9});
      if (complete) actor.updateFood(Math.min(20,before.food+5));
    },150);
  }
  // 记录原始取消使用包，确认原生无反应时客户端确实释放输入。
  const onDig = ({status}) => { if (status === 5) packets.push({packet:'release',mode}); };
  // 保持同一真实服务器与连接，重置对照组的独立物资和饥饿值。
  async function setScene(count, food) {
    actor.inventory.updateSlot(slot,new Item(bread,count));
    actor.updateFood(food);
    await until(() => bot.heldItem?.name === 'bread' && bot.heldItem.count === count && bot.food === food,'客户端收到原始面包与饥饿值');
  }
  // 每轮从真实玩家发起，比较原始包数量、收件答复、服端独立读数与角色回执。
  async function run(scene, question, answer, state, expected, uses) {
    mode = scene;
    const first = packets.length, before = reading();
    const sample = await ask(question,answer);
    const after = reading(), wire = packets.slice(first);
    assert.deepEqual(after,expected);
    assert.equal(sample.meal.state,state);
    assert.equal(wire.filter(p => p.packet === 'use_item').length,uses);
    if (mode === 'native') assert.equal(wire.filter(p => p.packet === 'release').length,1);
    rounds.push({serverMode:mode,before,after,packets:wire,...sample});
  }
  // 在当前玩家原话上换一个工作号重提，沿原工作号读回，并验证服端没有收到第二次使用。
  async function retry(original) {
    const {controller,generation,order} = original, first = packets.length;
    const request = {version:1,key:config.bridgeKey,method:'partner.begin',id:'meal-retry.'+order,
      context:{controller,generation,order},skill:'eat_bread',arguments:{sourceMessage:order}};
    assert.ok((await query(config.channel,request))?.action);
    const duplicate = (await query(config.channel,{...request,method:'partner.receipt'})).action;
    assert.deepEqual(duplicate.result.meal.original,{controller,work:original.work});
    assert.equal(duplicate.result.reasonCode,'bread_already_attempted');
    assert.equal(duplicate.result.meal.attempted,false);
    const receipt = (await query(config.channel,{...request,method:'partner.receipt',id:original.work})).action;
    assert.deepEqual(receipt.result.meal,original.meal);
    assert.equal(packets.length,first);
    original.duplicate = {work:request.id,reason:duplicate.result.reasonCode,originalWork:original.work,originalState:receipt.result.meal.state};
  }
  actor._client.on('use_item',onUse);
  actor._client.on('block_dig',onDig);
  try {
    const order = '你饿了，吃一块面包吧。', success = '吃了一块面包，主手库存和饥饿值都核对过了。';
    await setScene(2,13);
    await run('native',order,'已经尝试吃面包，还没收到完成、库存或饥饿的确认。','unconfirmed',{count:2,food:13},1);
    await retry(rounds.at(-1));
    await run('fixed_complete',order,success,'verified',{count:1,food:18},1);
    await run('fixed_player_slot',order,success,'verified',{count:0,food:20},1);
    await run('fixed_complete','我有面包可以吃吗？','要我吃一块面包的话，请明确告诉我。','not_attempted',{count:0,food:20},0);
    await setScene(1,13);
    await run('fixed_missing_health','请你自己吃一个面包','主手面包少了一块，饥饿值变化还没收到确认。','partial',{count:0,food:13},1);
    await retry(rounds.at(-1));
    return {slot,server:require('flying-squid/package.json').version,client:require('mineflayer/package.json').version,rounds};
  } finally {
    actor._client.removeListener('use_item',onUse);
    actor._client.removeListener('block_dig',onDig);
  }
}

module.exports = { checkMeal };
