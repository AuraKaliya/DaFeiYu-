#include "message_store_db.hpp"
#include "chat_log.hpp"

namespace dfy::app {
using namespace message_db;
namespace {
using Json = nlohmann::json;
// 旧档案重建后也可能保留单个新列，升级时只补齐缺少的列。
bool has_column(sqlite3* db,std::string_view table,std::string_view name) {
    Statement columns(db,"SELECT 1 FROM pragma_table_info(?) WHERE name=?");
    columns.bind(1,table); columns.bind(2,name);
    return columns.next();
}
}

// 独立档案调用者可沿用无诊断写口的入口。
MessageStore::MessageStore(const std::filesystem::path& profile) : MessageStore(profile,nullptr) {}

// 只在升级事务提交后报告迁移，失败时保留公开类别并向调用方传播原异常。
// 步骤：跟踪初始化阶段 → 核对提交结果 → 发布升级或故障证据。
MessageStore::MessageStore(const std::filesystem::path& profile,SoftwareLog* log) : state_(std::make_unique<State>()) {
    std::string_view stage="directory";
    std::int64_t previous=-1;
    try { initialize(profile,stage,previous); }
    catch (const SqliteError& e) {
        ChatLog::database(log,stage,error_category(e.code),previous,e.code);
        throw;
    } catch (const std::filesystem::filesystem_error&) {
        ChatLog::database(log,stage,"filesystem",previous);
        throw;
    } catch (const std::exception&) {
        ChatLog::database(log,stage,stage=="version" ? "unsupported_version" : "invalid_record",previous);
        throw;
    }
    if (previous>0 && previous<schema_version) ChatLog::database(log,"migration","",previous,0,state_->conversation);
}

// 默认回滚日志和完整同步使原文接纳先于业务交付，逻辑会话号只在新库签发。
// 步骤：打开目录内的数据库 → 识别版本 → 原子建表与签发身份 → 读取固定身份。
void MessageStore::initialize(const std::filesystem::path& profile,std::string_view& stage,std::int64_t& previous) {
    std::filesystem::create_directories(profile);
    stage="open";
    const auto path = (profile/"main-conversation.sqlite3").u8string();
    check(sqlite3_open_v2(reinterpret_cast<const char*>(path.c_str()),&state_->db,SQLITE_OPEN_READWRITE|SQLITE_OPEN_CREATE,nullptr));
    auto* db = state_->db;
    stage="setup";
    register_case_matching(db);
    check(sqlite3_busy_timeout(db,150));
    sql(db,"PRAGMA synchronous=FULL");
    stage="begin";
    Transaction transaction(db);
    {
        stage="version";
        {
            Statement version(db,"PRAGMA user_version");
            const bool found=version.next();
            if (found) previous=version.number(0);
            if (!found || previous>schema_version) throw std::runtime_error("messages: unsupported database version");
        }
        stage=previous==0 ? "create" : "migration";
        if (previous==0) {
            sql(db,"CREATE TABLE conversation(id TEXT NOT NULL); INSERT INTO conversation VALUES(lower(hex(randomblob(16))));"
                "CREATE TABLE messages(id INTEGER PRIMARY KEY,source TEXT NOT NULL,submission TEXT NOT NULL,envelope TEXT NOT NULL,"
                "utc INTEGER NOT NULL,latest INTEGER NOT NULL DEFAULT 0,UNIQUE(source,submission));"
                "CREATE TABLE receipts(rev INTEGER PRIMARY KEY,message INTEGER NOT NULL,body TEXT NOT NULL);"
                "CREATE INDEX receipt_history ON receipts(message,rev); PRAGMA user_version=1");
        }
        if (previous<2) {
            sql(db,"CREATE TABLE outbox(message INTEGER PRIMARY KEY)");
            Statement existing(db,"SELECT m.id,r.body FROM messages m JOIN receipts r ON r.rev=m.latest");
            while (existing.next()) index_delivery(db,existing.number(0),Json::parse(existing.text(1)));
            sql(db,"PRAGMA user_version=2");
        }
        if (previous<3) sql(db,"ALTER TABLE conversation ADD COLUMN memory_revision INTEGER NOT NULL DEFAULT 0;"
            "CREATE TABLE personal_memory(message INTEGER PRIMARY KEY,topic TEXT NOT NULL,active INTEGER NOT NULL);"
            "CREATE INDEX active_memory_topic ON personal_memory(topic,message DESC) WHERE active=1; PRAGMA user_version=3");
        if (previous<4) sql(db,"ALTER TABLE personal_memory ADD COLUMN kind TEXT NOT NULL DEFAULT '';"
            "CREATE TABLE memory_review(message INTEGER PRIMARY KEY,series INTEGER NOT NULL,version INTEGER NOT NULL,"
            "basis INTEGER NOT NULL,excerpt TEXT NOT NULL,event_utc INTEGER NOT NULL);"
            "CREATE INDEX review_versions ON memory_review(series,version,message); PRAGMA user_version=4");
        if (previous<5) sql(db,"CREATE TABLE main_experience(message INTEGER PRIMARY KEY,parent INTEGER NOT NULL UNIQUE,topic TEXT NOT NULL,active INTEGER NOT NULL,open_offer INTEGER NOT NULL);"
            "CREATE INDEX experience_topic ON main_experience(topic,message DESC) WHERE active=1;"
            "CREATE TABLE experience_review(topic TEXT NOT NULL,kind TEXT NOT NULL,anchor INTEGER NOT NULL,later INTEGER NOT NULL,"
            "evidence TEXT NOT NULL,interpretation TEXT NOT NULL,PRIMARY KEY(topic,kind,anchor,later)); PRAGMA user_version=5");
        if (previous<6) sql(db,"CREATE TABLE task_memory(id INTEGER PRIMARY KEY,origin TEXT NOT NULL UNIQUE,goal TEXT NOT NULL,tool TEXT NOT NULL,"
            "body TEXT NOT NULL,active INTEGER NOT NULL DEFAULT 1,reason TEXT NOT NULL,signature TEXT NOT NULL,review TEXT NOT NULL DEFAULT '');"
            "CREATE INDEX task_review_queue ON task_memory(id) WHERE active=1 AND reason<>'' AND review='';"
            "CREATE INDEX task_transition ON task_memory(signature) WHERE active=1 AND signature<>''; PRAGMA user_version=6");
        if (previous<7) {
            sql(db,"CREATE TABLE task_observation(task INTEGER PRIMARY KEY,family TEXT NOT NULL,before_value TEXT NOT NULL,"
                "expected TEXT NOT NULL,actual TEXT NOT NULL,action INTEGER NOT NULL,baseline INTEGER NOT NULL,readback INTEGER NOT NULL,effect TEXT NOT NULL);"
                "CREATE INDEX observation_series ON task_observation(family,task);"
                "CREATE TABLE reflection_progress(family TEXT PRIMARY KEY,cursor INTEGER NOT NULL DEFAULT 0,head INTEGER NOT NULL DEFAULT 0);"
                "CREATE TABLE task_understanding(id INTEGER PRIMARY KEY,family TEXT NOT NULL,parent INTEGER NOT NULL,through_task INTEGER NOT NULL,"
                "relation TEXT NOT NULL,claim TEXT NOT NULL,cites TEXT NOT NULL,contrast INTEGER NOT NULL,valid INTEGER NOT NULL DEFAULT 1);"
                "CREATE INDEX understanding_series ON task_understanding(family,through_task); PRAGMA user_version=7");
            Statement old(db,"SELECT id,body FROM task_memory WHERE active=1 ORDER BY id");
            while (old.next()) index_task_observation(db,old.number(0),Json::parse(old.text(1)));
        }
        if (previous<8) {
            sql(db,"ALTER TABLE task_understanding ADD COLUMN recall_text TEXT NOT NULL DEFAULT ''; PRAGMA user_version=8");
            Statement rows(db,"SELECT id,claim FROM task_understanding WHERE valid=1");
            while (rows.next()) {
                Statement update(db,"UPDATE task_understanding SET recall_text=? WHERE id=?");
                update.bind(1,Json::parse(rows.text(1)).at("text").get<std::string>());
                update.bind(2,rows.number(0)); update.next();
            }
        }
        if (previous<9) sql(db,"CREATE TABLE IF NOT EXISTS child_owner(id INTEGER PRIMARY KEY,plugin TEXT NOT NULL,preset INTEGER NOT NULL,"
            "subject TEXT NOT NULL,channel TEXT NOT NULL,access INTEGER NOT NULL,source INTEGER NOT NULL DEFAULT 0,"
            "UNIQUE(plugin,preset,subject,channel));"
            "CREATE TABLE IF NOT EXISTS child_note(id INTEGER PRIMARY KEY,owner INTEGER NOT NULL,event TEXT NOT NULL,topic TEXT NOT NULL,"
            "content TEXT NOT NULL,source INTEGER NOT NULL,UNIQUE(owner,event));"
            "CREATE INDEX IF NOT EXISTS child_topic ON child_note(owner,topic,id DESC); PRAGMA user_version=9");
        if (previous<10) sql(db,"CREATE TABLE IF NOT EXISTS child_letter(id INTEGER PRIMARY KEY,owner INTEGER NOT NULL,"
            "exchange TEXT NOT NULL,phase TEXT NOT NULL,signature TEXT NOT NULL,envelope TEXT NOT NULL,source INTEGER NOT NULL,"
            "received INTEGER NOT NULL DEFAULT 0,seen INTEGER NOT NULL DEFAULT 0,UNIQUE(owner,exchange,phase));"
            "CREATE INDEX IF NOT EXISTS letter_pending ON child_letter(id) WHERE received=0;"
            "CREATE INDEX IF NOT EXISTS letter_inbox ON child_letter(id) WHERE received=1 AND seen=0; PRAGMA user_version=10");
        if (previous<11) sql(db,"CREATE TABLE IF NOT EXISTS knowledge_article(article TEXT PRIMARY KEY,revision INTEGER NOT NULL DEFAULT 0,head INTEGER NOT NULL DEFAULT 0);"
            "CREATE TABLE IF NOT EXISTS knowledge_edition(id INTEGER PRIMARY KEY,article TEXT NOT NULL,tag TEXT NOT NULL,base INTEGER NOT NULL,"
            "topic TEXT NOT NULL,applies TEXT NOT NULL,statement TEXT NOT NULL,proposer TEXT NOT NULL,published INTEGER NOT NULL DEFAULT 0,"
            "UNIQUE(article,tag));"
            "CREATE TABLE IF NOT EXISTS knowledge_basis(edition INTEGER NOT NULL,position INTEGER NOT NULL,reference TEXT NOT NULL,"
            "kind TEXT NOT NULL,dependency TEXT NOT NULL,PRIMARY KEY(edition,position));"
            "CREATE TABLE IF NOT EXISTS knowledge_grant(edition INTEGER NOT NULL,child INTEGER NOT NULL,rights INTEGER NOT NULL,PRIMARY KEY(edition,child));"
            "PRAGMA user_version=11");
        if (previous<12) sql(db,"CREATE TABLE IF NOT EXISTS observation_case(name TEXT PRIMARY KEY,scope TEXT NOT NULL,cursor INTEGER NOT NULL DEFAULT 0,head INTEGER NOT NULL DEFAULT 0);"
            "CREATE TABLE IF NOT EXISTS case_member(id INTEGER PRIMARY KEY,name TEXT NOT NULL,checkpoint TEXT NOT NULL,reference TEXT NOT NULL UNIQUE,"
            "kind TEXT NOT NULL,record INTEGER NOT NULL,dependency TEXT NOT NULL,attribution TEXT NOT NULL,path TEXT NOT NULL,reader TEXT NOT NULL,"
            "reading TEXT NOT NULL,met INTEGER NOT NULL,active INTEGER NOT NULL DEFAULT 1);"
            "CREATE INDEX IF NOT EXISTS case_sequence ON case_member(name,id) WHERE active=1;"
            "CREATE INDEX IF NOT EXISTS case_dependency ON case_member(dependency) WHERE active=1;"
            "CREATE TABLE IF NOT EXISTS case_opinion(id INTEGER PRIMARY KEY,name TEXT NOT NULL,parent INTEGER NOT NULL,through_member INTEGER NOT NULL,"
            "judgement TEXT NOT NULL,body TEXT NOT NULL,cites TEXT NOT NULL,valid INTEGER NOT NULL DEFAULT 1); PRAGMA user_version=12");
        if (previous<13) sql(db,"CREATE TABLE IF NOT EXISTS letter_digest(letter INTEGER PRIMARY KEY,state TEXT NOT NULL,selection TEXT NOT NULL);"
            "CREATE INDEX IF NOT EXISTS digest_queue ON letter_digest(letter) WHERE state='pending'; PRAGMA user_version=13");
        if (previous<14) {
            sql(db,"CREATE TABLE IF NOT EXISTS case_term(name TEXT NOT NULL,kind TEXT NOT NULL,term TEXT NOT NULL COLLATE NOCASE,PRIMARY KEY(name,kind,term));"
                "CREATE INDEX IF NOT EXISTS case_checkpoint ON case_member(checkpoint COLLATE NOCASE,name) WHERE active=1; PRAGMA user_version=14");
            Statement cases(db,"SELECT name,scope FROM observation_case");
            while(cases.next()) index_case_terms(db,cases.text(0),Json::parse(cases.text(1)));
        }
        if(previous<15) sql(db,"CREATE INDEX IF NOT EXISTS case_native_checkpoint ON case_member(name,checkpoint,id) WHERE active=1 AND kind='tool_readback';"
            "CREATE INDEX IF NOT EXISTS case_kind_sequence ON case_member(name,kind,id) WHERE active=1; PRAGMA user_version=15");
        if(previous<16) sql(db,"CREATE TABLE IF NOT EXISTS idle_schedule(id INTEGER PRIMARY KEY CHECK(id=1),next_queue INTEGER NOT NULL CHECK(next_queue BETWEEN 0 AND 2));"
            "INSERT OR IGNORE INTO idle_schedule VALUES(1,0); PRAGMA user_version=16");
        // 已交付的旧信保留原样；开始和结束来源不一致时，停用相关报告和派生解释。
        if(previous<17) sql(db,"CREATE VIEW IF NOT EXISTS readable_letter AS SELECT e.* FROM child_letter e WHERE e.received=1 "
            "AND (e.source=0 OR EXISTS(SELECT 1 FROM personal_memory p WHERE p.message=e.source AND p.active=1)) "
            "AND (e.phase='start' OR EXISTS(SELECT 1 FROM child_letter s WHERE s.owner=e.owner AND s.exchange=e.exchange AND s.phase='start' AND s.source=e.source));"
            "CREATE TEMP TABLE invalid_member AS SELECT m.id,m.name FROM case_member m WHERE m.active=1 AND m.kind='sender_report' "
            "AND NOT EXISTS(SELECT 1 FROM readable_letter l WHERE l.id=m.record);"
            "UPDATE case_opinion SET valid=0 WHERE EXISTS(SELECT 1 FROM invalid_member m WHERE m.name=case_opinion.name AND m.id<=case_opinion.through_member);"
            "UPDATE observation_case SET cursor=0,head=CASE WHEN head IN(SELECT id FROM case_opinion WHERE valid=0) THEN 0 ELSE head END "
            "WHERE EXISTS(SELECT 1 FROM invalid_member m WHERE m.name=observation_case.name AND m.id<=observation_case.cursor);"
            "UPDATE case_member SET active=0 WHERE id IN(SELECT id FROM invalid_member); DROP TABLE invalid_member; PRAGMA user_version=17");
        if(previous<18) sql(db,"CREATE TABLE IF NOT EXISTS tone_correction(message INTEGER PRIMARY KEY,reply INTEGER NOT NULL,parent INTEGER NOT NULL,"
            "basis INTEGER NOT NULL,project TEXT NOT NULL,state TEXT NOT NULL,body TEXT NOT NULL,rewrite INTEGER NOT NULL DEFAULT 0,active INTEGER NOT NULL DEFAULT 1);"
            "CREATE INDEX IF NOT EXISTS tone_project ON tone_correction(project,message DESC) WHERE active=1 AND state='ready';"
            "CREATE INDEX IF NOT EXISTS tone_draft ON tone_correction(message) WHERE active=1 AND state='draft'; PRAGMA user_version=18");
        if(previous<19) sql(db,"CREATE TABLE IF NOT EXISTS recent_dialogue(slot INTEGER PRIMARY KEY CHECK(slot=1),"
            "through_message INTEGER NOT NULL,authority INTEGER NOT NULL,body TEXT NOT NULL,tone TEXT NOT NULL);"
            "CREATE INDEX IF NOT EXISTS recent_dialogue_reply ON messages(json_extract(envelope,'$.replyTo'),id) WHERE source='main';"
            "PRAGMA user_version=19");
        if(previous<20) {
            sql(db,"CREATE TABLE IF NOT EXISTS knowledge_library(library TEXT PRIMARY KEY,category TEXT NOT NULL CHECK(category IN ('observed','external')),"
                "summary TEXT NOT NULL,origin TEXT NOT NULL,tags TEXT NOT NULL);"
                "INSERT OR IGNORE INTO knowledge_library VALUES('observed','observed','从本体亲历、原件或已核验的读回整理','本档案的可读原件','[]'),"
                "('external','external','主人导入的客观资料','外部资料及其注明的出处','[]');");
            if (!has_column(db,"knowledge_article","library"))
                sql(db,"ALTER TABLE knowledge_article ADD COLUMN library TEXT NOT NULL DEFAULT 'observed'");
            if (!has_column(db,"knowledge_edition","claim_kind"))
                sql(db,"ALTER TABLE knowledge_edition ADD COLUMN claim_kind TEXT NOT NULL DEFAULT 'legacy'");
            sql(db,"PRAGMA user_version=20");
        }
        if(previous<21) sql(db,"CREATE TABLE IF NOT EXISTS knowledge_document(reference TEXT PRIMARY KEY,title TEXT NOT NULL,"
            "origin TEXT NOT NULL,sha256 TEXT NOT NULL,body TEXT NOT NULL,active INTEGER NOT NULL DEFAULT 1);"
            "PRAGMA user_version=21");
        if(previous<22) sql(db,"CREATE TABLE IF NOT EXISTS tone_scope_vector(slot INTEGER PRIMARY KEY CHECK(slot=1),"
            "scope TEXT NOT NULL,encoder TEXT NOT NULL,components TEXT NOT NULL); PRAGMA user_version=22");
        if(previous<23) {
            sql(db,"CREATE TABLE IF NOT EXISTS recent_dialogue_origin(message INTEGER PRIMARY KEY,parent INTEGER NOT NULL)");
            index_recent_origins(db);
            sql(db,"PRAGMA user_version=23");
        }
        if(previous<24) {
            if (!has_column(db,"knowledge_edition","publisher"))
                sql(db,"ALTER TABLE knowledge_edition ADD COLUMN publisher TEXT NOT NULL DEFAULT 'owner'");
            sql(db,"PRAGMA user_version=24");
        }
        if(previous<25) {
            if (!has_column(db,"knowledge_edition","verification"))
                sql(db,"ALTER TABLE knowledge_edition ADD COLUMN verification TEXT NOT NULL DEFAULT ''");
            sql(db,"CREATE INDEX IF NOT EXISTS checked_knowledge_family ON knowledge_edition(json_extract(verification,'$.family'),article) "
                "WHERE verification<>''; PRAGMA user_version=25");
        }
        if(previous<26) sql(db,"CREATE TABLE IF NOT EXISTS delegation(ref TEXT PRIMARY KEY,message INTEGER NOT NULL UNIQUE,"
            "package TEXT NOT NULL,version TEXT NOT NULL,binding TEXT NOT NULL,host TEXT NOT NULL,generation TEXT NOT NULL,"
            "goal TEXT NOT NULL,phase TEXT NOT NULL DEFAULT 'proposed',effect TEXT NOT NULL DEFAULT 'unknown',"
            "detail TEXT NOT NULL DEFAULT '',following INTEGER NOT NULL DEFAULT 1,notified INTEGER NOT NULL DEFAULT 0);"
            "CREATE INDEX IF NOT EXISTS delegation_pending ON delegation(message) WHERE following=1 AND notified=0;"
            "PRAGMA user_version=26");
        if(previous<27) {
            if (!has_column(db,"delegation","previous_ref"))
                sql(db,"ALTER TABLE delegation ADD COLUMN previous_ref TEXT NOT NULL DEFAULT ''");
            sql(db,"CREATE UNIQUE INDEX IF NOT EXISTS delegation_revision ON delegation(previous_ref) WHERE previous_ref<>'';"
                "PRAGMA user_version=27");
        }
        if(previous<28) sql(db,"CREATE TABLE IF NOT EXISTS user_avatar(slot INTEGER PRIMARY KEY CHECK(slot=1),revision INTEGER NOT NULL,pixels TEXT NOT NULL);"
            "INSERT OR IGNORE INTO user_avatar VALUES(1,0,''); PRAGMA user_version=28");
        if(previous<29) sql(db,"CREATE TABLE IF NOT EXISTS profile_avatar(owner TEXT PRIMARY KEY CHECK(owner IN ('user','assistant')),"
            "revision INTEGER NOT NULL,pixels TEXT NOT NULL);"
            "INSERT OR IGNORE INTO profile_avatar SELECT 'user',revision,pixels FROM user_avatar WHERE slot=1;"
            "INSERT OR IGNORE INTO profile_avatar VALUES('assistant',0,''); DROP TABLE user_avatar; PRAGMA user_version=29");
    }
    stage="identity";
    Statement identity(db,"SELECT id FROM conversation");
    if (!identity.next()) throw std::runtime_error("messages: missing conversation identity");
    const auto profile_id=identity.text(0);
    if (profile_id.size()!=32 || profile_id.find_first_not_of("0123456789abcdef")!=profile_id.npos || identity.next())
        throw std::runtime_error("messages: invalid or ambiguous conversation identity");
    state_->conversation = profile_id;
    stage="commit";
    transaction.commit();
}
}
