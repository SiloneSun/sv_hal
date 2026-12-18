#ifndef BSP_308G_UVC_RUNTIME_H
#define BSP_308G_UVC_RUNTIME_H
#include "frame_queue.h"
#include <functional>
#include <string>
#include <atomic>
#include <condition_variable>
#include <thread>
namespace bsp_308g {
struct uvc_parameters { bool h264; unsigned width, height, fps; };
struct uvc_callbacks {
    std::function<int(const uvc_parameters&)> start;
    std::function<int()> stop;
    std::function<void()> idr;
    std::function<int(unsigned, unsigned, unsigned char*, std::size_t&)> control;
    std::function<void()> disconnected;
};
class uvc_runtime {
public:
    ~uvc_runtime();
    int start(uvc_callbacks callbacks, const std::string& path);
    void request_stop();
    int join();
    bool ready() const { return opened.load(); }
    int preparation_status() const { return preparation_result.load(); }
    uvc_frame_queue frames;
private:
    void run();
    std::thread worker;
    std::atomic<bool> closing{false}, opened{false};
    std::mutex mutex;
    std::condition_variable changed;
    uvc_callbacks callbacks;
    std::string path;
    int result = 0;
    std::atomic<int> preparation_result{-4};
};
}
#endif
