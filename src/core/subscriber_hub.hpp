#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace hearthlink {

// Thread-safe subscriber registry that guarantees `remove(id)` NEVER returns while
// any callback for that subscriber is still executing on another thread (prevents UAF).
template <typename CallbackSet>
class SubscriberHub {
public:
    uint64_t add(CallbackSet cbs) {
        std::lock_guard<std::mutex> lock(mutex_);
        auto slot = std::make_shared<Slot>();
        slot->id = next_id_++;
        slot->cbs = std::move(cbs);
        slots_.push_back(std::move(slot));
        return slots_.back()->id;
    }

    // Updates callbacks in place (waits if a callback is currently running on another thread).
    bool update(uint64_t id, std::function<void(CallbackSet &)> mutator) {
        std::unique_lock<std::mutex> lock(mutex_);
        for (auto &slot : slots_) {
            if (slot->id == id && slot->alive) {
                if (slot->active_thread != std::this_thread::get_id()) {
                    slot->done_cv.wait(lock, [&]() { return slot->in_flight == 0; });
                }
                mutator(slot->cbs);
                return true;
            }
        }
        return false;
    }

    // Marks subscriber removed and blocks until every in-flight callback for this subscriber
    // finishes executing. Safe to call while a streaming thread is dispatching frames.
    void remove(uint64_t id) {
        std::shared_ptr<Slot> target;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (auto it = slots_.begin(); it != slots_.end(); ++it) {
                if ((*it)->id == id) {
                    target = *it;
                    target->alive = false;
                    slots_.erase(it);
                    break;
                }
            }
        }
        if (!target) {
            return;
        }
        std::unique_lock<std::mutex> lock(mutex_);
        if (!(target->in_flight == 1 && target->active_thread == std::this_thread::get_id())) {
            target->done_cv.wait(lock, [&]() { return target->in_flight == 0; });
        }
    }

    size_t count() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return slots_.size();
    }

    // Invokes `fn(slot.cbs)` for each live subscriber while holding an in-flight lease on that
    // slot (so `remove()` waits for `fn` to finish before the caller can destroy the subscriber).
    template <typename Fn>
    void dispatch(Fn &&fn) {
        std::vector<std::shared_ptr<Slot>> snapshot;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            snapshot = slots_;
        }
        for (const auto &slot : snapshot) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!slot->alive) {
                    continue;
                }
                ++slot->in_flight;
                slot->active_thread = std::this_thread::get_id();
            }

            try {
                fn(slot->cbs);
            } catch (...) {
                release_slot(slot);
                throw;
            }
            release_slot(slot);
        }
    }

    // Invokes `fn(slot.cbs)` on one specific subscriber safely (e.g. initial status delivery).
    template <typename Fn>
    void dispatch_one(uint64_t id, Fn &&fn) {
        std::shared_ptr<Slot> target;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            for (const auto &slot : slots_) {
                if (slot->id == id && slot->alive) {
                    target = slot;
                    ++target->in_flight;
                    target->active_thread = std::this_thread::get_id();
                    break;
                }
            }
        }
        if (!target) {
            return;
        }
        try {
            fn(target->cbs);
        } catch (...) {
            release_slot(target);
            throw;
        }
        release_slot(target);
    }

private:
    struct Slot {
        uint64_t id = 0;
        bool alive = true;
        int in_flight = 0;
        std::thread::id active_thread{};
        std::condition_variable done_cv;
        CallbackSet cbs;
    };

    void release_slot(const std::shared_ptr<Slot> &slot) {
        std::lock_guard<std::mutex> lock(mutex_);
        --slot->in_flight;
        if (slot->in_flight == 0) {
            slot->active_thread = std::thread::id{};
            slot->done_cv.notify_all();
        }
    }

    mutable std::mutex mutex_;
    uint64_t next_id_ = 1;
    std::vector<std::shared_ptr<Slot>> slots_;
};

} // namespace hearthlink
