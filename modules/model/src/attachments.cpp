#include "attachments.hpp"
#include <dafeiyu/composer_message.hpp>
#include <stdexcept>
#include <map>
#include <algorithm>
#include <vector>

namespace dfy::model {
namespace {
using Json = nlohmann::json;
// 严格解码桌面文件的原始字节，拒绝非法字符、填充及大小矛盾。
std::string binary(const std::string& data) {
    constexpr std::string_view alphabet="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    if (data.size()%4 || data.size()>1024*1024) throw std::invalid_argument("attachments: invalid data");
    std::string result;
    for (std::size_t i=0;i<data.size();i+=4) {
        unsigned bits=0, padding=0;
        for (std::size_t j=0;j<4;++j) {
            bits<<=6;
            if (data[i+j]=='=' && i+4==data.size() && j>=2) { ++padding; continue; }
            const auto pos=alphabet.find(data[i+j]);
            if (padding || pos==alphabet.npos) throw std::invalid_argument("attachments: invalid data");
            bits|=static_cast<unsigned>(pos);
        }
        if ((padding==1 && (bits&255)) || (padding==2 && (bits&65535))) throw std::invalid_argument("attachments: invalid padding");
        result+=static_cast<char>(bits>>16);
        if (padding<2) result+=static_cast<char>(bits>>8);
        if (!padding) result+=static_cast<char>(bits);
    }
    return result;
}
}

// 归档摘要只投影文字与文件名，避免把附件编码误当作聊天正文。
std::string composer_summary(const std::string& content) {
    if (!content.starts_with(composer_prefix)) return content;
    const auto input=Json::parse(content.substr(composer_prefix.size()),nullptr,false);
    if (!input.is_object() || !input.contains("text") || !input.at("text").is_string() ||
        !input.contains("files") || !input.at("files").is_array()) return content;
    auto text=input.at("text").get<std::string>();
    for (const auto& file:input.at("files")) {
        if (!file.is_object() || !file.contains("name") || !file.at("name").is_string()) return content;
        text+=" [附件："+file.at("name").get<std::string>()+"]";
    }
    return text;
}
// 只识别真人消息中的版本化组合输入；其他来源与普通文字沿用原协议。
// 步骤：还原正文 → 校验名称、类型与数据 → 编码文字、内联图片或待上传文档。
Json attachment_content(const Message& message) {
    if (message.source!=MessageSource::human || !message.content.starts_with(composer_prefix)) return wire_content(message);
    const auto input=Json::parse(message.content.substr(composer_prefix.size()),nullptr,false);
    if (!input.is_object() || !input.contains("text") || !input["text"].is_string() ||
        !input.contains("files") || !input["files"].is_array()) return wire_content(message);
    auto plain=message;
    plain.content=input.at("text").get<std::string>();
    const auto& files=input.at("files");
    if (files.empty()) return wire_content(plain);
    if (files.size()>8) throw std::invalid_argument("attachments: too many files");
    auto parts=Json::array();
    if (!plain.content.empty()) parts.push_back({{"type","text"},{"text",wire_content(plain)}});
    for (const auto& file:files) {
        const auto name=file.at("name").get<std::string>(), mime=file.at("mime").get<std::string>();
        const auto& data=file.at("data").get_ref<const std::string&>();
        if (name.empty() || name.size()>1024 || name.find_first_of("\r\n\0",0,3)!=name.npos)
            throw std::invalid_argument("attachments: invalid filename");
        if (file.at("kind")=="text") {
            plain.content="附件 "+name+"\n"+data;
            parts.push_back({{"type","text"},{"text",wire_content(plain)}});
        } else {
            const auto raw=binary(data);
            if (file.at("size")!=raw.size()) throw std::invalid_argument("attachments: invalid size");
            if (file.at("kind")=="image" && (mime=="image/png" || mime=="image/jpeg" || mime=="image/gif" || mime=="image/webp"))
                parts.push_back({{"type","image_url"},{"image_url",{{"url","data:"+mime+";base64,"+data}}}});
            else if (file.at("kind")=="file") parts.push_back({{"type","file"},{"file",{{"filename",name},{"data",data}}}});
            else throw std::invalid_argument("attachments: invalid type");
        }
    }
    return parts;
}

// 同一请求内相同文件只上传一次。不同供应商按自身协议引用已经接纳的原件。
// 步骤：遍历实际用户内容块 → 获取文档编号 → 装配供应商引用并保持消息顺序。
void resolve_documents(Json& body,const Config& config,const std::function<std::string(const std::string&,const std::string&)>& upload) {
    auto messages=Json::array();
    std::map<std::pair<std::string,std::string>,std::string> uploaded;
    for (auto& message:body.at("messages")) {
        auto& content=message.at("content");
        if (message.at("role")=="user" && content.is_array()) {
            auto parts=Json::array();
            for (auto& part:content) {
                if (part.at("type")!="file") { parts.push_back(std::move(part)); continue; }
                if (config.provider=="qwen" && !config.model.starts_with("qwen-long")) throw std::runtime_error("attachments: document model required");
                const auto& file=part.at("file");
                auto [entry,inserted]=uploaded.try_emplace(std::pair{file.at("filename").get<std::string>(), file.at("data").get<std::string>()});
                if (inserted) entry->second=upload(entry->first.first,binary(entry->first.second));
                const auto& id=entry->second;
                if (id.empty() || id.size()>128 || id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=id.npos)
                    throw std::runtime_error("attachments: invalid upload receipt");
                if (config.provider=="qwen") messages.push_back({{"role","system"},{"content","fileid://"+id}});
                else parts.push_back({{"type","file"},{"file_id",id}});
            }
            if (parts.empty()) parts.push_back({{"type","text"},{"text","请查看所附文件。"}});
            if (std::ranges::all_of(parts,[](const auto& part) { return part.at("type")=="text"; })) {
                std::string joined;
                for (const auto& part:parts) { if (!joined.empty()) joined+="\n"; joined+=part.at("text").get<std::string>(); }
                content=std::move(joined);
            } else content=std::move(parts);
        }
        messages.push_back(std::move(message));
    }
    body["messages"]=std::move(messages);
}
}
