#include "mod/Switcher.h"

#include <array>
#include <cmath>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "ll/api/event/EventBus.h"
#include "ll/api/event/client/ClientJoinLevelEvent.h"
#include "ll/api/event/input/KeyInputEvent.h"
#include "ll/api/event/render/UIRenderEvent.h"
#include "ll/api/service/TargetedBedrock.h"

#include "mc/client/game/ClientInstance.h"
#include "mc/client/game/IMinecraftGame.h"
#include "mc/client/gui/CaretMeasureData.h"
#include "mc/client/gui/Font.h"
#include "mc/client/gui/FontHandle.h"
#include "mc/client/gui/GuiData.h"
#include "mc/client/gui/ScreenSizeData.h"
#include "mc/client/gui/TextAlignment.h"
#include "mc/client/gui/TextMeasureData.h"
#include "mc/client/gui/screens/ScreenView.h"
#include "mc/client/player/LocalPlayer.h"
#include "mc/client/renderer/BaseActorRenderContext.h"
#include "mc/client/renderer/actor/ItemRenderer.h"
#include "mc/client/renderer/screen/MinecraftUIRenderContext.h"
#include "mc/deps/core/math/Color.h"
#include "mc/deps/core/math/Vec2.h"
#include "mc/deps/input/HIDController.h"
#include "mc/deps/input/KeyboardEventProcessor.h"
#include "mc/deps/input/RectangleArea.h"
#include "mc/deps/input/win/HIDControllerGameCoreDesktop.h"
#include "mc/locale/I18n.h"
#include "mc/locale/Localization.h"
#include "mc/network/PacketSender.h"
#include "mc/network/packet/CommandRequestPacket.h"
#include "mc/network/packet/CommandRequestPacketPayload.h"
#include "mc/server/commands/CommandContext.h"
#include "mc/server/commands/CommandPermissionLevel.h"
#include "mc/server/commands/CurrentCmdVersion.h"
#include "mc/server/commands/PlayerCommandOrigin.h"
#include "mc/world/item/ItemStack.h"
#include "mc/world/level/GameType.h"

#include "mod/Mod.h"
#include "mod/Platform.h"

