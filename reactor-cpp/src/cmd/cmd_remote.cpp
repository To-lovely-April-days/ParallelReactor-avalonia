#include "cmd/cmd_remote.hpp"

#include <mutex>
#include <optional>
#include <string>

namespace reactor::cmd {

bool CommandPolicy::strict_local = false;

bool RemoteControl::set_allowed(bool on) {
    bool was = allowed_.exchange(on);
    if (!on) clear_controller();
    return was != on;
}

void RemoteControl::note_accepted_write(const std::string& name, const std::string& address, int64_t wall_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    last_ = Controller{name, address, wall_ms};
}

std::optional<RemoteControl::Controller> RemoteControl::controller(int64_t now_wall_ms) const {
    std::lock_guard<std::mutex> lk(mu_);
    if (!last_) return std::nullopt;
    if (now_wall_ms - last_->last_write_wall_ms >= kControllerWindowMs) return std::nullopt;
    return last_;
}

void RemoteControl::clear_controller() {
    std::lock_guard<std::mutex> lk(mu_);
    last_.reset();
}

}  // namespace reactor::cmd
