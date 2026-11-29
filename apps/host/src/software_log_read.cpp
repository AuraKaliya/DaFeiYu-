#include "software_log_read.hpp"
#include <algorithm>
#include <fstream>
#include <map>
#include <regex>
#include <nlohmann/json.hpp>

namespace dfy::app {
namespace {
using Json=nlohmann::json;
namespace fs=std::filesystem;
struct Segment { fs::path path; std::string writer; uint64_t number; };

// 只枚举本产品所拥有的段，给定单文件可使用开发者的归档文件名。
std::vector<Segment> segments(const fs::path& source) {
    if (!fs::is_directory(source)) return {{fs::absolute(source),{},0}};
    static const std::regex product(R"((software-[0-9]+-[0-9]+-[0-9]+)-([0-9]+)\.jsonl)");
    std::vector<Segment> files;
    for (const auto& entry : fs::directory_iterator(source)) {
        const auto name=entry.path().filename().u8string();
        const std::string utf8(name.begin(),name.end());
        std::smatch match;
        if (entry.is_regular_file() && std::regex_match(utf8,match,product))
            files.push_back({fs::absolute(entry.path()),match[1].str(),std::stoull(match[2].str())});
    }
    std::ranges::sort(files,[](const auto& a,const auto& b) {
        return std::tie(a.writer,a.number)<std::tie(b.writer,b.number);
    });
    return files;
}
// 对写入器已有格式核对公共字段，未来结构版本仍可返回原行。
bool known_record(const Json& row) {
    return row.contains("event") && row.at("event").is_string() && row.contains("seq") &&
        row.at("seq").is_number_unsigned() && row.at("seq")>0 && row.contains("level") &&
        row.at("level").is_string() && row.contains("utcMs") && row.at("utcMs").is_number_integer();
}
}

// 复制 UTF-8 字节，原路径的分隔符和参数值保持原样。
std::string log_path_text(const fs::path& path) {
    const auto bytes=path.u8string();
    return {bytes.begin(),bytes.end()};
}

// 从固定文件长度读取快照，逐条交付有效前缀，每个段分开报告丢条与缺尾。
// 步骤：枚举并排序选定段 → 流式读取至快照末尾 → 汇总覆盖范围与首个异常位置。
Json scan_software_logs(const fs::path& source,
    const std::function<void(const fs::path&,uint64_t,const Json&)>& visit) {
    Json files=Json::array();
    std::map<std::string,uint64_t> last;
    bool ok=true;
    for (const auto& seg:segments(source)) {
        Json stats{{"file",log_path_text(seg.path)},{"rows",0},{"dropped",0},{"partialTail",false}};
        if (!seg.writer.empty()) {
            auto& previous=last[seg.writer];
            if (seg.number>previous && seg.number-previous>1) stats["missingSegmentsBefore"]=seg.number-previous-1;
            previous=seg.number;
        }
        uint64_t line=0,dropped=0;
        try {
            std::ifstream in(seg.path,std::ios::binary);
            if (!in) throw std::runtime_error("cannot open file");
            auto left=fs::file_size(seg.path);
            // 软件日志单段通常至多 1 MiB；限制单行，历史或拼接文件仍可流式查阅。
            std::string data;
            while (left) {
                int c=in.get();
                if (c==EOF) throw std::runtime_error("file changed during read");
                --left;
                if (c!='\n') {
                    if (data.size()>=1024*1024) throw std::runtime_error("record exceeds 1 MiB");
                    data.push_back(static_cast<char>(c));
                    continue;
                }
                const auto row=Json::parse(data,nullptr,false);
                if (!row.is_object() || !row.contains("schema") || !row.at("schema").is_number_unsigned() ||
                    (row.at("schema")==1 && !known_record(row))) throw std::runtime_error("invalid software record");
                if (row.value("schema",uint64_t{})==1) dropped+=row.value("droppedBefore",uint64_t{});
                visit(seg.path,line+1,row);
                ++line;
                data.clear();
            }
            stats["partialTail"]=!data.empty();
        } catch (const std::exception& error) {
            stats["error"]=error.what();
            stats["errorLine"]=line+1;
            ok=false;
        }
        stats["rows"]=line;
        stats["dropped"]=dropped;
        files.push_back(std::move(stats));
    }
    return {{"kind","summary"},{"ok",ok},{"files",std::move(files)}};
}
}
