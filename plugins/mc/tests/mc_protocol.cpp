#include "world_protocol.hpp"
#include <cmath>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>

namespace {
using Json = nlohmann::json;
// 确认畸形或串线的快照不会交付调用者。
void rejects(const auto& action) {
    try { action(); } catch (const std::exception&) { return; }
    throw std::runtime_error("invalid MC message accepted");
}

// 从原工作读回已知与未知位置，拒绝替换目标、捏造到达和混用旧位置。
// 步骤：建立移动帧 → 核对数据缺失 → 注入冲突的目标、终态和时点。
void move_progress_protocol() {
    const Json source{{"generation","00112233-4455-6677-8899-aabbccddeeff"},{"order",2}};
    const auto controller = std::string(32,'a');
    const Json target{{"x",2},{"y",-60},{"z",0}};
    const auto arguments = Json{{"context",source},{"arguments",target}}.dump();
    Json action = source;
    action.update(Json{{"controller",controller},{"exited",false},{"skill","move"}});
    Json receipt{{"version",1},{"id","walk"},{"action",action}};
    auto& sample = receipt["action"]["result"]["progress"];
    sample = {{"phase","unknown"},{"path","timeout"},{"sampledAtMs",210},{"targetCell",target}};
    const auto read = [&] { return dfy::mc::partner_reply(receipt.dump(),"walk",controller,"move",arguments); };
    if (Json::parse(read().progress) != sample) throw std::runtime_error("unknown move sample lost its time or target");
    sample["position"] = target;
    rejects(read);
    sample.update(Json{{"phase","moving"},{"path","partial"},{"distance",std::sqrt(0.5)},{"lastMovedAtMs",200}});
    if (Json::parse(read().progress) != sample) throw std::runtime_error("measured movement was lost");
    sample["distance"] = 0;
    rejects(read);
    sample["distance"] = std::sqrt(0.5);
    sample["targetCell"]["x"] = 3;
    rejects(read);
    sample["targetCell"] = target;
    sample["lastMovedAtMs"] = 220;
    rejects(read);
    sample["lastMovedAtMs"] = 200;
    sample["phase"] = "arrived";
    rejects(read);
}

// 仅接受原玩家、最后目标格和双方实际距离一致的会合回执。
// 步骤：建立三格内的有效读数 → 改换玩家、最终格和距离 → 核对只有旧站位的回执。
void meeting_protocol() {
    const Json context{{"generation","00112233-4455-6677-8899-aabbccddeeff"},{"order",3}};
    const auto controller = std::string(32,'c');
    const auto owner = "11002233-4455-6677-8899-aabbccddeeff";
    const Json args{{"place","player"},{"recipient",owner}};
    const Json actor{{"x",5.5},{"y",-60},{"z",2.5}}, player{{"x",6.5},{"y",-60},{"z",2.5}}, cell{{"x",6},{"y",-60},{"z",2}};
    const Json meeting{{"recipient",owner},{"entityId",8},{"dimension","overworld"},{"position",player},{"distance",1.0},{"sampledAtMs",40}};
    Json action = context;
    action.update(Json{{"controller",controller},{"exited",true},{"skill","move"}});
    auto& result = action["result"];
    result = {{"status","done"},{"arrived",true},{"target","player"},{"position",actor},{"meeting",meeting},
        {"progress",{{"phase","arrived"},{"path","success"},{"sampledAtMs",41},{"targetCell",cell},{"position",actor},{"distance",1.0}}}};
    const auto read = [&] {
        return dfy::mc::partner_reply(Json{{"version",1},{"id","meet"},{"action",action}}.dump(),"meet",controller,"move",
            Json{{"context",context},{"arguments",args}}.dump());
    };
    if (!read().exited) throw std::runtime_error("meeting did not exit");
    for (const auto& changed : Json::array({Json{{"recipient",context.at("generation")}},Json{{"sampledAtMs",42}},
        Json{{"position",actor}},Json{{"distance",4.0}}})) {
        result["meeting"] = meeting;
        result["meeting"].update(changed);
        rejects(read);
    }
    result.erase("meeting");
    rejects(read);
}

// 检查采掘轮询只接受原目标、已核实的破坏数和本次库存。
// 步骤：读取真实阶段 → 注入错格和倒置时点 → 对照退出时的库存。
void collect_progress_protocol() {
    const Json source{{"generation","00112233-4455-6677-8899-aabbccddeeff"},{"order",2}};
    const auto controller = std::string(32,'b');
    const Json target{{"x",2},{"y",-61},{"z",0}};
    Json args = target;
    args.update(Json{{"block","grass_block"},{"count",1},{"item","minecraft:dirt"},{"requiredStock",1}});
    const auto arguments = Json{{"context",source},{"arguments",args}}.dump();
    Json action = source;
    action.update(Json{{"controller",controller},{"exited",false},{"skill","collect"}});
    Json receipt{{"version",1},{"id","dig"},{"action",action}};
    auto& result = receipt["action"]["result"];
    result["broken"] = 1;
    auto& step = result["progress"];
    step = {{"phase","awaiting_pickup"},{"phaseSinceMs",110},{"sampledAtMs",125},{"lastBreakAtMs",108},{"broken",1},
        {"targetCell",target},{"block","grass_block"},{"stock",{{"item","dirt"},{"current",0},{"required",1}}}};
    const auto read = [&] { return dfy::mc::partner_reply(receipt.dump(),"dig",controller,"collect",arguments); };
    if (Json::parse(read().progress) != step) throw std::runtime_error("collection progress lost");
    const Json awaiting = step;
    step["phase"] = "checking_target";
    rejects(read);
    result["broken"] = step["broken"] = 0;
    step.erase("lastBreakAtMs");
    if (Json::parse(read().progress).at("targetCell") != target) throw std::runtime_error("checked target lost its identity");
    step = awaiting;
    result["broken"] = 1;
    step["targetCell"]["x"] = 3;
    rejects(read);
    step["targetCell"] = target;
    step["lastBreakAtMs"] = 130;
    rejects(read);
    step["lastBreakAtMs"] = 108;
    receipt["action"]["exited"] = true;
    result["status"] = "interrupted";
    result["stock"] = {{"after",0}};
    if (!read().exited) throw std::runtime_error("partial collect progress lost");
    step["stock"]["current"] = 1;
    rejects(read);
    step["stock"]["current"] = 0;
    Json stack{{"state","left_view"},{"entityId",9},{"item","dirt"},{"seenCount",1},{"targetCell",target},
        {"position",target},{"seenAtMs",107},{"leftAtMs",112},{"selfCount",0},{"otherCount",1},
        {"lastCollector",{{"entityId",10},{"self",false},{"count",1},{"sampledAtMs",110}}}};
    auto& pickups = result["pickups"] = {{"scope","one_new_stack_near_each_target"},{"attempted",1},{"omitted",0},
        {"recent",Json::array({stack})},{"selfCollected",Json::object()},{"otherCollected",{{"dirt",1}}}};
    if (!read().exited) throw std::runtime_error("other collector receipt lost");
    step["pickup"] = {{"state","left_view"},{"entityId",9},{"item","dirt"},{"selfCount",0},{"otherCount",1},
        {"lastCollector",stack.at("lastCollector")}};
    if (Json::parse(read().progress).at("pickup") != step.at("pickup")) throw std::runtime_error("active pickup missing");
    step["pickup"]["selfCount"] = 1;
    rejects(read);
    step.erase("pickup");
    pickups["selfCollected"]["dirt"] = 1;
    rejects(read);
    pickups["selfCollected"] = Json::object();
    pickups["recent"][0]["targetCell"]["x"] = 3;
    rejects(read);
    result.erase("pickups");
    result["capacity"] = {{"item","dirt"},{"scope","main_and_hotbar"},{"sampledAtMs",123},{"status","sampled"},
        {"slots",36},{"stackSize",64},{"mergeSpace",0},{"emptySlots",0},{"unknownSlots",0},{"knownSpace",0}};
    result["status"] = "blocked";
    result["reasonCode"] = "pickup_inventory_full";
    if (!read().exited) throw std::runtime_error("full inventory lost its capacity sample");
    result["capacity"]["emptySlots"] = 1;
    rejects(read);
    result["capacity"]["knownSpace"] = 64;
    rejects(read);
    result.erase("capacity");
    rejects(read);
}

// 验证独立拾取的工作只按原实体、实际收取人与角色库存结算。
// 步骤：构造完整拾取 → 注入异堆和库存错配 → 核对受阻后的部分实效。
void ground_pickup_protocol() {
    const std::string generation = "00112233-4455-6677-8899-aabbccddeeff", entity = "00112233-4455-6677-8899-aabbccddee00";
    const auto controller = std::string(32,'c');
    const Json context{{"generation",generation},{"order",2}}, position{{"x",2},{"y",-60},{"z",1}};
    const Json args{{"observation","source"},{"entity",entity},{"item","minecraft:dirt"},{"count",3}};
    const auto envelope = Json{{"context",context},{"arguments",args}}.dump();
    const dfy::mc::BridgeConfig config{{},std::string(64,'a'),controller};
    auto invalid = args;
    const auto submit = [&] { return dfy::mc::partner_request("partner.start","ground",config,"pickup_drop",
        Json{{"context",context},{"arguments",invalid}}.dump()); };
    if (Json::parse(submit()).at("arguments") != args) throw std::runtime_error("pickup arguments lost");
    invalid["entity"] = std::string(36,'x');
    rejects(submit);
    invalid = args;
    invalid["observation"] = std::string(129,'a');
    rejects(submit);
    auto action = context;
    action.update(Json{{"controller",controller},{"skill","pickup_drop"},{"exited",true}});
    Json frame{{"version",1},{"id","ground"},{"action",action}};
    auto& result = frame["action"]["result"];
    result["status"] = "done";
    result["dropTarget"] = {{"observation","source"},{"entity",entity},{"generation",generation},{"dimension","overworld"},
        {"observedAtMs",100},{"sampledAtMs",105},{"radius",8},{"original",{{"entityId",8},{"item","dirt"},{"count",3}}},
        {"state","tracked"},{"entityId",8},{"position",position},{"distance",2},{"withinOriginalRadius",true},{"item","dirt"},{"count",3}};
    auto& pickup = result["pickup"] = {{"item","dirt"},{"requested",3},{"stockBefore",2},{"stockAfter",5},{"stockCurrent",true},
        {"stockSampledAtMs",125},{"verifiedCount",3},{"approachAttempted",true}};
    auto& observed = pickup["observed"] = {{"state","left_view"},{"entityId",8},{"uuid",entity},{"item","dirt"},{"seenCount",3},
        {"position",position},{"seenAtMs",106},{"leftAtMs",121},{"selfCount",3},{"otherCount",0},
        {"lastCollector",{{"entityId",1},{"self",true},{"count",3},{"sampledAtMs",120}}}};
    result["inventoryDelta"] = {{"dirt",3}};
    auto& progress = result["progress"] = {{"phase","received"},{"entity",entity},{"item","dirt"},{"requested",3},
        {"selfCount",3},{"otherCount",0},{"stock",5},{"sampledAtMs",125}};
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),"ground",controller,"pickup_drop",envelope); };
    const auto success = read();
    if (!success.arrived || !success.changed || !success.inventory_attempted || Json::parse(success.progress) != progress)
        throw std::runtime_error("ground pickup lost packet, inventory or work progress");
    auto resumed = frame;
    auto resume_args = args;
    resume_args["resumeWork"] = "partial";
    auto& resumed_result = resumed["action"]["result"];
    resumed_result["dropTarget"]["original"]["count"] = 5;
    resumed_result["pickup"]["continuation"] = {{"work","partial"},{"root","first"},{"sourceMessage",1},{"originalCount",5},{"verifiedBefore",1},{"otherBefore",1}};
    const auto read_resume = [&] { return dfy::mc::partner_reply(resumed.dump(),"ground",controller,"pickup_drop",
        Json{{"context",context},{"arguments",resume_args}}.dump()); };
    if (!read_resume().arrived) throw std::runtime_error("verified pickup continuation lost");
    resumed_result["pickup"]["continuation"]["verifiedBefore"] = 0;
    rejects(read_resume);
    invalid = resume_args;
    if (Json::parse(submit()).at("skill") != "resume_pickup_drop") throw std::runtime_error("legacy bridge can ignore pickup remainder");
    observed["uuid"] = generation;
    rejects(read);
    observed["uuid"] = entity;
    result["inventoryDelta"]["dirt"] = 2;
    rejects(read);
    result["inventoryDelta"]["dirt"] = 3;
    pickup["stockCurrent"] = false;
    rejects(read);
    pickup["stockCurrent"] = true;
    observed["selfCount"] = progress["selfCount"] = pickup["verifiedCount"] = 0;
    observed["otherCount"] = progress["otherCount"] = 3;
    observed["lastCollector"]["self"] = false;
    rejects(read);
    result["status"] = "blocked";
    if (read().changed) throw std::runtime_error("another collector credited the companion");
    observed["selfCount"] = progress["selfCount"] = pickup["verifiedCount"] = 1;
    observed["otherCount"] = progress["otherCount"] = observed["lastCollector"]["count"] = 2;
    if (!read().changed || read().arrived) throw std::runtime_error("partial pickup lost its effect");
    result["reasonCode"] = "pickup_other_stack_nearby";
    rejects(read);
    result["nearbyDrop"] = {{"entityId",9},{"uuid",generation},{"stack",nullptr},{"position",position},{"sampledAtMs",121}};
    if (!read().changed) throw std::runtime_error("new neighboring stack discarded an earlier pickup");
    result["nearbyDrop"]["uuid"] = entity;
    rejects(read);
}

