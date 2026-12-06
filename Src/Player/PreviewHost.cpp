#include "Player/PreviewHost.hpp"

#include "Core/Project.hpp"

#include <array>
#include <cstdio>
#include <memory>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace CNovels {

PreviewHost::PreviewHost(std::filesystem::path session):session_(std::move(session)) {
#ifdef _WIN32
    _setmode(_fileno(stdout),_O_BINARY);
#endif
}

void PreviewHost::draw(SDL_Renderer* renderer,Uint64 now) {
    if (now<nextFrame_) return;
    nextFrame_=now+33;
    const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> image(
        SDL_RenderReadPixels(renderer,nullptr),SDL_DestroySurface);
    if (!image) return;
    const std::unique_ptr<SDL_IOStream,decltype(&SDL_CloseIO)> bytes(SDL_IOFromDynamicMem(),SDL_CloseIO);
    if (!bytes || !SDL_SaveBMP_IO(image.get(),bytes.get(),false)) return;
    const auto* data=static_cast<const char*>(SDL_GetPointerProperty(
        SDL_GetIOProperties(bytes.get()),SDL_PROP_IOSTREAM_DYNAMIC_MEMORY_POINTER,nullptr));
    const auto size=SDL_TellIO(bytes.get());
    if (!data || size<=0 || size>64*1024*1024) return;
    const auto length=static_cast<uint32_t>(size);
    const std::array<unsigned char,8> header{'C','N','F','1',
        static_cast<unsigned char>(length>>24),static_cast<unsigned char>(length>>16),
        static_cast<unsigned char>(length>>8),static_cast<unsigned char>(length)};
    if (std::fwrite(header.data(),1,header.size(),stdout)!=header.size() ||
        std::fwrite(data,1,length,stdout)!=length || std::fflush(stdout)!=0)
        throw std::runtime_error("Studio disconnected its Game viewport");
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
