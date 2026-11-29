const { test } = require('node:test');
const assert = require('node:assert/strict');
const { EventEmitter } = require('node:events');
const { trackSelfVitals } = require('../bridge/self-vitals.cjs');
const { observeShore } = require('../bridge/shore.cjs');
const { Position } = require('./test-position.cjs');
const { observationInput } = require('../bridge/partner-observe.cjs');

// 使用可控的出生代次和协议包核对来源，保留公共氧气属性作为旁人污染的对照。
function fixture() {
  const bot = Object.assign(new EventEmitter(), { _client: new EventEmitter(), entity: { id: 17 }, game: { dimension: 'overworld' },
    player: { uuid: '00112233-4455-6677-8899-aabbccddeeff' }, oxygenLevel: 20,
    registry: { entitiesByName: { player: { metadataKeys: ['flags','air_supply'] } } } });
  let at = 1000;
  let world = 'a';
  const vitals = trackSelfVitals(bot,() => world,() => at);
  return { bot, vitals, read: () => vitals.read('inspect',world), advance: ms => { at += ms; }, spawn: () => { world = 'b'; },
    air: (entityId,value,key = 1) => bot._client.emit('entity_metadata',{ entityId, metadata: [{ key,value }] }),
    health: (health,food) => bot._client.emit('update_health',{ health,food }) };
}

// 旁人空气变化和无关元数据不刷新本人读数，查询时保留生命及空气各自的原采样。
test('self vitals only use packets for the current body and named air field', () => {
  const f = fixture();
  f.air(18,24);
  f.air(17,900,0);
  assert.deepEqual([f.read().health,f.read().air],[{ state:'unknown' },{ state:'unknown' }]);
  f.health(23.5,14);
  f.air(17,-8);
  const sample = f.read();
  assert.deepEqual([sample.actor,sample.entityId,sample.health.points,sample.health.food,sample.air.ticks],
    [f.bot.player.uuid,17,23.5,14,-8]);
  f.air(18,300);
  assert.deepEqual(f.read().air,sample.air);
  assert.deepEqual(f.read().health,sample.health);
  assert.equal(observationInput({ mode:'vitals' }).mode,'vitals');
  assert.throws(() => observationInput({ mode:'vitals', around:'player' }),{ code:'observe_vitals_parameters' });
});

// 按本人最近物理刻读取接地与垂直速度，逾时、传送或换实体后等待新刻。
// 步骤：核对独立字段和来源 → 隔离过期与失效的读数 → 关闭后检查监听归还。
test('motion keeps its physics tick and body across repeated vitals reads', () => {
  const f = fixture(), unknown = { state:'unknown' };
  const tick = (ground, y) => {
    f.bot.entity.onGround = ground;
    f.bot.entity.velocity = { y };
    f.bot.emit('physicsTick');
  };
  assert.deepEqual(f.read().motion,unknown);
  tick(false,-0.5);
  const falling = { state:'sampled', source:'client.physicsTick', sampledAtMs:1000, onGround:false, verticalBlocksPerTick:-0.5 };
  assert.deepEqual(f.read().motion,falling);
  f.advance(250);
  assert.deepEqual(f.read().motion,falling);
  f.advance(1);
  assert.deepEqual(f.read().motion,unknown);
  tick(true,NaN);
  assert.deepEqual([f.read().motion.onGround,f.read().motion.verticalBlocksPerTick],[true,null]);
  tick(undefined,0);
  assert.deepEqual([f.read().motion.onGround,f.read().motion.verticalBlocksPerTick],[null,0]);
  tick(undefined,Infinity);
  assert.deepEqual(f.read().motion,unknown);
  for (const event of ['forcedMove','mount','death']) {
    tick(true,0);
    f.bot.emit(event);
    assert.deepEqual(f.read().motion,unknown);
  }
  f.bot.physicsEnabled = false;
  tick(true,0);
  f.bot.physicsEnabled = true;
  assert.deepEqual(f.read().motion,unknown);
  tick(true,0);
  f.bot.vehicle = {id:31};
  assert.deepEqual(f.read().motion,unknown);
  f.bot.emit('mount');
  f.bot.emit('forcedMove');
  tick(false,-0.5);
  assert.deepEqual(f.read().motion,unknown);
  f.bot.vehicle = null;
  f.bot.emit('dismount');
  assert.deepEqual(f.read().motion,unknown);
  tick(true,0);
  assert.equal(f.read().motion.onGround,true);
  f.bot.entity = { id:17 };
  assert.deepEqual(f.read().motion,unknown);
  tick(true,0);
  f.spawn();
  assert.deepEqual(f.read().motion,unknown);
  tick(false,0.2);
  assert.equal(f.read().motion.verticalBlocksPerTick,0.2);
  f.vitals.close();
  assert.deepEqual(f.bot.eventNames(),[]);
});

