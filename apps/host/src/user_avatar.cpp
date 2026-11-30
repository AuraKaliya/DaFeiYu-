#include "message_store_db.hpp"

namespace dfy::app {
// 以 96×96 的 RGB 像素分别保存用户与大肥鱼头像，空串表示默认图标。只在修订不同时返回图像。
// 步骤：检查定长像素编码 → 按原修订原子更新 → 读回实际修订及冲突状态。
nlohmann::json MessageStore::avatar(std::string_view owner,std::int64_t revision,const std::string* pixels) {
    constexpr std::size_t encoded_size=96*96*3/3*4;
    constexpr auto alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (owner!="user" && owner!="assistant") throw std::invalid_argument("avatar: invalid owner");
    if (pixels && (revision<0 || (!pixels->empty() &&
        (pixels->size()!=encoded_size || pixels->find_first_not_of(alphabet)!=pixels->npos))))
        throw std::invalid_argument("avatar: invalid image");
    std::lock_guard lock(state_->mutex);
    // 当前连接串行访问；条件更新同时防止另一个连接用旧头像覆盖新修订。
    if (pixels) {
        message_db::Statement save(state_->db,"UPDATE profile_avatar SET pixels=?1,revision=revision+1 WHERE owner=?3 AND revision=?2 AND pixels<>?1");
        save.bind(1,*pixels); save.bind(2,revision); save.bind(3,owner); save.next();
    }
    message_db::Statement get(state_->db,"SELECT revision,CASE WHEN revision=? AND ?=0 THEN '' ELSE pixels END FROM profile_avatar WHERE owner=?");
    get.bind(1,revision); get.bind(2,pixels!=nullptr); get.bind(3,owner);
    if (!get.next()) throw std::runtime_error("avatar: unavailable");
    const auto current=get.number(0);
    nlohmann::json result{{"revision",std::to_string(current)}};
    if (pixels || current!=revision) {
        auto content=get.text(1);
        if (pixels) result["state"]=content==*pixels ? "saved" : "conflict";
        result["pixels"]=std::move(content);
    }
    return result;
}
}
