const assert = require('node:assert/strict');
const fs = require('node:fs');
const path = require('node:path');
const {execFileSync} = require('node:child_process');

// 用独立领域回执取得原工作号，再从正式软件日志查该工作接纳、实效和退出。
// 步骤：提取带身份的终态 → 按宿主实例及原工作查询 → 比较业务原因和实际读数。
function check(cli, root, scenario) {
  const trace = fs.readFileSync(path.join(root,'trace','events.jsonl'),'utf8').trim().split('\n').map(JSON.parse);
  const base = ['--log-query',path.join(root,'user','logs'),'--type','plugin.mc.companion','--instance',trace[0].instance];
  const query = args => execFileSync(cli,[...base,...args],{encoding:'utf8'}).trim().split('\n').map(JSON.parse);
  const all = query([]);
  assert.equal(all.pop().matched,all.length);
  const instance = all[0].record.pluginInstance;
  const actions = trace.filter(r=>r.kind==='mail.received' && r.category==='mc.partner.action')
    .map(r=>r.body).filter(f=>f.bridgeWork && f.bridgeExited && f.result && ['move','collect','place','fill_target','craft','route'].includes(f.skill));
  assert.ok(actions.length,scenario);
  for (const action of actions) {
    const rows = query(['--pluginInstance',String(instance),'--work',action.bridgeWork]);
    assert.equal(rows.pop().matched,rows.length);
    assert.ok(rows.every(r=>r.file && r.line && r.record.invocation && r.record.work===action.bridgeWork));
    const events = rows.map(r=>r.record);
    const accepted = events.filter(r=>r.event==='action.accepted');
    assert.equal(accepted.length,1,action.bridgeWork);
    const ends = events.filter(r=>r.event==='action.finished');
    assert.equal(ends.length,1,action.bridgeWork);
    const c = ends[0].content, actual = action.result;
    assert.equal(c.status,actual.status);
    assert.equal(c.reason,actual.reasonCode ?? actual.reason ?? '');
    if (actual.broken!==undefined) assert.equal(c.terrain.broken,actual.broken);
    if (actual.arrived!==undefined) assert.equal(c.motion.arrived,actual.arrived);
    if (actual.route) assert.deepEqual([c.motion.laps,c.motion.checkpoints],[actual.route.laps,actual.route.checkpoints.length]);
    if (actual.cells) assert.equal(c.terrain.placedCells,actual.cells.filter(cell=>cell.status==='placed').length);
    if (actual.placed!==undefined) assert.equal(c.terrain.placed,actual.placed);
    if (actual.craft) assert.deepEqual([c.terrain.consumed,c.terrain.produced],[actual.craft.consumed,actual.craft.produced]);
    if (actual.status==='interrupted') assert.ok(events.some(r=>r.event==='action.stop_requested'));
    assert.equal(accepted[0].invocation,ends[0].invocation);
  }
  if (scenario.endsWith('correction-late')) {
    const original=all.find(r=>r.record.event==='action.exit_unconfirmed').record;
    const lifecycle=query(['--pluginInstance',String(instance),'--work',original.work]).slice(0,-1).map(r=>r.record);
    assert.deepEqual(lifecycle.map(r=>[r.event,r.level]),[['action.accepted','info'],['action.stop_requested','info'],
      ['action.exit_unconfirmed','warn'],['action.fault','error'],['action.recovered','info'],['action.finished','info']]);
    assert.deepEqual([lifecycle.at(-1).content.status,lifecycle.at(-1).content.terrain.broken],['interrupted',1]);
  }
  if (scenario.startsWith('partner-refused-collection')) {
    const declined = all.filter(r=>r.record.event==='action.refused' && r.record.content.reason==='denied');
    assert.equal(declined.length,1);
    assert.equal(declined[0].record.content.action,'gather_ground');
    const original = query(['--pluginInstance',String(instance),'--work',declined[0].record.work]);
    assert.equal(original.pop().matched,1);
    assert.equal(original[0].record.content.effect,'none');
  }
  const skipped = all.filter(r=>r.record.event==='action.refused' && r.record.content.reason==='prerequisite_failed');
  if (scenario.endsWith('-stock') || scenario.endsWith('-blocked') || scenario.endsWith('-no-pickup')) {
    assert.ok(skipped.length,'依赖失败应能查到后继原工作');
    for (const {record} of skipped) {
      const events=query(['--pluginInstance',String(instance),'--work',record.work]);
      assert.equal(events.pop().matched,1);
      assert.equal(events[0].record.content.effect,'none');
    }
  }
}
module.exports={check};
