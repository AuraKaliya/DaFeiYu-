const { test } = require('node:test');
const assert = require('node:assert/strict');
const { EventEmitter } = require('node:events');
const { eatBread, oneBreadOrder } = require('../bridge/eat-bread.cjs');

// 用可控服务包验证当前主手消费和饥饿读回，保留同一条原话以重放不同工作号。
function game(text = '你饿了，吃一块面包吧。') {
  const slots = Array(46).fill(null);
  slots[36] = {name:'bread',type:7,count:2};
  const entity = {id:12}, bot = Object.assign(new EventEmitter(),{entity,quickBarSlot:0,food:13,isAlive:true,game:{gameMode:'survival'},
    registry:{itemsByName:{bread:{id:7,stackSize:64}}},inventory:{slots,hotbarStart:36,inventoryStart:9,inventoryEnd:45},_client:new EventEmitter()});
  Object.defineProperty(bot,'heldItem',{get:() => slots[36+bot.quickBarSlot]});
  let uses = 0, stops = 0, order = 2;
  const claims = new Map();
  const inbox = {get:(_generation,id) => id === order ? {type:'player.message',text} : null,
    itemWork:(_generation,id,claim) => { if (claim && !claims.has(id)) claims.set(id,claim); return claims.get(id); }};
  const world = {read:() => ({generation:'a'}),gameMode:() => ({value:'survival',source:'login',revision:1,sampledAtMs:0}),
    vitals:() => ({actor:'actor',entityId:12,dimension:'overworld',
    readAtMs:Math.floor(performance.now()),health:{state:'sampled',food:bot.food,sampledAtMs:0}})};
  bot.activateItem = () => { ++uses; bot.usingHeldItem = true; };
  bot.deactivateItem = () => { ++stops; bot.usingHeldItem = false; };
  const run = (id = 'one') => {
    const job = {id,abort:new AbortController(),receipt:{generation:'a',order,controller:'controller',result:{}}};
    return {job,done:eatBread(bot,world,inbox,job,{sourceMessage:order},35)};
  };
  const stock = () => { slots[36] = {...slots[36],count:1}; bot._client.emit('set_slot',{windowId:0,slot:36}); };
  const food = () => { bot.food = 18; bot._client.emit('update_health',{food:18,health:20}); };
  const finish = (id = 12) => { if (id === entity.id) bot.usingHeldItem = false; bot._client.emit('entity_status',{entityId:id,entityStatus:9}); };
  return {bot,world,run,stock,food,finish,slots,uses:() => uses,stops:() => stops,next:() => ++order};
}

// 限定为给伙伴本人吃一份普通面包，询问、转交、多个和否定语句均不产生消费授权。
test('one ordinary bread requires a direct player instruction', () => {
  for (const allow of ['你饿了，吃一块面包吧。','请你自己吃一个面包','把手里的面包吃掉吧']) assert.ok(oneBreadOrder(allow),allow);
  for (const deny of ['你能吃面包吗？','给我吃个面包','不要吃面包','先吃两个面包','如果饿了再吃面包','把面包给我'])
    assert.equal(oneBreadOrder(deny),false,deny);
});

// 只有同一身体完成使用、原槽普通面包准确少一且饥饿相符才确认；同一原话不能另号再吃。
test('one message consumes once and requires both game effects and self completion', async () => {
  const g = game(), first = g.run();
  g.finish(13); g.stock(); g.food(); g.finish();
  await first.done;
  assert.deepEqual([first.job.receipt.result.meal.state,g.uses()],['verified',1]);
  await assert.rejects(g.run('new-work').done,{code:'bread_already_attempted'});
  assert.equal(g.uses(),1);
  g.next();
  const second = g.run('new-order');
  second.job.abort.abort();
  await assert.rejects(second.done);
  assert.equal(g.uses(),2);
});

