// One inference worker behind a bounded FIFO queue, shared by both servers.
#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <thread>

#include "surya/protocol.hpp"

namespace surya {

class JobManager {
public:
    using Finished = std::function<void(const json& envelope)>;

    JobManager(InferenceBackend& backend, const Limits& limits, std::size_t capacity);
    ~JobManager();

    std::string submit(Request request, Finished finished = {});  // throws busy
    json status(const std::string& job, std::int64_t wait_ms, bool with_response = true);  // throws invalid_request when unknown
    bool cancel(const std::string& job);
    bool cancel_request(const json& id);  // by caller-supplied request id
    json counts();
    // Stops accepting work; queued jobs are cancelled, the active one gets `grace_ms`.
    void shutdown(std::int64_t grace_ms);

private:
    struct Job {
        std::string id;
        Request request;
        Finished finished;
        CancelToken cancel;
        std::string state = "queued";
        json response;
        int done = 0, total = 0;
        CancelToken::Clock::time_point finished_at;
    };
    using Ref = std::shared_ptr<Job>;

    void run();
    void complete(const Ref& job, const std::string& state, json response);
    void prune();
    Ref find(const std::string& id);
    void cancel_locked(const Ref& job, std::unique_lock<std::mutex>& lock);

    InferenceBackend& backend_;
    const Limits limits_;
    const std::size_t capacity_;
    std::mutex mutex_;
    std::condition_variable wake_, changed_;
    std::deque<Ref> queue_;
    std::map<std::string, Ref> jobs_;
    Ref active_;
    bool stopping_ = false;
    std::thread worker_;
};

}  // namespace surya
