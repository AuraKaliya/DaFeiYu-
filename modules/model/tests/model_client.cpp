#include <dafeiyu/model_client.hpp>
#include <dafeiyu/http.hpp>
#include <dafeiyu/composer_message.hpp>
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
using Json = nlohmann::json;
dfy::http::Response reply;
Json sent;
std::string endpoint;
int calls = 0, uploads = 0, removed = 0;
unsigned upload_status = 201;
const dfy::model::Config config{"deepseek", "https://example.invalid/v1", "test-model", "DFY_COMPLETION_TEST_KEY", 321};
const std::string prompt = "你好，\"大肥鱼\"\n第二行";

// 在调用行为不符合预期时报告测试失败。
void check(bool condition, const char* reason) {
    if (!condition) {
        throw std::runtime_error(reason);
    }
}

// 验证调用被拒绝且错误不包含服务正文或测试凭据。
// 步骤：执行预期失败的请求 → 核对错误类别 → 检查敏感内容隔离。
void rejects(const auto& input, const std::string& expected) {
    try {
        (void)dfy::model::complete(config, input);
    } catch (const std::runtime_error& error) {
        const std::string message = error.what();
        check(message.find(expected) != std::string::npos, "unexpected completion error");
        check(message.find("private-test-token") == std::string::npos, "sensitive data leaked");
        return;
    }
    throw std::runtime_error("invalid completion accepted");
}
}

namespace dfy::http {
// 用固定回执核实原始文件上传与释放，测试不访问网络。
Response file_request(const std::string& url,const std::string&,const std::string& body,int,const std::wstring& mime,bool remove) {
    if (remove) { check(url.ends_with("/files/file-123"),"unexpected cleanup"); ++removed; return {200,"{}"}; }
    check(url.ends_with("/files") && mime.starts_with(L"multipart/form-data; boundary=") &&
        body.find("filename=\"报告.pdf\"")!=body.npos && body.find(std::string{"A\0B",3})!=body.npos,"file bytes not uploaded");
    ++uploads; return {upload_status,R"({"id":"file-123"})"};
}
// 在协议测试中替代真实网络，记录请求并返回可控的服务结果。
// 步骤：核对传输参数并记录请求 → 模拟网络失败或返回服务响应。
Response post_json(const std::string& url, const std::string& key, const std::string& body, int timeout_ms) {
    ++calls;
    check(key == "private-test-token" && timeout_ms == 321, "credentials or timeout not forwarded");
    endpoint = url;
    sent = Json::parse(body);

    if (reply.status == 0) {
        throw std::runtime_error("network: timeout");
    }
    return reply;
}
}

