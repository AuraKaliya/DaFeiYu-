// 为无游戏依赖的只读夹具提供伙伴模块所继承的三种基类，构造目标即表明开始了寻路。
class UnusedGoal {
  // 只读运动查询不创建寻路目标，也不启动身体动作。
  constructor() { throw new Error('unexpected pathfinding during self observation'); }
}

module.exports = { goals: { Goal:UnusedGoal, GoalLookAtBlock:UnusedGoal, GoalFollow:UnusedGoal } };
