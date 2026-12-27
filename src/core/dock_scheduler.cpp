#include "core/dock_scheduler.hpp"

namespace hearthlink {

DockTaskScheduler::DockTaskScheduler(size_t max_control_queue, size_t max_transfer_queue)
    : max_control_queue_(max_control_queue), max_transfer_queue_(max_transfer_queue) {
    control_thread_ = std::thread(&DockTaskScheduler::control_loop, this);
    transfer_thread_ = std::thread(&DockTaskScheduler::transfer_loop, this);
}

DockTaskScheduler::~DockTaskScheduler() {
    shutdown();
}

bool DockTaskScheduler::enqueue_control(TaskFn fn) {
    if (stop_requested_.load() || !fn) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(control_mutex_);
        if (stop_requested_.load() || control_queue_.size() >= max_control_queue_) {
            return false;
        }
        ControlItem item;
        item.fn = std::move(fn);
        control_queue_.push_back(std::move(item));
    }
    control_cv_.notify_one();
    return true;
}

bool DockTaskScheduler::enqueue_key(TaskFn fn, StaleFn on_stale, std::chrono::milliseconds max_wait) {
    if (stop_requested_.load() || !fn) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(control_mutex_);
        if (stop_requested_.load() || control_queue_.size() >= max_control_queue_) {
            return false;
        }
        ControlItem item;
        item.fn = std::move(fn);
        item.on_stale = std::move(on_stale);
        item.has_deadline = true;
        item.deadline = std::chrono::steady_clock::now() + max_wait;
        control_queue_.push_back(std::move(item));
    }
    control_cv_.notify_one();
    return true;
}

bool DockTaskScheduler::enqueue_status_poll(TaskFn fn) {
    if (stop_requested_.load() || !fn) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(control_mutex_);
        if (stop_requested_.load() || status_poll_pending_ ||
            control_queue_.size() >= max_control_queue_) {
            return false;
        }
        ControlItem item;
        item.fn = std::move(fn);
        item.is_status_poll = true;
        status_poll_pending_ = true;
        control_queue_.push_back(std::move(item));
    }
    control_cv_.notify_one();
    return true;
}

bool DockTaskScheduler::enqueue_transfer(TaskFn fn) {
    if (stop_requested_.load() || !fn) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(transfer_mutex_);
        if (stop_requested_.load() || transfer_queue_.size() >= max_transfer_queue_) {
            return false;
        }
        transfer_queue_.push_back(std::move(fn));
    }
    transfer_cv_.notify_one();
    return true;
}

void DockTaskScheduler::shutdown() {
    stop_requested_.store(true);
    {
        std::lock_guard<std::mutex> lock(control_mutex_);
        control_queue_.clear();
        status_poll_pending_ = false;
    }
    control_cv_.notify_all();
    {
        std::lock_guard<std::mutex> lock(transfer_mutex_);
        transfer_queue_.clear();
    }
    transfer_cv_.notify_all();

    if (control_thread_.joinable()) {
        control_thread_.join();
    }
    if (transfer_thread_.joinable()) {
        transfer_thread_.join();
    }
}

void DockTaskScheduler::control_loop() {
    while (true) {
        ControlItem item;
        {
            std::unique_lock<std::mutex> lock(control_mutex_);
            control_cv_.wait(lock,
                             [this]() { return stop_requested_.load() || !control_queue_.empty(); });
            if (stop_requested_.load()) {
                return;
            }
            item = std::move(control_queue_.front());
            control_queue_.pop_front();
            if (item.is_status_poll) {
                status_poll_pending_ = false;
            }
        }
        if (item.has_deadline && std::chrono::steady_clock::now() > item.deadline) {
            if (item.on_stale) {
                item.on_stale();
            }
            continue;
        }
        if (item.fn) {
            item.fn(stop_requested_);
        }
    }
}

void DockTaskScheduler::transfer_loop() {
    while (true) {
        TaskFn task;
        {
            std::unique_lock<std::mutex> lock(transfer_mutex_);
            transfer_cv_.wait(lock,
                              [this]() { return stop_requested_.load() || !transfer_queue_.empty(); });
            if (stop_requested_.load()) {
                return;
            }
            task = std::move(transfer_queue_.front());
            transfer_queue_.pop_front();
        }
        if (task) {
            task(stop_requested_);
        }
    }
}

} // namespace hearthlink