// 在真实采样顺序中替换脚底碰撞盒，验证边缘候选、半砖和未加载格。
// 步骤：等待本轮游戏物理刻 → 核对单格与多格接触 → 缺少地形或接地时保留不确定性。
test('support uses foot overlap with loaded collision faces on the requested tick', async () => {
  const { readSupport } = require('../bridge/self-support.cjs');
  const f = fixture(), bot = f.bot, blocks = new Map();
  bot.physics = { playerHalfWidth:0.3 };
  bot.entity.onGround = true;
  bot.entity.position = new Position(-0.5,63.5,0.5);
  bot.blockAt = p => blocks.has([p.x,p.y,p.z].join()) ? blocks.get([p.x,p.y,p.z].join()) : {name:'air',shapes:[]};
  const slab = {name:'oak_slab',shapes:[[0,0,0,1,0.5,1]]};
  const sample = async () => {
    const pending = readSupport(bot,{vitals:f.vitals.read},'foot','a',new AbortController().signal);
    bot.emit('physicsTick');
    return (await pending).support;
  };
  blocks.set('-1,63,0',slab);
  let support = await sample();
  assert.deepEqual([support.state,support.contacts[0].cell,support.contacts[0].block],['contact',{x:-1,y:63,z:0},'oak_slab']);
  bot.entity.position.x = 0;
  blocks.set('0,63,0',{name:'oak_stairs',shapes:[[0,0,0,1,0.5,1],[0.5,0.5,0,1,1,1]]});
  support = await sample();
  assert.equal(support.state,'candidates');
  assert.equal(support.contacts.length,2);
  blocks.set('-1,63,0',null);
  support = await sample();
  assert.deepEqual([support.state,support.unknownCells,support.contacts.length],['candidates',1,1]);
  blocks.set('-1,63,0',{name:'stone',shapes:[[0,0,0,1,1,1]]});
  bot.entity.position.set(-0.3,63.5,0.5);
  assert.equal((await sample()).state,'unconfirmed');  // 足底只碰到相邻半砖的边线。
  blocks.clear();
  bot.entity.position.set(0.2,64.5,0.5);
  blocks.set('0,63,0',{name:'oak_fence',shapes:[[0.375,0,0.375,0.625,1.5,0.625]]});
  assert.equal((await sample()).contacts[0].block,'oak_fence');
  blocks.clear();
  bot.entity.position.set(0.6,64,0.5);
  blocks.set('1,63,0',{name:'piston_head',shapes:[[-0.25,0.75,0,0.75,1,1]]});
  assert.equal((await sample()).contacts[0].cell.x,1);
  blocks.set('1,63,0',{name:'broken',shapes:[[null]]});
  assert.equal((await sample()).unknownCells,1);
  bot.entity.onGround = false;
  assert.deepEqual(await sample(),{state:'off_ground'});
  const cancel = new AbortController();
  const pending = readSupport(bot,{vitals:f.vitals.read},'foot','a',cancel.signal);
  cancel.abort();
  await assert.rejects(pending,{name:'AbortError'});
  assert.equal(bot.listenerCount('physicsTick'),1);
  const waiting = readSupport(bot,{vitals:f.vitals.read},'foot','a',new AbortController().signal);
  const keepAlive = setTimeout(() => {},300);
  try { assert.deepEqual((await waiting).support,{state:'unknown'}); }
  finally { clearTimeout(keepAlive); }
  assert.equal(bot.listenerCount('physicsTick'),1);
  f.vitals.close();
});

