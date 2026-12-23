// Copyright (c) 2026, WH, All rights reserved.
#include "BaseEnvironment.h"
#include "MainMenuTips.h"
#include "AnimationHandler.h"
#include "CBaseUILabel.h"
#include "Color.h"
#include "ConVar.h"
#include "Environment.h"
#include "Font.h"
#include "Graphics.h"
#include "i18n.h"

#include "OsuKeyBinds.h"
#include "Bancho.h"

#include "fmt/format.h"
#include "Algorithms.h"
#include "UniquePtr.h"
#include "Span.h"

#include <array>
#include <cmath>

namespace cv {
extern ConVar main_menu_last_tip_index;
}

namespace neomod::mainmenu {
namespace {
// allow dynamic and static tips
using DynamicTipFunc = std::function<std::string()>;
struct Tip {
    Tip(std::string_view str) : staticString(str) {}
    Tip(DynamicTipFunc tipReturningFunc) : dynamicTipFunc(new DynamicTipFunc{std::move(tipReturningFunc)}) {}

    [[nodiscard]] std::string get() const { return dynamicTipFunc ? (*dynamicTipFunc)() : std::string{staticString}; }

   private:
    std::string_view staticString;
    Mc::unique_ptr<DynamicTipFunc> dynamicTipFunc{nullptr};
};

std::string keyName(const OsuKeyBinds::Bind &bind) { return env->scanCodeToString(bind.get()); }

template <typename... Binds>
bool areBound(const Binds &...binds) {
    return ((binds.get() != 0) && ...);
}

// an empty tip is skipped
Mc::span<const Tip> getAllTips() {
    // clang-format off
// NOTE: must have at least 1 non-empty tip in here
static std::array s_tips{
    Tip{_(R"(Press Alt + Enter to toggle Fullscreen.)")},
    Tip{_(R"(Press Ctrl + O to open the options menu from anywhere.)")},
    Tip{_(R"(Press Shift + F1 to open the in-game console.)")},
    Tip{_(R"(Type "find" and a word in the console to search all settings.)")},
#if !defined(MCENGINE_PLATFORM_WASM) // irrelevant for web
#if defined(MCENGINE_FEATURE_BASS) && defined(MCENGINE_FEATURE_SOLOUD)
#if defined(MCENGINE_PLATFORM_WINDOWS)
    Tip{_(R"(BASS (ASIO/Exclusive mode) can be picked as the audio engine in the options.)")},
#else
    Tip{_(R"(BASS can be picked as the audio engine in the options.)")},
#endif // defined(MCENGINE_PLATFORM_WINDOWS)
#endif // defined(MCENGINE_FEATURE_BASS) && defined(MCENGINE_FEATURE_SOLOUD)
#if (defined(MCENGINE_FEATURE_SDLGPU) + defined(MCENGINE_FEATURE_DIRECTX11) + \
     (defined(MCENGINE_FEATURE_OPENGL) || defined(MCENGINE_FEATURE_GLES32))) > 1
    Tip{_(R"(The renderer can be changed in the options, under Graphics.)")},
#endif
#endif // !defined(MCENGINE_PLATFORM_WASM)

    // gameplay
    Tip{
        []() -> std::string {
            if(!areBound(binds::TOGGLE_MODSELECT)) return "";
            return tformat(R"(Press {:s} during gameplay to change mods in realtime.)", keyName(binds::TOGGLE_MODSELECT));
        }
    },
    Tip{
        []() -> std::string {
            if(!areBound(binds::SEEK_TIME)) return "";
            return tformat(R"(Hold {:s} and scroll to change the speed while playing or watching a replay.)", keyName(binds::SEEK_TIME));
        }
    },
    Tip{
        []() -> std::string {
            if(!areBound(binds::SEEK_TIME)) return "";
            return tformat(R"(Hold {:s} and drag across the screen to seek through the map.)", keyName(binds::SEEK_TIME));
        }
    },
    Tip{
        []() -> std::string {
            if(!areBound(binds::QUICK_SAVE, binds::QUICK_LOAD)) return "";
            return tformat(R"(Press {:s} to save your position in a map and {:s} to jump back to it.)",
                keyName(binds::QUICK_SAVE), keyName(binds::QUICK_LOAD));
        }
    },
    Tip{
        []() -> std::string {
            if(!areBound(binds::TOGGLE_SCOREBOARD)) return "";
            return tformat(R"(Press {:s} to toggle the scoreboard, or Shift + {:s} to toggle the whole HUD.)",
                keyName(binds::TOGGLE_SCOREBOARD), keyName(binds::TOGGLE_SCOREBOARD));
        }
    },
    Tip{
        []() -> std::string {
            if(!areBound(binds::DECREASE_LOCAL_OFFSET, binds::INCREASE_LOCAL_OFFSET)) return "";
            return tformat(R"(Press {:s} or {:s} while playing to adjust the offset of the current map. Hold Alt for 1 ms steps.)",
                keyName(binds::DECREASE_LOCAL_OFFSET), keyName(binds::INCREASE_LOCAL_OFFSET));
        }
    },
    Tip{_(R"(Hover over the bottom of the screen while paused to change the dim, offset and skin settings of a single map.)")},
    Tip{_(R"(Hold Alt and scroll to change the volume, even while playing.)")},
    Tip{
        []() -> std::string {
            if(areBound(binds::SMOKE)) return "";
            return std::string{_(R"(You can bind a key for cursor smoke in the options.)")};
        }
    },

    // song browser
    Tip{_(R"(Search for maps by their stats, e.g. stars>6, bpm>=180, length<120 (in seconds) or sliders>50%.)")},
    Tip{_(R"(Press Shift + F2 to go back to the previous random map.)")},
    Tip{_(R"(Hold Ctrl while starting a map to watch Auto play it.)")},
    Tip{_(R"(Right-click a map to edit, export or delete it.)")},
    Tip{_(R"(Move the cursor to the left edge of the mod selection screen for experimental mods.)")},

    // skins and files
    Tip{_(R"(Shift + Click on a skin in the dropdown list to change the source for base skin elements.)")},
    Tip{_(R"(Drop an image or sound file onto the window to add it to your current skin.)")},
    Tip{_(R"(Drop .osz, .osk or .osr files onto the window to import them. osu!lazer replays work too.)")},
    Tip{_(R"(Beatmap skins are off by default, you can enable them in the skin options.)")},

    // online
    Tip{
        []() -> std::string {
            if(!BanchoState::is_online() || !areBound(binds::TOGGLE_CHAT, binds::TOGGLE_EXTENDED_CHAT)) return "";
            return tformat(R"(Press {:s} or {:s} anywhere to open chat.)",
                keyName(binds::TOGGLE_CHAT), keyName(binds::TOGGLE_EXTENDED_CHAT));
        }
    },
    Tip{
        []() -> std::string {
            if(!BanchoState::is_online() || !areBound(binds::SAVE_SCREENSHOT)) return "";
            return tformat(R"(Press Shift + {:s} to upload a screenshot and copy its link.)", keyName(binds::SAVE_SCREENSHOT));
        }
    },
    Tip{
        []() -> std::string {
            if(!BanchoState::is_online()) return "";
            return std::string{_(R"(Type /np in chat to share the map you're playing.)")};
        }
    },
};
    // clang-format on

