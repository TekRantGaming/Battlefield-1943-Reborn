// See sender_filter.h.

#include "sender_filter.h"

namespace bf::net {

void SenderFilter::note_sent(uint32_t ip, uint16_t port, Clock::time_point now)
{
    std::lock_guard lock(mutex_);
    when_[key(ip, port)] = now;
    if (when_.size() > prune_above) {
        for (auto it = when_.begin(); it != when_.end();)
            it = now - it->second > answer_window ? when_.erase(it) : ++it;
    }
}

SenderFilter::Verdict SenderFilter::allowed(uint32_t ip, uint16_t port, Clock::time_point now, bool accept_all)
{
    Verdict verdict;
    if (accept_all)
        return verdict;
    std::lock_guard lock(mutex_);
    const auto it = when_.find(key(ip, port));
    if (it != when_.end() && now - it->second < answer_window)
        return verdict;
    verdict.allowed = false;
    ++dropped_;
    verdict.dropped = dropped_;
    if (dropped_ == 1 || now - logged_ > std::chrono::seconds(10)) {
        logged_ = now;
        verdict.log_drop = true;
    }
    return verdict;
}

size_t SenderFilter::size()
{
    std::lock_guard lock(mutex_);
    return when_.size();
}

}  // namespace bf::net
