#include "companion.hpp"
#include "run_log.hpp"
#include <dafeiyu/companion_abi_v2.h>
#include <nlohmann/json.hpp>

namespace dfy::app {
namespace {
// 在受保护回调内复制插件借出的有界身份。
std::string identity(dfy_v2_string_view value) {
    if (value.length > 128 || (value.length && !value.data)) throw std::invalid_argument("companion: invalid partner identity");
    return value.length ? std::string(value.data,value.length) : std::string{};
}
}

// 宿主只提交启动和停止意图，循环及其子会话由原 DLL 持有。
void CompanionSession::switch_partner(plugins::PluginInstance& instance, bool listen) {
    const auto capability = instance.query<dfy_v2_companion_partner_api>(DFY_V2_COMPANION_PARTNER_INTERFACE,DFY_V2_COMPANION_PARTNER_VERSION);
    if (!capability) throw std::invalid_argument("companion: plugin-owned partner unavailable");
    instance.invoke(*capability,[listen](const auto& api, auto* plugin) {
        const auto command = listen ? api.listen : api.stop;
        if (!command || command(plugin,nullptr)) throw std::runtime_error("companion: partner command rejected");
    });
}

// 启动由插件持有的伙伴会话，宿主仅对接实际注册的信箱。
// 步骤：启用原实例并接管退出责任 → 核对双向地址 → 开放投影，绑定失败则向原实例请求停止。
void CompanionSession::listen_partner(plugins::PluginInstance& instance) {
    if (partner_) return;
    switch_partner(instance,true);
    auto& projection = partner_.emplace();
    try {
        const auto addresses = instance.mailbox_addresses();
        const events::MailboxId sender_box{addresses.outbound};
        if (!addresses.inbound || !addresses.outbound || mailboxes_.network->sender(mailboxes_.identity,sender_box) != instance.generation())
            throw std::logic_error("companion: plugin did not bind its own mailbox");
        projection.inbox = sender_box;
        projection.outgoing = {addresses.inbound};
        projection.input.enabled = true;
    } catch (...) {
        close();
        throw;
    }
}

// 验证主会话工具授予的地址仍指向当前配对玩家和世界。
bool CompanionSession::accepts_partner_messages(const CompanionAddress& address) const noexcept {
    return partner_ && !stopping_ && partner_->input.ready && !partner_->input.departed && bound() && address_ == address;
}

// 在原会话中接纳投递，只有仍然有效的配对能取得同轮同类请求的原编号。
// 步骤：重试时核对原地址和正文 → 新请求由发送入口校验最新现场 → 保存已入队编号。
std::uint64_t CompanionSession::send_partner(const CompanionAddress& address, CompanionMessageKind kind, std::string text,
    std::optional<PartnerPost>& posted) {
    if (posted) {
        if (!accepts_partner_messages(address)) throw std::invalid_argument("companion: original binding unavailable");
        if (posted->text != text) throw std::logic_error("companion: one request of each kind per turn");
        return posted->revision;
    }
    if (!partner_) throw std::invalid_argument("companion: original binding unavailable");
    const auto revision = send(address,kind,messages_.next(CompanionSide::primary),
        kind == CompanionMessageKind::inquiry ? messages_.task() : 0,text);
    posted.emplace(std::move(text), revision);
    return revision;
}

// 借用同一世界内的最近回执，避免覆盖原任务事实或触发新工作。
// 步骤：核对当前地址 → 筛选原任务及消息类型 → 返回有限的最近记录。
std::string CompanionSession::partner_receipts(const CompanionAddress& address) const {
    if (!accepts_partner_messages(address)) throw std::invalid_argument("companion: partner world unavailable");
    auto values = nlohmann::json::array();
    const auto delta = messages_.since(0);
    const auto task = messages_.task();
    std::size_t bytes = 0;
    if (task) for (auto item = delta.messages.rbegin(); item != delta.messages.rend() && values.size() < 6; ++item) {
        if (item->address != address || item->task != task) continue;
        nlohmann::json value{{"id",item->revision},{"replyTo",item->reply_to},
            {"origin",item->from == CompanionSide::game ? "game" : "main"},{"text",item->text}};
        bytes += value.dump().size();
        if (bytes >= 24*1024) break;
        values.push_back(std::move(value));
    }
    return nlohmann::json{{"task",task},{"windowGap",delta.gap},{"latestFirst",std::move(values)}}.dump();
}

// 读取插件自己的状态及信箱事实，宿主只维护可供界面查询的值快照。
// 步骤：核对原实例 → 复制角色状态及绑定 → 投影已收到的事实 → 在正式停止后释放原地址。
void CompanionSession::advance_partner() {
    auto& projection = *partner_;
    if (!bound()) {
        projection.closed = true;
        projection.input.ready = false;
        projection.input.readable = false;
        projection.input.execution_mode.clear();
        projection.input.execution_state.clear();
        queued_.reset();
        address_.reset();
        messages_.bind(std::nullopt);
        return;
    }
    const auto instance = instance_.lock();
    const auto capability = instance->query<dfy_v2_companion_partner_api>(DFY_V2_COMPANION_PARTNER_INTERFACE,DFY_V2_COMPANION_PARTNER_VERSION);
    if (!capability) throw std::logic_error("companion: original partner capability unavailable");
    const auto [phase,world] = instance->invoke(*capability,[&](const auto& api, auto* plugin) {
        dfy_v2_partner_status value{};
        if (!api.status || api.status(plugin,&value,nullptr) || value.ready > 1 ||
            value.phase < DFY_V2_PARTNER_CLOSED || value.phase > DFY_V2_PARTNER_STOPPING)
            throw std::runtime_error("companion: invalid partner status");
        if (!projection.input.enabled) return std::pair{value.phase,std::string{}};
        projection.input.ready = value.ready != 0;
        projection.input.cursor = value.cursor;
        projection.input.departed = value.departed;
        projection.input.owner = identity(value.player);
        if (value.settled || value.phase == DFY_V2_PARTNER_LISTENING) projection.settled = value.settled;
        return std::pair{value.phase,identity(value.world)};
    });
    projection.closed = phase == DFY_V2_PARTNER_CLOSED;
    if (phase != DFY_V2_PARTNER_LISTENING) projection.stop_accepted = true;
    if (!projection.input.enabled) return;
    projection.input.readable = projection.input.ready;
    if (const auto execution = instance->query<dfy_v2_companion_partner_execution_api>(DFY_V2_COMPANION_PARTNER_EXECUTION_INTERFACE,
        DFY_V2_COMPANION_PARTNER_EXECUTION_VERSION)) instance->invoke(*execution,[&](const auto& api, auto* plugin) {
        dfy_v2_partner_execution value{};
        if (!api.status || api.status(plugin,&value,nullptr) || value.readable > 1 || value.reserved ||
            (projection.input.ready && !value.readable)) throw std::runtime_error("companion: invalid execution status");
        projection.input.readable = value.readable != 0;
        projection.input.execution_mode = identity(value.mode);
        projection.input.execution_state = identity(value.state);
    });
    if (!world.empty() && (!address_ || address_->world != world)) {
        CompanionAddress current{id(),offer_.generation,world,runtime::next_domain()};
        messages_.bind(current);
        address_ = std::move(current);
        projection.revisions.fill({});
        projection.delegation = projection.inquiry = 0;
        queued_.reset();
        projection.input.gap = false;
    }
    for (std::size_t count = 0; count < 16; ++count) {
        auto item = mailboxes_.network->read(mailboxes_.identity,projection.inbox);
        if (!item.event) break;
        const auto& record = item.event.get();
        if (log_) {
            try {
                const auto& payload = *record.payload;
                const auto* text = payload.find("text");
                if (text && text->kind() == runtime::ValueKind::string) {
                    log_->append("mail.received",{{"mailbox",projection.inbox.value},{"domain",record.id.domain},
                        {"message",record.id.sequence},{"instance",offer_.generation},{"category",payload.descriptor()->name()},
                        {"body",nlohmann::json::parse(text->as_string(),nullptr,false)}});
                }
            } catch (...) {}
        }
        try { accept_partner(*record.payload); }
        catch (const nlohmann::json::exception&) { projection.input.gap = true; }
    }
    if (phase != DFY_V2_PARTNER_LISTENING && !stopping_) close();
    if (projection.closed || (world.empty() && phase == DFY_V2_PARTNER_LISTENING)) {
        address_.reset();
        messages_.bind(std::nullopt);
        projection.delegation = projection.inquiry = 0;
        queued_.reset();
    }
}

// 把原信任入口接受的命令实际投递给插件，接纳只表明进入信箱。
// 步骤：核对原绑定 → 构造有界分类信封 → 容量足够时转交并等待独立答复。
void CompanionSession::flush_partner_message() {
    if (!queued_ || !partner_) return;
    auto& item = *queued_;
    if (!address_ || item.address != *address_) { queued_.reset(); return; }
    const bool delegation = item.kind == CompanionMessageKind::delegation;
    if (stopping_) {
        messages_.post(*address_,CompanionSide::game,CompanionMessageKind::failed,messages_.next(CompanionSide::game),item.revision,
            "伙伴已停止，原消息未投递");
        queued_.reset();
        return;
    }
    const auto body = nlohmann::json{{"generation",item.address.world},{"player",partner_->input.owner},
        {"id",item.revision},{"task",item.task},{"text",item.text}}.dump();
    const auto category = delegation ? "mc.partner.delegate" : "mc.partner.query";
    try {
        const auto receipt = mailboxes_.network->deliver_next(mailboxes_.identity,partner_->outgoing,
            events::mailbox_text(category,1,body,mailboxes_.network->payload_limit()));
        if (log_) {
            try {
                log_->append("mail.accepted",{{"mailbox",partner_->outgoing.value},{"domain",receipt.event.domain},
                    {"message",receipt.event.sequence},{"category",category},{"body",nlohmann::json::parse(body)}});
            } catch (...) {}
        }
    } catch (const std::length_error&) { return; }
    (delegation ? partner_->delegation : partner_->inquiry) = item.revision;
    queued_.reset();
}

// 将原角色已观察或真正完成的事实投影为原计划板消息。
// 步骤：核对分类与游戏代次 → 关联原事件修订 → 复制真实发言、失败或控制回执。
void CompanionSession::accept_partner(const runtime::StructValue& payload) {
    const auto descriptor = payload.descriptor();
    if (descriptor->version() != 1) return;
    const auto type = descriptor->name();
    const auto* text = payload.find("text");
    if (!text || text->kind() != runtime::ValueKind::string) return;
    const auto frame = nlohmann::json::parse(text->as_string(),nullptr,false);
    if (!frame.is_object()) return;
    const bool confirmed = type == "mc.partner.motion" && frame.value("status","") == "exit_confirmed" && frame.contains("action");
    const bool action = type == "mc.partner.action" || confirmed;
    const auto& data = confirmed ? frame.at("action") : frame;
    if (!data.is_object() || !data.contains("generation")) return;
    if (type == "mc.partner.control") {
        const auto phase = data.at("phase");
        control_ = ControlReceipt{data.at("generation"),data.at("order"),
            phase == "released" ? ControlPhase::released : ControlPhase::unconfirmed};
        partner_->input.control = control_;
        return;
    }
    if (!address_ || data.at("generation") != address_->world) return;
    if (type == "mc.partner.report" || type == "mc.partner.answer") {
        const bool report = type == "mc.partner.report";
        auto& pending = report ? partner_->delegation : partner_->inquiry;
        if (!pending || data.at("id") != pending) return;
        const auto kind = !data.at("ok").get<bool>() ? CompanionMessageKind::failed :
            report ? CompanionMessageKind::report : CompanionMessageKind::answer;
        messages_.post(*address_,CompanionSide::game,kind,messages_.next(CompanionSide::game),pending,data.at("text"));
        pending = 0;
        return;
    }
    if (type == "mc.partner.event") {
        const auto& fact = data.at("event");
        const auto order = fact.at("sequence").get<std::uint64_t>();
        const auto kind = fact.at("type").get<std::string>();
        const bool speech = kind == "player.message";
        const auto message = messages_.post(*address_,CompanionSide::primary,
            speech ? CompanionMessageKind::utterance : CompanionMessageKind::event,messages_.next(CompanionSide::primary),
            0,speech ? fact.at("text").get<std::string>() : kind);
        partner_->revisions[order%partner_->revisions.size()] = {order,message.revision};
        return;
    }
    if (!action && type != "mc.partner.turn") return;
    if (action && data.contains("task")) {
        if (data.at("task") == messages_.task()) {
            auto brief = confirmed ? data.dump() : std::string(text->as_string());
            if (brief.size() > 4096) brief = nlohmann::json{{"skill",data.at("skill")},{"effect",data.at("effect")},
                {"invocation",data.at("invocation")},{"bodyOmitted",true}}.dump();
            messages_.post(*address_,CompanionSide::game,CompanionMessageKind::status,messages_.next(CompanionSide::game),
                messages_.task(),brief);
        }
        return;
    }
    const auto order = data.at("order").get<std::uint64_t>();
    const auto [known,revision] = partner_->revisions[order%partner_->revisions.size()];
    if (known != order || !revision) return;
    if (type == "mc.partner.turn" && data.at("failed") == true)
        messages_.post(*address_,CompanionSide::game,CompanionMessageKind::failed,messages_.next(CompanionSide::game),revision,"游戏决策回合未完成");
    if (action && data.at("skill") == "reply" && data.contains("result")) {
        const auto& result = data.at("result");
        if (result.value("sent",false) && !result.value("reused",false))
            messages_.post(*address_,CompanionSide::game,CompanionMessageKind::report,messages_.next(CompanionSide::game),revision,result.at("text"));
    }
}
}