// 校验世界时刻、维度级天气和旧桥接，防止把泛化场景、其他维度或过期读数当作末次报告。
void conditions_protocol() {
    const std::string world = "00112233-4455-6677-8899-aabbccddeeff", controller(32,'c');
    const Json context{{"generation",world},{"order",2}}, missing{{"state","unknown"}};
    Json command{{"context",context},{"arguments",{{"mode","world_conditions"}}}};
    Json action = context;
    action.update(Json{{"controller",controller},{"skill","observe"},{"exited",true},{"result",{{"status","done"}}}});
    Json frame{{"version",1},{"id","weather"},{"action",action}};
    auto& result = frame["action"]["result"];
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),"weather",controller,"observe",command.dump()); };
    if (read().arrived || Json::parse(read().payload).at("reasonCode") != "world_conditions_unavailable")
        throw std::runtime_error("old bridge observation incorrectly supplied weather");
    auto& sample = result["environment"] = {{"id","weather"},{"generation",world},{"actor",world},{"dimension","overworld"},
        {"level","server:map"},{"readAtMs",10000},{"weatherScope","overworld_packets"},{"clock",missing},{"ticking",missing},
        {"rain",{{"state","reported"},{"source","start_raining"},{"active",true},{"sampledAtMs",123}}},{"rainLevel",missing},{"thunderLevel",missing}};
    if (!read().arrived || read().changed) throw std::runtime_error("valid weather observation lost");
    result["gameMode"] = {{"value","creative"},{"source","change_game_mode"},{"revision",2},{"sampledAtMs",88}};
    if (!read().arrived) throw std::runtime_error("current game mode observation lost");
    result["gameMode"]["sampledAtMs"] = 10001; rejects(read);
    result["gameMode"] = {{"value","unknown"},{"source","default"}}; rejects(read); result.erase("gameMode");
    command["arguments"]["mode"] = "rest";
    if (Json::parse(read().payload).at("reasonCode") != "rest_unavailable") throw std::runtime_error("old bridge supplied bed survey");
    const Json foot{{"x",1},{"y",90},{"z",0}}, head{{"x",2},{"y",90},{"z",0}};
    result["rest"] = {{"observation","weather"},{"generation",world},{"dimension","overworld"},{"source","client.blockStates"},
        {"center",foot},{"radius",4},{"vertical",2},{"cells",405},{"unknownCells",0},{"complete",1},{"fragments",0},{"fragment",nullptr},{"danger","unknown"},
        {"nearest",{{"block","red_bed"},{"foot",foot},{"head",head},{"facing","east"},{"footOccupied",false},{"headOccupied",false}}}};
    if (!read().arrived || read().changed) throw std::runtime_error("validated bed observation lost");
    auto& rest = result["rest"];
    rest["danger"] = "safe"; rejects(read); rest["danger"] = "unknown";
    rest["unknownCells"] = 404; rejects(read); rest["unknownCells"] = 0;
    rest["nearest"]["facing"] = "west"; rejects(read); rest["nearest"]["facing"] = "east";
    rest["generation"] = "old"; rejects(read); rest["generation"] = world;
    rest["complete"] = 0; rest["nearest"] = nullptr; rest["fragments"] = 1;
    rest["fragment"] = {{"cell",foot},{"block","red_bed"},{"part","foot"},{"facing","east"},{"reason","unloaded"}};
    rejects(read); rest["unknownCells"] = 1;
    if (!read().arrived) throw std::runtime_error("missing bed mate lost");
    rest["fragment"]["reason"] = "outside"; rejects(read);
    command["arguments"]["mode"] = "world_conditions"; rejects(read); result.erase("rest");
    sample["clock"] = {{"state","reported"},{"source","update_time"},{"sampledAtMs",70},{"tickDayTime",false},{"dayTick",12400}};
    rejects(read);
    sample["clock"]["state"] = "old_report";
    if (!read().arrived) throw std::runtime_error("old game time report lost");
    sample["rain"]["active"] = false; rejects(read); sample["rain"]["active"] = true;
    sample["dimension"] = "the_nether"; sample["weatherScope"] = "outside_overworld"; rejects(read);
    sample["rain"] = missing;
    if (!read().arrived) throw std::runtime_error("nether clock lost");
    sample["generation"] = "old"; rejects(read); sample["generation"] = world;
    command["arguments"]["mode"] = "vitals"; rejects(read);
}

