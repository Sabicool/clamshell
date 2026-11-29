// One background thread that runs jobs in order: Clamshell saves answers
// there (an SD card write on the 3DS can take seconds) while the next card
// is already on screen.
#pragma once
#include <condition_variable>
#include <deque>
#include <functional>
#include <initializer_list>
#include <mutex>

namespace anki {

class Worker {
public:
    // cores: the CPU cores to try, in order (-2: the app's own core)
    explicit Worker(size_t stack_bytes = 1024 * 1024, std::initializer_list<int> cores = {2, 1, -2});
    ~Worker();
    void submit(std::function<void()> job);
    bool idle();  // nothing queued or running
    void wait();  // until idle
    int core() const { return core_; }  // the CPU core it runs on (-2: the app's own)
    // until done() is true (checked after each job) or nothing is left
    void wait_until(const std::function<bool()>& done);

private:
    static void entry(void* self);
    void loop();
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> jobs_;
    bool running_ = false, stop_ = false, started_ = false;
    int core_ = -2;
    void* thread_ = nullptr;
    struct Sys;  // the 3DS's own lock and event
    Sys* sys_ = nullptr;
};

}  // namespace anki