    return s_tips;
}

int s_currentIdx{-1};

constexpr Color GLOW_COLOR{rgb(110, 180, 255)};
constexpr int GLOW_RADIUS{4};

}  // namespace

WrappedText::WrappedText(McFont *font, float xPos, float yPos, float xSize, float ySize)
    : CBaseUIContainer(xPos, yPos, xSize, ySize), font(font) {
    // the container itself is the click surface (onMouseUpInside callback): opt back into
    // hit candidacy; the wrapped line labels are decoration and must not win the click
    this->bClickThroughSelf = false;
}

WrappedText *WrappedText::setOnMouseUpInsideCallback(std::function<void(MouseButtonFlags)> cb) {
    this->onMouseUpCB = std::move(cb);
    return this;
}

WrappedText *WrappedText::setFont(McFont *font) {
    this->font = font;
    this->lastText.clear();  // re-wrap on the next setText
    return this;
}

WrappedText *WrappedText::setTextColor(Color color) {
    this->textColor = color;
    return this;
}

WrappedText *WrappedText::setText(const std::string &text, float wrapWidth) {
    if(text == this->lastText && wrapWidth == this->lastWrapWidth) return this;
    this->lastText = text;
    this->lastWrapWidth = wrapWidth;
    this->freeElements();
    const float yPad = std::round((float)this->font->getDPI() / 96.f) + 5.f;
    const float lineHeight = this->font->getHeight() + yPad;
    const auto lines = this->font->wrap(text, wrapWidth);
    float width = 0.f;
    for(const auto &line : lines) width = Mc::max(width, std::ceil(this->font->getStringWidth(line)));
    float yCounter = 0.f;
    for(const auto &line : lines) {
        auto *label = new CBaseUILabel(0, yCounter, width, lineHeight, "", line);
        label->setTextJustification(TEXT_JUSTIFICATION::CENTERED)
            ->setDrawBackground(false)
            ->setDrawFrame(false)
            ->setHandleLeftMouse(false);
        yCounter += lineHeight;
        CBaseUIContainer::addBaseUIElement(label);
    }
    this->setSize(width, yCounter);
    return this;
}