// 验证新宿主不能接受创造零耗料、返回生存后的新修订或没有模式来源的“放置成功”。
void survival_placement_protocol() {
    const std::string world = "00112233-4455-6677-8899-aabbccddeeff", controller(32,'b');
    const Json context{{"generation",world},{"order",3}}, point{{"x",2},{"y",90},{"z",0}};
    Json args = point; args["block"] = "dirt";
    const auto request = Json{{"context",context},{"arguments",args}}.dump();
    const dfy::mc::BridgeConfig config{"channel",std::string(64,'a'),controller};
    if (Json::parse(dfy::mc::partner_request("partner.begin","work",config,"place",request)).at("skill") != "survival_place" ||
        Json::parse(dfy::mc::partner_request("partner.begin","work",config,"fill_target",request)).at("skill") != "survival_fill_target" ||
        !dfy::mc::survival_policy_reply(R"({"version":1,"id":"work","policy":"survival_material_v1"})","work","place") ||
        dfy::mc::survival_policy_reply(R"({"version":1,"id":"work","policy":"survival_material_v1"})","work","eat_bread"))
        throw std::runtime_error("placement dispatch lost the guarded protocol");
    Json block = point; block["block"] = "dirt";
    Json action = context; action.update(Json{{"skill","place"},{"controller",controller},{"exited",true}});
    Json frame{{"version",1},{"id","work"},{"action",action}};
    const Json start{{"value","survival"},{"source","login"},{"revision",1},{"sampledAtMs",2}};
    auto& result = frame["action"]["result"] = {{"status","done"},{"placed",true},{"placementAttempted",true},
        {"blocks",Json::array({block})},{"placementMode",{{"start",start},{"latest",start}}},{"materialBefore",6},{"materialAfter",6}};
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),"work",controller,"place",request); };
    rejects(read);
    result["materialAfter"] = 5;
    if (!read().placement_verified) throw std::runtime_error("survival placement and material debit lost");
    result["placementMode"]["latest"]["revision"] = 3; rejects(read);
    result["placementMode"]["latest"] = start; result["placementMode"]["latest"]["value"] = "creative"; rejects(read);
    result.erase("placementMode"); rejects(read);
}

// 回放进食工作从已提交到部分及完整证据的回执，拒绝未同时核实的成功结果。
void meal_protocol() {
    const std::string world = "00112233-4455-6677-8899-aabbccddeeff", controller(32,'c');
    const Json context{{"generation",world},{"order",2}};
    Json command{{"context",context},{"arguments",{{"sourceMessage",2}}}};
    auto action = context;
    action.update(Json{{"controller",controller},{"skill","eat_bread"},{"exited",false},{"result",Json::object()}});
    Json frame{{"version",1},{"id","meal"},{"action",action}};
    auto& result = frame["action"]["result"];
    auto& meal = result["meal"] = {{"sourceMessage",2},{"state","waiting"},{"attempted",true},{"useFinished",false},
        {"releaseRequested",false},{"submittedAtMs",12},{"handAfter",nullptr},{"stockAfter",nullptr},{"foodAfter",nullptr},
        {"before",{{"actor",world},{"entityId",7},{"dimension","overworld"},{"slot",36},{"hand",1},{"stock",4},
            {"food",17},{"foodSampledAtMs",6},{"readAtMs",10}}}};
    const Json mode{{"value","survival"},{"source","login"},{"revision",1},{"sampledAtMs",4}};
    meal["startMode"] = mode;
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),"meal",controller,"eat_bread",command.dump()); };
    if (read().exited || read().changed) throw std::runtime_error("meal admission became confirmed");
    frame["action"]["exited"] = true;
    meal["endMode"] = mode;
    result["status"] = "blocked";
    meal.update(Json{{"state","partial"},{"handAfter",0},{"stockAfter",3},{"inventoryAtMs",42}});
    if (read().changed || !read().inventory_attempted) throw std::runtime_error("partial meal lost its attempt");
    result["status"] = "done";
    rejects(read);
    meal.update(Json{{"state","verified"},{"useFinished",true},{"useFinishedAtMs",41},{"foodAfter",20},{"foodAtMs",44}});
    if (!read().changed || !read().arrived) throw std::runtime_error("real meal verification missing");
    meal["endMode"]["revision"] = 4; rejects(read); meal["endMode"] = mode;
    meal["startMode"]["value"] = "adventure"; rejects(read); meal["startMode"] = mode;
    meal["conflict"] = {{"source","held_item_changed"},{"sampledAtMs",28}};
    rejects(read);
    meal.erase("conflict");
    meal["useFinishedAtMs"] = 11;
    rejects(read);
    meal["useFinishedAtMs"] = 41;
    meal["stockAfter"] = 2;
    rejects(read);
    meal["stockAfter"] = 3;
    command["arguments"]["sourceMessage"] = 1;
    rejects(read);
}

