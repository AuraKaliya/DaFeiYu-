#pragma once
#include "webview_support.hpp"
#include "frame_channel.hpp"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <functional>
#include <vector>

namespace dfy::tests { struct UiDialogueGate; }
namespace dfy::ui {
// 仅由命令行验收模式启动的固定 CDP 检查，不向页面公开脚本执行接口或调试端口。
class InteractionProbe : public std::enable_shared_from_this<InteractionProbe> {
  public:
    // 固定浏览器及完成通知，在宿主 STA 内串行运行检查。
    InteractionProbe(ICoreWebView2* view, std::function<void(bool)> finished);
    // 准备固定测试序列并提交第一项；不操作系统鼠标、键盘或输入法设置。
    void start();
    // 验证多次真实 Frame 销毁、重建和旧视图拒绝，不操作桌面。
    void start_lifecycle(std::shared_ptr<const FrameChecks> checks);
#ifdef DFY_UI_RUN_STATUS_TEST
    // 检查固定房间样本的输入、忙时选项、详情和窄屏布局。
    void start_room_preview(bool busy);
    // 从真实主文档核对对话、原回合控制回执和文档权限。
    void start_main_panel(std::shared_ptr<const FrameChecks> checks, std::shared_ptr<tests::UiDialogueGate> gate);
    // 以受控回合验证后台收尾时正式面板显示的等待对象及超时提示。
    void start_panel_shutdown(std::shared_ptr<tests::UiDialogueGate> gate);
    // 在独立桌面进程核对后台读数、显式退出或意外终止的界面反馈。
    void start_observer(bool stop, bool log_error, const std::filesystem::path& replacement_ready);
    // 从托盘冷启动的正式聊天窗内核对两次确认及取消后的原会话。
    void start_tray_panel(const std::filesystem::path& profile);
    // 在正式面板执行长历史的双窗同步、关窗入库、分页刷新及重启核对。
    void start_history(std::wstring_view mode, const std::filesystem::path& profile);
    // 从重开的本体读取旧任务卡，点选较早的同名原件并核对送达。
    void start_task_resume(const std::filesystem::path& profile);
    // 在两个独立正式面板核对同一来源的公开信件、断连恢复及原代次失效。
    void start_mailbox(std::wstring_view mode, const std::filesystem::path& profile);
    // 从正式设置入口，用可控的原生协议回包核对目录和本窗选择。
    void start_plugin_settings();
    // 在两个独立设置窗口核对同一后台的目录、选中项及重载后的新代次。
    void start_plugin_windows(std::wstring_view mode, const std::filesystem::path& profile);
    // 通过真实插件重载核对未声明、过期及新代次明确发布的只读字段。
    void start_plugin_fields(const std::filesystem::path& profile);
    // 从真实设置页核对受控写入、跨文档恢复、同伴的旧目录和原后台回执。
    void start_plugin_actions(std::wstring_view mode, const std::filesystem::path& profile);
    // 从真实设置入口核对本体采用的供应商、超时和修订。
    void start_host_settings();
    // 用独立设置窗口复核保存、冲突保留、旧回执和原配置重启采用。
    void start_host_save(std::wstring_view mode, const std::filesystem::path& profile);
    // 以原生测试命令推进状态面板并核对主文档收到的只读值。
    void start_run_status(std::function<void()> submit, std::function<void()> approve);
#endif
    // 在原生计时器中继续等待释放条件，不阻塞 STA 消息循环。
    void advance() noexcept { if (!waiting_) next(); }
    // 使晚到完成回调失效并归还浏览器持有。
    void close() noexcept { closed_ = true; view_.Reset(); }
    // 返回已通过的协议检查数。
    std::size_t passed() const noexcept { return current_; }
    // 超时时提供固定检查名称，便于定位未满足的原生或页面条件。
    const char* current_step() const noexcept { return current_ < steps_.size() ? steps_[current_].name.c_str() : ""; }
    // 关闭后仍需等待正在交回的协议调用，不把放弃显示当作回调已经结束。
    bool pending() const noexcept { return waiting_; }
  private:
    using Json = nlohmann::json;
#ifdef DFY_UI_RUN_STATUS_TEST
    // 在已打开的正式主文档追加原生队列容量、身份与恢复检查。
    void check_dialogue_queue(std::shared_ptr<tests::UiDialogueGate> gate);
    // 模拟待发命令或回执在刷新边界丢失，核对原身份和实际生效次数。
    void check_dialogue_recovery();
    // 通过正式窗口追加真实撤权，刷新后沿原件核对实效、送模与草稿。
    void check_memory_revocation(std::shared_ptr<tests::UiDialogueGate> gate);
#endif
    struct Step { std::string name; std::wstring method; Json parameters; bool frame; std::function<void(const Json&)> check; std::function<bool()> ready; };
    // 添加固定协议调用，不接收来自插件的脚本或方法名。
    void call(std::string name, std::wstring method, Json parameters, std::function<void(const Json&)> check = {});
    // 添加一个必须返回 true 的 DOM 断言，并选择主文档或已选 Frame。
    void evaluate(std::string name, std::string script, bool frame = false);
    // 有界等待只读页面条件，允许框架完成异步渲染，不重放操作。
    void expect(std::string name, std::string condition, bool frame = false);
    // 添加一对浏览器键盘事件，不向 Windows 注入键盘输入。
    void key(std::string name, std::string value, int code, int modifiers = 0);
    // 登记由宿主原生计数确认的等待条件，不接受页面自报释放。
    void wait_for(std::string name, std::function<bool()> ready);
    // 异步执行当前项，完成后验证并递交下一项，异常只使当前验收失败。
    void next() noexcept;
    ComPtr<ICoreWebView2> view_;
    std::function<void(bool)> finished_;
    std::vector<Step> steps_;
    std::size_t current_ = 0;
    std::string frame_id_;
    int context_ = 0;
    bool closed_ = false, waiting_ = false, completed_ = false;
};
}
