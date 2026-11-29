const { test } = require('node:test');
const assert = require('node:assert/strict');
const { EventEmitter } = require('node:events');
const { observeWorld } = require('../bridge/world.cjs');
const { observationInput } = require('../bridge/partner-observe.cjs');
const { trackWorldConditions } = require('../bridge/world-conditions.cjs');

// 通过真实世界代次入口控制地图切换、出生及服务端包，公共天气属性故意设成污染值。
function fixture() {
  const bot = Object.assign(new EventEmitter(),{_client:new EventEmitter(),player:{uuid:'00112233-4455-6677-8899-aabbccddeeff'},
    game:{dimension:'overworld'},entity:{id:4,position:{x:0,y:60,z:0}},inventory:{items:() => []},isRaining:true});
  const world = observeWorld(bot);
  const read = () => world.conditions('work',world.read()?.generation);
  const send = (method,packet) => bot._client.emit(method,packet);
  return {bot,world,read,send};
}

// 没有源包时保留未知，只接受本地图实际收到的时刻、服务端目标频率和不同天气信号。
test('world conditions report independent original packets and times before the first spawn', () => {
  const f = fixture();
  assert.deepEqual(f.read().clock,{state:'unknown'});
  assert.deepEqual(f.read().rain,{state:'unknown'});
  f.send('login',{worldState:{name:'minecraft:overworld'}});
  f.send('update_time',{time:[0,12400],tickDayTime:false});
  f.send('set_ticking_state',{tick_rate:10,is_frozen:true});
  f.send('game_state_change',{reason:'start_raining',gameMode:0});
  f.send('game_state_change',{reason:'rain_level_change',gameMode:0.25});
  f.bot.emit('spawn');
  const sample = f.read();
  assert.deepEqual([sample.level,sample.clock.dayTick,sample.clock.tickDayTime,sample.ticking.targetTicksPerSecond,sample.ticking.frozen],
    ['minecraft:overworld',12400,false,10,true]);
  assert.deepEqual([sample.rain.active,sample.rainLevel.value,sample.thunderLevel.state],[true,0.25,'unknown']);
  f.send('game_state_change',{reason:2,gameMode:0});
  assert.equal(f.read().rain.active,false);
  assert.deepEqual(f.read().clock,sample.clock);
  assert.deepEqual(f.read().rainLevel,sample.rainLevel);
  f.send('update_time',{time:[2147483647,-1],tickDayTime:true});
  assert.equal(f.read().clock.dayTick,Number(((1n<<63n)-1n)%24000n));
  assert.deepEqual(observationInput({mode:'world_conditions'}),{mode:'world_conditions'});
  assert.throws(() => observationInput({mode:'world_conditions',radius:1}));
  f.world.close();
  assert.equal(f.bot._client.listenerCount('set_ticking_state'),0);
});

// 同维度换图、下界、重复出生及断线均隔离旧样本；读不到天气强度时保留未知。
test('world conditions do not carry overworld precipitation into another map or dimension', () => {
  const f = fixture(), initial = f.world.read().generation;
  f.send('game_state_change',{reason:'start_raining',gameMode:0});
  f.bot.emit('respawn');
  f.send('respawn',{worldState:{name:'server:second'}});
  f.bot.emit('spawn');
  assert.throws(() => f.world.conditions('work',initial));
  assert.deepEqual([f.read().level,f.read().rain.state],['server:second','unknown']);
  f.bot.game.dimension = 'the_nether';
  f.send('respawn',{worldState:{name:'minecraft:the_nether'}});
  f.send('game_state_change',{reason:7,gameMode:0.8});
  f.send('update_time',{time:[0,13700],tickDayTime:true});
  f.bot.emit('respawn'); f.bot.emit('spawn');
  const nether = f.read();
  assert.deepEqual([nether.weatherScope,nether.clock.dayTick,nether.rainLevel.state],['outside_overworld',13700,'unknown']);
  f.bot.emit('spawn');
  assert.equal(f.read().clock.state,'unknown');
  f.bot.emit('end');
  assert.throws(f.read);
  f.world.close();
});

// 当前时刻每次只来自时间包；长时间没有新包时提供原报告，冻结或较慢服务器也不作墙钟外推。
test('an old time packet remains separate from the configured server tick rate', () => {
  const bot = {_client:new EventEmitter(),game:{dimension:'overworld'}};
  let at = 100;
  const track = trackWorldConditions(bot,() => at);
  track.spawn('map');
  const read = () => track.read('w','map','actor','server:world');
  bot._client.emit('update_time',{time:[0,12300],tickDayTime:true});
  at += 5000;
  assert.equal(read().clock.state,'reported');
  ++at;
  assert.deepEqual([read().clock.state,read().clock.dayTick,read().ticking.state],['old_report',12300,'unknown']);
  bot._client.emit('set_ticking_state',{tick_rate:5,is_frozen:false});
  bot._client.emit('game_state_change',{reason:7,gameMode:1});
  assert.deepEqual([read().clock.dayTick,read().rain.state,read().rainLevel.value],[12300,'unknown',1]);
  bot._client.emit('update_time',{time:[0,12400],tickDayTime:false});
  assert.deepEqual([read().clock.state,read().clock.dayTick,read().ticking.targetTicksPerSecond],['reported',12400,5]);
  track.close();
});

// 只有新地图的原始模式包可授权放置。无效模式不能借用客户端默认生存，切出再返回会改变修订号。
test('placement mode follows the active map and remembers a round trip through creative', () => {
  const f = fixture();
  f.bot.game.gameMode = 'survival';
  const read = () => f.world.placementMode(f.world.read()?.generation);
  assert.deepEqual(read(),{value:'unknown'});
  f.send('login',{worldState:{name:'minecraft:overworld',gamemode:'survival'}});
  f.bot.emit('spawn');
  const first = read();
  assert.deepEqual([first.value,first.source],['survival','login']);
  f.send('game_state_change',{reason:'change_game_mode',gameMode:1});
  assert.deepEqual(read(),{value:'unknown'});
  f.bot.game.gameMode = 'creative';
  assert.equal(read().value,'creative');
  f.bot.game.gameMode = 'survival';
  f.send('game_state_change',{reason:3,gameMode:0});
  assert.ok(read().revision > first.revision);
  f.send('game_state_change',{reason:3,gameMode:7});
  assert.deepEqual(read(),{value:'unknown'});
  f.send('respawn',{worldState:{name:'server:second',gamemode:'survival'}});
  assert.deepEqual(read(),{value:'unknown'});
  f.bot.emit('spawn');
  assert.equal(read().source,'respawn');
  f.bot.emit('end');
  assert.deepEqual(f.world.placementMode(first.generation),{value:'unknown'});
  f.world.close();
});