// 验证生命与空气可分别未知，拒绝旧代次、错时和错误量纲。
// 步骤：绑定原工作和自身身份 → 回读两种样本 → 替换代次、读数或查询范围并验证拒绝。
void vitals_protocol() {
    const std::string world = "00112233-4455-6677-8899-aabbccddeeff", controller(32,'c');
    const Json context{{"generation",world},{"order",2}};
    Json command{{"context",context},{"arguments",{{"mode","vitals"}}}};
    auto action = context;
    action.update(Json{{"controller",controller},{"skill","observe"},{"exited",true},{"result",{{"status","done"}}}});
    Json frame{{"version",1},{"id","health"},{"action",action}};
    auto& sample = frame["action"]["result"]["vitals"] = {{"id","health"},{"generation",world},{"actor",world},{"entityId",4},
        {"dimension","overworld"},{"readAtMs",42},{"health",{{"state","unknown"}}},{"air",{{"state","unknown"}}}};
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),"health",controller,"observe",command.dump()); };
    if (!read().arrived || read().changed) throw std::runtime_error("unknown vitals became an action");
    auto& motion = sample["motion"] = {{"state","unknown"}};
    if (!read().arrived) throw std::runtime_error("unknown motion lost");
    motion["onGround"] = true;
    rejects(read);
    motion = {{"state","sampled"},{"sampledAtMs",42},{"source","client.physicsTick"},{"onGround",false},{"verticalBlocksPerTick",-0.25}};
    sample["readAtMs"] = 292;
    if (!read().arrived || read().changed) throw std::runtime_error("motion at freshness limit lost");
    sample["readAtMs"] = 293;
    rejects(read);
    sample["readAtMs"] = 41;
    rejects(read);
    sample["readAtMs"] = 42;
    motion["onGround"] = nullptr;
    if (!read().arrived) throw std::runtime_error("independent velocity lost");
    motion["verticalBlocksPerTick"] = nullptr;
    rejects(read);
    motion["onGround"] = true;
    if (!read().arrived) throw std::runtime_error("independent ground flag lost");
    motion["verticalBlocksPerTick"] = "-0.1";
    rejects(read);
    motion["verticalBlocksPerTick"] = 0;
    motion["onGround"] = 1;
    rejects(read);
    motion["onGround"] = false;
    motion["source"] = "server";
    rejects(read);
    motion["source"] = "client.physicsTick";
    motion["onGround"] = true;
    command["arguments"]["mode"] = "support";
    rejects(read);
    auto& support = sample["support"] = {{"state","contact"},{"source","client.blockShapes"},{"physicsAtMs",42},
        {"feet",{{"x",0.5},{"y",63.5},{"z",0.5}}},{"halfWidth",0.3},{"unknownCells",0}};
    support["contacts"].push_back(Json{{"cell",{{"x",0},{"y",63},{"z",0}}},{"block","oak_slab"},{"box",{0,0,0,1,0.5,1}}});
    if (!read().arrived || read().changed) throw std::runtime_error("support contact lost or changed the world");
    command["arguments"]["mode"] = "vitals";
    rejects(read);
    command["arguments"]["mode"] = "support";
    support["unknownCells"] = 1;
    rejects(read);
    support["state"] = "candidates";
    if (!read().arrived) throw std::runtime_error("partial support coverage lost");
    support["physicsAtMs"] = 41;
    rejects(read);
    support["physicsAtMs"] = 42;
    auto& contact = support["contacts"][0];
    contact["box"][4] = 1;
    rejects(read);
    contact["box"][4] = 0.5;
    contact["cell"]["x"] = 1;
    rejects(read);
    support = {{"state","off_ground"}};
    rejects(read);
    motion["onGround"] = false;
    if (!read().arrived) throw std::runtime_error("airborne support reading lost");
    sample.erase("support");
    motion = {{"state","unknown"}};
    command["arguments"] = {{"mode","effects"},{"effect","slowness"}};
    rejects(read);
    auto& effects = sample["effects"] = {{"coverage","observed_registered_packets"},{"timing","nominal_20tps"},{"target","slowness"},
        {"omitted",0},{"entries",Json::array()}};
    if (!read().arrived) throw std::runtime_error("unobserved effect query lost");
    auto& entry = effects["entries"].emplace_back(Json{{"id",1},{"name","slowness"},{"state","observed"},{"source","entity_effect"},
        {"sampledAtMs",42},{"amplifier",2},{"durationTicks",20},{"estimatedRemainingTicks",20}});
    if (!read().arrived || read().changed) throw std::runtime_error("effect observation changed the world");
    sample["readAtMs"] = 1042;
    rejects(read);
    entry["estimatedRemainingTicks"] = 0;
    entry["state"] = "expiry_unconfirmed";
    if (!read().arrived) throw std::runtime_error("estimated expiry lost");
    entry["state"] = "removed";
    rejects(read);
    entry = {{"id",1},{"name","slowness"},{"state","removed"},{"source","remove_entity_effect"},{"sampledAtMs",1000}};
    if (!read().arrived) throw std::runtime_error("explicit removal lost");
    entry["name"] = "speed";
    rejects(read);
    sample["readAtMs"] = 42;
    sample.erase("effects");
    command["arguments"].erase("effect");
    command["arguments"]["mode"] = "vitals";
    sample.erase("motion");
    sample["health"] = {{"state","sampled"},{"source","update_health"},{"points",19.5},{"food",12},{"sampledAtMs",42}};
    sample["air"] = {{"state","sampled"},{"source","entity_metadata.air_supply"},{"ticks",-8},{"sampledAtMs",39}};
    if (!read().arrived) throw std::runtime_error("signed air or fractional health lost");
    sample["air"]["waterCell"] = {{"x",0},{"y",-1},{"z",0}};
    auto& shore = sample["shore"] = {{"entityId",4},{"sampledAtMs",43},{"airSampledAtMs",39},{"status","reachable"},
        {"reason","path_verified"},{"stand",{{"x",1},{"y",0},{"z",0}}},{"coverage",{{"origin",{{"x",0},{"y",-1},{"z",0}}},
        {"radius",4},{"below",1},{"above",3},{"inspected",40},{"unknown",0},{"candidates",1},{"boundaryReached",true}}}};
    if (!read().arrived || read().changed) throw std::runtime_error("shoreline observation became an action");
    shore["entityId"] = 5;
    rejects(read);
    shore["entityId"] = 4;
    sample["air"]["waterCell"]["x"] = 9;
    rejects(read);
    sample["air"]["waterCell"]["x"] = 0;
    shore["airSampledAtMs"] = 40;
    rejects(read);
    shore["airSampledAtMs"] = 39;
    shore["stand"]["x"] = 5;
    rejects(read);
    shore.erase("stand");
    shore.update(Json{{"status","blocked"},{"reason","no_path_in_range"}});
    if (!read().arrived) throw std::runtime_error("bounded no-path evidence lost");
    shore["coverage"]["unknown"] = 1;
    rejects(read);
    sample.erase("shore");
    auto& event = sample["airEpisode"] = {{"episode",1},{"phase","depleted"},{"samples",2},{"firstAtMs",33},{"lastAtMs",39},
        {"firstTicks",0},{"lastTicks",-8},{"minimumTicks",-8}};
    if (!read().arrived) throw std::runtime_error("depletion evidence lost");
    event["phase"] = "recovered";
    rejects(read);
    event.update(Json{{"samples",4},{"lastTicks",6},{"recoveryTicks",2},{"recoveryAtMs",38}});
    sample["air"]["ticks"] = 16;
    if (!read().arrived) throw std::runtime_error("confirmed positive air lost");
    event["recoveryTicks"] = 6;
    rejects(read);
    sample.erase("airEpisode");
    sample["air"]["sampledAtMs"] = 43;
    rejects(read);
    sample["air"] = {{"state","unknown"},{"ticks",300}};
    rejects(read);
    sample["air"] = {{"state","unknown"}};
    sample["generation"] = "stale";
    rejects(read);
    sample["generation"] = world;
    command["arguments"]["around"] = "player";
    rejects(read);
}

// 对照指箱原话及两段库存，拒绝错误格位、夸大的容量与缺读冒充实读。
void chest_protocol() {
    const std::string world = "00112233-4455-6677-8899-aabbccddeeff", controller(32,'d');
    const Json context{{"generation",world},{"order",3}};
    const auto args = Json{{"context",context},{"arguments",{{"mode","chest"},{"message",2},{"item","minecraft:cobblestone"}}}}.dump();
    Json action = context;
    action.update(Json{{"controller",controller},{"skill","observe"},{"exited",true},{"result",{{"status","done"}}}});
    Json frame{{"version",1},{"id","box"},{"action",action}};
    auto& chest = frame["action"]["result"]["chest"] = {{"id","box"},{"generation",world},{"owner",world},{"actor",world},
        {"dimension","overworld"},{"cell",{{"x",2},{"y",-60},{"z",-2}}},{"message",2},{"item","cobblestone"},
        {"pointedAtMs",4},{"sampledAtMs",8}};
    chest["container"] = {{"slots",27},{"stackSize",64},{"emptySlots",26},{"mergeSpace",56},{"knownSpace",1720},
        {"unknownSlots",0},{"stored",8},{"status","sampled"}};
    chest["stock"] = {{"slots",36},{"stackSize",64},{"emptySlots",35},{"mergeSpace",0},{"knownSpace",2240},
        {"unknownSlots",1},{"stored",0},{"status","partial"}};
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),"box",controller,"observe",args); };
    if (!read().arrived || read().changed) throw std::runtime_error("single chest read reported a transfer");
    chest["container"]["knownSpace"] = 1728;
    rejects(read);
    chest["container"]["knownSpace"] = 1720;
    chest["stock"]["status"] = "sampled";
    rejects(read);
    chest["stock"]["status"] = "partial";
    chest["message"] = 3;
    rejects(read);
}

