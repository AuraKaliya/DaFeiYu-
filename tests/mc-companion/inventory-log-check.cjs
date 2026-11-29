const assert = require('node:assert/strict');
const fs = require('node:fs');
const {join} = require('node:path');
const {execFileSync} = require('node:child_process');

// 为原行动交付固定的服端库存、拾取者或进食读数。
function fixture(root, scenario) {
  const refused=scenario.endsWith('refused'), interrupted=scenario.endsWith('interrupted');
  // 由实际接收的工具调用生成一次绑定身份的终态。
  // 步骤：保存桥接原工作 → 按技能与场景给出服端读数 → 交回原回执。
  return (method,id,context,skill,args) => {
    assert.equal(method,'partner.begin');
    fs.writeFileSync(join(root,'inventory-work'),id);
    let result;
    if (skill==='eat_bread') {
      const mode={value:'survival',source:'login',revision:1,sampledAtMs:4};
      const meal={sourceMessage:context.order,state:'not_attempted',attempted:false,useFinished:false,
        releaseRequested:false,before:null,handAfter:null,stockAfter:null,foodAfter:null};
      if (refused) result={status:'blocked',reasonCode:'bread_requires_survival',meal:{...meal,startMode:{...mode,value:'creative'}}};
      else {
        Object.assign(meal,{state:interrupted ? 'partial' : 'verified',attempted:true,startMode:mode,endMode:mode,submittedAtMs:12,
          before:{actor:context.generation,entityId:7,dimension:'overworld',slot:36,hand:1,stock:4,food:17,foodSampledAtMs:6,readAtMs:10},
          inventoryAtMs:42,handAfter:0,stockAfter:3});
        if (!interrupted) Object.assign(meal,{useFinished:true,useFinishedAtMs:41,foodAfter:20,foodAtMs:44});
        result={status:interrupted ? 'interrupted' : 'done',meal};
      }
    } else {
      assert.equal(skill,'pickup_drop');
      const {entity}=args, position={x:2,y:-60,z:1};
      result=refused ? {status:'blocked',reasonCode:'pickup_target_changed'} : {status:'done',
        dropTarget:{observation:'source',entity,generation:context.generation,dimension:'overworld',observedAtMs:100,sampledAtMs:105,radius:8,
          original:{entityId:8,item:'dirt',count:3},state:'tracked',entityId:8,position,distance:2,withinOriginalRadius:true,item:'dirt',count:3},
        pickup:{item:'dirt',requested:3,stockBefore:2,stockAfter:5,stockCurrent:true,stockSampledAtMs:125,verifiedCount:3,approachAttempted:true,
          observed:{state:'left_view',entityId:8,uuid:entity,item:'dirt',seenCount:3,position,seenAtMs:106,leftAtMs:121,selfCount:3,otherCount:0,
            lastCollector:{entityId:1,self:true,count:3,sampledAtMs:120}}},
        inventoryDelta:{dirt:3},progress:{phase:'received',entity,item:'dirt',requested:3,selfCount:3,otherCount:0,stock:5,sampledAtMs:125}};
    }
    return {...context,skill,exited:true,result};
  };
}

// 沿桥接原工作核对接纳、确认数量与最终状态，保留中断时缺失的饥饿读数。
function check(cli, root, scenario) {
  const work=fs.readFileSync(join(root,'inventory-work'),'utf8');
  const base=['--log-query',join(root,'user','logs'),'--type','plugin.mc.companion','--work',work];
  const read=args=>execFileSync(cli,args,{encoding:'utf8'}).trim().split('\n').map(JSON.parse);
  const {instance,pluginInstance}=read(base)[0].record;
  const rows=read([...base,'--instance',instance,'--pluginInstance',String(pluginInstance)]);
  assert.equal(rows.pop().matched,rows.length);
  assert.ok(rows.every(r=>r.file && r.line && r.record.turn && r.record.invocation && r.record.work===work));
  const events=rows.map(r=>r.record), c=events.at(-1).content;
  if (scenario.endsWith('refused')) {
    assert.deepEqual(events.map(r=>r.event),['action.refused']);
    assert.deepEqual([c.effect,c.reason],['none',scenario.includes('meal') ? 'bread_requires_survival' : 'pickup_target_changed']);
  } else {
    assert.deepEqual(events.map(r=>r.event),scenario.endsWith('interrupted') ?
      ['action.accepted','action.effect_pending','action.finished'] : ['action.accepted','action.finished']);
    if (scenario.endsWith('interrupted')) {
      assert.deepEqual([c.status,c.effect,c.inventory.breadAfter,c.inventory.foodAfter],['interrupted','unknown',3,undefined]);
    } else if (scenario.endsWith('meal')) {
      assert.deepEqual([c.inventory.meal,c.inventory.handAfter,c.inventory.breadAfter,c.inventory.foodAfter],['verified',0,3,20]);
    } else assert.deepEqual([c.inventory.verifiedPickup,c.inventory.stockBefore,c.inventory.stockAfter],[3,2,5]);
  }
}
module.exports={fixture,check};
