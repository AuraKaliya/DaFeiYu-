#include "delegation_store.hpp"
#include "message_store_db.hpp"
#include <dafeiyu/utf8.hpp>

namespace dfy::app {
using namespace message_db;
namespace {
constexpr auto columns = "SELECT ref,package,version,binding,host,generation,goal,phase,effect,detail,message,following,previous_ref,"
    "coalesce((SELECT ref FROM delegation AS child WHERE child.previous_ref<>'' AND child.previous_ref=delegation.ref),'') FROM delegation ";
// 复制一行已持久化的委托，返回值不借用数据库页。
Delegation row(const Statement& q) {
    return {q.text(0),q.text(1),q.text(2),q.text(3),q.text(4),q.text(5),q.text(6),
        q.text(7),q.text(8),q.text(9),q.number(10),q.number(11)!=0,q.text(12),q.text(13)};
}
// 验证需持久化并会交给用户或模型的文本。
bool valid(std::string_view value,std::size_t limit) {
    return !value.empty() && value.size()<=limit && value.find(char{})==value.npos && runtime::valid_utf8(value);
}
}
// 建立绑定真实主人来信的提案，遇同号重投只接受完全一致的原始条件。
// 步骤：核对来信与载荷 → 写入或复用原行 → 复查身份后提交。
Delegation DelegationStore::propose(std::int64_t message,std::string package,std::string version,std::string binding,
    std::string host,std::string generation,std::string goal,std::string replaces) {
    if (!valid(package,64) || !valid(version,64) || !valid(binding,128) || !valid(host,128) ||
        !valid(generation,32) || !valid(goal,1024) || goal.find_first_not_of(" \r\n\t")==goal.npos)
        throw std::invalid_argument("work: invalid proposal");
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Transaction tx(state.db);
    Statement owner(state.db,"SELECT 1 FROM messages WHERE id=? AND source IN ('desktop','terminal') "
        "AND json_extract(envelope,'$.sender')='user' AND json_extract(envelope,'$.route')='send'");
    owner.bind(1,message);
    if (!owner.next()) throw std::invalid_argument("work: owner message required");
    const auto ref=store_.conversation()+"/work/"+std::to_string(message);
    if (!replaces.empty()) {
        Statement retire(state.db,"UPDATE delegation SET following=0 WHERE ref=? AND package=? AND binding=? AND version=? AND message<>? "
            "AND (following=1 OR EXISTS(SELECT 1 FROM delegation child WHERE child.ref=? AND child.previous_ref=?))");
        retire.bind(1,replaces); retire.bind(2,package); retire.bind(3,binding); retire.bind(4,version); retire.bind(5,message);
        retire.bind(6,ref); retire.bind(7,replaces);
        retire.next();
        if (sqlite3_changes(state.db)!=1) throw std::invalid_argument("work: original proposal withdrawn, revised or rebound");
    }
    Statement put(state.db,"INSERT INTO delegation(ref,message,package,version,binding,host,generation,goal,previous_ref) "
        "VALUES(?,?,?,?,?,?,?,?,?) ON CONFLICT(ref) DO NOTHING");
    put.bind(1,ref); put.bind(2,message); put.bind(3,package); put.bind(4,version);
    put.bind(5,binding); put.bind(6,host); put.bind(7,generation); put.bind(8,goal); put.bind(9,replaces); put.next();
    Statement get(state.db,(std::string(columns)+"WHERE ref=?").c_str());
    get.bind(1,ref);
    if (!get.next()) throw std::runtime_error("work: missing proposal");
    auto value=row(get);
    if (value.package!=package || value.version!=version || value.binding!=binding || value.goal!=goal ||
        value.host!=host || value.generation!=generation || value.previous!=replaces) throw std::invalid_argument("work: proposal conflict");
    tx.commit();
    return value;
}
// 按完整的不可变引用读取本档案中的原件。
Delegation DelegationStore::read(const std::string& ref) const {
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,(std::string(columns)+"WHERE ref=?").c_str());
    q.bind(1,ref);
    if (!q.next()) throw std::invalid_argument("work: unknown reference");
    return row(q);
}
// 用单次条件更新抢占首次派发权，崩溃后的 checking 仅可只读查证。
bool DelegationStore::claim(const Delegation& target) {
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,"UPDATE delegation SET phase='checking' WHERE ref=? AND phase='proposed' AND following=1 "
        "AND host=? AND generation=? AND version=? AND binding=?");
    q.bind(1,target.ref); q.bind(2,target.host); q.bind(3,target.generation); q.bind(4,target.version); q.bind(5,target.binding);
    q.next();
    return sqlite3_changes(state.db)==1;
}
// 只推进原工作；退出先于实效到达时，允许同一原号补上首次确认的实效。
void DelegationStore::observe(const std::string& ref,bool accepted,bool exited,std::string_view effect,std::string_view detail) {
    if ((effect!="unknown" && effect!="applied" && effect!="not_applied") ||
        (!detail.empty() && !valid(detail,2048))) throw std::invalid_argument("work: invalid receipt");
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,"UPDATE delegation SET phase=CASE WHEN ? AND ? THEN 'finished' WHEN ? THEN 'declined' WHEN ? THEN 'accepted' ELSE phase END,"
        "effect=CASE WHEN ?='unknown' THEN effect ELSE ? END,detail=? WHERE ref=? AND (phase IN ('checking','accepted') "
        "OR (phase='finished' AND effect='unknown' AND ?12 AND ?11 AND ?9!='unknown')) "
        "AND (effect='unknown' OR ?9='unknown' OR effect=?10) AND (phase!='accepted' OR ?11)");
    q.bind(1,exited); q.bind(2,accepted); q.bind(3,exited); q.bind(4,accepted); q.bind(5,effect); q.bind(6,effect);
    q.bind(7,detail); q.bind(8,ref); q.bind(9,effect); q.bind(10,effect); q.bind(11,accepted); q.bind(12,exited); q.next();
}
// 停止该委托的通知和未使用许可，保留实际已经发生的工作。
void DelegationStore::withdraw(const std::string& ref) {
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,"UPDATE delegation SET following=0 WHERE ref=?");
    q.bind(1,ref); q.next();
}
// 在待办索引内按原件轮转，进程重启从头检查未投递事项。
std::optional<Delegation> DelegationStore::next(std::int64_t after) const {
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,(std::string(columns)+"WHERE following=1 AND notified=0 AND phase!='proposed' AND message>? ORDER BY message LIMIT 1").c_str());
    q.bind(1,after);
    return q.next() ? std::optional(row(q)) : std::nullopt;
}
// 渠道原件落盘后才标记通知完成，崩溃时可按同一投递号再次核对。
void DelegationStore::notified(const std::string& ref) {
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,"UPDATE delegation SET notified=1 WHERE ref=? AND phase IN ('finished','declined')");
    q.bind(1,ref); q.next();
}
// 按主人来信倒序列出最近的委托，详情仍沿完整原号读取。
nlohmann::json DelegationStore::recent() const {
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,"SELECT ref,goal,phase,following FROM delegation ORDER BY message DESC LIMIT 8");
    auto result=nlohmann::json::array();
    while (q.next()) result.push_back({{"reference",q.text(0)},{"goal",q.text(1)},{"phase",q.text(2)},{"following",q.number(3)!=0}});
    return result;
}
// 在本档案判断是否有委托可供查询。
bool DelegationStore::has_work() const {
    auto& state=*store_.state_;
    std::lock_guard lock(state.mutex);
    Statement q(state.db,"SELECT 1 FROM delegation LIMIT 1");
    return q.next();
}
}