// 以两次同步窗口验证同一箱内存取工作，只按原方向的一致双边差额确认实效。
// 步骤：验证完整转移 → 拒绝单边声称及伪造完成 → 用原工作号核对迟到回执。
void chest_transfer_protocol(bool withdraw) {
    const std::string world = "00112233-4455-6677-8899-aabbccddeeff", controller(32,'d');
    Json context{{"generation",world},{"order",3}}, args{{"sourceMessage",3},{"observation","box"},{"item","cobblestone"},{"count",8}};
    Json action = context;
    const auto amount = withdraw ? "withdrawn" : "stored";
    if (withdraw) args["destination"] = "companion_inventory";
    action.update(Json{{"controller",controller},{"skill",withdraw ? "withdraw_item" : "store_item"},{"exited",true},{"result",{{"status","done"}}}});
    Json frame{{"version",1},{"id","work"},{"action",action}};
    auto& result = frame["action"]["result"];
    auto& proof = result[withdraw ? "withdrawal" : "deposit"] = {{"work","work"},{"generation",world},{"dimension","overworld"},{"sourceMessage",3},{"pointedMessage",2},
        {"cell",{{"x",2},{"y",-60},{"z",-2}}},{"owner",world},{"actor",world},{"item","cobblestone"},{"observation","box"},
        {"state","verified"},{"attempted",true},{"limit",8},{"requested",8},{amount,8},{"remaining",0}};
    if (withdraw) proof.update(Json{{"direction","withdraw"},{"destination","companion_inventory"}});
    // 构造至多只有一栈圆石的完整槽位范围。
    const auto slots = [](int count,int stored) {
        return Json{{"slots",count},{"emptySlots",count-(stored>0)},{"stackSize",64},{"unknownSlots",0},
            {"stored",stored},{"mergeSpace",stored ? 64-stored : 0},{"knownSpace",count*64-stored},{"status","sampled"}};
    };
    proof["before"] = {{"sampledAtMs",10},{"container",slots(27,withdraw ? 8 : 0)},{"stock",slots(36,withdraw ? 0 : 8)}};
    proof["after"] = {{"sampledAtMs",11},{"container",slots(27,withdraw ? 0 : 8)},{"stock",slots(36,withdraw ? 8 : 0)}};
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),frame.at("id").get<std::string>(),controller,
        frame.at("action").at("skill").get<std::string>(),Json{{"context",context},{"arguments",args}}.dump()); };
    if (!read().changed || !read().arrived) throw std::runtime_error("verified chest deposit lost");
    const Json verified = proof;
    if (withdraw) {
        proof["deliverTo"] = "00112233-4455-6677-8899-aabbccddee00";
        rejects(read);
        proof = verified;
        proof["direction"] = "deposit";
        rejects(read);
        proof = verified;
        proof["destination"] = "player_inventory";
        rejects(read);
        proof = verified;
    }
    proof["after"]["stock"] = proof["before"]["stock"];
    rejects(read);
    proof = verified;
    proof["state"] = "pending";
    rejects(read);
    for (const auto key : {"after",amount,"remaining"}) proof.erase(key);
    result["status"] = "interrupted";
    if (read().changed || !read().inventory_attempted) throw std::runtime_error("pending chest effect lost");
    frame["id"] = "lookup";
    frame["action"]["skill"] = "observe";
    args = {{"mode","chest_receipt"},{"work","work"}};
    result = {{"status","done"},{"chestReceipt",verified}};
    if (read().changed || !read().arrived) throw std::runtime_error("chest receipt recheck performed a change");
    args["work"] = "other";
    rejects(read);
}

