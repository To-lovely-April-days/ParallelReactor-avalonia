#include "net/auth.hpp"

#include <cstdint>
#include <iterator>
#include <mutex>
#include <string>

namespace reactor::net {

AuthContext AuthContext::local_identity() {
    AuthContext a;
    a.ok = true;
    a.local = true;
    a.name = "local";
    return a;
}

AuthContext AuthContext::remote_identity() {
    AuthContext a;
    a.ok = true;
    a.name = "remote";
    return a;
}

bool KeyedThrottle::allow(const std::string& key, int64_t now_ms) {
    std::lock_guard<std::mutex> lk(mu_);
    auto it = last_.find(key);
    if (it == last_.end()) {
        if (last_.size() >= 1000)
            for (auto i = last_.begin(); i != last_.end();)
                i = now_ms - i->second > window_ms_ * 2 ? last_.erase(i) : std::next(i);
        last_[key] = now_ms;
        return true;
    }
    if (now_ms - it->second < window_ms_) return false;
    it->second = now_ms;
    return true;
}

}  // namespace reactor::net
