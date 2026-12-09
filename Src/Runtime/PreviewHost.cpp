#include "Runtime/PreviewHost.hpp"

#include "Core/FrameProfile.hpp"
#include "Core/Project.hpp"

#include <array>
#include <cerrno>
#include <cstdio>
#include <memory>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#else
#include <csignal>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <sys/uio.h>
#include <unistd.h>
#endif

namespace CNovels {

PreviewHost::PreviewHost(std::filesystem::path session):session_(std::move(session)) {
#ifdef _WIN32
    _setmode(_fileno(stdout),_O_BINARY);
#else
    stdoutFlags_=::fcntl(STDOUT_FILENO,F_GETFL);
    if (stdoutFlags_<0 || ::fcntl(STDOUT_FILENO,F_SETFL,stdoutFlags_|O_NONBLOCK)<0)
        throw std::system_error(errno,std::generic_category(),"Could not configure Studio Game viewport");
    try {
#ifdef __APPLE__
        // Darwin may signal the process for a broken pipe, even from a masked writer thread.
        stdoutNoSignal_=::fcntl(STDOUT_FILENO,F_GETNOSIGPIPE);
        if (stdoutNoSignal_<0 || ::fcntl(STDOUT_FILENO,F_SETNOSIGPIPE,1)<0)
            throw std::system_error(errno,std::generic_category(),"Could not configure Studio Game viewport");
#endif
        writer_=std::thread(&PreviewHost::sendFrames,this);
    } catch (...) {
#ifdef __APPLE__
        if (stdoutNoSignal_>=0) ::fcntl(STDOUT_FILENO,F_SETNOSIGPIPE,stdoutNoSignal_);
#endif
        ::fcntl(STDOUT_FILENO,F_SETFL,stdoutFlags_);
        throw;
    }
#endif
}

PreviewHost::~PreviewHost() {
#ifndef _WIN32
    {
        std::scoped_lock lock(outputMutex_);
        stopping_=true;
    }
    outputReady_.notify_one();
    writer_.join();
#ifdef __APPLE__
    ::fcntl(STDOUT_FILENO,F_SETNOSIGPIPE,stdoutNoSignal_);
#endif
    ::fcntl(STDOUT_FILENO,F_SETFL,stdoutFlags_);
#endif
}

void PreviewHost::draw(SDL_Renderer* renderer,Uint64 now,cn::FrameProfile* profile) {
    if (now<nextFrame_) return;
    nextFrame_=now+33;
    cn::ProfileTimer readback(profile?&profile->readbackMs:nullptr);
    const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> image(
        SDL_RenderReadPixels(renderer,nullptr),SDL_DestroySurface);
    readback.stop();
    if (!image) return;
#ifndef _WIN32
    // Replace any unsent frame. Once a packet has started, keep its remaining bytes intact.
    {
        std::scoped_lock lock(outputMutex_);
        latestFrame_.reset();
    }
#endif
    cn::ProfileTimer encode(profile?&profile->encodeMs:nullptr);
    std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> bytes(SDL_IOFromDynamicMem(),SDL_CloseIO);
    if (!bytes || !SDL_SaveBMP_IO(image.get(),bytes.get(),false)) return;
    const auto* data=static_cast<const char*>(SDL_GetPointerProperty(
        SDL_GetIOProperties(bytes.get()),SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER,nullptr));
    const auto size=SDL_TellIO(bytes.get());
    encode.stop();
    if (!data || size<=0 || size>64*1024*1024) return;
    const auto length=static_cast<uint32_t>(size);
    // CNF2 adds the big-endian Player frame number before the BMP payload.
    std::array<unsigned char,16> header{'C','N','F',static_cast<unsigned char>(profile?'2':'1'),
        static_cast<unsigned char>(length>>24),static_cast<unsigned char>(length>>16),
        static_cast<unsigned char>(length>>8),static_cast<unsigned char>(length)};
    if (profile) {
        for (int i=0;i<8;++i) header[8+i]=static_cast<unsigned char>(profile->frame>>(56-8*i));
        profile->previewBytes=length;
    }
    const std::size_t headerSize=profile?16:8;
#ifdef _WIN32
    cn::ProfileTimer write(profile?&profile->writeMs:nullptr);
    if (std::fwrite(header.data(),1,headerSize,stdout)!=headerSize ||
        std::fwrite(data,1,length,stdout)!=length || std::fflush(stdout)!=0)
        throw std::runtime_error("Studio disconnected its Game viewport");
#else
    const auto frame=profile?profile->frame:0;
    std::scoped_lock lock(outputMutex_);
    if (frame) writeTimes_.try_emplace(frame,0.);
    latestFrame_=FramePacket{std::move(bytes),header,data,length,headerSize,0,frame};
#endif
}

void PreviewHost::flushFrames() {
#ifndef _WIN32
    {
        std::scoped_lock lock(outputMutex_);
        if (writeFailed_) throw std::runtime_error("Studio disconnected its Game viewport");
    }
    outputReady_.notify_one();
#endif
}

#ifndef _WIN32
void PreviewHost::sendFrames() {
#ifndef __APPLE__
    // Keep a broken pipe local to this writer so the Player can report it on stderr.
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals,SIGPIPE);
    if (::pthread_sigmask(SIG_BLOCK,&signals,nullptr)!=0) {
        std::scoped_lock lock(outputMutex_);
        writeFailed_=true;
        return;
    }
#endif