// 核对交物观察、停止位置和收件证据都属于同一玩家与原工作。
// 步骤：构造跨堆备料 → 核对提交与收件 → 对照停投位置、剩余量和迟到回执。
void handoff_protocol() {
    const std::string world = "00112233-4455-6677-8899-aabbccddeeff", owner = "00112233-4455-6677-8899-aabbccddee00";
    const auto controller = std::string(32,'d');
    const Json context{{"generation",world},{"order",2}};
    const auto args = Json{{"context",context},{"arguments",{{"mode","handoff"},{"recipient",owner},{"item","minecraft:dirt"},{"count",66}}}}.dump();
    auto action = context;
    action.update(Json{{"controller",controller},{"skill","observe"},{"exited",true}});
    Json frame{{"version",1},{"id","offer"},{"action",action}};
    auto& result = frame["action"]["result"];
    result["status"] = "done";
    auto& sample = result["handoff"] = {{"id","offer"},{"generation",world},{"dimension","overworld"},{"sampledAtMs",20},
        {"recipient",owner},{"item","dirt"},{"count",66},{"window","inventory"},
        {"actor",{{"uuid",world},{"position",{{"x",0},{"y",-60},{"z",0}}}}},
        {"target",{{"state","visible"},{"entityId",8},{"position",{{"x",3},{"y",-60},{"z",0}}},{"distance",3}}}};
    auto& stock = sample["stock"] = {{"status","sampled"},{"scope","main_and_hotbar"},{"start",9},{"end",45},{"stackSize",64},
        {"available",70},{"missing",0},{"excluded",0},{"unknownSlots",0},{"selected",Json::array({
            {{"slot",9},{"held",64},{"take",64}},{{"slot",10},{"held",6},{"take",2}}})}};
    const auto read = [&] { return dfy::mc::partner_reply(frame.dump(),"offer",controller,"observe",args); };
    if (!read().arrived || read().changed) throw std::runtime_error("read-only handoff inventory lost");
    sample["recipient"] = world;
    rejects(read);
    sample["recipient"] = owner;
    sample["target"]["distance"] = 2;
    rejects(read);
    sample["target"] = {{"state","not_tracked"}};
    if (!read().arrived) throw std::runtime_error("unknown recipient position lost");
    stock["selected"][1]["slot"] = 9;
    rejects(read);
    stock["selected"][1]["slot"] = 10;
    stock["missing"] = 1;
    rejects(read);
    stock["missing"] = 0;
    sample["target"] = {{"state","visible"},{"entityId",8},{"position",{{"x",2},{"y",-60},{"z",0}}},{"distance",2}};
    frame["action"]["skill"] = "give_item";
    frame["id"] = "give";
    result["status"] = "blocked";
    result["reasonCode"] = "handoff_receipt_unconfirmed";
    auto& transfer = result["transfer"] = {{"observation","offer"},{"recipient",owner},{"item","dirt"},{"requested",66},
        {"attemptedClicks",3},{"returnedClicks",3},{"submitted",66},{"sourceClaimed",true},
        {"stockBefore",70},{"stockAfter",4},{"stockCurrent",true},{"sampledAtMs",50}};
    result["inventoryDelta"] = {{"dirt",-66}};
    auto command = Json::parse(args);
    command["arguments"].erase("mode");
    command["arguments"]["observation"] = "offer";
    const auto give = [&] { return dfy::mc::partner_reply(frame.dump(),"give",controller,"give_item",command.dump()); };
    if (!give().inventory_attempted || give().changed || give().arrived) throw std::runtime_error("uncertain transfer reported receipt");
    result["status"] = "done";
    rejects(give);
    result["status"] = "blocked";
    transfer["submitted"] = 67;
    rejects(give);
    transfer["submitted"] = 66;
    result["inventoryDelta"]["dirt"] = -65;
    rejects(give);
    result["inventoryDelta"]["dirt"] = -66;
    auto& proof = result["receipt"] = {{"source","unavailable"},{"coverage","unavailable"},{"thrown",0},{"recipientPicked",0},
        {"otherPicked",0},{"throwUnknown",66},{"pickupUnknown",0}};
    if (give().changed) throw std::runtime_error("unsupported observer reported a handoff");
    proof = {{"source","server_events"},{"coverage","read"},{"stream",world},{"afterSeq",12},{"throughSeq",25},
        {"thrown",66},{"recipientPicked",66},{"otherPicked",0},{"throwUnknown",0},{"pickupUnknown",0},{"omittedStacks",0},
        {"stacks",Json::array({{{"uuid",owner},{"count",64},{"dropSeq",13},{"spawnSeq",14}},
            {{"uuid",world},{"count",2},{"dropSeq",15},{"spawnSeq",16}}})}};
    result["status"] = "done";
    result.erase("reasonCode");
    if (!give().changed || !give().arrived) throw std::runtime_error("confirmed recipient pickup lost");
    proof["collectors"] = Json::array({{{"uuid",world},{"count",66}}});
    proof["omittedOtherUnits"] = 0;
    rejects(give);
    proof["collectors"][0]["uuid"] = owner;
    if (!give().arrived) throw std::runtime_error("verified collector UUID lost");
    proof["recipientPicked"] = 65;
    rejects(give);
    proof["recipientPicked"] = 66;
    proof["stacks"][1]["uuid"] = owner;
    rejects(give);
    proof["stacks"][1]["uuid"] = world;
    frame["action"]["exited"] = false;
    result["status"] = "running";
    transfer["progressAtMs"] = 58;
    proof["collectors"] = Json::array();
    proof["recipientPicked"] = 0;
    proof["pickupUnknown"] = 66;
    const auto progress = Json::parse(give().progress);
    if (progress.at("phase") != "awaiting_receipt" || progress.at("submitted") != 66 || progress.at("thrown") != 66 ||
        progress.at("recipientPicked") != 0 || progress.at("pickupUnknown") != 66 || progress.at("sampledAtMs") != 58)
        throw std::runtime_error("in-flight handoff mixed submitted and received quantities");
    transfer["progressAtMs"] = 19;
    rejects(give);
    transfer.erase("progressAtMs");
    if (!give().progress.empty()) throw std::runtime_error("legacy handoff fabricated a new progress sample");
    frame["action"]["exited"] = true;
    proof["collectors"] = Json::array({{{"uuid",owner},{"count",66}}});
    proof["recipientPicked"] = 66;
    proof["pickupUnknown"] = 0;
    const Json late = proof;
    result["status"] = "blocked";
    proof["recipientPicked"] = 0; proof["pickupUnknown"] = 66; proof["collectors"] = Json::array(); proof["throughSeq"] = 16;
    auto& bound = result["handoffReceipt"] = {{"id","give"},{"work","give"},{"order",frame.at("action").at("order")},{"observation","offer"},
        {"generation",world},{"dimension","overworld"},{"recipient",owner},{"item","dirt"},{"requested",66},{"submitted",66},
        {"originalStatus","blocked"},{"sampledAtMs",150},{"sourceThrough",16},{"receipt",late}};
    if (!give().changed) throw std::runtime_error("original transfer lost its verified throws");
    command["arguments"]["withdrawalWork"] = "withdraw";
    const auto config = dfy::mc::configured_bridge(Json{{"channel","test"},{"bridgeKey",std::string(64,'a')}}.dump());
    const auto wire = [&] { return Json::parse(dfy::mc::partner_request("partner.begin","give",config,"give_item",command.dump())); };
    if (wire().at("skill") != "give_withdrawn_item") throw std::runtime_error("legacy bridge can ignore withdrawal work");
    command["arguments"]["withdrawalWork"] = ""; rejects(wire);
    command["arguments"]["withdrawalWork"] = "withdraw";
    rejects(give);
    transfer["withdrawalWork"] = "withdraw";
    rejects(give);
    bound["withdrawalWork"] = "withdraw";
    if (!give().changed) throw std::runtime_error("original withdrawal and give link lost");
    bound["withdrawalWork"] = "other"; rejects(give);
    command["arguments"].erase("withdrawalWork"); transfer.erase("withdrawalWork"); bound.erase("withdrawalWork");
    bound["item"] = "stone"; rejects(give); bound["item"] = "dirt";
    bound["sourceThrough"] = 20; rejects(give); bound["sourceThrough"] = 16;
    bound["receipt"]["stream"] = owner; rejects(give);
    result.erase("handoffReceipt");
    auto stopped = frame;
    auto& stop_result = stopped["action"]["result"];
    stop_result["status"] = "blocked";
    stop_result["reasonCode"] = "handoff_recipient_distant";
    stop_result.erase("receipt");
    stop_result["transfer"].update(Json{{"submitted",64},{"attemptedClicks",1},{"returnedClicks",1},{"stockAfter",6}});
    stop_result["inventoryDelta"]["dirt"] = -64;
    auto& check = stop_result["recipientCheck"] = {{"observation","offer"},{"generation",world},{"dimension","overworld"},
        {"sampledAtMs",43},{"recipient",owner},{"remaining",2},{"actor",sample.at("actor")},{"target",sample.at("target")},
        {"reasonCode","handoff_recipient_distant"}};
    auto& target = check["target"];
    target["distance"] = target["position"]["x"] = 8;
    const auto partial = [&] { return dfy::mc::partner_reply(stopped.dump(),"give",controller,"give_item",command.dump()); };
    if (!partial().inventory_attempted) throw std::runtime_error("partial handoff lost the original attempt");
    check["remaining"] = 66;
    rejects(partial);
    check["remaining"] = 2;
    check["sampledAtMs"] = 19;
    rejects(partial);
    check["sampledAtMs"] = 51;
    rejects(partial);
    check["sampledAtMs"] = 43;
    check["recipient"] = world;
    rejects(partial);
    check["recipient"] = owner;
    target["distance"] = target["position"]["x"] = 1;
    rejects(partial);
    stop_result["reasonCode"] = check["reasonCode"] = "handoff_recipient_moved";
    if (!partial().inventory_attempted) throw std::runtime_error("change of aim within range was lost");
    target["distance"] = target["position"]["x"] = 1.75;
    rejects(partial);
    stop_result["reasonCode"] = check["reasonCode"] = "handoff_recipient_unavailable";
    target = {{"state","not_tracked"}};
    if (!partial().inventory_attempted) throw std::runtime_error("loss of recipient tracking fabricated a position");

    frame["action"]["skill"] = "observe";
    frame["id"] = "lookup";
    command["arguments"] = {{"mode","handoff_receipt"},{"work","give"}};
    result = {{"status","done"},{"handoffReceipt",{{"id","lookup"},{"work","give"},{"order",2},{"observation","offer"},
        {"generation",world},{"dimension","overworld"},{"recipient",owner},{"item","dirt"},{"requested",66},{"submitted",66},
        {"originalStatus","blocked"},{"sampledAtMs",150},{"sourceThrough",16},{"receipt",late}}}};
    const auto lookup = [&] { return dfy::mc::partner_reply(frame.dump(),"lookup",controller,"observe",command.dump()); };
    if (!lookup().arrived || lookup().changed) throw std::runtime_error("read-only late handoff lost");
    result["handoffReceipt"]["sourceThrough"] = 14;
    rejects(lookup);
    result["handoffReceipt"]["sourceThrough"] = 16;
    result["handoffReceipt"]["work"] = "another-give";
    rejects(lookup);
}

