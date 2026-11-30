#include "delegation_store.hpp"
#include <cstdlib>
#include <iostream>

namespace {
using namespace dfy::app;
// 核对一个持久化事实，失败时交给 CTest 登记。
void require(bool ok,const char* message) { if (!ok) throw std::runtime_error(message); }
// 在写入派发边界后直接退出，另一个进程检查不能二次派发。
// 步骤：固定一份真实来信 → 多路重复申请 → 重启查证原件和撤回资格。
void check(const std::filesystem::path& path,bool crash) {
    MessageStore db(path);
    DelegationStore work(db);
    if (crash) {
        const auto input=db.put("desktop","first",{{"sender","user"},{"route","send"},{"text","核对交付"}},{{"state","pending"}});
        const auto before=work.propose(input.message.id,"fixture","1","warehouse","host-1","7","核对交付");
        auto other=before;
        other.generation="8";
        require(!work.claim(other) && work.claim(before) && !work.claim(before),"invalid admission");
        std::_Exit(31);
    }
    const auto before=work.next(0);
    require(before && before->phase=="checking" && before->effect=="unknown" && !work.claim(*before),"replayed after restart");
    work.observe(before->ref,true,false,"applied","原工作已生效");
    work.observe(before->ref,true,true,"not_applied","冲突回执");
    require(work.read(before->ref).phase=="accepted","conflicting receipt accepted");
    work.withdraw(before->ref);
    work.observe(before->ref,true,true,"applied","迟到退出");
    const auto after=work.read(before->ref);
    require(!work.next(0) && !after.following && after.phase=="finished" && after.effect=="applied","lost original receipt");
    bool foreign=false;
    try { work.read("other/work/1"); } catch (const std::invalid_argument&) { foreign=true; }
    require(foreign,"accepted foreign profile");
}
}
// 按测试驱动指定的阶段打开隔离档案。
int wmain(int argc,wchar_t** argv) {
    try { if (argc!=3) return 2; check(argv[1],std::wstring_view(argv[2])==L"crash"); return 0; }
    catch (const std::exception& error) { std::cerr<<error.what(); return 1; }
}
