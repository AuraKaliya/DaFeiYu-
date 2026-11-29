const directions = new Map([['north',[0,-1]],['south',[0,1]],['west',[-1,0]],['east',[1,0]]]);

// 在本人脚格附近检查已加载方块，逐对核对床头尾，仅以完整的最近床为示例。
// 步骤：遍历固定窗口 → 读取同色同向两半 → 单独统计完整床和未能配对的床格 → 保留覆盖及未知危险。
function restSurvey(bot,environment) {
  const center = bot.entity.position.floored(), radius = 4, vertical = 2;
  const key = p => [p.x,p.y,p.z].join(',');
  const cells = new Map(), beds = [];
  const result = {observation:environment.id,generation:environment.generation,dimension:environment.dimension,
    source:'client.blockStates',center,radius,vertical,cells:405,unknownCells:0,complete:0,fragments:0,nearest:null,fragment:null,danger:'unknown'};
  if (typeof bot.isABed !== 'function' || ![center.x,center.y,center.z].every(Number.isSafeInteger))
    throw Object.assign(new Error('当前角色或床方块判读不可用'),{code:'rest_unavailable'});
  for (let x=-radius;x<=radius;++x) for (let y=-vertical;y<=vertical;++y) for (let z=-radius;z<=radius;++z) {
    const point = center.offset(x,y,z);
    const outside = Number.isInteger(bot.game.minY) && Number.isInteger(bot.game.height) &&
      (point.y < bot.game.minY || point.y >= bot.game.minY+bot.game.height);
    const block = outside ? null : bot.blockAt(point,false);
    if (!block?.name) { cells.set(key(point),null); ++result.unknownCells; continue; }
    if (!bot.isABed(block)) { cells.set(key(point),false); continue; }
    const props = block.getProperties?.() ?? {};
    const bed = {point,block:block.name,part:['foot','head'].includes(props.part) ? props.part:null,
      facing:directions.has(props.facing) ? props.facing:null,occupied:typeof props.occupied === 'boolean' ? props.occupied:null};
    cells.set(key(point),bed);
    beds.push(bed);
  }
  beds.sort((a,b) => a.point.distanceTo(center)-b.point.distanceTo(center));
  for (const bed of beds) {
    const offset = directions.get(bed.facing), sign = bed.part === 'head' ? -1:1;
    const other = offset && bed.part ? cells.get(key(bed.point.offset(sign*offset[0],0,sign*offset[1]))) : undefined;
    if (other && other.block === bed.block && other.facing === bed.facing && other.part === (bed.part === 'foot' ? 'head':'foot')) {
      if (bed.part === 'foot') ++result.complete;
      const [foot,head] = bed.part === 'foot' ? [bed,other]:[other,bed];
      result.nearest ??= {block:bed.block,foot:foot.point,head:head.point,facing:bed.facing,footOccupied:foot.occupied,headOccupied:head.occupied};
    } else {
      ++result.fragments;
      const reason = !offset || !bed.part ? 'unreadable' : other === undefined ? 'outside' : other === null ? 'unloaded':'unpaired';
      result.fragment ??= {block:bed.block,cell:bed.point,part:bed.part,facing:bed.facing,reason};
    }
  }
  return result;
}

module.exports = {restSurvey};
