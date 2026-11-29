const { pathfinder } = require('mineflayer-pathfinder');
const { partnerService } = require('./partner.cjs');

// 将用户设置里的语义地标复制为有限的游戏坐标，不接受模型给出的任意落点。
function landmarks(input = {}) {
  if (!input || typeof input !== 'object' || Array.isArray(input) || Object.keys(input).length > 16)
    throw new Error('无效地标目录');
  const result = new Map();
  for (const [id, place] of Object.entries(input)) {
    if (!/^[a-z][a-z0-9-]{0,23}$/.test(id) || !place || typeof place.label !== 'string' || !place.label.trim() ||
      place.label.length > 32 || typeof place.dimension !== 'string' || !place.dimension || place.dimension.length > 128 ||
      ![place.x, place.y, place.z].every(Number.isSafeInteger) || Math.abs(place.x) > 30000000 ||
      Math.abs(place.z) > 30000000 || Math.abs(place.y) > 2048) throw new Error('无效地标');
    if ([...result.values()].some(entry => entry.label === place.label)) throw new Error('地标名称重复');
    result.set(id, { label: place.label, dimension: place.dimension, x: place.x, y: place.y, z: place.z });
  }
  return result;
}

// 建立正式伙伴执行器，控制释放只在原执行器的所有工作确已退出时确认。
// 步骤：绑定原角色与寻路器 → 签发一次接管 → 等待退出 → 复制原接管回执。
function partnerConnection(bot,world,inbox,places,owner,witness) {
  bot.loadPlugin(pathfinder);
  const partner = partnerService(bot,world,inbox,places,owner,witness);
  let release, closing;
  const close = () => closing ??= partner.close();
  // 一次接管只关联原游戏代次，重投不覆盖首个来源或再次停止。
  function releaseControl(generation, order = 0) {
    if (world.read()?.generation !== generation || (release && release.generation !== generation))
      throw new Error('接管的游戏绑定已失效');
    if (!release) {
      const record = { generation, order, phase: 'requested' };
      release = record;
      close().then(() => { record.phase = 'released'; }, () => { record.phase = 'unconfirmed'; });
    }
    return { ...release };
  }
  return { partner, releaseControl, close,
    // 当前出生仅能读取自己的接管结果。
    controlReceipt(generation) { return release?.generation === generation ? {...release} : null; },
    // 执行器关闭后，新请求不能重新获得当前角色。
    execution() { return {mode:'partner',state:release?.phase ?? (closing ? 'unavailable':'ready')}; },
  };
}
module.exports = { landmarks,partnerConnection };