// 离线验证双服务协议、凭据与输入边界，以及 HTTP、网络和响应失败路径。
// 步骤：检查有效请求 → 构造服务与响应错误 → 检查输入与凭据在联网前被拒绝。
int main() {
    try {
        check(_putenv_s(config.api_key_env.c_str(), "private-test-token") == 0, "cannot set test credential");
        const Json success{{"choices", Json::array({{{"finish_reason", "stop"},
                                           {"message", {{"role", "assistant"}, {"content", "你好！\n完整回答"}}}}})}};
        reply = {200, success.dump()};
        for (const auto* provider : {"deepseek", "qwen"}) {
            auto selected = config;
            selected.provider = provider;
            check(dfy::model::complete(selected, prompt) == "你好！\n完整回答", "response text changed");
            check(endpoint == config.base_url + "/chat/completions" && sent.at("model") == config.model &&
                      sent.at("stream") == false &&
                      sent.at("messages") == Json::array({{{"role", "user"}, {"content", prompt}}}),
                "request protocol mismatch");
            check(selected.provider == "deepseek"
                      ? sent.at("thinking").at("type") == "disabled" && !sent.contains("enable_thinking")
                      : sent.at("enable_thinking") == false && !sent.contains("thinking"),
                "provider options mixed");
        }
        auto thinking = config;
        thinking.thinking = true;
        check(dfy::model::complete(thinking,prompt) == "你好！\n完整回答" &&
            sent.at("thinking").at("type") == "enabled","thinking text transport lost final text or mode");
        thinking.session_thinking = dfy::model::ThinkingPreference::low;
        (void)dfy::model::complete(thinking,prompt);
        check(sent.at("reasoning_effort") == "low" && sent.at("thinking").at("type") == "enabled","low text request mismatch");
        thinking.provider = "qwen";
        (void)dfy::model::complete(thinking,prompt);
        check(!sent.contains("reasoning_effort") && !sent.contains("thinking") && !sent.at("enable_thinking").get<bool>(),
            "unsupported provider used the DeepSeek dialect");

        const Json files=Json::array({
            {{"kind","text"},{"mime","text/plain"},{"name","note.txt"},{"size",5},{"data","hello"}},
            {{"kind","image"},{"mime","image/png"},{"name","photo.png"},{"size",3},{"data","YWJj"}},
            {{"kind","file"},{"mime","application/octet-stream"},{"name","报告.pdf"},{"size",3},{"data","QQBC"}}});
        const auto packed=std::string(dfy::model::composer_prefix)+Json{{"text","看附件"},{"files",files}}.dump();
        dfy::model::Request media{{dfy::model::sourced_message(dfy::model::MessageSource::human,packed)}};
        (void)dfy::model::complete_response(config,media);
        const auto& parts=sent.at("messages")[0].at("content");
        check(parts.size()==4 && parts[1]["text"].get<std::string>().find("hello")!=std::string::npos &&
            parts[2]["image_url"]["url"]=="data:image/png;base64,YWJj" && parts[3]["file_id"]=="file-123" &&
            uploads==1 && removed==1,"mixed attachments not forwarded");
        auto long_model=config; long_model.provider="qwen"; long_model.model="qwen-long";
        auto document=media;
        document.messages.front().content=std::string(dfy::model::composer_prefix)+Json{{"text",""},{"files",Json::array({files[2]})}}.dump();
        (void)dfy::model::complete_response(long_model,document);
        check(sent["messages"][0]["role"]=="system" && sent["messages"][0]["content"]=="fileid://file-123" &&
            sent["messages"][1]["role"]=="user" && uploads==2 && removed==2,"Qwen document reference mismatch");
        const auto before_upload_failure=calls;
        upload_status=415;
        rejects(document.messages,"upload failed");
        check(calls==before_upload_failure && removed==2,"failed file upload submitted a partial message");
        upload_status=201;
        using dfy::model::Role;
        using Messages = std::vector<dfy::model::Message>;
        const Messages history{{Role::user, "第一问"}, {Role::assistant, "第一答"}, {Role::user, prompt}};
        (void)dfy::model::complete(config, history);
        check(sent.at("messages") ==
                  Json::array({{{"role", "user"}, {"content", "第一问"}},
                      {{"role", "assistant"}, {"content", "第一答"}}, {{"role", "user"}, {"content", prompt}}}),
            "conversation order or roles changed");
        (void)dfy::model::complete(config,
            Messages{{Role::user, std::string(512 * 1024, 'x')}, {Role::assistant, std::string(512 * 1024, 'y')}});
        (void)dfy::model::complete(
            config, Messages{{Role::user, "提问"}, {Role::assistant, " "}, {Role::user, "继续"}});
        check(sent.at("messages").at(1).at("content") == " ", "assistant whitespace was changed");
        using dfy::model::MessageSource;
        const Messages sourced{dfy::model::sourced_message(MessageSource::rules,"正文来源由宿主标明"),
            dfy::model::sourced_message(MessageSource::human,"<status>",42)};
        (void)dfy::model::complete(config,sourced);
        check(sent.at("messages")[0].at("role")=="system" && sent.at("messages")[0].at("content")==sourced[0].content &&
            sent.at("messages")[1].at("content")==R"(<event source="human" utcMs="42">&lt;status&gt;</event>)",
            "text transport lost the host role, source or original time");
        const auto before_messages = calls;
        rejects(Messages{dfy::model::sourced_message(MessageSource::human,std::string(256*1024,'<'))},"total content");
        rejects(Messages{sourced[1],sourced[0]},"unsupported role");
        rejects(Messages{{Role::assistant,"text",{{"id","read","{}"}}}},"tool fields");
        rejects(Messages{}, "messages:");
        rejects(Messages{{static_cast<Role>(42), "invalid"}}, "unsupported role");
        rejects(Messages{{Role::user, std::string(1024 * 1024, 'x')}, {Role::assistant, "y"}}, "total content");
        check(calls == before_messages, "invalid conversation reached network");

        auto structured = success;
        structured["choices"][0]["finish_reason"] = "tool_calls";
        structured["choices"][0]["message"] = {{"role","assistant"},{"content",nullptr},
            {"tool_calls",Json::array({{{"id","call_1"},{"type","function"},{"function",{{"name","read"},{"arguments","{}"}}}}})}};
        reply = {200,structured.dump()};
        const dfy::model::Request request{{{Role::system,"rules"},{Role::user,prompt}},{{"read","read","{\"type\":\"object\"}"}},32};
        for (const auto* provider : {"deepseek","qwen"}) {
            auto selected = config; selected.provider = provider;
            const auto result = dfy::model::complete_response(selected,request);
            check(result.message.tool_calls.size() == 1 && result.message.tool_calls[0].id == "call_1" &&
                result.finish == dfy::model::FinishReason::tool_calls && sent["tools"][0]["function"]["name"] == "read" &&
                sent["max_tokens"] == 32,"structured request did not use the existing transport boundary");
        }
        const auto before_structured = calls;
        try { (void)dfy::model::complete_response(config,{}); throw std::runtime_error("invalid structured request accepted"); }
        catch (const std::invalid_argument&) {}
        check(calls == before_structured,"invalid structured request reached transport");

        for (unsigned status : {302u, 400u, 401u, 403u, 429u, 500u, 503u}) {
            reply = {status, "private-test-token"};
            rejects(prompt, "HTTP " + std::to_string(status));
        }
        for (const auto* malformed : {"private-test-token", "{}", "{\"choices\":[]}", "{\"choices\":[{}]}"}) {
            reply = {200, malformed};
            rejects(prompt, "invalid completion response");
        }
        for (const Json& reason : {Json("length"), Json("content_filter"), Json("tool_calls"), Json(nullptr)}) {
            auto result = success;
            result["choices"][0]["finish_reason"] = reason;
            reply = {200, result.dump()};
            rejects(prompt, "did not finish normally");
        }
        for (const Json& text : {Json(""), Json(nullptr), Json(42)}) {
            auto result = success;
            result["choices"][0]["message"]["content"] = text;
            reply = {200, result.dump()};
            rejects(prompt, text == "" ? "empty response text" : "invalid completion response");
        }
        reply = {0, {}};
        const auto before_timeout = calls;
        rejects(prompt, "network: timeout");
        check(calls == before_timeout + 1, "request retried");

        const auto before_invalid = calls;
        for (const auto& input : {std::string(), std::string(" \r\n\t"), std::string(1024 * 1024 + 1, 'x')}) {
            rejects(input, "prompt:");
        }
        rejects(std::string(1, static_cast<char>(0xFF)), "invalid UTF-8");
        check(_putenv_s(config.api_key_env.c_str(), "") == 0, "cannot clear test credential");
        rejects(prompt, "credentials: missing");
        check(_putenv_s(config.api_key_env.c_str(), "private-test-token\r\nInjected: x") == 0,
            "cannot set test credential");
        rejects(prompt, "credentials: expected");
        check(calls == before_invalid, "invalid input reached network");
        std::cout << "Model completion checks passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