// 部分效果、取消和未满前置分别留证，不能因客户端调用返回而重试原消费。
test('partial or cancelled meals retain evidence and do not resubmit', async () => {
  const g = game(), partial = g.run();
  g.stock(); g.finish();
  await assert.rejects(partial.done,{code:'bread_unconfirmed'});
  assert.equal(partial.job.receipt.result.meal.state,'partial');
  await assert.rejects(g.run('again').done,{code:'bread_already_attempted'});
  const c = game(), active = c.run();
  active.job.abort.abort();
  await assert.rejects(active.done);
  assert.equal(c.stops(),1);
  assert.equal(c.bot._client.listenerCount('entity_status'),0);
  const full = game(); full.bot.food = 20;
  await assert.rejects(full.run().done,{code:'bread_not_hungry'});
  const custom = game(); custom.slots[36].components = [{type:'custom_name'}];
  await assert.rejects(custom.run().done,{code:'bread_not_held'});
  const denied = game('我有面包吗？');
  await assert.rejects(denied.run().done,{code:'bread_order_required'});
  assert.deepEqual([full.uses(),custom.uses(),denied.uses()],[0,0,0]);
});

// 客户端显示为生存也不能代替服务端来源，消费进行中切出再切回同样保留未知归因。
test('a meal requires the active server survival mode before and throughout use', async () => {
  for (const value of ['unknown','creative','adventure','spectator']) {
    const g = game();
    g.world.gameMode = () => ({value});
    await assert.rejects(g.run().done,{code:value === 'unknown' ? 'bread_mode_unknown':'bread_requires_survival'});
    assert.equal(g.uses(),0);
  }
  const g = game(), active = g.run();
  let mode = {value:'creative',source:'change_game_mode',revision:2,sampledAtMs:2};
  g.world.gameMode = () => mode;
  g.bot._client.emit('game_state_change',{reason:3});
  mode = {...mode,value:'survival',revision:3};
  g.bot._client.emit('game_state_change',{reason:3});
  g.stock(); g.food(); g.finish();
  await assert.rejects(active.done,{code:'bread_unconfirmed'});
  const meal = active.job.receipt.result.meal;
  assert.deepEqual([meal.state,meal.startMode.revision,meal.endMode.revision,g.stops()],['partial',1,3,1]);
});

// 采样期间换槽或无关饥饿变化都使归因不完整，后来读到相同终值也不能补成成功。
test('intervening slot and food changes cannot be credited as an unequivocal meal', async () => {
  const g = game(), attempt = g.run();
  g.bot._client.emit('update_health',{food:9});
  g.stock(); g.food(); g.finish();
  await assert.rejects(attempt.done,{code:'bread_unconfirmed'});
  assert.equal(attempt.job.receipt.result.meal.conflict.source,'update_health');
  const c = game(), other = c.run();
  c.bot.quickBarSlot = 1;
  c.bot.emit('heldItemChanged',null);
  c.bot.quickBarSlot = 0;
  c.stock(); c.food(); c.finish();
  await assert.rejects(other.done,{code:'bread_unconfirmed'});
  assert.equal(other.job.receipt.result.meal.conflict.source,'held_item_changed');
});

// 玩家库存专用包的槽号以快捷栏零起算，实际扣除原槽可以提供独立库存证据。
test('direct player inventory packets identify the original hand slot', async () => {
  const g = game(), attempt = g.run();
  g.slots[36] = {...g.slots[36],count:1};
  g.bot._client.emit('set_player_inventory',{slotId:0});
  g.food(); g.finish();
  await attempt.done;
  assert.equal(attempt.job.receipt.result.meal.state,'verified');
});

// 旁槽的临时面包增减不能被最终恢复掩盖，两个协议入口对相同库存统一核对。
test('changes outside the held slot keep separate evidence', async () => {
  const other = game(), conflicting = other.run();
  other.slots[10] = {...other.slots[36]};
  other.bot._client.emit('set_player_inventory',{slotId:10});
  other.slots[10] = null;
  other.bot._client.emit('set_slot',{windowId:0,slot:10});
  other.stock(); other.food(); other.finish();
  await assert.rejects(conflicting.done,{code:'bread_unconfirmed'});
  assert.equal(conflicting.job.receipt.result.meal.conflict.source,'inventory_changed');
});
