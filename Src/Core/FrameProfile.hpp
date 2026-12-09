#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>

namespace cn {

inline constexpr int frameCaptureSeconds=5;

struct FrameProfile {
    std::uint64_t frame=0;
    double totalMs=0,updateMs=0,worldMs=0,lightingMs=0,lightSetupMs=0;
    double lightDrawMs=0,lightCompositeMs=0;
    double legacyUiMs=0,rmlUiMs=0,rmlLayoutMs=0,rmlRenderMs=0;
    double presentMs=0,delayMs=0;
    double readbackMs=0,encodeMs=0,writeMs=0;
    std::uint64_t previewBytes=0;
    std::size_t lights=0,occluders=0;
};

class ProfileTimer {
public:
    using Clock=std::chrono::steady_clock;

    explicit ProfileTimer(double* total)
        :total_(total),start_(total?Clock::now():Clock::time_point{}) {}
    ~ProfileTimer() { stop(); }
    ProfileTimer(const ProfileTimer&)=delete;
    ProfileTimer& operator=(const ProfileTimer&)=delete;

    void stop() {
        if (!total_) return;
        *total_+=std::chrono::duration<double,std::milli>(Clock::now()-start_).count();
        total_=nullptr;
    }

private:
    double* total_;
    Clock::time_point start_;
};

}
