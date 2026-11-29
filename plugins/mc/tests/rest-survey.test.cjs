const assert = require('node:assert/strict');
const test = require('node:test');
const { Position } = require('./test-position.cjs');
const { restSurvey } = require('../bridge/rest-survey.cjs');
const { observationInput } = require('../bridge/partner-observe.cjs');

// 以同一张负坐标地图测试床状态，不提供行走、看向、交互或入睡方法。
function fixture() {
  const center = new Position(-1,64,-1), cells = new Map(), reads = [];
  const key = p => [p.x,p.y,p.z].join(',');
  const bot = {entity:{position:center},game:{minY:-64,height:384},isABed:b => ['red_bed','blue_bed'].includes(b.name),
    blockAt(p,extra) { assert.equal(extra,false); reads.push(key(p)); return cells.has(key(p)) ? cells.get(key(p)) : {name:'air'}; }};
  const set = (x,z,value) => cells.set(key(center.offset(x,0,z)),value);
  const bed = (part,facing,occupied,name = 'red_bed') => ({name,getProperties:() => ({part,facing,occupied})});
  const read = () => restSurvey(bot,{id:'query',generation:'world',dimension:'overworld'});
  return {set,bed,read,reads,center};
}

test('水平九格和垂直五格仅扫描一次，完整床按床头尾去重并给出较近的一张',() => {
  const {set,bed,read,reads,center} = fixture();
  set(0,1,bed('foot','east',false)); set(1,1,bed('head','east',true));
  set(2,2,bed('head','west',false,'blue_bed')); set(3,2,bed('foot','west',false,'blue_bed'));
  const result = read();
  assert.equal(reads.length,405); assert.equal(new Set(reads).size,405);
  assert.deepEqual([result.complete,result.fragments,result.unknownCells,result.danger],[2,0,0,'unknown']);
  assert.deepEqual(result.nearest,{block:'red_bed',foot:center.offset(0,0,1),head:center.offset(1,0,1),facing:'east',footOccupied:false,headOccupied:true});
});

test('尚未加载、窗口边缘以及不相容的颜色或朝向都是未成对的床格',() => {
  for (const [x,other,expected,fragmentCount] of [[0,null,'unloaded',1],[4,false,'outside',1],
    [0,{name:'stone'},'unpaired',1],[0,{name:'blue_bed',getProperties:() => ({part:'head',facing:'east'})},'unpaired',2],
    [0,{name:'red_bed',getProperties:() => ({part:'head',facing:'north'})},'unpaired',2]]) {
    const {set,bed,read} = fixture();
    set(x,0,bed('foot','east',false));
    if (other !== false) set(x+1,0,other);
    const result = read();
    assert.deepEqual([result.complete,result.nearest,result.fragments,result.fragment.reason,result.unknownCells],
      [0,null,fragmentCount,expected,other === null ? 1:0]);
  }
});

test('已加载未见床、缺图和不可读的床属性保留各自证据；拒绝改中心或附加操作',() => {
  const {set,read} = fixture();
  assert.deepEqual([read().complete,read().unknownCells],[0,0]);
  set(0,0,null); set(1,0,{name:'red_bed'});
  assert.deepEqual([read().unknownCells,read().fragment.reason],[1,'unreadable']);
  assert.deepEqual(observationInput({mode:'rest'}),{mode:'rest'});
  assert.throws(() => observationInput({mode:'rest',around:'player'}));
});
