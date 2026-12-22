#include "surya/jobs.hpp"

#include <algorithm>

#include "surya/files.hpp"

namespace surya {
namespace {
constexpr std::size_t kKept = 64;
constexpr auto kKeptFor = std::chrono::minutes(10);
Error cancelled() { return Error("cancelled", "The request was cancelled"); }
}  // namespace

JobManager::JobManager(InferenceBackend& backend, const Limits& limits, std::size_t capacity)
    : backend_(backend), limits_(limits), capacity_(capacity), worker_([this] { run(); }) {}

JobManager::~JobManager() {
    shutdown(0);
    if (worker_.joinable()) worker_.join();
}

std::string JobManager::submit(Request request, Finished finished) {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (stopping_) throw Error("busy", "The server is shutting down", {{"reason", "shutdown"}});
    if (queue_.size() + (active_ ? 1 : 0) >= capacity_) throw Error("busy", "The request queue is full", {{"capacity", capacity_}});
    prune();
    auto job = std::make_shared<Job>();
    job->id = random_hex(16);
    job->request = std::move(request);
    job->finished = std::move(finished);
    jobs_[job->id] = job;
    queue_.push_back(job);
    wake_.notify_one();
    return job->id;
}

JobManager::Ref JobManager::find(const std::string& id) {
    const auto found = jobs_.find(id);
    if (found == jobs_.end()) throw Error("invalid_request", "No job has this id", {{"field", "job"}, {"reason", "unknown_job"}});
    return found->second;
}

json JobManager::status(const std::string& id, std::int64_t wait_ms, bool with_response) {
    std::unique_lock<std::mutex> lock(mutex_);
    const auto job = find(id);
    if (wait_ms > 0) changed_.wait_for(lock, std::chrono::milliseconds(wait_ms), [&] { return !job->response.is_null(); });
    json out = {{"job", job->id}, {"id", job->request.id}, {"status", job->state}, {"progress", {{"done", job->done}, {"total", job->total}}}};
    if (with_response && !job->response.is_null()) out["response"] = job->response;
    return out;
}

void JobManager::cancel_locked(const Ref& job, std::unique_lock<std::mutex>& lock) {
    job->cancel.cancel();
    const auto queued = std::find(queue_.begin(), queue_.end(), job);
    if (queued == queue_.end()) return;
    queue_.erase(queued);
    lock.unlock();
    complete(job, "cancelled", failure(job->request.id, cancelled()));
    lock.lock();
}

bool JobManager::cancel(const std::string& id) {
    std::unique_lock<std::mutex> lock(mutex_);
    const auto job = find(id);
    if (!job->response.is_null()) return false;
    cancel_locked(job, lock);
    return true;
}

bool JobManager::cancel_request(const json& id) {
    std::unique_lock<std::mutex> lock(mutex_);
    for (const auto& item : jobs_)
        if (item.second->request.id == id && item.second->response.is_null()) {
            const auto job = item.second;
            cancel_locked(job, lock);
            return true;
        }
    return false;
}

json JobManager::counts() {
    const std::lock_guard<std::mutex> lock(mutex_);
    return {{"queued", queue_.size()}, {"active", active_ ? 1 : 0}, {"capacity", capacity_}};
}

void JobManager::complete(const Ref& job, const std::string& state, json response) {
    Finished finished;
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (!job->response.is_null()) return;
        job->state = state;
        job->response = std::move(response);
        job->finished_at = CancelToken::Clock::now();
        finished = std::move(job->finished);
        if (active_ == job) active_.reset();
    }
    changed_.notify_all();
    if (finished) finished(job->response);
}

void JobManager::prune() {
    std::vector<Ref> done;
    for (const auto& item : jobs_) if (!item.second->response.is_null()) done.push_back(item.second);
    std::sort(done.begin(), done.end(), [](const Ref& a, const Ref& b) { return a->finished_at < b->finished_at; });
    const auto now = CancelToken::Clock::now();
    for (std::size_t i = 0; i < done.size(); ++i)
        if (done.size() - i > kKept || now - done[i]->finished_at > kKeptFor) jobs_.erase(done[i]->id);
}

void JobManager::run() {
    for (;;) {
        Ref job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) return;
            job = queue_.front();
            queue_.pop_front();
            active_ = job;
            job->state = "running";
        }
        json response;
        std::string state = "succeeded";
        try {
            response = success(job->request.id, run_request(backend_, job->request, limits_, job->cancel, [&](int done, int total) {
                const std::lock_guard<std::mutex> lock(mutex_);
                job->done = done;
                job->total = total;
            }));
        } catch (const Error& e) {
            state = e.code() == "cancelled" ? "cancelled" : "failed";
            response = failure(job->request.id, e);
        } catch (const std::bad_alloc&) {
            state = "failed";
            response = failure(job->request.id, Error("internal", "Not enough memory"));
        } catch (const std::exception& e) {
            state = "failed";
            response = failure(job->request.id, Error("internal", e.what()));
        }
        complete(job, state, std::move(response));
    }
}

void JobManager::shutdown(std::int64_t grace_ms) {
    std::unique_lock<std::mutex> lock(mutex_);
    stopping_ = true;
    while (!queue_.empty()) cancel_locked(queue_.front(), lock);
    wake_.notify_all();
    if (!active_) return;
    changed_.wait_for(lock, std::chrono::milliseconds(grace_ms), [&] { return !active_; });
    if (active_) active_->cancel.cancel();
    // Generation checks the flag between compute graphs, so this is short.
    changed_.wait_for(lock, std::chrono::seconds(5), [&] { return !active_; });
}

}  // namespace surya
