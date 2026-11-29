const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');

const modes = ['survival','creative','adventure','spectator'];
const answers = ['服务端最近确认我在生存模式。','服务端最近确认我在创造模式。','服务端最近确认我在冒险模式。','服务端最近确认我在旁观模式。'];
const unknown = '还没有可信的本人模式读数。';
const first = '你现在是什么游戏模式？', other = '你现在是生存还是创造？', eat = '请你自己吃一个面包';

// 固定传输单独设置服务端包和客户端显示，包含旧桥接缺少可选读数、询问闲置以及未授权消费。
function gameModeTransport(bot,world) {
  let uses = 0;
  bot.activateItem = () => { ++uses; };
  const denied = {skill:'eat_bread',status:'blocked'};
  const scenes = [
    {question:first,answer:unknown},
    {question:other,value:0,answer:answers[0]},
    {question:first,value:1,answer:answers[1]},
    {question:eat,...denied,answer:'我当前不在生存模式，没有使用面包。'},
    {question:first,value:2,answer:answers[2]},
    {question:other,value:3,answer:answers[3]},
    {question:first,value:7,answer:unknown},
    {question:eat,...denied,answer:'还没有可信的本人模式读数，我没有使用面包。'},
    {question:other,legacy:true,answer:unknown},
  ];
  return {scenes,
    // 无效包保留 Mineflayer 的生存显示；必须以真实模式源得出未知。
    prepare(scene) {
      if (scene.value !== undefined) {
        bot.game.gameMode = modes[scene.value] ?? 'survival';
        bot._client.emit('game_state_change',{reason:'change_game_mode',gameMode:scene.value});
      }
      if (scene.legacy) world.gameMode = () => undefined;
    },
    // 逐轮核对原始游戏技能、未知字段和非生存委托，问答全程没有实际使用包。
    check(root) {
      assert.equal(uses,0);
      const row = fs.readFileSync(path.join(root,'trace','events.jsonl'),'utf8').trim().split('\n').map(JSON.parse)
        .filter(e => e.kind === 'mail.received' && e.category === 'mc.partner.action' && e.body.skill === 'eat_bread');
      assert.deepEqual(row.map(e => [e.body.order,e.body.result.reasonCode,e.body.result.meal.attempted]),
        [[5,'bread_requires_survival',false],[9,'bread_mode_unknown',false]]);
    },
  };
}

module.exports = {gameModeTransport,modes,answers,unknown,first,other,eat};
