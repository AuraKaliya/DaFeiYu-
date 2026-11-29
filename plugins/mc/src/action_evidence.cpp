#include "action_evidence.hpp"

namespace dfy::mc {
namespace {
using Json = nlohmann::json;
struct Field { const char* name; const char* path; const char* kind; };
constexpr Field arguments[] = {
    {"x","/x","number?"},{"y","/y","number?"},{"z","/z","number?"},{"place","/place","text?"},
    {"distance","/distance","integer?"},{"message","/message","integer?"},{"item","/item","text?"},
    {"block","/block","text?"},{"count","/count","integer?"},{"requiredStock","/requiredStock","integer?"},
    {"observation","/observation","text?"},{"entity","/entity","text?"},{"route","/route","text?"},
    {"laps","/laps","integer?"},{"ingredient","/ingredient","text?"},{"pickupItem","/pickupItem","text?"},
    {"source","/source","text?"},{"resumeWork","/resumeWork","text?"},{"grant","/grant","text?"},
    {"question","/question","text?"},{"index","/index","integer?"},{"generation","/generation","text?"},
    {"order","/order","integer?"},{"waypoints","/waypoints","#"},{"exact","/exact","boolean?"},{"recipient","/recipient","text?"},{"targetCells","/cells","#"},{"taskRevision","/taskRevision","integer?"},{"sourceMessage","/sourceMessage","integer?"}
};
constexpr Field motion[] = {
    {"arrived","/arrived","boolean?"},{"moved","/moved","boolean?"},{"observed","/observed","boolean?"},
    {"x","/position/x","number?"},{"y","/position/y","number?"},{"z","/position/z","number?"},
    {"laps","/route/laps","integer?"},{"requestedLaps","/route/requested","integer?"},{"checkpoints","/route/checkpoints","#"},
    {"stock","/stock","integer?"},{"carriedLower","/carried/lower","integer?"},{"carriedUpper","/carried/upper","integer?"},
    {"phase","/progress/phase","text?"},{"distance","/progress/distance","number?"}
};
constexpr Field terrain[] = {
    {"broken","/broken","integer?"},{"changedCells","/changes","#"},{"started","/started","boolean?"},
    {"pickupLower","/pickup/lower","integer?"},{"pickupUpper","/pickup/upper","integer?"},
    {"stockBefore","/stock/before","integer?"},{"stockAfter","/stock/after","integer?"},{"stockItem","/stock/item","text?"},
    {"placed","/placed","boolean?"},{"placementAttempted","/placementAttempted","boolean?"},
    {"materialBefore","/materialBefore","integer?"},{"materialAfter","/materialAfter","integer?"},
    {"consumed","/craft/consumed","integer?"},{"produced","/craft/produced","integer?"},
    {"remaining","/craft/remaining","integer?"},{"craftAttempted","/craftAttempted","boolean?"}
};
constexpr Field inventory[] = {
    {"verifiedPickup","/pickup/verifiedCount","integer?"},{"pickupAttempted","/pickup/approachAttempted","boolean?"},
    {"stockBefore","/pickup/stockBefore","integer?"},{"stockAfter","/pickup/stockAfter","integer?"},
    {"stockCurrent","/pickup/stockCurrent","boolean?"},{"remainingState","/pickup/effect/remainingState","text?"},
    {"pendingPickup","/pickup/effect/pendingPickup","integer?"},{"meal","/meal/state","text?"},
    {"useAttempted","/meal/attempted","boolean?"},{"handBefore","/meal/before/hand","integer?"},
    {"handAfter","/meal/handAfter","integer?"},{"breadBefore","/meal/before/stock","integer?"},
    {"breadAfter","/meal/stockAfter","integer?"},{"foodBefore","/meal/before/food","integer?"},{"foodAfter","/meal/foodAfter","integer?"}
};

// 从动作层原件选取已声明的标量，缺测和空值保留为空缺。
template<std::size_t N>
Json project(bool definition, const Json& data, const Field (&fields)[N]) {
    Json out = Json::object();
    for (const auto& field : fields) {
        const std::string_view kind = field.kind;
        if (definition) { out[field.name] = kind == "#" ? "integer?" : kind; continue; }
        const Json::json_pointer path(field.path);
        if (!data.contains(path)) continue;
        const auto& value = data.at(path);
        if (kind == "#" && value.is_array()) out[field.name] = value.size();
        else if ((kind == "integer?" && value.is_number_integer()) || (kind == "number?" && value.is_number()) ||
            (kind == "boolean?" && value.is_boolean()) || (kind == "text?" && value.is_string() && value.get_ref<const std::string&>().size() <= 1024))
            out[field.name] = value;
    }
    return out;
}
}

// 汇总逐格和指定拾取对象的实读数，不把未观察的格当作失败或已放置。
Json action_fields(bool definition, const Json& args, const Json& receipt) {
    auto blocks = project(definition,receipt,terrain);
    for (const auto* state : {"placed","present","blocked"}) {
        const auto key = std::string(state)+"Cells";
        if (definition) blocks[key] = "integer?";
        else if (receipt.contains("cells") && receipt.at("cells").is_array()) {
            int count = 0;
            for (const auto& cell : receipt.at("cells")) if (cell.is_object() && cell.value("status","") == state) ++count;
            blocks[key] = count;
        }
    }
    if (definition) blocks["selfCollected"] = "integer?";
    else if (receipt.contains("pickups")) {
        auto item = args.value("pickupItem",args.value("item",""));
        if (item.starts_with("minecraft:")) item.erase(0,10);
        const auto counts = receipt.at("pickups").value("selfCollected",Json::object());
        if (counts.contains(item) && counts.at(item).is_number_integer()) blocks["selfCollected"] = counts.at(item);
    }
    return {{"arguments",project(definition,args,arguments)},{"motion",project(definition,receipt,motion)},
        {"terrain",std::move(blocks)},{"inventory",project(definition,receipt,inventory)}};
}
}