// 观察本人效果的更新、估算耗尽和明确移除，按来源隔离旁人、换身体及未见包的情况。
test('self effects distinguish an applied packet, nominal expiry and explicit removal', () => {
  const f = fixture(), bot = f.bot;
  bot.registry.effects = [{id:0,name:'Speed'},{id:1,name:'Slowness'},{id:2,name:'Haste'}];
  const read = (effect = 'slowness') => f.vitals.read('potion','a',{effect}).effects;
  const apply = (entity,id,amplifier,duration) => bot.emit('entityEffect',entity,{id,amplifier,duration});
  assert.equal(f.read().effects,undefined);
  assert.deepEqual(observationInput({mode:'effects',effect:'slowness'}).options,{effect:'slowness'});
  assert.throws(() => observationInput({mode:'effects',effect:'Slow/Ness'}),{code:'observe_effect_parameters'});
  assert.equal(read('unknown_spell').coverage,'unregistered_name');
  assert.deepEqual(read().entries,[]);
  apply({id:18},1,2,300);
  assert.deepEqual(read().entries,[]);
  apply(bot.entity,1,1,20);
  f.advance(150);
  assert.deepEqual(read().entries[0],{id:1,name:'slowness',state:'observed',source:'entity_effect',sampledAtMs:1000,
    amplifier:1,durationTicks:20,estimatedRemainingTicks:17});
  f.advance(850);
  assert.equal(read().entries[0].state,'expiry_unconfirmed');
  apply(bot.entity,1,0,-1);
  assert.deepEqual([read().entries[0].state,read().entries[0].estimatedRemainingTicks],['observed',null]);
  bot.emit('entityEffectEnd',bot.entity,{id:1});
  assert.deepEqual(read().entries[0],{id:1,name:'slowness',state:'removed',source:'remove_entity_effect',sampledAtMs:2000});
  apply(bot.entity,0,0,100);
  assert.equal(read('speed').entries[0].name,'speed');
  apply(bot.entity,0,-2,100);
  assert.deepEqual(read('speed').entries,[]);
  for (let id = 3; id <= 12; ++id) {
    bot.registry.effects[id] = {id,name:'Effect'+id};
    apply(bot.entity,id,0,100);
  }
  const all = f.vitals.read('list','a',{}).effects;
  assert.deepEqual([all.entries.length,all.omitted,all.entries[0].id],[8,3,12]);
  bot.emit('death');
  bot.isAlive = false;
  assert.equal(read().coverage,'unavailable');
  bot.isAlive = true;
  assert.deepEqual(read().entries,[]);
  apply(bot.entity,1,1,20);
  bot.entity = {id:17};
  assert.deepEqual(read().entries,[]);
  apply(bot.entity,1,1,20);
  f.spawn();
  assert.deepEqual(f.vitals.read('potion','b',{effect:'slowness'}).effects.entries,[]);
  f.vitals.close();
  assert.throws(read,{code:'observe_vitals_unavailable'});
  assert.equal(bot.listenerCount('entityEffect'),0);
});

