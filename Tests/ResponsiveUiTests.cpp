#include "UI/ResponsiveUi.hpp"
#include "Core/Project.hpp"

#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
SDL_Color pixel(SDL_Surface* surface,int x,int y) {
    SDL_Color color{};
    require(SDL_ReadSurfacePixel(surface,x,y,&color.r,&color.g,&color.b,&color.a),SDL_GetError());
    return color;
}
}

int main(int argc,char** argv) {
    try {
        require(argc==3,"Expected starter and font paths");
        const cn::fs::path project=argv[1],font=argv[2];
        const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurface(1920,1080,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
        const std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer(
            SDL_CreateSoftwareRenderer(surface.get()),SDL_DestroyRenderer);
        require(renderer!=nullptr,SDL_GetError());
        cn::ResponsiveUi ui(renderer.get(),project,font);
        const auto hud=cn::uiDocument(project/"Assets/UI/hud.ui",cn::UiRole::Rpg);
        const auto dialog=cn::uiDocument(project/"Assets/UI/dialogue.ui",cn::UiRole::VisualNovel);
        const auto radio=cn::uiDocument(project/"Assets/UI/radio.ui",cn::UiRole::Radio);
        cn::UiState state;
        state.lives=3;
        state.orbs=12;
        state.hasLives=true;
        state.hasOrbs=true;
        ui.setState(state);
        ui.open("hud",hud);
        const auto frame=[&](int w,int h,float density=1.f) {
            SDL_SetRenderDrawColor(renderer.get(),0,0,0,255);
            SDL_RenderClear(renderer.get());
            ui.render(w,h,density);
            SDL_RenderPresent(renderer.get());
            const auto problems=ui.takeDiagnostics();
            if (!problems.empty()) throw std::runtime_error(problems.front());
        };
        frame(960,540);
        const auto wide=*ui.bounds("counters");
        require(wide.w>wide.h*3,"The wide HUD must stack its counters horizontally");
        require(ui.property("counters","flex-direction")->value=="row","The default flex direction must be a row");
        frame(640,480);
        require(ui.bounds("menu")->x>500,"Menu must follow the right edge at 4:3");
        frame(390,640);
        const auto narrow=*ui.bounds("counters");
        require(narrow.h>wide.h && narrow.w<wide.w,"The narrow HUD must switch to vertical counters");
        require(ui.property("counters","flex-direction")->value=="column","The breakpoint must alter computed layout");
        const auto orig=pixel(surface.get(),20,20);
        require(orig.r>0 && orig.g>0,"The software preview must render the styled background");
        frame(1920,1080,2.f);
        require(std::abs(ui.bounds("counters")->x-wide.x*2.f)<1.f,
                "Density-independent offsets must scale with Retina");
        require(ui.append("hud","hud-bar","button",{{"id","from-code"},{"data-action","load_scene mansion"}},"Run"),
                "C++ must append controls to the shared UI document");
        frame(960,540);
        require(ui.activate("from-code") && ui.takeActions()==std::vector<std::string>{"load_scene mansion"},
                "A code-created control must dispatch through document events");
        const auto color=ui.property("menu","background-color")->value;
        ui.setPreviewState("menu","hover");
        frame(960,540);
        require(ui.property("menu","background-color")->value!=color,"The preview must apply simulated hover styling");
        SDL_Event tab{}, enter{};
        tab.type=enter.type=SDL_EVENT_KEY_DOWN;
        tab.key.scancode=SDL_SCANCODE_TAB;
        enter.key.scancode=SDL_SCANCODE_RETURN;
        require(ui.key(tab) && ui.key(enter) &&
                ui.takeActions()==std::vector<std::string>{"load_scene start"},"Tab and Enter must operate a focused button");
        state.speaker="Narrator";
        state.text="A long sentence with many words wraps inside the panel when the viewport becomes narrow.";
        state.canContinue=true;
        ui.setState(state);
        ui.open("dialog",dialog);
        frame(390,640);
        require(ui.bounds("line")->w<390 && ui.bounds("dialogue-panel")->y>400,
                "Novel UI must wrap dialogue and remain anchored inside the viewport");
        const auto next=*ui.bounds("next");
        const SDL_FPoint point{next.x+next.w/2,next.y+next.h/2};
        SDL_Event down{},up{};
        down.type=SDL_EVENT_MOUSE_BUTTON_DOWN;
        up.type=SDL_EVENT_MOUSE_BUTTON_UP;
        down.button.button=up.button.button=SDL_BUTTON_LEFT;
        require(ui.pointer(down,point) && ui.pointer(up,point) &&
                ui.takeActions()==std::vector<std::string>{"ui.continue"},
                "Player pointer input must dispatch the modal document's action");
        ui.close("dialog");
        ui.open("radio",radio);
        frame(960,540);
        require(ui.bounds("counters").has_value() && ui.bounds("radio-panel").has_value(),
                "Radio UI must render alongside the RPG HUD");
        require(ui.activate("next") && ui.takeActions()==std::vector<std::string>{"ui.continue"},
                "The radio must use the same event contract");
        state.speaker.clear();
        state.text.clear();
        state.choices={{0,"First choice"},{1,"Second choice"}};
        state.canContinue=false;
        ui.setState(state);
        frame(960,540);
        require(!ui.bounds("next"),"Choices must replace Continue at the end of a block");
        ui.clear();
        const auto pack=cn::readJson(font/"fonts.json");
        require(pack.at("fallbacks").size()>=20,"The packaged typeface needs the multilingual fallbacks");
        for (const auto& entry : pack.at("sources"))
            require(cn::fs::is_regular_file(font/entry.at("file").get<std::string>()),"A font or its license was not copied");
        const auto multilingual=cn::uiDocument(project/"Assets/UI/font-check.ui",std::string(R"(
            <rml version="2" role="rpg"><body style="color: #ffffff; font-size: 24px;">
                <p style="display: block;">
                    <span id="small" style="display: inline-block; font-size: 15px;">MMMM</span>
                    <span id="large" style="display: inline-block; font-size: 30px;">MMMM</span>
                </p>
                <p id="alphabet" style="font-weight: 700;">English Русский Ελληνικά tiếng Việt</p>
                <p id="arabic" lang="ar" dir="rtl">العربية مرحباً</p>
                <p id="hebrew" lang="he" dir="rtl">שלום בעברית</p>
                <p id="indic" lang="hi">नमस्ते दुनिया</p>
                <p id="cjk" lang="ja">日本語 中文 한국어</p>
                <p id="symbols">☀ ★ ♫ ∑ ↔ 🙂</p>
                <p id="hidden" data-cn-enabled="false" data-if="has_lives">Hidden element</p>
                <div data-cn-enabled="false"><button id="hidden-child" data-action="quit">Disabled ancestor</button></div>
            </body></rml>)"));
        ui.setState(state);
        ui.open("font-check",multilingual);
        frame(960,540);
        for (const auto* id : {"alphabet","arabic","hebrew","indic","cjk","symbols"}) {
            const auto bounds=ui.bounds(id);
            require(bounds && bounds->h>12,"A multilingual sample failed to lay out with the built-in typeface");
            bool hasInk=false;
            for (int y=int(bounds->y);y<int(bounds->y+bounds->h) && !hasInk;++y)
                for (int x=0;x<900 && !hasInk;++x) hasInk=pixel(surface.get(),x,y).r>40;
            require(hasInk,"A multilingual sample failed to render");
        }
        const auto small=ui.bounds("small");
        const auto large=ui.bounds("large");
        require(small && large && small->w>45.f && large->w>100.f &&
                large->w>1.8f*small->w && large->w<2.2f*small->w,"Shaping at one size must not change another size's advances");
        require(!ui.bounds("hidden") && !ui.activate("hidden-child"),
                "Elements switched off in the document must disappear even when their data condition is true");
        ui.clear();
        const auto fontAsset=project/"Assets/project-face.ttf";
        ui.setSourceOverrides({{fontAsset,cn::readText(font/"NotoSans.ttf")}});
        const auto projectFont=cn::uiDocument(project/"Assets/UI/project-face.ui",std::string(R"(
            <rml version="2" role="rpg"><head><style>
                @font-face { font-family: project-face; src: "Assets/project-face.ttf"; }
                body { font-family: project-face; font-size: 24px; }
            </style></head>
            <body><button id="options" data-key="F10" data-action="load_scene start">Language</button></body></rml>)"));
        ui.open("project-font",projectFont);
        frame(960,540);
        require(ui.bounds("options")->h>12,"An RCSS font face must reach the shared shaper with its declared family name");
        SDL_Event shortcut{};
        shortcut.type=SDL_EVENT_KEY_DOWN;
        shortcut.key.scancode=SDL_SCANCODE_F10;
        require(ui.key(shortcut) && ui.takeActions()==std::vector<std::string>{"load_scene start"},
                "A visible input control must accept its declared keyboard shortcut");
        std::cout << "Responsive layout, density, C++ controls, modal input and overlay layering verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
