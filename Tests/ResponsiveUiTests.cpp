#include "UI/ResponsiveUi.hpp"
#include "UI/NovelTextLayout.hpp"
#include "Core/Project.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition,const char* message) {
    if (!condition) throw std::runtime_error(message);
}
void novelMarkupWorkflow() {
    const cn::Json manifest={{"novelTextStyles",{{"wine","#F2A4C5"}}}};
    const auto styles=cn::novelTextStyles(manifest);
    const cn::Json arguments={{"scene.name","[b]{{ speaker }} <img/>"}};
    const auto markup=cn::formatNovelMarkup("[style=wine][b]Hello[/b][/style], {scene.name}! [[i]",arguments,styles);
    require(markup.plain=="Hello, [b]{{ speaker }} <img/>! [i]",
            "Novel markup must keep inserted values and escaped brackets literal");
    require(markup.rml=="<span style=\"color:#F2A4C5\"><b>Hello</b></span>, [b]&#x7b;&#x7b; speaker &#x7d;&#x7d; &lt;img/&gt;! [i]",
            "Only recognized novel tags may generate RmlUi elements");
    const auto source="label start:\n    \"[b][i]Bad markup[/b][/i]\"\n";
    bool diagnosed=false;
    try { cn::compileProjectNovel(source,"example.novel",manifest); }
    catch (const cn::NovelSourceError& error) { diagnosed=error.line==2; }
    require(diagnosed,"Invalid markup must be reported on the source line");
    const std::string fourClusters="е\u0301👨‍👩‍👧‍👦🇷🇺क्ष";
    require(cn::novelGraphemeBoundaries(fourClusters).size()==5,
            "Combining characters, emoji families, flags and Indic conjuncts must remain intact");
    const auto ruby=cn::formatNovelMarkup("a[ruby=とうきょう]東京[/ruby]z",{},styles);
    require(cn::novelTextBoundaries(ruby,0,ruby.plain.size())==std::vector<std::size_t>{0,1,7,8} &&
            cn::novelTextBoundaries(ruby,1,8)==std::vector<std::size_t>{0,6,7},
            "The ruby base and annotation must share a page and reveal boundary");
}
void novelCastWorkflow(const cn::Project& project) {
    const auto program=cn::compileNovel(R"(character local "Alex"
character guest "Alex"
image neutral "Assets/Art/Medical/alpina.png"
image startled "Assets/Art/Medical/alpina-relieved.png"
label start:
    show guest neutral at left
    show local neutral at right
    pose guest startled
    guest "Incoming."
    local "Outgoing."
    return
)",project.asset("Assets/Novels/cast-test.novel"));
    cn::Json settings={
        {"schema",1},
        {"chatTitle","Namesakes"},
        {"characters",{
            {"local",{{"outgoing",true},{"avatar","Assets/Art/Medical/alpina.png"}}},
            {"guest",{{"avatar","Assets/Art/Medical/hoshi.png"},
                      {"portrait","Assets/Art/Medical/alpina.png"},
                      {"poses",{{"Assets/Art/Medical/alpina-relieved.png","Assets/Art/Medical/hoshi.png"}}}}}
        }}
    };
    const auto cast=cn::readNovelCast(project.root(),settings);
    auto game=cn::Json::object(),scene=cn::Json::object();
    cn::NovelSession session(program,"start");
    session.advance(program,game,scene);
    cn::UiState state;
    const auto translate=[](const std::string& value){ return value=="Alex"?std::string{"Алекс"}:value; };
    cn::applyNovelFrame(state,project,session.frame(),cn::NovelMode::Fullscreen,translate,cast);
    require(state.novelLeftPortrait=="/Assets/Art/Medical/hoshi.png" && state.novelLeftSpeaking &&
            !state.novelRightSpeaking && state.speaker=="Алекс" && state.novelChatTitle=="Namesakes",
            "The stage must resolve portraits and speaker highlight by actor and pose");
    const auto message=[&](const cn::NovelFrame& frame){
        return cn::novelMessage(project,cast,program,{frame.speaker,frame.text,false,frame.speakerId},translate);
    };
    const auto restored=cn::NovelSession::restore(program,session.snapshot(program));
    const auto incoming=message(restored.frame());
    session.advance(program,game,scene);
    const auto outgoing=message(session.frame());
    require(restored.frame().speakerId=="guest" && !incoming.outgoing && outgoing.outgoing &&
            incoming.speaker==outgoing.speaker && incoming.avatar!=outgoing.avatar,
            "A translated namesake and a restored line must keep their own avatar and message side");
    const auto oldHistory=cn::novelMessage(project,cast,program,{"Alex","Old caption."},translate);
    require(oldHistory.avatar.empty() && !oldHistory.outgoing,"Ambiguous legacy history must remain readable without assigning the wrong actor");
}
SDL_Color pixel(SDL_Surface* surface,int x,int y) {
    SDL_Color color{};
    require(SDL_ReadSurfacePixel(surface,x,y,&color.r,&color.g,&color.b,&color.a),SDL_GetError());
    return color;
}
}

