#include "task_memory_fixture.hpp"
#include "main_messages.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <fstream>
#include <semaphore>
#include <thread>

namespace dfy::tests::task_memory {
namespace {
using namespace std::chrono_literals;

// 固定模型只提出语料里的检索词，宿主线程决定主人原话抵达的时机。
// 步骤：逐步放行模型请求 → 插入补充或取消 → 核对回执、真正送模的证据和最终投递。
void replay(const fs::path& data,const Json& row) {
    const auto id=row.at("id").get<std::string>();
    const auto& queries=row.at("queries");
    const auto inputs=row.value("inputs",Json::object());
    const auto cancel_at=row.value("cancelAt",0u);
    const auto db=std::make_shared<app::MessageStore>(data);
    std::vector<model::Request> requests;
    std::atomic<std::size_t> entered=0;
    std::binary_semaphore release{0};
    const auto answer="本次核对已结束："+id;
    app::ApplicationRunConfig config;
    config.trace_directory=data/"logs"/id;
    app::Application host({},data/"empty",data,model::Backend{[&](const auto&,const model::Request& request)->model::Response {
        requests.push_back(request);
        const auto step=++entered;
        require(release.try_acquire_for(5s),"model reply was not released");
        if(step>queries.size()) return {{model::Role::assistant,answer}};
        Json args{{"view","comparisons"},{"topics",queries.at(step-1)},{"need","single"},{"count",1}};
        return {{model::Role::assistant,"",{{"q"+std::to_string(step),"memory_search",args.dump()}}},model::FinishReason::tool_calls};
    }},config);
    host.bind_messages(db,id,nullptr);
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
    require(std::ranges::any_of(requests.front().tools,[](const auto& t) {
        return t.name=="memory_search" && t.description.find("最新补充中的新词")!=std::string::npos &&
            t.description.find("跳过主人排除的对象")!=std::string::npos;
    }),"active tool contract does not explain the clarification boundary");
    const auto& expected=row.at("states");
    require(work.size()==expected.size(),"unexpected number of effective search calls");
    for(std::size_t i=0;i<work.size();++i) {
        const auto state=Json::parse(work[i].at("output").get<std::string>()).at("state");
        require(work[i].at("step")==i+1 && state==expected[i],"step "+std::to_string(i+1)+": expected "+expected[i].dump()+", got "+state.dump());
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
    require(sample!=samples.end(),"comparison evidence unavailable");
    auto last_query=expected.size();
    while(last_query>1 && expected.at(last_query-1)=="unavailable") --last_query;
    const auto subject=db->conversation()+"/session/"+std::to_string(run.session)+"/turn/"+std::to_string(run.sequence);
    require(sample->at("subject")==subject && sample->at("fact")==last_query,
        "comparison fact not bound to its actual search step");
    const auto& results=sample->at("value").at("items");
    if(row.contains("case")) {
        const auto reference=db->conversation()+"/comparison/"+row.at("case").get<std::string>();
        require(results.size()==1 && results.front().at("reference")==reference && !results.front().at("facts").empty(),"wrong evidence sent");
    } else require(results.empty(),"unconfirmed evidence reached model");
    require(turn.answer==answer && db->page(true,0,db->watermark(),1).records.at(0).envelope.at("text")==answer,"answer not delivered");
}
}

// 复用同一旧档案逐题重开应用，检查一次澄清不会变为后续回合的长期别称。
void comparison_clarification(const fs::path& corpus,const fs::path& data) {
    populate_comparison_archive(data,4);
    std::ifstream input(corpus,std::ios::binary);
    require(input.good(),"missing clarification corpus");
    for(std::string line;std::getline(input,line);) {
        const auto row=Json::parse(line);
        try {replay(data,row);}
        catch(const std::exception& error) {throw std::runtime_error(row.at("id").get<std::string>()+": "+error.what());}
    }
}
}
