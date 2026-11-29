const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

// 用四条独立玩家原话驱动正式 Bridge 和 DLL，只替换主手使用与服务端回包。
function mealTransport(bot) {
  const scenes = [
    {question:'你饿了，吃一块面包吧。',answer:'吃了一块面包，主手库存和饥饿值都核对过了。',status:'done'},
    {question:'你饿了，吃一块面包吧。',answer:'吃了一块面包，主手库存和饥饿值都核对过了。',status:'done'},
    {question:'我有面包可以吃吗？',answer:'要我吃一块面包的话，请明确告诉我。',status:'blocked'},
    {question:'请你自己吃一个面包',answer:'主手面包少了一块，饥饿值变化还没收到确认。',status:'blocked',partial:true},
  ];
  const slots = Array(46).fill(null);
  let uses = 0, partial = false;
  bot.isAlive = true;
  bot.quickBarSlot = 0;
  bot.game.gameMode = 'survival';
  bot._client.emit('game_state_change',{reason:'change_game_mode',gameMode:0});
  bot.registry.itemsByName = {bread:{id:5,stackSize:64}};
  bot.inventory = {slots,hotbarStart:36,inventoryStart:9,inventoryEnd:45,items:() => slots.filter(Boolean)};
  Object.defineProperty(bot,'heldItem',{get:() => slots[36]});
  // 模拟真实主手消费的异步回包，最后一轮故意只返回库存与使用通知。
  bot.activateItem = () => {
    ++uses;
    bot.usingHeldItem = true;
    setTimeout(() => {
      slots[36] = slots[36].count > 1 ? {...slots[36],count:slots[36].count-1} : null;
      bot._client.emit('set_slot',{windowId:0,slot:36});
      bot.usingHeldItem = false;
      bot._client.emit('entity_status',{entityId:bot.entity.id,entityStatus:9});
      if (!partial) {
        bot.food = Math.min(20,bot.food+5);
        bot._client.emit('update_health',{food:bot.food,health:20});
      }
    },60);
  };
  bot.deactivateItem = () => { bot.usingHeldItem = false; };
  return {scenes,
    // 第一轮给两块面包，最后一轮换独立场景。中间两轮沿用原库存。
    prepare(scene) {
      partial = scene.partial === true;
      if (scene === scenes[0] || partial) { slots[36] = {type:5,name:'bread',count:2}; bot.food = 13; }
      bot._client.emit('update_health',{food:bot.food,health:20});
    },
    // 两个独立明确委托及一个部分案例各使用一次；询问保持零次消费。
    check(root) {
      assert.equal(uses,3);
      const mail = fs.readFileSync(path.join(root,'trace','events.jsonl'),'utf8').trim().split('\n').map(JSON.parse)
        .filter(row => row.kind === 'mail.received');
      const exits = mail.filter(row => row.category === 'mc.partner.action' && row.body.skill === 'eat_bread');
      assert.deepEqual(exits.map(({body}) => [body.order,body.result.meal.state,body.effect]),
        [[2,'verified',2],[3,'verified',2],[4,'not_attempted',1],[5,'partial',3]]);
      for (const exit of exits) {
        const accepted = mail.find(row => row.category === 'mc.partner.motion' && row.body.status === 'accepted' &&
          row.body.action.bridgeWork === exit.body.bridgeWork);
        assert.ok(accepted && accepted.seq < exit.seq);
      }
    },
  };
}

module.exports = {mealTransport};
