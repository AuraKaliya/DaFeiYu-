const { once } = require('node:events');

// 核对 1.21.4 注册表的碰撞面范围；越格活塞头及一格半高的栅栏仍在扫描覆盖内。
function knownShape(box) {
  return Array.isArray(box) && box.length === 6 && box.every(Number.isFinite) && [0,1,2].every(axis =>
    box[axis] >= -0.25 && box[axis] < box[axis+3] && box[axis+3] <= (axis === 1 ? 1.5 : 1.25));
}

// 用已加载方块的实际碰撞盒顶面与本人足底求交；共边或共点的面没有承托面积。
// 步骤：限定足底和相邻高度 → 记录未读格与每格一个接触面 → 按覆盖区分单格、多格和缺证。
function supportFaces(bot, motion) {
  if (motion?.state !== 'sampled' || motion.onGround === null) return {state:'unknown'};
  if (!motion.onGround) return {state:'off_ground'};
  const feet = bot.entity.position, halfWidth = bot.physics?.playerHalfWidth;
  if (!feet || ![feet.x,feet.y,feet.z].every(n => Number.isFinite(n) && Math.abs(n) < 29999999) ||
      !Number.isFinite(halfWidth) || halfWidth <= 0 || halfWidth > 0.5) return {state:'unknown'};
  const tolerance = 1e-7, contacts = [];
  let unknownCells = 0;
  for (let x = Math.floor(feet.x-halfWidth-0.25); x <= Math.floor(feet.x+halfWidth+0.25); ++x) {
    for (let z = Math.floor(feet.z-halfWidth-0.25); z <= Math.floor(feet.z+halfWidth+0.25); ++z) {
      for (let y = Math.ceil(feet.y-1.5-tolerance); y <= Math.floor(feet.y+tolerance); ++y) {
        const block = bot.blockAt(feet.clone().set(x,y,z),false);
        if (!block || !/^[a-z0-9_]{1,80}$/.test(block.name ?? '') ||
            !Array.isArray(block.shapes) || !block.shapes.every(knownShape)) { ++unknownCells; continue; }
        const box = block.shapes.find(([x0,,z0,x1,y1,z1]) =>
          feet.x+halfWidth > x+x0 && feet.x-halfWidth < x+x1 && feet.z+halfWidth > z+z0 && feet.z-halfWidth < z+z1 &&
          Math.abs(feet.y-(y+y1)) <= tolerance);
        if (box) contacts.push({cell:{x,y,z},block:block.name,box:[...box]});
      }
    }
  }
  const state = !contacts.length ? 'unconfirmed' : contacts.length === 1 && !unknownCells ? 'contact' : 'candidates';
  return {state,source:'client.blockShapes',physicsAtMs:motion.sampledAtMs,feet:{x:feet.x,y:feet.y,z:feet.z},halfWidth,unknownCells,contacts};
}

// 只在玩家查询时等待下一次物理刻并同步看脚底，超时和替换身体后保留未知。
// 步骤：绑定原实体 → 等待可取消的有界物理刻 → 核对原工作、代次及同刻运动 → 交付只读碰撞面。
async function readSupport(bot, world, id, generation, signal) {
  const body = bot.entity, timeout = AbortSignal.timeout(250);
  let tick = true;
  try { await once(bot,'physicsTick',{ signal:AbortSignal.any([signal,timeout]) }); }
  catch (error) {
    if (signal.aborted || !timeout.aborted) throw error;
    tick = false;
  }
  const vitals = world.vitals(id,generation);
  vitals.support = tick && body === bot.entity ? supportFaces(bot,vitals.motion) : {state:'unknown'};
  return vitals;
}

module.exports = { readSupport };
