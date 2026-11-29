#pragma once
#include "companion_messages.hpp"
namespace dfy::app {
struct CompanionBoard {
    runtime::DomainId session = 0;
    std::vector<std::uint64_t> tasks;
    std::uint64_t discarded_through = 0;
    bool historical = false, binding_current = false;
    CompanionDelta messages;
    bool partner = false;
};
}