// 用固定读数验证私有收件窗口及查看行动的目标、序号和退出状态。
// 步骤：核对查询帧 → 注入收件断档或替换来源 → 验证到达和非法终态。
void private_protocol() {
    const std::string generation = "12345678-1234-1234-1234-123456789abc", key(64, 'a');
    const auto args = Json{{"generation", generation}, {"after", 1}}.dump();
    const auto request = Json::parse(dfy::mc::inbox_request("r", key, args));
    if (request.at("method") != "chat.read" || request.at("key") != key) throw std::runtime_error("missing pairing");
    const std::string controller(32, 'b');
    const auto listen = Json::parse(dfy::mc::inbox_request("r",key,args,controller));
    if (listen.at("method") != "partner.listen" || listen.at("controller") != controller)
        throw std::runtime_error("partner listen lost its control identity");
    const auto detach = Json{{"generation",generation},{"controller",controller}}.dump();
    const auto takeover = Json::parse(dfy::mc::control_request("r",key,Json{{"generation",generation}}.dump()));
    if (Json::parse(dfy::mc::control_request("r",key,detach)).at("method") != "control.detach" ||
        takeover.at("method") != "control.stop" || takeover.at("scope") != "role")
        throw std::runtime_error("detach and takeover share the wrong protocol method");
    Json detached{{"generation",generation},{"controller",controller},{"order",0},{"phase","released"}};
    Json stop_reply{{"version",1},{"id","r"},{"control",detached}};
    if (Json::parse(dfy::mc::control_reply(stop_reply.dump(),"r",detach)) != detached)
        throw std::runtime_error("detach did not retain the original controller");
    stop_reply["control"]["controller"] = std::string(32,'c');
    rejects([&] { dfy::mc::control_reply(stop_reply.dump(),"r",detach); });
    Json reply{{"version", 1}, {"id", "r"}, {"inbox", {{"generation", generation}, {"owner", generation},
        {"oldest", 2}, {"latest", 2}, {"gap", false}, {"more", false}, {"messages", {{{"sequence", 2}, {"text", "查看"}}}}}}};
    if (Json::parse(dfy::mc::inbox_reply(reply.dump(), "r", args)) != reply.at("inbox")) throw std::runtime_error("inbox lost");
    const auto air_query = Json{{"generation",generation},{"after",1},{"airAfter",1}}.dump();
    if (Json::parse(dfy::mc::inbox_request("r",key,air_query,controller)).at("airAfter") != 1)
        throw std::runtime_error("air cursor lost");
    rejects([&] { dfy::mc::inbox_request("r",key,air_query); });
    auto air_frame = reply;
    air_frame["inbox"]["execution"] = {{"mode","partner"},{"state","ready"}};
    auto& notice = air_frame["inbox"]["airNotice"] = {{"generation",generation},{"dimension","overworld"},{"actor",generation},{"entityId",7},
        {"sequence",2},{"source","entity_metadata.air_supply"},{"airEpisode",{{"episode",1},{"phase","recovered"},{"samples",3},
            {"firstAtMs",4},{"lastAtMs",7},{"firstTicks",0},{"minimumTicks",0},{"lastTicks",8},{"recoveryAtMs",6},{"recoveryTicks",4}}}};
    const auto read_air = [&] { return Json::parse(dfy::mc::inbox_reply(air_frame.dump(),"r",air_query)); };
    if (read_air().at("airNotice") != notice) throw std::runtime_error("recovered air notice lost");
    rejects([&] { dfy::mc::inbox_reply(air_frame.dump(),"r",args); });
    notice["sequence"] = 1;
    rejects(read_air);
    notice["sequence"] = 2;
    air_frame["inbox"]["execution"]["state"] = "busy";
    rejects(read_air);
    auto released = reply;
    released["inbox"]["execution"] = {{"mode","partner"},{"state","released"}};
    if (Json::parse(dfy::mc::inbox_reply(released.dump(), "r", args)) != released.at("inbox"))
        throw std::runtime_error("lost non-executable bridge status");
    released["inbox"]["execution"]["mode"] = "none";
    rejects([&] { dfy::mc::inbox_reply(released.dump(), "r", args); });
    released["inbox"]["execution"] = {{"mode","partner"},{"state","busy"}};
    if (Json::parse(dfy::mc::inbox_reply(released.dump(),"r",args)) != released.at("inbox"))
        throw std::runtime_error("busy bridge was not reported as readable");
    auto presence = reply;
    const Json entered{{"sequence",2},{"type","player.entered"}};
    presence["inbox"]["presence"] = entered;
    presence["inbox"]["messages"][0] = entered;
    if (Json::parse(dfy::mc::inbox_reply(presence.dump(), "r", args)) != presence.at("inbox")) throw std::runtime_error("lost presence");
    presence["inbox"]["messages"][0]["text"] = "invented";
    rejects([&] { dfy::mc::inbox_reply(presence.dump(), "r", args); });
    presence["inbox"]["messages"][0] = entered;
    presence["inbox"]["presence"]["type"] = "player.left";
    rejects([&] { dfy::mc::inbox_reply(presence.dump(), "r", args); });
    presence["inbox"]["presence"]["sequence"] = 3;
    rejects([&] { dfy::mc::inbox_reply(presence.dump(), "r", args); });
    reply["inbox"]["gap"] = true;
    rejects([&] { dfy::mc::inbox_reply(reply.dump(), "r", args); });
    reply["inbox"]["gap"] = false;
    reply["inbox"]["messages"][0]["sequence"] = 3;
    rejects([&] { dfy::mc::inbox_reply(reply.dump(), "r", args); });

    const auto target = Json{{"generation", generation}, {"order", 2}, {"place", "hillside"}}.dump();
    const auto stop = Json::parse(dfy::mc::inspect_request("inspect.stop", "a", key, target));
    if (stop.contains("place") || stop.at("order") != 2) throw std::runtime_error("wrong stop scope");
    Json action = Json::parse(target);
    action.update(Json{{"phase", "arrived"}, {"exited", true}, {"moved", true}, {"stone", nullptr}, {"position", {{"x", 10}, {"y", 2}, {"z", -1}}}});
    Json observed{{"version", 1}, {"id", "a"}, {"action", action}};
    if (!dfy::mc::inspect_reply(observed.dump(), "a", target).arrived) throw std::runtime_error("lost arrival");
    observed["action"]["exited"] = false;
    rejects([&] { dfy::mc::inspect_reply(observed.dump(), "a", target); });
    observed["action"]["exited"] = true;
    observed["action"]["order"] = 3;
    rejects([&] { dfy::mc::inspect_reply(observed.dump(), "a", target); });
}
}