namespace gms::switcher {
namespace {

constexpr int kKeyEsc = 27;
constexpr int kKeyF3  = 114;
constexpr int kKeyF4  = 115;

// In Java Edition's order: F4 goes Creative -> Survival -> Adventure -> Spectator -> Creative.
struct ModeInfo {
    GameType    type;
    char const* command;
    char const* langKey;
    char const* englishName;
    char const* icon;
};

constexpr std::array<ModeInfo, 4> kModes{{
    {GameType::Creative, "creative", "gameMode.creative", "Creative Mode", "minecraft:grass_block"},
    {GameType::Survival, "survival", "gameMode.survival", "Survival Mode", "minecraft:iron_sword"},
    {GameType::Adventure, "adventure", "gameMode.adventure", "Adventure Mode", "minecraft:empty_map"},
    {GameType::Spectator, "spectator", "gameMode.spectator", "Spectator Mode", "minecraft:ender_eye"},
}};

// Java Edition's layout, in GUI pixels.
constexpr float kSlotSize   = 26.0f;
constexpr float kSlotStep   = 31.0f;                    // slot size + 5 px gap
constexpr float kIconOffset = 5.0f;                     // 16 px icon inside a 26 px slot

struct State {
    std::vector<ll::event::ListenerPtr> listeners;
    std::set<int>                       keysDown;
    bool                                f3Down     = false;
    bool                                f3HeldBack = false; // F3 is down but not yet passed to the game
    bool                                comboUsed  = false; // a key was pressed while F3 was down
    bool                                replaying  = false; // replayKey is feeding the game a key
    bool                                open     = false;
    int                                 selected = 0;
    // Like Java's "previous game mode": the mode you had before the last change, however
    // it changed (this switcher, /gamemode, the server).
    GameType                                 lastSeen = GameType::Undefined;
    GameType                                 previous = GameType::Undefined;
    std::array<std::unique_ptr<ItemStack>, 4> icons;
    bool                                     iconsMade = false;
};

State& state() {
    static State s;
    return s;
}

ClientInstance* client() {
    auto ci = ll::service::getClientInstance();
    return ci ? ci.as_ptr() : nullptr;
}

LocalPlayer* localPlayer() {
    auto* ci = client();
    return ci ? ci->getLocalPlayer() : nullptr;
}

bool inGame() {
    auto* ci = client();
    return ci && ci->getLocalPlayer() != nullptr && ci->getTopScreenName() == "hud_screen";
}

GameType currentMode(Player const& player) {
    GameType mode = player.getPlayerGameType();
    // "Default" means the world's default mode, which the client doesn't know; treat it as Survival.
    return mode == GameType::Default || mode == GameType::Undefined ? GameType::Survival : mode;
}

int indexOf(GameType mode) {
    for (size_t i = 0; i < kModes.size(); ++i) {
        if (kModes[i].type == mode) return static_cast<int>(i);
    }
    return -1;
}

std::string translate(char const* key, char const* fallback) {
    auto&       i18n = getI18n();
    std::string text = i18n.get(key, i18n.getCurrentLanguage().get());
    return text.empty() || text == key ? std::string(fallback) : text;
}

void chat(std::string const& message) {
    if (auto* ci = client()) ci->getGuiData()->displayClientMessage(message, std::nullopt, false);
}

void sendCommand(std::string const& command) {
    auto* ci     = client();
    auto* player = ci ? ci->getLocalPlayer() : nullptr;
    if (player == nullptr) return;
    CommandContext context(
        command,
        std::make_unique<PlayerCommandOrigin>(player->getLevel(), player->getOrCreateUniqueID()),
        static_cast<int>(CurrentCmdVersion::Latest)
    );
    CommandRequestPacket packet(CommandRequestPacketPayload(context, false));
    ci->getPacketSender().sendToServer(packet);
}

// ---- The switcher ----

void open() {
    auto& st     = state();
    auto* player = localPlayer();
    if (player == nullptr || !inGame()) return;
    if (player->getCommandPermissionLevel() < CommandPermissionLevel::GameDirectors) {
        // Java Edition's debug feedback for this case.
        chat("§e§l[Debug]:§r Unable to open game mode switcher; no permission");
        return;
    }
    // Java starts on your previous mode; with none yet, Creative <-> Survival.
    GameType cur  = currentMode(*player);
    GameType pick = st.previous;
    if (pick == GameType::Undefined || pick == cur) {
        pick = cur == GameType::Creative ? GameType::Survival : GameType::Creative;
    }
    int index   = indexOf(pick);
    st.selected = index < 0 ? 0 : index;
    st.open     = true;
}

void selectNext() {
    auto& st    = state();
    st.selected = (st.selected + 1) % static_cast<int>(kModes.size());
}

void close() { state().open = false; }

// Releasing F3 switches to the selected mode (if it isn't already the current one).
void apply() {
    auto& st = state();
    if (!st.open) return;
    st.open      = false;
    auto* player = localPlayer();
    if (player == nullptr) return;
    auto const& mode = kModes[static_cast<size_t>(st.selected)];
    if (mode.type == currentMode(*player)) return;
    sendCommand(std::string("/gamemode ") + mode.command);
}

void trackMode() {
    auto& st     = state();
    auto* player = localPlayer();
    if (player == nullptr) return;
    GameType cur = currentMode(*player);
    if (st.lastSeen != GameType::Undefined && cur != st.lastSeen) {
        st.previous = st.lastSeen;
    }
    st.lastSeen = cur;
}

// Feed a key to the game as if it had just been pressed or released. It goes through
// LeviLamina's key event again, so other mods (like Lamium's debug screen) see it too.
void replayKey(HIDController& controller, int code, bool down) {
    auto& st     = state();
    auto& device = static_cast<HIDControllerGameCoreDesktop&>(controller);
    st.replaying = true;
    if (down) {
        device.onKeyDown(code, ::Bedrock::Input::KeyboardEventProcessor::InputOrigin::Hardware);
    } else {
        device.onKeyUp(code);
    }
    st.replaying = false;
}

// F3 works like Java Edition: whatever F3 does on its own (the debug screen) happens when
// you let go, and only if you didn't use F3+F4. To do that, F3 is held back from the game
// while it's down in gameplay and replayed on release. If any other key is pressed while
// F3 is down, F3 is handed to the game first so other F3 shortcuts (F3+G, F3+B) still work.
void onKey(ll::event::KeyInputEvent& event) {
    auto& st = state();
    if (st.replaying) return; // our own replayed F3: let it through untouched

    int const  code   = event.keyCode();
    bool const down   = event.isDown();
    bool const repeat = down && st.keysDown.contains(code);
    if (down) {
        st.keysDown.insert(code);
    } else {
        st.keysDown.erase(code);
    }

    if (code == kKeyF3) {
        if (down) {
            if (!repeat) {
                st.f3Down     = true;
                st.comboUsed  = false;
                st.f3HeldBack = inGame();
            }
            if (st.f3HeldBack) event.cancel(); // also swallows key repeat while held back
            return;
        }
        st.f3Down = false;
        apply();
        if (st.f3HeldBack) {
            st.f3HeldBack = false;
            event.cancel();
            if (!st.comboUsed) {
                replayKey(event.controller(), kKeyF3, true);
                replayKey(event.controller(), kKeyF3, false);
            }
        }
        return;
    }
    if (code == kKeyF4 && down && st.f3Down && (st.open || inGame())) {
        st.comboUsed = true;
        if (!repeat) {
            if (st.open) {
                selectNext();
            } else {
                open();
            }
        }
        event.cancel(); // F3+F4 belongs to the switcher
        return;
    }
    if (down && !repeat && st.f3Down && st.f3HeldBack) {
        // Another F3 shortcut: give the game F3 first, then this key, in the usual order.
        st.f3HeldBack = false;
        st.comboUsed  = true;
        replayKey(event.controller(), kKeyF3, true);
    }
    if (code == kKeyEsc && down && st.open) {
        close();
        event.cancel(); // close the switcher, don't open the pause menu
    }
}

// ---- Drawing ----

::mce::Color color(unsigned rgb) {
    return ::mce::Color(
        static_cast<float>((rgb >> 16) & 0xFF) / 255.0f,
        static_cast<float>((rgb >> 8) & 0xFF) / 255.0f,
        static_cast<float>(rgb & 0xFF) / 255.0f,
        1.0f
    );
}

void fill(MinecraftUIRenderContext& ctx, float x0, float y0, float x1, float y1, unsigned rgb, float alpha) {
    if (x1 <= x0 || y1 <= y0 || alpha <= 0.0f) return;
    ::RectangleArea rect{x0, x1, y0, y1};
    ctx.fillRectangle(rect, color(rgb), alpha);
}

// ---- Java Edition's current switcher, rebuilt from rectangles (panel pixels) ----
// 125x75 panel: 1 px black outline with rounded corners, a dark title bar across the top,
// a translucent black body, four 26x26 slots and the "F4 Next" hint.

constexpr unsigned kBlack     = 0x000000;
constexpr unsigned kTitleEdge = 0x545454;
constexpr unsigned kTitleFill = 0x1B1B1B;
constexpr float    kBodyAlpha = 0.40f;
constexpr float    kSlotAlpha = 0.84f;

struct SlotColors {
    unsigned outerLight, outerDark, innerDark, innerLight;
};
constexpr SlotColors kGreySlot{0x939393, 0x5C5C5C, 0x606060, 0x7A7A7A};
constexpr SlotColors kGoldSlot{0xF5DD8C, 0x8C7108, 0xA8890B, 0xB3910C};

float slotX(float panelX, int i) { return panelX + 3.0f + static_cast<float>(i) * kSlotStep; }

void px(MinecraftUIRenderContext& ctx, float x, float y, unsigned rgb, float alpha = 1.0f) {
    fill(ctx, x, y, x + 1, y + 1, rgb, alpha);
}

// The translucent body, leaving out the slots (they have their own, darker background).
void drawBody(MinecraftUIRenderContext& ctx, float x, float y) {
    float const top = y + 27.0f, bottom = y + 53.0f;
    fill(ctx, x + 1, y + 22, x + 124, top, kBlack, kBodyAlpha);
    float gapStart = x + 1;
    for (int i = 0; i < 4; ++i) {
        float const sx = slotX(x, i);
        fill(ctx, gapStart, top, sx, bottom, kBlack, kBodyAlpha);
        gapStart = sx + kSlotSize;
    }
    fill(ctx, gapStart, top, x + 124, bottom, kBlack, kBodyAlpha);
    fill(ctx, x + 1, bottom, x + 124, y + 72, kBlack, kBodyAlpha);
    fill(ctx, x + 2, y + 72, x + 124, y + 73, kBlack, kBodyAlpha);
    fill(ctx, x + 3, y + 73, x + 123, y + 74, kBlack, kBodyAlpha);
    // Beside the title bar's rounded bottom corners.
    px(ctx, x + 1, y + 20, kBlack, kBodyAlpha);
    fill(ctx, x + 1, y + 21, x + 3, y + 22, kBlack, kBodyAlpha);
    px(ctx, x + 123, y + 21, kBlack, kBodyAlpha);
}

void drawFrame(MinecraftUIRenderContext& ctx, float x, float y) {
    // Outline with rounded corners.
    fill(ctx, x + 2, y, x + 123, y + 1, kBlack, 1.0f);
    fill(ctx, x, y + 2, x + 1, y + 72, kBlack, 1.0f);
    fill(ctx, x + 124, y + 2, x + 125, y + 73, kBlack, 1.0f);
    fill(ctx, x + 3, y + 74, x + 122, y + 75, kBlack, 1.0f);
    px(ctx, x + 1, y + 1, kBlack);
    px(ctx, x + 123, y + 1, kBlack);
    px(ctx, x + 1, y + 72, kBlack);
    px(ctx, x + 2, y + 73, kBlack);
    px(ctx, x + 122, y + 73, kBlack);
    px(ctx, x + 123, y + 73, kBlack);

    // Title bar: 2 px grey edge, dark fill, black line underneath, rounded corners.
    fill(ctx, x + 2, y + 1, x + 123, y + 2, kTitleEdge, 1.0f);
    fill(ctx, x + 1, y + 2, x + 124, y + 19, kTitleEdge, 1.0f);
    fill(ctx, x + 2, y + 19, x + 124, y + 20, kTitleEdge, 1.0f);
    px(ctx, x + 1, y + 19, kBlack);
    fill(ctx, x + 3, y + 20, x + 122, y + 21, kTitleEdge, 1.0f);
    px(ctx, x + 2, y + 20, kBlack);
    fill(ctx, x + 122, y + 20, x + 124, y + 21, kBlack, 1.0f);
    fill(ctx, x + 3, y + 21, x + 123, y + 22, kBlack, 1.0f);
    fill(ctx, x + 4, y + 3, x + 121, y + 4, kTitleFill, 1.0f);
    fill(ctx, x + 3, y + 4, x + 122, y + 18, kTitleFill, 1.0f);
    fill(ctx, x + 4, y + 18, x + 121, y + 19, kTitleFill, 1.0f);
}

// A 26x26 slot: black outline with rounded corners, two bevel rings (light top-left on the
// outside, dark top-left on the inside, so it looks sunken) and a dark see-through middle.
void drawSlot(MinecraftUIRenderContext& ctx, float x, float y, SlotColors const& c) {
    float const s = kSlotSize;
    // Outline
    fill(ctx, x + 1, y, x + s - 1, y + 1, kBlack, 1.0f);
    fill(ctx, x + 1, y + s - 1, x + s - 1, y + s, kBlack, 1.0f);
    fill(ctx, x, y + 1, x + 1, y + s - 1, kBlack, 1.0f);
    fill(ctx, x + s - 1, y + 1, x + s, y + s - 1, kBlack, 1.0f);
    for (auto [cx, cy] : {std::pair{x, y}, {x + s - 1, y}, {x, y + s - 1}, {x + s - 1, y + s - 1}}) {
        px(ctx, cx, cy, kBlack, 0.46f);
    }
    // Outer ring
    fill(ctx, x + 1, y + 1, x + s - 1, y + 2, c.outerLight, 1.0f);
    fill(ctx, x + 1, y + 2, x + 2, y + s - 1, c.outerLight, 1.0f);
    fill(ctx, x + s - 2, y + 2, x + s - 1, y + s - 1, c.outerDark, 1.0f);
    fill(ctx, x + 2, y + s - 2, x + s - 2, y + s - 1, c.outerDark, 1.0f);
    // Inner ring
    fill(ctx, x + 2, y + 2, x + s - 2, y + 3, c.innerDark, 1.0f);
    fill(ctx, x + 2, y + 3, x + 3, y + s - 2, c.innerDark, 1.0f);
    fill(ctx, x + s - 3, y + 3, x + s - 2, y + s - 2, c.innerLight, 1.0f);
    fill(ctx, x + 3, y + s - 3, x + s - 3, y + s - 2, c.innerLight, 1.0f);
    // Middle
    fill(ctx, x + 3, y + 3, x + s - 3, y + s - 3, kBlack, kSlotAlpha);
}

void makeIcons() {
    auto& st = state();
    if (st.iconsMade) return;
    st.iconsMade = true;
    for (size_t i = 0; i < kModes.size(); ++i) {
        auto stack = std::make_unique<ItemStack>();
        stack->reinit(kModes[i].icon, 1, 0);
        if (stack->isNull()) {
            Mod::getInstance().getSelf().getLogger().warn("Couldn't create the {} icon", kModes[i].icon);
            continue;
        }
        st.icons[i] = std::move(stack);
    }
}

struct TextRun {
    std::string text;
    unsigned    rgb;
};

// Draws runs of text side by side, centred on cx, with a drop shadow like Java's GUI text.
void drawCentered(MinecraftUIRenderContext& ctx, Font& font, std::vector<TextRun> const& runs, float cx, float y) {
    float total = 0.0f;
    for (auto const& run : runs) total += static_cast<float>(ctx.getLineLength(font, run.text, 1.0f, false));
    float x = std::floor(cx - total / 2.0f);
    for (auto const& run : runs) {
        float const        w = static_cast<float>(ctx.getLineLength(font, run.text, 1.0f, false));
        ::RectangleArea    rect{x, x + w + 4.0f, y, y + 10.0f};
        ::TextMeasureData  measure{1.0f, 0.0f, true, false, false, ::ui::TextAlignment::Left};
        ::CaretMeasureData caret{0, false};
        ctx.drawText(font, rect, std::string(run.text), color(run.rgb), 1.0f, ::ui::TextAlignment::Left, measure, caret);
        x += w;
    }
}

void draw(MinecraftUIRenderContext& ctx, ClientInstance& ci) {
    auto& st = state();
    makeIcons();

    ::Vec2 const ui = ci.getGuiData()->mScreenSizeData->clientUIScreenSize.get();
    float const  cx = std::floor(ui.x / 2.0f);
    float const  cy = std::floor(ui.y / 2.0f);

    // Panel, slots (the selected one gold) - Java's layout around the screen centre.
    float const panelX = cx - 62.0f;
    float const panelY = cy - 58.0f;
    float const slotY  = panelY + 27.0f;
    drawBody(ctx, panelX, panelY);
    drawFrame(ctx, panelX, panelY);
    for (int i = 0; i < 4; ++i) {
        drawSlot(ctx, slotX(panelX, i), slotY, i == st.selected ? kGoldSlot : kGreySlot);
    }

    // Item icons, drawn by the game's own item renderer (so the grass block is 3D).
    IClientInstance& uiClient = ctx.mClient;
    if (auto* renderer = uiClient.getItemRenderer()) {
        BaseActorRenderContext renderContext(ctx.mScreenContext, uiClient, uiClient.getMinecraftGame_DEPRECATED());
        for (int i = 0; i < 4; ++i) {
            auto const& icon = st.icons[static_cast<size_t>(i)];
            if (!icon) continue;
            float const x = slotX(panelX, i);
            renderer->renderGuiItemNew(renderContext, *icon, 0, x + kIconOffset, slotY + kIconOffset, false, 1.0f, 1.0f, 1.0f, 0);
        }
    }

    // Title (the selected mode's name) and the "[ F4 ] Next" hint.
    ::FontHandle fontHandle = ci.getFontHandle();
    Font*        font       = fontHandle.mDefaultFont.get();
    if (font != nullptr) {
        auto const& mode = kModes[static_cast<size_t>(st.selected)];
        drawCentered(ctx, *font, {{translate(mode.langKey, mode.englishName), 0xFFFFFF}}, cx, panelY + 7.0f);
        drawCentered(ctx, *font, {{"F4", 0x54FFFF}, {" Next", 0xFFFFFF}}, cx, panelY + 59.0f);
        ctx.flushText(0.0f, std::nullopt);
    }
}

void onRender(ll::event::AfterUIRenderEvent& event) {
    if (event.screenView().getScreenName() != "hud_screen") return;
    auto& st = state();
    trackMode();
    if (!st.open) return;

    // Close if a menu opened over the game, or the game lost focus (F3's release would be missed).
    if (!inGame() || !platform::isGameWindowFocused()) {
        close();
        return;
    }
    // F3 released without a key event reaching us: switch now, as a release would.
    if (!platform::isAnyKeyDown({kKeyF3})) {
        st.f3Down     = false;
        st.f3HeldBack = false;
        apply();
        return;
    }
    if (auto* ci = client()) draw(event.uiRenderContext(), *ci);
}

void onJoinLevel(ll::event::ClientJoinLevelEvent&) {
    auto& st = state();
    st.open      = false;
    st.lastSeen  = GameType::Undefined;
    st.previous  = GameType::Undefined;
    st.iconsMade = false;
    for (auto& icon : st.icons) icon.reset(); // items belong to the world's item registry
}

} // namespace

void install() {
    auto& bus = ll::event::EventBus::getInstance();
    auto& st  = state();
    // Highest priority: see F3 and F4 before other mods, so a cancelled key never reaches them.
    st.listeners.push_back(bus.emplaceListener<ll::event::KeyInputEvent>(onKey, ll::event::EventPriority::Highest));
    st.listeners.push_back(bus.emplaceListener<ll::event::AfterUIRenderEvent>(onRender));
    st.listeners.push_back(bus.emplaceListener<ll::event::ClientJoinLevelEvent>(onJoinLevel));
}

void uninstall() {
    auto& bus = ll::event::EventBus::getInstance();
    auto& st  = state();
    for (auto& listener : st.listeners) bus.removeListener(listener);
    st.listeners.clear();
    st.open = false;
    for (auto& icon : st.icons) icon.reset();
}

} // namespace gms::switcher
