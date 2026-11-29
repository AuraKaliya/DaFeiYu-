#pragma once
#include "companion_messages.hpp"
#include <dafeiyu/tool_executor.hpp>

namespace dfy::app {
enum class ControlPhase { requested, released, unconfirmed };
struct ControlReceipt {
    std::string world;
    std::uint64_t order = 0;
    ControlPhase phase = ControlPhase::requested;
};
struct PlayerInboxStatus {
    bool enabled = false, ready = false, gap = false;
    std::uint64_t cursor = 0;
    std::string owner;
    std::optional<ControlReceipt> control;
    std::uint64_t departed = 0;
    bool readable = false;
    std::string execution_mode, execution_state;
};

}
