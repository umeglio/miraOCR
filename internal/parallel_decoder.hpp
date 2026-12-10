#pragma once

// Worker persistente C++17/STL. I job sono eseguiti FIFO; una eccezione nel
// job arriva tramite std::future e non termina il worker. Nessun thread detached.
// Se il job prende in prestito un Frame, il chiamante DEVE fare get()/wait()
// anche quando un'altra fase dello scan lancia eccezione, prima di liberare
// o riutilizzare i pixel. Il pool non conserva risultati di frame precedenti.

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace miraOCR::detail {

class ParallelDecoderPool {
public:
    explicit ParallelDecoderPool(unsigned worker_count = 1) {
        const unsigned count = std::clamp(worker_count, 1u, 8u);
        workers_.reserve(count);
        try {
            for (unsigned i = 0; i < count; ++i)
                workers_.emplace_back([this] { run(); });
        } catch (...) {
            {
                std::lock_guard<std::mutex> guard(mutex_);
                stopping_ = true;
            }
            ready_.notify_all();
            for (auto& worker : workers_) if (worker.joinable()) worker.join();
            throw;
        }
    }

    ~ParallelDecoderPool() {
        {
            std::lock_guard<std::mutex> guard(mutex_);
            stopping_ = true;
        }
        ready_.notify_all();
        for (auto& worker : workers_) if (worker.joinable()) worker.join();
    }

    ParallelDecoderPool(const ParallelDecoderPool&) = delete;
    ParallelDecoderPool& operator=(const ParallelDecoderPool&) = delete;
    ParallelDecoderPool(ParallelDecoderPool&&) = delete;
    ParallelDecoderPool& operator=(ParallelDecoderPool&&) = delete;

    template <class Fn>
    auto submit(Fn&& callable) -> std::future<std::invoke_result_t<Fn>> {
        static_assert(std::is_invocable_v<Fn>, "Il job del decoder non accetta argomenti");
        using Result = std::invoke_result_t<Fn>;
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<Fn>(callable));
        auto future = task->get_future();
        {
            std::lock_guard<std::mutex> guard(mutex_);
            if (stopping_) throw std::runtime_error("ParallelDecoderPool in chiusura");
            jobs_.emplace_back([task]() mutable { (*task)(); });
        }
        ready_.notify_one();
        return future;
    }

private:
    void run() {
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                ready_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
                if (jobs_.empty()) {
                    if (stopping_) return;
                    continue;
                }
                job = std::move(jobs_.front());
                jobs_.pop_front();
            }
            job(); // packaged_task cattura l'eccezione nel suo future
        }
    }

    std::mutex mutex_;
    std::condition_variable ready_;
    std::deque<std::function<void()>> jobs_;
    std::vector<std::thread> workers_;
    bool stopping_ = false;
};

} // namespace miraOCR::detail