void WrappedText::draw() {
    if(!this->bVisible) return;

    const float glow = this->hoverAnim;
    const float dpiScale = (float)this->font->getDPI() / 96.f;
    for(auto *label : this->getElementsAs<CBaseUILabel>()) {
        // faint copies all around, fading out with the distance
        label->setDrawTextOutline(false);
        for(int radius = 1; radius <= GLOW_RADIUS && glow > 0.f; radius++) {
            const float falloff = 1.f - (float)radius / (float)(GLOW_RADIUS + 1);
            label->setTextColor(Color(GLOW_COLOR).setA(0.25f * falloff * glow));
            for(int i = 0; i < 8; i++) {
                const float angle = (float)i * PI_F / 4.f;
                g->pushTransform();
                g->translate(std::cos(angle) * (float)radius * dpiScale, std::sin(angle) * (float)radius * dpiScale);
                label->draw();
                g->popTransform();
            }
        }
        // the glow takes the place of the outline
        label->setDrawTextOutline(true)->setOutlineColor(Color(Colors::BLACK).setA(1.f - glow));
        label->setTextColor(Colors::scale(this->textColor, 1.f + 0.25f * glow));
    }

    CBaseUIContainer::draw();
}

void WrappedText::onMouseInside() {
    CBaseUIContainer::onMouseInside();
    if(this->onMouseUpCB) this->hoverAnim.set(1.f, 0.1f, anim::QuadOut);
}

void WrappedText::onMouseOutside() {
    CBaseUIContainer::onMouseOutside();
    this->hoverAnim.set(0.f, 0.15f, anim::QuadOut);
}

void WrappedText::onMouseUpInside(MouseButtonFlags buttons) {
    if(this->onMouseUpCB) {
        this->onMouseUpCB(buttons);
    }
}

std::string getCurrentTip() {
    std::string current;
    if(s_currentIdx == -1 || (current = getAllTips()[s_currentIdx].get()).empty()) {
        cycleToNextTip();
    }
    current = getAllTips()[s_currentIdx].get();
    assert(!current.empty());
    return tformat("Tip: {:s}", current);
}

void cycleTip(int addIndex) {
    const auto tips = getAllTips();
    const int numTips = static_cast<int>(tips.size());

    int idx = cv::main_menu_last_tip_index.getInt();
    for(int tried = 0; tried < numTips; tried++) {
        idx = ((idx + addIndex) % numTips + numTips) % numTips;
        if(!tips[idx].get().empty()) break;
    }

    s_currentIdx = idx;
    cv::main_menu_last_tip_index.setValue(idx);
}

void cycleToPreviousTip() { cycleTip(-1); }
void cycleToNextTip() { cycleTip(1); }

}  // namespace neomod::mainmenu
