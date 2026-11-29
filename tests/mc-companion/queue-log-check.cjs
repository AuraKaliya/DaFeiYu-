const assert = require('node:assert/strict');
const fs = require('node:fs');
const {join} = require('node:path');
const {execFileSync} = require('node:child_process');

// 把第一项保持在途，按真实清空或替换操作决定哪一项实际抵达。
function fixture(root, scenario) {
  const active=join(root,'queue-active'), replacement=join(root,'queue-replacement');
  // 依据原工作和实际控制帧推进在途移动。
  // 步骤：登记派发 → 读回或中断 → 保存实际抵达的工作。
  return (method,id,context,skill,args)=>{
    assert.equal(skill,'move');
    if (method==='partner.begin') {
      assert.ok(args.x===1 || args.x===3,'已撤销的第二项不能派发');
      fs.writeFileSync(args.x===1 ? active : replacement,id);
      return {...context,skill,exited:false,result:{}};
    }
    const original=id===fs.readFileSync(active,'utf8');
    if (original && method==='partner.stop')
      return {...context,skill,exited:true,result:{status:'interrupted'}};
    if (!original || (scenario.endsWith('clear') && fs.existsSync(join(root,'queue-edited')))) {
      fs.writeFileSync(join(root,'queue-ended'),id);
      return {...context,skill,exited:true,result:{status:'done',arrived:true,position:{x:original ? 1 : 3,y:64,z:1}}};
    }
    return {...context,skill,exited:false,result:{}};
  };
}

// 分别按在途、未派发和替换后的原工作核对最终结果。
function check(cli,root,scenario) {
  const active=fs.readFileSync(join(root,'queue-active'),'utf8'), replace=scenario.endsWith('replace');
  const base=['--log-query',join(root,'user','logs'),'--type','plugin.mc.companion'];
  const read=args=>execFileSync(cli,args,{encoding:'utf8'}).trim().split('\n').map(JSON.parse);
  const {instance,pluginInstance}=read([...base,'--work',active])[0].record;
  // 核对指定原工作的查询覆盖与物理行。
  const query=work=>{
    const rows=read([...base,'--instance',instance,'--pluginInstance',String(pluginInstance),'--work',work]);
    assert.equal(rows.pop().matched,rows.length);
    assert.ok(rows.every(r=>r.file && r.line && r.record.work===work));
    return rows.map(r=>r.record);
  };
  const original=query(active);
  assert.equal(original.filter(r=>r.event==='action.accepted').length,1);
  assert.equal(original.filter(r=>r.event==='action.stop_requested').length,Number(replace));
  assert.equal(original.at(-1).content.status,replace ? 'interrupted' : 'done');
  const skipped=query(active.replace(/\.1$/,'.2'));
  assert.deepEqual(skipped.map(r=>[r.event,r.content.reason,r.content.effect]),[['action.refused',replace ? 'replaced' : 'cleared','none']]);
  if (replace) {
    const next=query(fs.readFileSync(join(root,'queue-replacement'),'utf8'));
    assert.deepEqual(next.map(r=>r.event),['action.accepted','action.finished']);
    assert.equal(next.at(-1).content.motion.x,3);
  }
}
module.exports={fixture,check};
