#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>

namespace hearthlink {

// Dual-worker background scheduler for the Android TV dock (pure C++, zero Qt dependency):
// - Control worker: remote keys, text entry, device refresh, app list/launch, and coalesced status polls.
// - Transfer worker: long-running file pushes (up to 120 s), isolated so remote keys stay responsive.
// Both workers share a cancel flag and join cleanly on shutdown().
class DockTaskScheduler {
public:
    using TaskFn = std::function<void(const std::atomic<bool> &cancel)>;
    using StaleFn = std::function<void()>;

    explicit DockTaskScheduler(size_t max_control_queue = 16, size_t max_transfer_queue = 4);
    ~DockTaskScheduler();

    DockTaskScheduler(const DockTaskScheduler &) = delete;
    DockTaskScheduler &operator=(const DockTaskScheduler &) = delete;

    // Enqueues a normal user-requested control task (refresh devices, send text, list/launch apps).
    // Returns false if the control queue is full or scheduler is stopped.
    bool enqueue_control(TaskFn fn);

    // Enqueues a remote key press with a staleness deadline (default 1000 ms).
    // If the key waits in the queue longer than `max_wait`, `fn` is NOT run and `on_stale` is called.
    // Returns false if the control queue is full or scheduler is stopped.
    bool enqueue_key(TaskFn fn, StaleFn on_stale,
                     std::chrono::milliseconds max_wait = std::chrono::milliseconds(1000));

    // Enqueues a periodic status poll. At most ONE status poll may wait in the queue at a time;
    // additional polls while one is already queued are coalesced (dropped quietly, returns false).
    bool enqueue_status_poll(TaskFn fn);

    // Enqueues a file push on the dedicated transfer worker so control tasks stay responsive.
    // Returns false if the transfer queue is full or scheduler is stopped.
    bool enqueue_transfer(TaskFn fn);

    // Signals cancellation to any running adb child and joins both worker threads.
    void shutdown();

private:
    struct ControlItem {
        TaskFn fn;
        StaleFn on_stale;
        bool is_status_poll = false;
        bool has_deadline = false;
        std::chrono::steady_clock::time_point deadline{};
    };

    void control_loop();
    void transfer_loop();

    const size_t max_control_queue_;
    const size_t max_transfer_queue_;

    std::atomic<bool> stop_requested_{false};

    std::mutex control_mutex_;
    std::condition_variable control_cv_;
    std::deque<ControlItem> control_queue_;
    bool status_poll_pending_ = false;
    std::thread control_thread_;

    std::mutex transfer_mutex_;
    std::condition_variable transfer_cv_;
    std::deque<TaskFn> transfer_queue_;
    std::thread transfer_thread_;
};

} // namespace hearthlink
