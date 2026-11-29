#pragma once
#include "message_store.hpp"
#include <winsqlite/winsqlite3.h>
#include <mutex>
#include <set>

namespace dfy::app::message_db {
struct MemoryBasis { std::string kind,dependency; std::int64_t record; };
// 在写入回执或从旧档案重建索引时，同事务核对一条消息的待办状态。
void index_delivery(sqlite3* db,std::int64_t id,const nlohmann::json& receipt);
// 只接受当前档案签发的完整原件号。
std::int64_t memory_message(std::string_view identity,const std::string& conversation);
// 取已获正式接纳的主人原话。
std::optional<std::string> owner_quote(sqlite3* db,std::int64_t id);
// 与本次复盘的游标和结论同事务登记轮转进度。
void complete_idle_queue(sqlite3* db,IdleQueue queue);
// 检验同档案原件的可见性、证据种类及撤权依赖。
std::optional<MemoryBasis> resolve_basis(sqlite3* db,const std::string& profile,const std::string& reference);
// 从本档案完整回执号核对一次原生直接采样，转发与缺少采样字段的结果不可登记。
std::optional<nlohmann::json> verified_channel_observation(sqlite3* db,const std::string& profile,const std::string& reference);
// 按不可变比较条件绑定一份独立读回或已收报告，同一原件不会增加票数。
void link_case_member(sqlite3* db,const std::string& profile,const std::string& name,const std::string& checkpoint,
    const std::string& reference,std::string_view attribution);
// 原件撤权与依赖它的比较解释在同一写事务中停用。
void revoke_case_basis(sqlite3* db,const std::string& dependency);
// 新登记和升级已有比较共用同一份主题字段索引。
void index_case_terms(sqlite3* db,const std::string& name,const nlohmann::json& scope);
// 为当前连接登记字宽折叠及数字边界函数，不改写档案。
void register_case_matching(sqlite3* db);
struct CaseTermMatch {
    std::string name;
    bool ambiguous=false,registered=false,excluded=false;
    // 只在同一匹配等级内排除登记键，保留同名的其他候选和仍未解决的歧义。
    void consider(const std::string& candidate,const std::set<std::string>& denied);
};
// 仅按档案的对象名、登记别称和比较键展开排除范围，不读取原件和证据。
std::set<std::string> excluded_case_names(sqlite3* db,const std::vector<std::string>& words);
// 对有可见依据的最高匹配组应用排除范围，多个候选仍需主人澄清。
CaseTermMatch resolve_case_terms(sqlite3* db,const std::vector<std::string>& topics,const std::set<std::string>& denied);
// 检查整项登记名或组合问词，保留已登记主对象对相近候选的约束。
CaseTermMatch resolve_composed_terms(sqlite3* db,const std::vector<std::string>& topics,const std::set<std::string>& denied,bool whole_only=false);
// 在任务原件的写事务内索引独立核验过的观察，旧档案升级也复用同一规则。
void index_task_observation(sqlite3* db, std::int64_t id, const nlohmann::json& task);
// 将结构化预测应用到独立读回，供个人理解和知识验核共用。
std::string_view task_prediction(const nlohmann::json& claim,std::string_view before,std::string_view expected,std::string_view actual);
// 在新观察事务内撤下被读回反驳的已发布规律，返回受影响的条目键。
std::vector<std::string> withdraw_challenged_knowledge(sqlite3* db,std::int64_t task);
// 保存已采用摘要的原件及其主人来信依赖，允许跨检查点查回。
void index_recent_origins(sqlite3* db);
// 在实际送达事务中为已有检查点保存之后结算的私聊原件号。
void index_recent_reply(sqlite3* db,std::int64_t reply,std::string_view parent);
// 用同一编码预算分段读取原件，返回下一段的 UTF-8 字节位置。
nlohmann::json original_page(nlohmann::json item,std::string_view text,std::size_t offset);
// 将系统返回码映射为可公开核对的失败，避免泄漏 SQL 参数或消息正文。
inline void check(int code) {
    if (code!=SQLITE_OK) throw std::runtime_error("messages: SQLite error "+std::to_string(code));
}
// 执行宿主内置的固定 SQL。
inline void sql(sqlite3* db, const char* text) { check(sqlite3_exec(db,text,nullptr,nullptr,nullptr)); }

struct Transaction {
    enum Mode { write, read };
    sqlite3* db;
    // 写入先取得写序列，纯读按首次查询冻结目录与原件的同一快照。
    explicit Transaction(sqlite3* connection,Mode mode=write) : db(connection) { sql(db,mode==write ? "BEGIN IMMEDIATE" : "BEGIN"); }
    // 失败或异常离开时撤销本次写入。
    ~Transaction() { if (db) sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr); }
    // 写盘成功后转移到已完成状态，提交失败仍保留回滚责任。
    void commit() { sql(db,"COMMIT"); db = nullptr; }
};
struct Statement {
    sqlite3_stmt* stmt = nullptr;
    // 预编译一条固定语句，由本作用域独占游标。
    Statement(sqlite3* db, const char* text) { check(sqlite3_prepare_v2(db,text,-1,&stmt,nullptr)); }
    // 归还语句和它持有的读取位置。
    ~Statement() { sqlite3_finalize(stmt); }
    // 将带长度的 UTF-8 数据复制为 SQL 参数。
    void bind(int column, std::string_view value) {
        check(sqlite3_bind_text64(stmt,column,value.data(),value.size(),SQLITE_TRANSIENT,SQLITE_UTF8));
    }
    // 不经浮点格式转换绑定消息或修订号。
    void bind(int column, std::int64_t value) { check(sqlite3_bind_int64(stmt,column,value)); }
    // 读取下一行并区分正常结束与存储失败。
    bool next() {
        const int result = sqlite3_step(stmt);
        if (result!=SQLITE_ROW && result!=SQLITE_DONE) check(result);
        return result==SQLITE_ROW;
    }
    // 读取本行非空的整数列。
    std::int64_t number(int column) const { return sqlite3_column_int64(stmt,column); }
    // 在游标前进前复制数据库给出的 UTF-8 文本。
    std::string text(int column) const {
        const auto* value = sqlite3_column_text(stmt,column);
        if (!value) throw std::runtime_error("messages: missing stored text");
        return {reinterpret_cast<const char*>(value),static_cast<std::size_t>(sqlite3_column_bytes(stmt,column))};
    }
};
}

namespace dfy::app {
struct MessageStore::State : TaskObservationWriter {
    sqlite3* db = nullptr;
    std::mutex mutex;
    std::string conversation;
    // 在本连接的一次事务内提交任务、来源关联与受影响知识的撤回。
    std::vector<std::string> record(const nlohmann::json& task) override;
    // 关闭此实例打开的唯一数据库句柄。
    ~State() { if (db) sqlite3_close_v2(db); }
};
}
