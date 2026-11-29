#include "task_memory_fixture.hpp"
#include "main_messages.hpp"
#include "message_store_db.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <iostream>
#include <semaphore>
#include <thread>

namespace dfy::tests::task_memory {
namespace {
using namespace std::chrono_literals;

// 探针只在第一条工具实际执行期间计数，区分对象目录、比较事实及原件正文。
struct ArchiveReads {
    std::atomic<bool> enabled=false;
    std::atomic<sqlite3*> comparison=nullptr;
    std::atomic<unsigned> directory=0,evidence=0,original=0;
    std::atomic<sqlite3_stmt*> alias_write=nullptr;
    std::atomic<int> write_result=SQLITE_OK;
    std::atomic<bool> in_transaction=false;
} archive_reads;
// 在真实档案连接准备读取语句时记录所需列；已排除的组连原件或事实列都不能请求。
int record_reads(void* connection,int op,const char* table,const char* column,const char*,const char*) {
    if (!archive_reads.enabled || !table) return SQLITE_OK;
    const auto db=static_cast<sqlite3*>(connection);
    if (op==SQLITE_TRANSACTION && archive_reads.comparison==db &&
        (std::string_view(table)=="ROLLBACK" || std::string_view(table)=="COMMIT")) archive_reads.comparison=nullptr;
    if (op!=SQLITE_READ || !column) return SQLITE_OK;
    const std::string_view t=table,c=column;
    if (t=="case_term" && c=="term") {++archive_reads.directory; archive_reads.comparison=db;}
    if (archive_reads.comparison!=db) return SQLITE_OK;
    if (t=="case_member" && (c=="reading" || c=="met" || c=="path" || c=="reader")) ++archive_reads.evidence;
    if ((t=="task_observation" && (c=="expected" || c=="actual")) || (t=="child_letter" && c=="envelope") ||
        (t=="case_opinion" && c=="body")) ++archive_reads.original;
    // 排除目录已读完，正向查找首次核对活动组时，通过另一连接提交登记变化。
    if (t=="case_member" && c=="name") if (auto* write=archive_reads.alias_write.exchange(nullptr)) {
        archive_reads.in_transaction=!sqlite3_get_autocommit(db);
        archive_reads.write_result=sqlite3_step(write);
    }
    return SQLITE_OK;
}
// 仅在当前离线进程新开的 SQLite 连接安装观察器，所有合法读写照常执行。
int observe_connection(sqlite3* db,char**,const sqlite3_api_routines*) {
    return sqlite3_set_authorizer(db,record_reads,db);
}
struct ReadObserver {
    // 在夹具已建好以后开始观察正式宿主的档案连接。
    ReadObserver() {app::message_db::check(sqlite3_auto_extension(reinterpret_cast<void(*)()>(observe_connection)));}
    // 归还连接创建钩子，异常时也解除计数与待写语句。
    ~ReadObserver() {
        archive_reads.enabled=false; archive_reads.alias_write=nullptr;
        sqlite3_cancel_auto_extension(reinterpret_cast<void(*)()>(observe_connection));
    }
};

// 固定模型只提出语料里的检索词，宿主线程决定主人原话抵达的时机。
// 步骤：逐步放行模型请求 → 插入补充或取消 → 核对回执、真正送模的证据和最终投递。
void replay(const fs::path& data,const Json& row) {
    const auto id=row.at("id").get<std::string>();
    const auto& queries=row.at("queries");
    const auto inputs=row.value("inputs",Json::object());
    const auto cancel_at=row.value("cancelAt",0u);
    const auto db=std::make_shared<app::MessageStore>(data);
    std::string original;
    if (row.contains("original")) {
        const Json envelope{{"sender","user"},{"route","send"},{"text","西馆原件标记 W-4027"}};
        const auto record=db->put("desktop","scope-original",envelope,{{"state","accepted"}});
        original=db->conversation()+"/"+std::to_string(record.message.id);

    }
    std::vector<model::Request> requests;
    std::atomic<std::size_t> entered=0;
    std::binary_semaphore release{0};
    const auto standard="本次核对已结束："+id;
    const auto answer=row.value("next","")=="ask_target" ? std::string("想继续查哪一份记录？") :
        row.value("next","")=="stop" ? std::string("好，这里就停下。") : standard;
    app::ApplicationRunConfig config;
    config.trace_directory=data/"logs"/id;
    app::Application host({},data/"empty",data,model::Backend{[&](const auto&,const model::Request& request)->model::Response {
        requests.push_back(request);
        const auto step=++entered;
        require(release.try_acquire_for(5s),"model reply was not released");
        if (step>queries.size()) {
            const auto sample=Json::parse(request.messages.back().content);
            for (const auto& item:sample.at("items")) if (item.at("key")=="memory.lookup_scope") {
                const auto& decision=item.at("value").at("next");
                if (decision=="ask_target") return {{model::Role::assistant,"想继续查哪一份记录？"}};
                if (decision=="stop") return {{model::Role::assistant,"好，这里就停下。"}};
            }
            return {{model::Role::assistant,standard}};
        }
        if (!original.empty()) {
            const auto snapshot=Json::parse(requests.front().messages.back().content).at("snapshot");
            return {{model::Role::assistant,"",{{"old"+std::to_string(step),"status_read",Json{{"snapshot",snapshot}}.dump()}}},model::FinishReason::tool_calls};
        }
        Json args{{"view","comparisons"},{"topics",queries.at(step-1)},{"need","single"},{"count",1}};
        return {{model::Role::assistant,"",{{"q"+std::to_string(step),"memory_search",args.dump()}}},model::FinishReason::tool_calls};
    }},config);
    host.bind_messages(db,id,nullptr);
    for (const auto& alias:row.value("aliases",Json::array()))
        host.main_messages()->manage_case({"/comparison","alias",alias.at(0),alias.at(1)});
    std::unique_ptr<sqlite3,decltype(&sqlite3_close)> writer(nullptr,sqlite3_close);
    std::optional<app::message_db::Statement> write;
    if (row.contains("aliasDuringRead")) {
        sqlite3* connection=nullptr;
        const auto file=(data/"main-conversation.sqlite3").u8string();
        app::message_db::check(sqlite3_open(reinterpret_cast<const char*>(file.c_str()),&connection));
        writer.reset(connection);
        app::message_db::Statement journal(connection,"PRAGMA journal_mode=WAL");
        require(journal.next() && journal.text(0)=="wal","concurrent alias fixture needs WAL");
        write.emplace(connection,"INSERT INTO case_term(name,kind,term) VALUES(?,'alias',?)");
        write->bind(1,row.at("aliasDuringRead").at(0).get<std::string>());
        write->bind(2,row.at("aliasDuringRead").at(1).get<std::string>());
    }
    if (!original.empty()) host.main_messages()->change_memory(original,row.at("original").get<std::string>());
    host.main_messages()->terminal(id,row.at("ask"));
    const auto run=host.conversation().display().turns.back().run;
    for(std::size_t step=1;step<=queries.size()+1;++step) {
        const auto deadline=std::chrono::steady_clock::now()+5s;
        while(entered.load()<step) {
            host.advance_plugins();
            const auto finished=host.conversation().advance();
            if (finished && finished->error) std::rethrow_exception(finished->error);
            require(std::chrono::steady_clock::now()<deadline,"expected model step "+std::to_string(step));
            std::this_thread::yield();
        }
        if (step==1 && row.contains("readEvidence")) {
            archive_reads.directory=0; archive_reads.evidence=0; archive_reads.original=0;
            archive_reads.comparison=nullptr;
            archive_reads.write_result=SQLITE_OK; archive_reads.in_transaction=false; archive_reads.alias_write=write ? write->stmt : nullptr;
            archive_reads.enabled=true;
        }
        if (step==2 && row.contains("readEvidence")) {
            archive_reads.enabled=false;
            const auto expected_read=row.at("readEvidence").get<bool>();
            std::cout<<id<<" SQLite READ directory="<<archive_reads.directory<<" evidence="<<archive_reads.evidence
                <<" original="<<archive_reads.original<<"\n";
            require(archive_reads.directory>0 && (archive_reads.evidence>0)==expected_read &&
                (archive_reads.original>0)==expected_read,"unexpected SQLite reads of directory, evidence or originals");
            if(write) require(archive_reads.write_result==SQLITE_DONE && archive_reads.in_transaction,
                "alias write did not commit while comparison held its read transaction");
        }
        if(step==1 && row.contains("wrongTurn"))
            require(host.append_dialogue({run.session,run.sequence+1},row.at("wrongTurn")).state==agent::InputAdmission::closed,
                "wrong-run supplement accepted");
        if(const auto messages=inputs.find(std::to_string(step));messages!=inputs.end())
            for(const auto& msg:*messages) require(host.append_dialogue(run,msg).state==agent::InputAdmission::accepted,"input not accepted");
        if(step==cancel_at) {
            if(row.contains("revoke")) host.main_messages()->change_memory(db->conversation()+row.at("revoke").get<std::string>(),std::nullopt);
            else require(host.conversation().cancel(),"cancel not accepted");
        }
        release.release();
        if(step==cancel_at) break;
    }
    drain(host);
    const auto work=trace(host.trace_file(),requests);
    const auto& expected=row.at("states");
    if (!original.empty()) {
        require(work.size()==2 && std::ranges::all_of(work,[](const auto& item) {
            return item.at("name")=="status_read" && item.at("output").template get<std::string>().find("W-4027")==std::string::npos;
        }),"historical snapshot exposed the selected original in a new model step");
    } else {
        require(std::ranges::any_of(requests.front().tools,[](const auto& t) {
            return t.name=="memory_search" && t.description.find("最新补充中的新词")!=std::string::npos &&
                t.description.find("跳过主人排除的对象")!=std::string::npos && t.description.find("有明确目标直接查")!=std::string::npos &&
                t.description.find("确实需要继续但目标不清才追问")!=std::string::npos &&
                t.description.find("no_match 或 ambiguous 时问对象或条件")==std::string::npos;
        }),"active tool contract does not explain the clarification boundary");
        require(work.size()==expected.size(),"unexpected number of effective search calls");
        for(std::size_t i=0;i<work.size();++i) {
            const auto state=Json::parse(work[i].at("output").get<std::string>()).at("state");
            require(work[i].at("step")==i+1 && state==expected[i],"step "+std::to_string(i+1)+": expected "+expected[i].dump()+", got "+state.dump());
        }
    }
    const auto& turn=host.conversation().display().turns.back();
    std::size_t received=0;
    for(const auto& [during,messages]:inputs.items()) {
        const auto model_step=std::stoul(during)+1;
        for(const auto& text:messages) {
            const auto& message=turn.inputs.at(received++);
            require(text==message.text && message.state==agent::InputState::submitted && message.model_step==model_step,"input lost its submitted step");
            const auto& requested=requests.at(model_step-1).messages;
            require(std::ranges::any_of(requested,[&](const auto& m){return m.role==model::Role::user && m.content==message.text;}),
                "submitted step did not receive the quoted user text");
        }
    }
    require(turn.inputs.size()==received,"unexpected supplemental input");
    if(cancel_at) {
        require(turn.result==runtime::OperationState::cancelled && turn.answer.empty() && requests.size()==cancel_at,"cancelled retry delivered an answer");
        return;
    }
    const auto status=Json::parse(requests.back().messages.back().content);
    const auto& samples=status.at("items");
    const auto sample=std::ranges::find_if(samples,[](const auto& s){return s.at("key")=="memory.comparisons";});
    if (row.contains("next")) {
        const auto scope=std::ranges::find_if(samples,[](const auto& s){return s.at("key")=="memory.lookup_scope";});
        require(scope!=samples.end() && scope->at("value").at("next")==row.at("next"),"wrong lookup decision");
    }
    if (row.contains("absentAt")) {
        const auto tail=Json::parse(requests.at(row.at("absentAt").get<unsigned>()-1).messages.back().content);
        require(std::ranges::none_of(tail.at("items"),[](const auto& s){return s.at("key")=="memory.comparisons";}),
            "old comparison reissued after owner correction");
        if (!original.empty()) {
            const auto first=Json::parse(requests.front().messages.back().content);
            require(std::ranges::any_of(first.at("items"),[](const auto& item){return item.at("key")=="memory.original";}),
                "explicit original missing before revision");
            require(std::ranges::none_of(tail.at("items"),[](const auto& item){return item.at("key")=="memory.original";}) &&
                tail.dump().find("W-4027")==std::string::npos && db->find("desktop","scope-original")->envelope.at("text")=="西馆原件标记 W-4027",
                "revised step still projects old original or removed it from the archive");
        }
    }
    if (row.value("noSample",false)) require(sample==samples.end(),"excluded comparison was reissued");
    else {
        require(sample!=samples.end(),"comparison evidence unavailable");
        auto last_query=expected.size();
        while(last_query>1 && expected.at(last_query-1)=="unavailable") --last_query;
        const auto subject=db->conversation()+"/session/"+std::to_string(run.session)+"/turn/"+std::to_string(run.sequence);
        require(sample->at("subject")==subject && sample->at("fact")==last_query,"comparison fact not bound to its actual search step");
        const auto& results=sample->at("value").at("items");
        if(row.contains("case")) {
            const auto reference=db->conversation()+"/comparison/"+row.at("case").get<std::string>();
            require(results.size()==1 && results.front().at("reference")==reference && !results.front().at("facts").empty(),"wrong evidence sent");
        } else require(results.empty(),"unconfirmed evidence reached model");
    }
    require(turn.answer==answer && db->page(true,0,db->watermark(),1).records.at(0).envelope.at("text")==answer,"answer not delivered");
}
}

// 复用同一旧档案逐题重开应用，检查一次澄清不会变为后续回合的长期别称。
void comparison_clarification(const fs::path& corpus,const fs::path& data) {
    populate_comparison_archive(data,4);
    ReadObserver observer;
    std::ifstream input(corpus,std::ios::binary);
    require(input.good(),"missing clarification corpus");
    for(std::string line;std::getline(input,line);) {
        const auto row=Json::parse(line);
        try {replay(data,row);}
        catch(const std::exception& error) {throw std::runtime_error(row.at("id").get<std::string>()+": "+error.what());}
    }
}
}