    for (;;) {
        {
            std::unique_lock lock(outputMutex_);
            outputReady_.wait(lock,[this]{ return stopping_ || partialFrame_ || latestFrame_; });
            if (stopping_) return;
        }
        pollfd pipe{STDOUT_FILENO,POLLOUT,0};
        const auto ready=::poll(&pipe,1,25);
        if (!ready || (ready<0 && errno==EINTR)) continue;

        std::scoped_lock lock(outputMutex_);
        if (stopping_) return;
        if (ready<0) {
            writeFailed_=true;
            return;
        }
        auto& packet=partialFrame_?partialFrame_:latestFrame_;
        if (!packet) continue;
        auto& frame=*packet;
        std::array<iovec,2> buffers{};
        int count=0;
        if (frame.offset<frame.headerSize)
            buffers[count++]={frame.header.data()+frame.offset,frame.headerSize-frame.offset};
        const auto bodyOffset=frame.offset>frame.headerSize?frame.offset-frame.headerSize:0;
        buffers[count++]={const_cast<char*>(frame.data+bodyOffset),frame.length-bodyOffset};
        const auto measurement=writeTimes_.find(frame.profileFrame);
        cn::ProfileTimer write(measurement!=writeTimes_.end()?&measurement->second:nullptr);
        const auto written=::writev(STDOUT_FILENO,buffers.data(),count);
        const auto error=errno;
        write.stop();
        if (written<0) {
            if (error==EAGAIN || error==EWOULDBLOCK || error==EINTR) continue;
            writeFailed_=true;
            return;
        }
        if (!written) continue;
        frame.offset+=static_cast<std::size_t>(written);
        if (frame.offset==frame.headerSize+frame.length) packet.reset();
        else if (!partialFrame_) {
            partialFrame_=std::move(latestFrame_);
            latestFrame_.reset();
        }
    }
}
#endif

void PreviewHost::mergeFrameProfile(std::span<cn::FrameProfile> frames) {
#ifdef _WIN32
    (void)frames;
#else
    std::scoped_lock lock(outputMutex_);
    for (auto& sample:frames)
        if (const auto time=writeTimes_.find(sample.frame);time!=writeTimes_.end()) sample.writeMs=time->second;
    writeTimes_.clear();
#endif
}

void PreviewHost::read(bool paused,const std::function<void(const SDL_Event&)>& dispatch) {
    for (unsigned batch=0;batch<16;++batch) {
        const auto packet=session_/("input-"+std::to_string(nextPacket_)+".json");
        if (!std::filesystem::is_regular_file(packet)) return;
        const auto input=cn::readJson(packet);
        std::error_code error;
        std::filesystem::remove(packet,error);
        ++nextPacket_;
        for (const auto& item : input) {
            const auto kind=item.value("kind",std::string{});
            SDL_Event event{};
            if (kind=="reset") {
                clearKeys();
                SDL_SetModState(SDL_KMOD_NONE);
                event.type=SDL_EVENT_WINDOW_FOCUS_LOST;
                dispatch(event);
            } else if (paused) continue;
            else if (kind=="down" || kind=="up") {
                event.type=kind=="down"?SDL_EVENT_KEY_DOWN:SDL_EVENT_KEY_UP;
                const auto code=item.value("key",0);
                if (code<=SDL_SCANCODE_UNKNOWN || code>=SDL_SCANCODE_COUNT) continue;
                event.key.scancode=static_cast<SDL_Scancode>(code);
                event.key.mod=SDL_Keymod(item.value("mod",0u));
                event.key.repeat=item.value("repeat",false);
                SDL_SetModState(event.key.mod);
                if (kind=="down") keys_.insert(event.key.scancode);
                else keys_.erase(event.key.scancode);
                dispatch(event);
            } else if (kind=="text") {
                const auto& text=item.at("text").get_ref<const std::string&>();
                event.type=SDL_EVENT_TEXT_INPUT;
                event.text.text=text.c_str();
                dispatch(event);
            } else if (kind=="motion") {
                event.type=SDL_EVENT_MOUSE_MOTION;
                event.motion.x=item.at("x");
                event.motion.y=item.at("y");
                dispatch(event);
            } else if (kind=="wheel") {
                event.type=SDL_EVENT_MOUSE_WHEEL;
                event.wheel.x=item.at("dx");
                event.wheel.y=item.at("dy");
                event.wheel.mouse_x=item.at("x");
                event.wheel.mouse_y=item.at("y");
                dispatch(event);
            } else if (kind=="press" || kind=="release") {
                event.type=kind=="press"?SDL_EVENT_MOUSE_BUTTON_DOWN:SDL_EVENT_MOUSE_BUTTON_UP;
                event.button.button=item.at("button");
                event.button.x=item.at("x");
                event.button.y=item.at("y");
                dispatch(event);
            }
        }
    }
}

}