// 用固定跨端消息覆盖有效、撤销、非法上限与错身份。
// 步骤：校验正常回执 → 更改来源和字段 → 验证撤销与配置边界。
int main() {
    try {
        const std::string id = "1.2";
        Json value = {{"version", 1}, {"id", id}, {"state", {
            {"generation", "12345678-1234-1234-1234-123456789abc"}, {"actor", "abcd1234-1234-1234-1234-123456789abc"},
            {"dimension", "overworld"}, {"position", {{"x", -1.5}, {"y", -60}, {"z", 0.5}}},
            {"cobblestone", 5}, {"signalAgeMs", 20}}}};
        if (Json::parse(dfy::mc::world_request(id)).at("method") != "state.read" ||
            Json::parse(dfy::mc::world_reply(value.dump(), id)) != value.at("state")) return 1;
        rejects([&] { dfy::mc::world_reply(value.dump(), "wrong"); });
        auto exploration = value;
        auto& survey = exploration["state"]["survey"];
        survey = {{"order", 2}, {"window", 1}, {"area", "0,-1,2"}, {"sample", 7}, {"returns", {3, 5, 7}}, {"seen", 4}, {"gained", 3}};
        if (Json::parse(dfy::mc::world_reply(exploration.dump(), id, true)).at("survey") != survey) return 1;
        rejects([&] { dfy::mc::world_reply(exploration.dump(), id); });
        survey["returns"] = {3, 3, 7};
        rejects([&] { dfy::mc::world_reply(exploration.dump(), id, true); });
        rejects([&] { dfy::mc::survey_request(id, std::string(64, 'a'), R"({"order":2,"inquiry":"wrong"})"); });
        const Json bad_fields{{"generation", "old"}, {"actor", 1}, {"dimension", "\n"},
            {"position", {{"x", false}, {"y", 0}, {"z", 0}}}, {"cobblestone", -1}, {"signalAgeMs", 1.5}};
        for (const auto& [key, bad] : bad_fields.items()) {
            auto copy = value;
            copy["state"][key] = bad;
            rejects([&] { dfy::mc::world_reply(copy.dump(), id); });
        }
        value["state"] = nullptr;
        if (dfy::mc::world_reply(value.dump(), id) != "null" || dfy::mc::configured_channel(R"({"channel":"test"})") != "test") return 1;
        rejects([] { dfy::mc::configured_channel(R"({"channel":"ok","channel":"also-ok"})"); });
        rejects([] { dfy::mc::configured_channel(R"({"channel":"../outside"})"); });
        private_protocol();
        move_progress_protocol();
        meeting_protocol();
        collect_progress_protocol();
        ground_pickup_protocol();
        chest_protocol();
        chest_transfer_protocol(false);
        chest_transfer_protocol(true);
        handoff_protocol();
        vitals_protocol();
        conditions_protocol();
        survival_placement_protocol();
        meal_protocol();
        const auto source = Json{{"generation","00112233-4455-6677-8899-aabbccddeeff"},{"order",2}};
        const auto config = dfy::mc::configured_bridge(Json{{"channel","test"},{"bridgeKey",std::string(64,'a')}}.dump());
        using dfy::mc::PlayerThinking;
        if (config.player_thinking != PlayerThinking::inherit ||
            dfy::mc::configured_bridge(R"({"channel":"test","playerThinking":"low"})").player_thinking != PlayerThinking::low ||
            dfy::mc::configured_bridge(R"({"channel":"test","playerThinking":"off"})").player_thinking != PlayerThinking::off) return 1;
        rejects([] { dfy::mc::configured_bridge(R"({"channel":"test","playerThinking":"high"})"); });
        const auto envelope = Json{{"context",source},{"arguments",{{"block","dirt"},{"count",2}}}}.dump();
        auto action = source;
        action["controller"] = config.controller;
        for (const auto method : {"partner.begin","partner.read","partner.stop","partner.receipt"}) {
            const auto frame = Json::parse(dfy::mc::partner_request(method,"work",config,"collect",envelope));
            if (frame.at("method") != method || frame.at("context") != action || frame.at("arguments") != Json::parse(envelope).at("arguments")) return 1;
        }
        action.update(Json{{"skill","collect"},{"exited",true},{"result",{{"status","blocked"},{"broken",1}}}});
        Json receipt{{"version",1},{"id","work"},{"action",action}};
        auto detail = receipt;
        const auto detail_args = Json{{"context",source},{"arguments",{{"mode","detail"},{"observation","original"}}}}.dump();
        detail["action"]["skill"] = "observe";
        detail["action"]["result"] = {{"status","done"},{"survey",Json::object()},
            {"sourceObservation",{{"id","original"},{"dimension","overworld"},{"generation",source.at("generation")}}}};
        if (!dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",detail_args).exited) return 1;
        detail["action"]["result"]["sourceObservation"]["id"] = "other";
        rejects([&] { dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",detail_args); });
        detail["action"]["result"]["sourceObservation"]["id"] = "original";
        detail["action"]["result"]["sourceObservation"]["generation"] = "other-world";
        rejects([&] { dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",detail_args); });
        const auto drop_args = Json{{"context",source},{"arguments",{{"mode","drops"},{"item","minecraft:dirt"}}}}.dump();
        const Json origin{{"x",0},{"y",0},{"z",0}};
        const Json dropped{{"entityId",13},{"position",origin},{"distance",0},{"item","dirt"},{"count",2}};
        auto& drops = detail["action"]["result"] = {{"status","done"},{"dropObservation",{{"id","work"},
            {"generation",source.at("generation")},{"dimension","overworld"},{"sampledAtMs",10},{"position",origin},
            {"radius",8},{"coverage","client_tracked_entities"},{"item","dirt"},{"omitted",0},{"unknownStack",0},
            {"unlocated",0},{"entities",Json::array({dropped})}}}};
        if (!dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",drop_args).exited) return 1;
        auto& entries = drops["dropObservation"]["entities"];
        entries.push_back(dropped);
        rejects([&] { dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",drop_args); });
        entries.erase(1);
        entries[0]["distance"] = 3;
        rejects([&] { dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",drop_args); });
        drops.erase("dropObservation");
        rejects([&] { dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",drop_args); });
        const Json target_args{{"context",source},{"arguments",{{"mode","drop"},{"observation","before"},{"entity",source.at("generation")}}}};
        auto& lost = drops["dropTarget"] = {{"observation","before"},{"entity",source.at("generation")},{"generation",source.at("generation")},
            {"dimension","overworld"},{"observedAtMs",10},{"sampledAtMs",11},{"radius",8},{"state","not_tracked"},
            {"original",{{"entityId",13},{"item","dirt"},{"count",2}}}};
        const auto recheck = [&] { return dfy::mc::partner_reply(detail.dump(),"work",config.controller,"observe",target_args.dump()); };
        if (!recheck().exited) return 1;
        lost["entityId"] = 13;
        rejects(recheck);
        lost.erase("entityId");
        lost["entity"] = "11112233-4455-6677-8899-aabbccddeeff";
        rejects(recheck);
        const auto partial = dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"collect",envelope);
        const auto speech = Json{{"context",source},{"arguments",{{"text","我在这儿。"}}}}.dump();
        auto delivered = receipt;
        delivered["action"]["skill"] = "reply";
        delivered["action"]["result"] = {{"status","blocked"},{"sent",false},{"delivery","not_sent"}};
        if (dfy::mc::partner_reply(delivered.dump(),"work",config.controller,"reply",speech).delivery != dfy::mc::ReplyDelivery::not_sent)
            return 1;
        delivered["action"]["result"]["sent"] = true;
        rejects([&] { dfy::mc::partner_reply(delivered.dump(),"work",config.controller,"reply",speech); });
        if (!partial.exited || partial.arrived || Json::parse(partial.payload).at("broken") != 1) return 1;
        rejects([&] { dfy::mc::partner_reply(receipt.dump(),"work",std::string(32,'b'),"collect",envelope); });
        receipt["action"]["order"] = 1;
        rejects([&] { dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"collect",envelope); });
        const auto placement = Json{{"context",source},{"arguments",{{"block","minecraft:oak_door"},{"x",1},{"y",-60},{"z",3}}}}.dump();
        const Json survival{{"value","survival"},{"revision",1},{"source","login"},{"sampledAtMs",2}};
        const Json mode{{"start",survival},{"latest",survival}};
        action = source;
        action["controller"] = config.controller;
        action.update(Json{{"skill","place"},{"exited",true},{"result",{{"status","interrupted"},{"placementAttempted",true},
            {"placed",true},{"placementMode",mode},{"materialBefore",1},{"materialAfter",0},{"blocks",Json::array({{{"block","oak_door"},{"x",1},{"y",-60},{"z",3},{"half","lower"}},
                {{"block","oak_door"},{"x",1},{"y",-59},{"z",3},{"half","upper"}}})}}}});
        receipt["action"] = action;
        const auto placed = dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"place",placement);
        if (!placed.exited || placed.arrived || !placed.placement_verified || !placed.placement_attempted) return 1;
        receipt["action"]["result"]["blocks"][1]["z"] = 4;
        rejects([&] { dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"place",placement); });
        const auto crafting = Json{{"context",source},{"arguments",{{"item","minecraft:oak_planks"},{"count",4},{"ingredient","oak_log"}}}}.dump();
        receipt["action"].update(Json{{"skill","craft"},{"result",{{"status","done"},{"item","oak_planks"},{"count",4},{"craftAttempted",true},
            {"craft",{{"ingredient","oak_log"},{"consumed",1},{"produced",4},{"remaining",0},{"batches",1},{"completedBatches",1}}},
            {"inventoryDelta",{{"oak_log",-1},{"oak_planks",4}}}}}});
        const auto crafted = dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"craft",crafting);
        if (!crafted.changed || !crafted.craft_attempted) return 1;
        receipt["action"]["result"]["inventoryDelta"]["oak_planks"] = 0;
        rejects([&] { dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"craft",crafting); });
        const Json first{{"x",1},{"y",-60},{"z",3}}, second{{"x",2},{"y",-60},{"z",3}};
        const auto fill = Json{{"context",source},{"arguments",{{"block","dirt"},{"cells",Json::array({first,second})},
            {"sourceMessage",1},{"taskRevision",2}}}}.dump();
        auto blocked = first;
        blocked.update(Json{{"before","air"},{"block","air"},{"status","blocked"},{"reasonCode","no_support"}});
        auto complete = second;
        complete.update(Json{{"before","air"},{"block","dirt"},{"status","placed"},{"material",{{"mode",mode},{"before",1},{"after",0}}}});
        auto change = second;
        change.update(Json{{"before","air"},{"after","dirt"}});
        action = source;
        action["controller"] = config.controller;
        action.update(Json{{"skill","fill_target"},{"exited",true},{"result",{{"status","blocked"},{"placementAttempted",true},
            {"sourceMessage",1},{"taskRevision",2},{"cells",Json::array({blocked,complete})},{"changes",Json::array({change})}}}});
        action["result"]["placementMode"] = mode;
        receipt["action"] = action;
        if (!dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"fill_target",fill).changed) return 1;
        receipt["action"]["result"]["cells"][1]["material"]["after"] = 1;
        rejects([&] { dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"fill_target",fill); });
        receipt["action"] = action;
        receipt["action"]["result"]["cells"][0]["x"] = 2;
        rejects([&] { dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"fill_target",fill); });
        receipt["action"] = action;
        receipt["action"]["result"]["changes"][0]["x"] = 3;
        rejects([&] { dfy::mc::partner_reply(receipt.dump(),"work",config.controller,"fill_target",fill); });
        return 0;
    } catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
