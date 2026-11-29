#include "message_store_db.hpp"
#include <array>

namespace dfy::app::message_db {
// 只索引主人声明的对象和条件，语料中的重复原件不会为额外命中加分。
void index_case_terms(sqlite3* db,const std::string& name,const nlohmann::json& scope) {
    for(const std::string kind:{"name","object","measure","conditions"}) {
        Statement add(db,"INSERT OR IGNORE INTO case_term(name,kind,term) VALUES(?,?,?)");
        add.bind(1,name); add.bind(2,kind); add.bind(3,kind=="name" ? name : scope.at(kind).get_ref<const std::string&>()); add.next();
    }
}
// 同等级里没有可选组时区分主人排除和从未命中，遇到第二个可选组即保留歧义。
void CaseTermMatch::consider(const std::string& candidate,const std::set<std::string>& denied) {
    if (denied.contains(candidate)) {excluded=name.empty() && !ambiguous; return;}
    excluded=false;
    if (name.empty()) name=candidate;
    else if (name!=candidate) ambiguous=true;
}
// 以档案内登记的对象、别称或比较键确定所有排除组；条件、度量和事实不参与认名。
// 步骤：折叠每个排除词 → 优先整项登记，否则核对编号边界内的片段 → 保留同名组。
std::set<std::string> excluded_case_names(sqlite3* db,const std::vector<std::string>& words) {
    std::set<std::string> denied;
    if (words.empty()) return denied;
    Statement query(db,"WITH words(word) AS (SELECT DISTINCT dfy_case_fold(value) FROM json_each(?) WHERE value<>''),"
        "matches(name,word,exact) AS (SELECT t.name,q.word,dfy_case_fold(t.term)=q.word FROM case_term t JOIN words q "
        "ON dfy_number_match(t.term,q.word) WHERE t.kind IN('name','object','alias')), "
        "ranked AS (SELECT name,exact,max(exact) OVER(PARTITION BY word) AS best FROM matches) "
        "SELECT DISTINCT name FROM ranked WHERE exact=best");
    query.bind(1,nlohmann::json(words).dump());
    while(query.next()) denied.insert(query.text(0));
    return denied;
}
// 对象、键或显式别名是定位依据，度量、适用条件与有效检查点仅参与消歧。
// 步骤：归并可见组的字段命中 → 选最高等级并过滤排除对象 → 返回唯一可选组或歧义。
CaseTermMatch resolve_case_terms(sqlite3* db,const std::vector<std::string>& topics,const std::set<std::string>& denied) {
    CaseTermMatch match;
    if (topics.size()==1) {
        Statement key(db,"SELECT c.name FROM observation_case c WHERE c.name=? AND EXISTS(SELECT 1 FROM case_member m WHERE m.name=c.name AND m.active=1)");
        key.bind(1,topics.front()); if(key.next()) {match.consider(key.text(0),denied); return match;}
    }
    Statement query(db,
        "WITH words(word) AS(VALUES(?1),(?2),(?3)),q(word) AS(SELECT DISTINCT lower(trim(word)) FROM words WHERE trim(word)<>''),"
        "hits(name,word,anchor,exact) AS("
        "SELECT t.name,q.word,t.kind IN('object','alias','name'),t.term=q.word FROM case_term t JOIN q "
        "WHERE instr(lower(t.term),q.word)>0 AND (q.word NOT GLOB '*[0-9０-９]*' OR dfy_number_match(t.term,q.word)) "
        "AND EXISTS(SELECT 1 FROM case_member m WHERE m.name=t.name AND m.active=1) "
        "UNION ALL SELECT m.name,q.word,0,1 FROM q JOIN case_member m ON m.checkpoint=q.word COLLATE NOCASE WHERE m.active=1 GROUP BY m.name,q.word),"
        "unique_hits(name,word,anchor,exact_anchor,exact) AS(SELECT name,word,max(anchor),max(anchor*exact),max(exact) FROM hits GROUP BY name,word) "
        "SELECT name,count(*) AS coverage,sum(exact_anchor) AS specific,sum(anchor) AS subjects,sum(exact) AS full,"
        "max(CASE WHEN word=lower(trim(?1)) THEN exact_anchor ELSE 0 END) FROM unique_hits "
        "GROUP BY name HAVING subjects>0 AND coverage=(SELECT count(*) FROM q) ORDER BY specific DESC,subjects DESC,full DESC,name LIMIT ?4");
    for(std::size_t i=0;i<3;++i) query.bind(static_cast<int>(i+1),i<topics.size() ? topics[i] : std::string{});
    query.bind(4,denied.empty() ? 2 : -1);
    if(!query.next()) return resolve_composed_terms(db,topics,denied);
    const auto score=[&]{return std::array{query.number(1),query.number(2),query.number(3),query.number(4)};};
    const auto best=score();
    if(!query.number(5)) {
        // 未折叠的子串可能只落在旁机；先检查是否有整项等价的登记名。
        const auto whole=resolve_composed_terms(db,topics,denied,true);
        if(!whole.name.empty() || whole.ambiguous || whole.registered || whole.excluded) return whole;
    }
    do {match.consider(query.text(0),denied);} while(!match.ambiguous && query.next() && score()==best);
    if(match.ambiguous) match.name.clear();
    return match;
}
}