// 让同一本人的余气包分别遇到干岸、封闭水体和缺失地形，核对纯观察的证据边界。
test('shore evidence separates a dry route, known obstruction and incomplete coverage', () => {
  const f = fixture();
  f.bot.entity.position = new Position(-0.01,-60.000041,0.5);
  const origin = f.bot.entity.position.floored();
  const solid = { name:'stone',boundingBox:'block',shapes:[[0,0,0,1,1,1]] };
  const water = {name:'water',boundingBox:'empty'}, air = {name:'air',boundingBox:'empty'};
  f.bot.blockAt = p => p.equals(origin) ? water : solid;
  const probe = () => assert.fail('sealed or unsampled water requested a route');
  assert.equal(observeShore(f.bot,f.read(),probe).reason,'air_unsampled');
  f.air(17,12);
  const sample = f.read();
  let shore = observeShore(f.bot,sample,probe);
  assert.deepEqual([shore.status,shore.reason,shore.coverage.origin.y,shore.airSampledAtMs],['blocked','sealed_volume',-61,sample.air.sampledAtMs]);
  f.bot.blockAt = p => p.equals(origin) ? water : p.y <= origin.y ? solid : air;
  const route = (from,stands,inside) => {
    assert.equal(from,f.bot.entity.position);
    const target = stands.find(p => p.equals(origin.offset(1,1,0)));
    assert.ok(target && inside(target));
    return {status:'success',path:[target]};
  };
  shore = observeShore(f.bot,sample,route);
  assert.deepEqual([shore.status,shore.stand],['reachable',{x:0,y:-60,z:0}]);
  assert.equal(observeShore(f.bot,{...sample,air:{...sample.air,waterCell:origin.offset(9,0,0)}},probe).reason,'air_location_unconfirmed');
  assert.equal(observeShore(f.bot,sample,() => ({status:'noPath'})).reason,'no_path_in_range');
  assert.equal(observeShore(f.bot,sample,() => ({status:'partial'})).status,'unconfirmed');
  const terrain = f.bot.blockAt;
  f.bot.blockAt = p => p.equals(origin.offset(0,1,1)) ? null : terrain(p);
  assert.equal(observeShore(f.bot,sample,() => ({status:'noPath'})).reason,'terrain_unknown');
});

// 角色替换、出生及维度变化分别隔离历史数据，坏包只撤下对应指标，关闭后释放监听。
test('vital readings stay with their original spawn, entity and dimension', () => {
  const f = fixture();
  f.air(17,280);
  f.health(12,10);
  f.bot.entity = { id:17 };
  assert.equal(f.read().air.state,'unknown');
  f.air(17,100);
  f.spawn();
  assert.equal(f.read().air.state,'unknown');
  assert.throws(() => f.vitals.read('old','a'),{ code:'observe_vitals_unavailable' });
  f.health(19,20);
  f.bot.game.dimension = 'the_nether';
  assert.equal(f.read().health.state,'unknown');
  f.health(12,15);
  f.air(17,50);
  f.health(11,21);
  f.air(17,0.5);
  assert.deepEqual([f.read().health.state,f.read().air.state],['unknown','unknown']);
  f.vitals.close();
  assert.deepEqual(f.bot._client.eventNames(),[]);
  assert.throws(f.read,{ code:'observe_vitals_unavailable' });
});

// 反复耗气和短时正值沿用原记录，只有持续回升才结算，再次耗尽另起一份。
test('air depletion coalesces real packets and confirms recovery before starting another episode', () => {
  const f = fixture();
  f.air(17,4);
  assert.equal(f.read().airEpisode,undefined);
  for (const ticks of [0,-1,-4,1,0]) f.air(17,ticks);
  const original = f.read().airEpisode;
  assert.deepEqual([original.episode,original.phase,original.samples,original.minimumTicks,original.lastTicks],[1,'depleted',5,-4,0]);
  const notice = f.vitals.notice('a',0);
  assert.deepEqual([notice.sequence,notice.airEpisode.phase,notice.airEpisode.samples],[1,'depleted',1]);
  assert.deepEqual(f.vitals.notice('a',0),notice);
  assert.equal(f.vitals.notice('a',1),undefined);
  f.air(18,300);
  assert.deepEqual(f.read().airEpisode,original);
  for (const ticks of [3,3,2]) f.air(17,ticks);
  assert.deepEqual([f.read().airEpisode.phase,f.read().airEpisode.recoveryTicks],['recovering',2]);
  f.air(17,6);
  const recovered = f.read().airEpisode;
  f.air(17,300);
  assert.deepEqual([recovered.episode,recovered.phase,recovered.samples,recovered.minimumTicks,recovered.lastTicks],[1,'recovered',9,-4,6]);
  assert.deepEqual(f.read().airEpisode,recovered);
  assert.deepEqual(f.vitals.notice('a',1).airEpisode,recovered);
  assert.equal(f.vitals.notice('a',2),undefined);
  f.air(17,-1);
  assert.deepEqual([f.read().airEpisode.episode,f.read().airEpisode.samples],[2,1]);
  f.spawn();
  assert.equal(f.read().airEpisode,undefined);
  assert.equal(f.vitals.notice('b',0),undefined);
});