int main(int argc,char** argv) {
    try {
        require(argc==4,"Expected starter, font and inventory template paths");
        const cn::fs::path project=argv[1],font=argv[2];
        novelCastWorkflow(cn::Project::open(project));
        novelMarkupWorkflow();
        const std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface(
            SDL_CreateSurface(1920,1080,SDL_PIXELFORMAT_RGBA32),SDL_DestroySurface);
        const std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer(
            SDL_CreateSoftwareRenderer(surface.get()),SDL_DestroyRenderer);
        require(renderer!=nullptr,SDL_GetError());
        cn::ResponsiveUi ui(renderer.get(),project,font);
        const auto hud=cn::uiDocument(project/"Assets/UI/hud.ui",cn::UiRole::Rpg);
        auto modal=hud;
        modal.modal=true;
        modal.order=30;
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
        const auto localization=cn::uiDocument(project/"localization.ui",R"(<rml version="2" role="rpg">
            <head><title>Localization</title></head><body data-model="ui">
            <p id="localized-static" data-loc="Static label">Static label</p>
            <p id="localized-condition" data-if="(scene_vars.caption | loc) == 'Translated caption'">Result</p>
            </body></rml>)");
        bool translatedStatic=false;
        ui.setTranslations([&](const std::string& key) {
            if (key=="Static label") {
                translatedStatic=true;
                return std::string{"Translated label"};
            }
            return key=="Source caption"?std::string{"Translated caption"}:key;
        });
        ui.setVariables(cn::Json::object(),{{"caption","Other caption"}});
        ui.open("localization",localization);
        frame(960,540);
        require(translatedStatic && !ui.bounds("localized-condition","localization"),"The Canvas must translate static labels");
        ui.setVariables(cn::Json::object(),{{"caption","Source caption"}});
        frame(960,540);
        require(ui.bounds("localized-condition","localization").has_value(),"The locale transform must translate reactive Canvas bindings");
        ui.close("localization");
        frame(960,540);
        ui.setTranslations({});
        ui.setVariables(cn::Json::object(),cn::Json::object());
        auto dock=cn::uiDocument(project/"dock.ui",R"(<rml version="2" role="rpg"><head><style>
            #dock-button { position: absolute; right: 0px; bottom: 0px; width: 40px; height: 24px; }
            </style></head><body><button id="dock-button" data-action="dock">Dock</button></body></rml>)");
        cn::applyCanvasSettings(dock,{{"safeArea",{10,15,20,25}},{"size",{120,80}},
                                      {"anchor","bottom-right"},{"priority",5}});
        require(dock.hasPriority && dock.order==5,"Canvas priority flows into document ordering");
        ui.open("dock",dock);
        frame(960,540);
        auto dockBounds=ui.bounds("dock-button","dock");
        require(dockBounds && dockBounds->x==900 && dockBounds->y==491,
                "The bottom-right Canvas follows the safe area");
        frame(640,480);
        dockBounds=ui.bounds("dock-button","dock");
        require(dockBounds && dockBounds->x==580 && dockBounds->y==431,
                "Anchored Canvas reflows on a viewport resize");
        ui.close("dock");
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
                ui.takeActions()==std::vector<std::string>{"main_menu"},"Tab and Enter must operate a focused button");
        ui.open("modal",modal);
        require(ui.append("modal","hud-bar","button",{{"id","from-code"},{"data-action","main_menu"}},"Return"),
                "Two Canvas instances may each use the same local ID");
        frame(960,540);
        require(ui.bounds("from-code","hud") && ui.bounds("from-code","modal") &&
                !ui.activate("from-code","hud") && ui.activate("from-code","modal") &&
                ui.takeActions()==std::vector<std::string>{"main_menu"},
                "A modal Canvas must own activation without changing local IDs");
        ui.close("modal");
        require(ui.activate("from-code","hud") && ui.takeActions()==std::vector<std::string>{"load_scene mansion"},
                "Closing a modal must restore activation on the Canvas below it");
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
        require(ui.append("hud","hud-bar","button",{{"id","slot-context"},{"data-inventory-slot","bag 2"}},"Slot"),
                "Inventory slots expose a context target");
        frame(960,540);
        const auto slot=*ui.bounds("slot-context");
        down.button.button=SDL_BUTTON_RIGHT;
        require(ui.pointer(down,{slot.x+slot.w/2,slot.y+slot.h/2}) &&
                ui.takeActions()==std::vector<std::string>{"items.context bag 2"},
                "Right click opens the context menu on the hit inventory slot");
        SDL_Event menu{};
        menu.type=SDL_EVENT_KEY_DOWN;
        menu.key.scancode=SDL_SCANCODE_F10;
        menu.key.mod=SDL_KMOD_SHIFT;
        require(ui.key(menu) && ui.takeActions()==std::vector<std::string>{"items.context bag 2"},
                "Shift+F10 opens the focused slot's context menu");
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
        state.novelFullscreen=true;
        state.novelBackground="/Assets/Art/Medical/room.png";
        state.novelLeft="/Assets/Art/Medical/alpina.png";
        ui.setState(state);
        ui.open("medical",cn::textNovelView(project/"Assets/UI/medical-view.ui"));
        frame(960,540);
        const auto sprite=ui.bounds("sprite-left","medical"), background=ui.bounds("background","medical");
        require(sprite && sprite->h>200 && background && background->w==960,"The Canvas must place the active staging images");
        const auto room=pixel(surface.get(),30,100);
        require(room.r<245 || room.g<245 || room.b<245,"The Canvas must draw the project image instead of a missing texture");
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
        const auto englishLabel=cn::uiDocument(project/"fallback-label.ui",R"(
            <rml version="2" role="rpg"><body style="color: #ffffff; font-size: 24px;">
                <p>Continue</p>
            </body></rml>)");
        const auto labelColumns=[&](const char* locale) {
            ui.setLanguage(locale);
            ui.open("fallback-label",englishLabel);
            frame(960,540);
            std::array<int,160> ink{};
            for (int y=0;y<40;++y)
                for (int x=0;x<int(ink.size());++x) ink[x]+=pixel(surface.get(),x,y).r>40;
            ui.clear();
            return ink;
        };
        const auto englishInk=labelColumns("en");
        require(std::ranges::any_of(englishInk,[](int value) { return value>0; }),
                "English fallback sample must render ink");
        require(englishInk==labelColumns("ar"),"Untranslated English labels must keep their reading order in an RTL locale");
        ui.setLanguage("en");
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
        ui.clear();
        const auto asset=project/"Assets/UI/component-sample.png";
        constexpr char picture[]=
            "\x89\x50\x4e\x47\x0d\x0a\x1a\x0a\x00\x00\x00\x0d\x49\x48\x44\x52"
            "\x00\x00\x00\x06\x00\x00\x00\x04\x08\x02\x00\x00\x00\x22\x66\xd9"
            "\x14\x00\x00\x00\x12\x49\x44\x41\x54\x78\x9c\x63\xf8\xcf\xc0\x00"
            "\x44\x0c\xc8\x14\xb9\x42\x00\x8c\xe9\x17\xe9\x98\xe0\x96\x91\x00"
            "\x00\x00\x00\x49\x45\x4e\x44\xae\x42\x60\x82";
        ui.setSourceOverrides({{asset,std::string(picture,sizeof(picture)-1)}});
        const auto components=cn::uiDocument(project/"Assets/UI/component-test.ui",std::string(R"(
            <rml version="2" role="rpg"><body style="width: 100%; height: 100%; margin: 0;">
                <div data-cn-image="Assets/UI/component-sample.png" data-cn-image-mode="fit"
                     data-cn-sampling="nearest" data-cn-tint="#8000FFFF"
                     style="width: 60px; height: 60px;" />
                <div data-cn-image="Assets/UI/component-sample.png" data-cn-image-mode="fill"
                     data-cn-region="2 0 2 4" style="width: 60px; height: 20px;" />
                <div data-cn-image="Assets/UI/component-sample.png" data-cn-image-mode="tile"
                     data-cn-sampling="nearest" style="width: 14px; height: 8px;" />
                <div data-cn-image="Assets/UI/component-sample.png" data-cn-slices="1 2 1 2"
                     data-cn-sampling="nearest" style="width: 60px; height: 20px;" />
                <div data-cn-image="Assets/UI/component-sample.png" data-cn-slices="100 100 100 100"
                     style="width: 2px; height: 2px;" />
                <p id="styled-text" data-cn-text-vertical="end" data-cn-text-overflow="ellipsis"
                   style="width: 60px; height: 60px; text-align: right; font-size: 15px;">This label is long</p>
            </body></rml>)"));
        ui.open("components",components);
        frame(480,270);
        require(pixel(surface.get(),6,4).r==0 && std::abs(int(pixel(surface.get(),6,15).r)-128)<=1,
                "Fit must keep letterboxing, and the tint must multiply source color");
        require(pixel(surface.get(),45,70).g==255,"Fill must sample only the chosen atlas region");
        require(pixel(surface.get(),1,82).r==255 && pixel(surface.get(),7,82).r==255 &&
                pixel(surface.get(),5,82).b==255,"Tile must repeat without sampling across the texture");
        require(pixel(surface.get(),1,95).r==255 && pixel(surface.get(),3,95).g==255 &&
                pixel(surface.get(),59,95).b==255,"Nine-slice corners must retain the source widths");
        const auto label=*ui.bounds("styled-text");
        bool ink=false;
        for (int y=int(label.y);y<int(label.y+label.h);++y)
            for (int x=0;x<int(label.w);++x)
                if (pixel(surface.get(),x,y).r>40) {
                    require(y>=label.y+label.h/2,"Bottom text alignment failed");
                    ink=true;
                }
        require(ink,"Text must remain rendered inside a vertically aligned label");
        ui.clear();
        const auto collections=cn::uiDocument(project/"Assets/UI/collection-test.ui",std::string(R"(
            <rml version="2" role="rpg"><body data-model="ui" style="width: 100%; height: 100%; margin: 0;">
                <div id="grid" data-cn-columns="3" style="width: 50%; column-gap: 6px; row-gap: 4px;">
                    <p id="row-template" data-for="row : rows" data-attr-id="row.id" style="height: 20px;">{{row.title}}</p>
                </div>
                <div id="anchor" style="position: absolute; bottom: 4px; right: 12px; left: 20px; height: 12px;" />
                <div id="scroll" data-cn-scroll="true" style="display: block; width: 75px; height: 45px; overflow-y: auto;">
                    <div id="scroll-content" style="display: block; height: 150px; background-color: #FF0000;" />
                </div>
            </body></rml>)"));
        state.rows={{"row-a","Alpha"},{"row-b","Beta"},{"row-c","Gamma"},{"row-d","Delta"}};
        ui.setState(state);
        ui.open("collections",collections);
        frame(480,270);
        const auto alpha=*ui.bounds("row-a");
        const auto beta=*ui.bounds("row-b");
        const auto gamma=*ui.bounds("row-c");
        const auto delta=*ui.bounds("row-d");
        require(alpha.w==76.f && beta.x-alpha.x==82.f && gamma.y==alpha.y &&
                delta.x==alpha.x && delta.y-alpha.y==24.f,
                "Repeated rows must wrap after the chosen number of equal-width columns, including gaps");
        const auto templateBounds=ui.bounds("row-template");
        require(templateBounds && templateBounds->x==alpha.x &&
                ui.hitId({delta.x+3,delta.y+3},true)==std::optional<std::string>{"row-template"},
                "A repeated item must select its shared template in the editor even with a dynamic ID");
        const auto anchor=*ui.bounds("anchor");
        require(anchor.x==20.f && anchor.w==448.f && anchor.y==254.f,
                "Opposing anchors must stretch an automatically sized element");
        const auto scroll=*ui.bounds("scroll");
        require(pixel(surface.get(),int(scroll.x+5),int(scroll.y+10)).r==255 &&
                pixel(surface.get(),int(scroll.x+5),int(scroll.y+47)).r==0,
                "Scroll content must be clipped to the panel");
        SDL_Event wheel{};
        wheel.type=SDL_EVENT_MOUSE_WHEEL;
        wheel.wheel.y=-5;
        require(ui.pointer(wheel,{scroll.x+5,scroll.y+10}),"A scroll panel must capture the wheel");
        SDL_Delay(100);
        frame(480,270);
        require(ui.bounds("scroll-content")->y<scroll.y,"Wheel input must move the scroll content");
        state.rows.pop_back();
        ui.setState(state);
        frame(360,270);
        require(ui.bounds("row-a")->w==56.f && !ui.bounds("row-d") && ui.bounds("anchor")->w==328.f,
                "Resize and list updates must reflow columns, anchors and repeated rows");
        ui.clear();
        const auto templatePath=project/"Assets/UI/action-box.rml";
        const auto stylePath=project/"Assets/UI/test-components.rcss";
        ui.setSourceOverrides({
            {templatePath,R"(<template name="action-box" content="slot"><head></head>
                <body><div class="shared"><p id="template-text" data-cn-text-vertical="center">Template</p><div id="slot" /></div></body></template>)"},
            {stylePath,".shared { display: block; padding: 6px; background-color: #111111; }"}
        });
        const auto states=cn::uiDocument(project/"Assets/UI/state-test.ui",std::string(R"(
            <rml version="2" role="rpg"><head>
                <link type="text/rcss" href="test-components.rcss" />
                <link type="text/template" href="action-box.rml" />
            </head><body style="width: 100%; height: 100%; margin: 0;">
                <template src="action-box">
                    <button id="action" data-action="quit"
                            data-cn-state-hover="background-color: #00FF00;"
                            data-cn-state-focus="background-color: #111199;"
                            data-cn-state-active="background-color: #AAAA00;"
                            data-cn-state-selected="background-color: #AAAAAA;"
                            data-cn-state-disabled="background-color: #0000FF;"
                            data-cn-transition-ms="40"
                            style="display: block; background-color: #FF0000; width: 40px; height: 24px;">Play</button>
                </template>
                <button id="fading" data-cn-visible-if="can_resume" data-cn-transition-ms="40"
                        data-action="quit" style="display: block; opacity: .8; width: 40px; height: 20px; background-color: #FFFFFF;">Fade</button>
                <button id="archived" disabled="disabled" data-action="quit"
                        data-cn-state-disabled="background-color: #0000FF;"
                        style="display: block; width: 40px; height: 20px; background-color: #FF0000;">Disabled</button>
            </body></rml>)"));
        ui.open("states",states);
        frame(480,270);
        require(ui.bounds("slot").has_value() && ui.bounds("template-text").has_value() && ui.bounds("action")->x==6.f &&
                ui.property("action","transition")->value!="none",
                "A shared template must inject its editable children and receive shared class styles");
        require(!ui.activate("archived") && !ui.activate("fading"),
                "Disabled and fade-hidden controls must both block activation");
        state.canResume=true;
        ui.setState(state);
        ui.setPreviewState("action","hover");
        frame(480,270);
        SDL_Delay(55);
        frame(480,270);
        const auto action=*ui.bounds("action");
        const auto colorAtAction=[&]{ return pixel(surface.get(),int(action.x+2),int(action.y+2)); };
        require(colorAtAction().g==255 && colorAtAction().r==0,
                "Hover and transitions must override the authored base color");
        require(ui.activate("fading") && ui.takeActions()==std::vector<std::string>{"quit"} &&
                std::abs(std::stof(ui.property("fading","opacity")->value)-.8f)<.01f,
                "A reveal transition must restore authored opacity and input");
        ui.setPreviewState("action","selected",true);
        frame(480,270);
        require(colorAtAction().r==170 && colorAtAction().g==170,"Selected state must be previewable");
        ui.setPreviewState("action","disabled",true);
        frame(480,270);
        require(colorAtAction().b==255 && colorAtAction().g==0,"Disabled state must be previewable");

        ui.clear();
        const auto effects=cn::uiDocument(project/"Assets/UI/effect-test.ui",std::string(R"(
            <rml version="2" role="rpg"><body style="width: 100%; height: 100%; margin: 0;">
                <div data-cn-blur-radius="4" data-cn-blur-mode="backdrop"
                     style="position: absolute; left: 30px; top: 20px; width: 40px; height: 40px; border-radius: 10px;">
                    <div style="position: absolute; left: 14px; top: 10px; height: 4px; width: 12px; background-color: #00FF00;" />
                </div>
                <div data-cn-blur-radius="4" data-cn-blur-mode="content"
                     style="position: absolute; left: 85px; top: 30px; width: 15px; height: 15px; background-color: #00FF00;" />
            </body></rml>)"));
        ui.open("effects",effects);
        SDL_SetRenderDrawColor(renderer.get(),255,0,0,255);
        SDL_RenderClear(renderer.get());
        SDL_SetRenderDrawColor(renderer.get(),0,0,255,255);
        const SDL_FRect half{50,0,100,100};
        SDL_RenderFillRect(renderer.get(),&half);
        ui.render(150,100,1.f);
        SDL_RenderPresent(renderer.get());
        const auto backdrop=pixel(surface.get(),49,42);
        require(backdrop.r>40 && backdrop.r<225 && backdrop.b>40 && backdrop.b<225,
                "Backdrop blur must sample the world on both sides of an edge");
        const auto sharp=pixel(surface.get(),49,31);
        require(sharp.g==255 && sharp.r==0 && sharp.b==0,"Backdrop blur must preserve foreground drawing");
        require(pixel(surface.get(),49,19).r>=250 && pixel(surface.get(),50,19).b>=250,
                "Backdrop blur must be confined to the panel");
        require(pixel(surface.get(),30,20).r>=250,"The backdrop clip must respect rounded corners");
        const auto content=pixel(surface.get(),85,35);
        require(content.g>30 && content.g<230 && content.b>20,"Content blur must soften and blend its edges");
        require(ui.takeDiagnostics().empty(),"Blur and its composition must produce no render warnings");
        ui.clear();
        const auto inventory=cn::uiDocument(project/"Assets/UI/inventory-grid.ui",cn::readText(argv[3]),cn::UiRole::Rpg);
        state.itemContainers={{"bag","Bag",{},{},{}}};
        cn::UiItemSlot first,second;
        first.index=1;
        first.count=4;
        first.quality=2;
        first.name="Wood";
        first.description="A stack of wood";
        first.container=second.container="bag";
        first.dropKey="bag 1";
        second.index=2;
        second.dropKey="bag 2";
        state.itemSlots={first,second};
        ui.setState(state);
        ui.open("hud:custom-inventory",inventory);
        frame(480,270);
        const auto slotOne=ui.bounds("item-slot-bag-1"),slotTwo=ui.bounds("item-slot-bag-2");
        require(slotOne && slotTwo && slotTwo->x>slotOne->x,"The inventory template places slots in a grid");
        const SDL_FPoint from{slotOne->x+slotOne->w/2,slotOne->y+slotOne->h/2};
        const SDL_FPoint to{slotTwo->x+slotTwo->w/2,slotTwo->y+slotTwo->h/2};
        SDL_Event mouseDown{},mouseUp{},mouseMove{};
        mouseDown.type=SDL_EVENT_MOUSE_BUTTON_DOWN;
        mouseUp.type=SDL_EVENT_MOUSE_BUTTON_UP;
        mouseMove.type=SDL_EVENT_MOUSE_MOTION;
        mouseDown.button.button=SDL_BUTTON_RIGHT;
        require(ui.pointer(mouseDown,from) && ui.takeActions()==std::vector<std::string>{"items.context bag 1"},
                "The inventory template wires slots to the container context menu");
        mouseDown.button.button=mouseUp.button.button=SDL_BUTTON_LEFT;
        ui.pointer(mouseDown,from);
        ui.pointer(mouseMove,{from.x+8,from.y});
        ui.pointer(mouseMove,to);
        ui.pointer(mouseUp,to);
        require(ui.takeActions()==std::vector<std::string>{"items.move bag 1 bag 2"},
                "Dragging between rendered slots dispatches an inventory transfer");
        state.itemSlots.front().contextMenu=true;
        state.itemMenu={{"split-stack","Split",{},{}, "items.half bag 1"},
                        {"merge-stack","Merge",{},{}, "items.collect bag 1"}};
        ui.setState(state);
        frame(480,270);
        require(ui.activate("split-stack") && ui.activate("merge-stack") &&
                ui.takeActions()==std::vector<std::string>{"items.half bag 1","items.collect bag 1"},
                "The grid context menu dispatches split and merge actions");
        std::cout << "Responsive layout, density, C++ controls, modal input and overlay layering verified\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
