#pragma once

#include "Core/Interface.hpp"
#include "Core/GameScreen.hpp"
#include "Core/Novel.hpp"
#include "Core/NovelView.hpp"
#include "Core/Inventory.hpp"

#include <SDL3/SDL.h>

#include <functional>
#include <map>
#include <memory>

namespace cn {

struct FrameProfile;

struct UiChoice {
    int index;
    std::string text, rml;
    std::string id, reason;
    bool enabled=true;
    std::string image, alt;
    bool operator==(const UiChoice&) const = default;
};

struct UiProperty {
    std::string value, selector, file;
    int line=0;
    bool inlineStyle=false;
};

struct UiLayout {
    SDL_FRect bounds,content;
    SDL_FPoint overflow;
};

struct UiItemSlot {
    int index=0, count=0;
    std::string id, name, label, icon;
    bool focused=false, selected=false, destination=false;
    bool contextMenu=false;
    std::string container, dropKey, action, description, category;
    int quality=0;
    double weight=0.;
    bool operator==(const UiItemSlot&) const = default;
};

struct UiListRow {
    std::string id, title, text, image, action;
    bool selected=false, disabled=false;
    std::string deleteAction;
    bool operator==(const UiListRow&) const = default;
};

struct UiNovelHistoryEntry {
    std::string speaker, text;
    bool choice=false;
    std::string speakerId;
    std::string textKey;
    Json arguments=Json::object();
    std::string rml;
    bool operator==(const UiNovelHistoryEntry&) const = default;
};

struct UiNovelMessage {
    std::string speaker, text, avatar;
    bool choice=false, outgoing=false;
    std::string rml;
    bool operator==(const UiNovelMessage&) const = default;
};

struct UiNovelActor {
    std::string id, image;
    float x=50.f, y=100.f, opacity=1.f, lift=0.f;
    int layer=0;
    std::string portrait;
    bool operator==(const UiNovelActor&) const = default;
};

struct UiState {
    int lives=0, orbs=0, stars=0;
    std::vector<int> lifeSlots;
    std::string encounter;
    bool hasStars=false, inNovel=false;
    std::string title, speaker, text, portrait, novelTextRml;
    std::string novelBackground, novelLeft, novelCenter, novelRight;
    std::string novelPreviousBackground;
    float novelPreviousBackgroundOpacity=0.f, novelBackgroundShade=0.f;
    std::string novelChatTitle, novelLeftPortrait, novelCenterPortrait, novelRightPortrait;
    bool novelLeftSpeaking=false, novelCenterSpeaking=false, novelRightSpeaking=false;
    float novelLeftLift=0.f, novelCenterLift=0.f, novelRightLift=0.f;
    bool novelFullscreen=false, novelRadio=false;
    bool novelInput=false;
    bool novelTitleCard=false;
    int novelChoiceCountdown=0;
    std::string novelInputDraft;
    bool canContinue=false, canResume=false, hasLives=false, hasOrbs=false;
    std::vector<UiChoice> choices;
    std::vector<UiListRow> rows;
    std::vector<UiListRow> saveSlots;
    std::vector<UiNovelHistoryEntry> novelHistory;
    std::vector<UiNovelMessage> novelMessages;
    std::vector<UiNovelActor> novelActors;
    bool novelPlaybackAvailable=false, novelAuto=false, novelSkip=false, novelCanSkip=false, novelCanRollback=false;
    std::string menuNotice;
    bool savingSlots=false, canSaveNovel=false;
    bool hasSaveMenu=false, hasSettingsMenu=false, hasHistoryMenu=false;
    bool hasNovelEndings=false;
    bool hasNovelRoutes=false, novelRouteMap=false;
    bool novelInstantText=false;
    int novelEndingsSeen=0, novelEndingsTotal=0, novelCompletedRuns=0;
    int textSize=100, masterVolume=100;
    std::vector<UiItemSlot> carriedItems,equipment;
    std::vector<UiItemSlot> itemSlots;
    std::vector<UiListRow> itemContainers;
    std::vector<UiListRow> itemMenu;
    std::vector<UiListRow> recipes,craftQueue,questObjectives;
    bool inventoryAvailable=false,inventoryOpen=false,inventoryCanUse=false;
    std::string inventoryDescription,inventoryNotice;
    int gameDay=0;
    std::string dayPhase;
    double daySeconds=0.;
};

void applyRpgUiVariables(UiState& state,const Json& game,const Json& scene,const std::string& encounterName);
void applyNovelFrame(UiState& state,const Project& project,const NovelFrame& frame,NovelMode mode,
                     const std::function<std::string(const std::string&)>& translate,const NovelCast& cast={},
                     const std::function<NovelText(const std::string&,const std::string&)>& translateLine={});
UiNovelMessage novelMessage(const Project& project,const NovelCast& cast,const NovelProgram& program,
                            const UiNovelHistoryEntry& entry,const std::function<std::string(const std::string&)>& translate,
                            const std::function<NovelText(const UiNovelHistoryEntry&)>& translateLine={});
void applyInventoryUi(UiState& state,const ItemCatalog& catalog,const Inventory& inventory,int focus,int selected,
                      const std::function<std::string(const std::string&)>& translate);
Json uiTranslations(const std::filesystem::path& root,const std::string& language,const std::string& fallback={});
std::filesystem::path bundledUiFonts();
std::string novelImage(const Project& project,const std::string& path);
UiNovelActor novelActor(const Project& project,const NovelPlacedActor& actor,const NovelCast& cast);

using UiSources=std::map<std::filesystem::path,std::string>;

class ResponsiveUi {
public:
    ResponsiveUi(SDL_Renderer* renderer,const std::filesystem::path& root,const std::filesystem::path& fonts={});
    ~ResponsiveUi();

    void open(std::string id,const UiDocument& document,bool takeFocus=false);
    void setViewport(const std::string& id,ScreenViewport viewport);
    void setCameraLayer(const std::string& id,int order,ScreenViewport viewport,SDL_Texture* texture);
    void setModal(const std::string& id,bool modal);
    void focusHighestModal();
    void focusNovelInput();
    void close(const std::string& id);
    void clear();
    bool empty() const;
    void setSourceOverrides(UiSources sources);
    std::vector<std::string> reloadStyleOverrides(UiSources sources);
    void setState(const UiState& state);
    void setVariables(const Json& game,const Json& scene);
    void setLanguage(std::string language);
    void setTranslations(std::function<std::string(const std::string&)> translate);
    std::vector<std::size_t> novelPageBoundaries(const NovelText& text,int width,int height,float density);
    void render(int width,int height,float density,FrameProfile* profile=nullptr);
    bool pointer(const SDL_Event& event,SDL_FPoint position,SDL_Keymod modifiers=SDL_KMOD_NONE);
    bool key(const SDL_Event& event);
    std::vector<std::string> takeActions();
    bool activate(const std::string& elementId,const std::string& documentId={});
    bool append(const std::string& documentId,const std::string& parentId,const std::string& tag,
                const std::map<std::string,std::string>& attributes,const std::string& text={});
    std::vector<std::string> takeDiagnostics();
    void setPreviewState(const std::string& elementId,const std::string& state,bool instant=false);
    std::optional<SDL_FRect> bounds(const std::string& elementId,const std::string& documentId={}) const;
    std::optional<UiLayout> layout(const std::string& elementId) const;
    std::optional<std::string> hitId(SDL_FPoint position,bool layoutSelection=false) const;
    std::optional<UiProperty> property(const std::string& elementId,const std::string& name) const;
    Json inspect(std::optional<SDL_FPoint> point={}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}
