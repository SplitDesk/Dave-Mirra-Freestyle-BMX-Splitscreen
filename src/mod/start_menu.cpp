#include "mod/start_menu.hpp"

#include <array>
#include <cstring>

#include "common/log.hpp"
#include "core/limits.hpp"
#include "core/pad_mapping.hpp"
#include "game/engine.hpp"
#include "hook/hook.hpp"
#include "mod/extra_riders.hpp"
#include "mod/hud.hpp"
#include "mod/input.hpp"
#include "mod/riders.hpp"

namespace bmx::startmenu {
namespace {

using namespace bmx::game;

constexpr uint32_t kCtlHeld = 0x10;
constexpr uint32_t kCtlChanged = 0x14;
constexpr uint32_t kBtnOpen = gameinput::kPause | gameinput::kEsc;
constexpr uint16_t kNoText = 0xFFFF;

// PAUSE action IDs stored in addr::kPauseItems ({u16 action, u16 string}[]).
constexpr uint16_t kPauseActionRestart = 1;
constexpr uint16_t kPauseActionEndRun = 6;

using OpenFn = void(__cdecl*)(int id);
using SetGameStateFn = void(__cdecl*)(int state);
using PauseCreateFn = void(__cdecl*)(int show);
using DestroyFn = void(__cdecl*)(uint32_t handle);
using SetColourFn = uint32_t(__cdecl*)(uint32_t handle, const void* font, uint32_t rgb, int extra);
using ColourFn = uint32_t(__cdecl*)();

const auto ScreenOpen = reinterpret_cast<OpenFn>(fn::ScreenOpen);
const auto ScreenTick = reinterpret_cast<IntFn>(fn::ScreenTick);
const auto TextDestroy = reinterpret_cast<DestroyFn>(fn::OverlayDestroy);
const auto TextSetColour = reinterpret_cast<SetColourFn>(fn::OverlaySetB);
const auto SelectedColour = reinterpret_cast<ColourFn>(fn::SelectedItemColour);
const void* const kFont = reinterpret_cast<const void*>(addr::kHudFont);

hook::Hook<SetGameStateFn> g_setGameState;
hook::Hook<PauseCreateFn> g_pauseCreate;

struct PlayerMenuState {
    bool open = false;
    uint8_t screenId = 0;
    uint8_t itemCount = 0;
    uint8_t selected = 0;
    uint32_t prevBits = 0;
};

struct State {
    std::array<PlayerMenuState, kMaxPlayers> menus{};
    bool inMenu = false;
    int currentPlayer = -1;
    bool closingAll = false;
};
State g;

// Returns whether `id` is one of the Start-menu screens (PAUSE and its
// sub-screens: OPTIONS, AUDIO OPTIONS, TRICK LIST, END RUN?/EXIT?, CHALLENGES,
// RECORDS, plus 0 close and 0x1A reopen last).
bool isStartMenuScreen(int id) {
    switch (id) {
        case 0:
        case 1:     // PAUSE
        case 2:     // OPTIONS
        case 3:     // AUDIO OPTIONS
        case 4:     // TRICK LIST
        case 5:
        case 6:
        case 7:     // END RUN? / EXIT?
        case 0x0D:  // CHALLENGES
        case 0x0E:
        case 0x0F:
        case 0x12:  // RECORDS
        case 0x13:
        case 0x14:
        case 0x15:
        case 0x1A:  // reopen last
            return true;
        default:
            return false;
    }
}

uint8_t* controller(int slot) {
    return reinterpret_cast<uint8_t*>(addr::kControllerArray + slot * addr::kControllerStride);
}

// Applies player `p`'s saved itemCount/selected to the live GameScreen entry.
void loadCursor(int p) {
    GameScreen* scr = gameScreen();
    if (!scr) return;
    scr->itemCount = g.menus[p].itemCount;
    scr->selected = g.menus[p].selected;
}

// Saves the live GameScreen entry's itemCount/selected back to player `p`.
void saveCursor(int p) {
    const uint8_t id = global<uint8_t>(addr::kGameScreen);
    GameScreen* scr = gameScreen();
    g.menus[p].screenId = id;
    if (id != 0 && scr) {
        g.menus[p].open = true;
        g.menus[p].itemCount = scr->itemCount;
        g.menus[p].selected = scr->selected;
    } else {
        g.menus[p].open = false;
        g.menus[p].itemCount = 0;
        g.menus[p].selected = 0;
    }
}

// Runs `f` inside player `p`'s HUD and rider/config context.
template <typename F>
void asPlayerContext(int p, F f) {
    const bool prevIn = g.inMenu;
    const int prevPlayer = g.currentPlayer;
    g.inMenu = true;
    g.currentPlayer = p;

    auto run = [&] {
        hud::begin(p);
        f();
        hud::end();
    };
    if (p == 0) {
        run();
    } else {
        extras::asPlayer(p, run);
    }

    g.currentPlayer = prevPlayer;
    g.inMenu = prevIn;
}

// SetGameState hook: while we are driving a per-player Start menu in
// splitscreen, do not let ScreenOpen pause or unpause the world/controllers.
// When the game itself leaves riding state (e.g. run end / replay / menus),
// close all open per-player Start menus immediately.
void __cdecl onSetGameState(int state) {
    if (g.inMenu) return;
    if (state != 0 && anyOpen()) closeAll();
    g_setGameState.original(state);
}

// Destroys all text handles stored in the live HUD's kMenuTexts[0..23].
// ScreenOpen(0) normally leaves them allocated in pool (1,1) and only hides
// the menu layer via kOverlayLayer = 0; with per-player Start menus we keep
// pool (1,1) visible for other players, so closed menus must free their texts.
void destroyMenuTexts() {
    auto* texts = reinterpret_cast<uint16_t*>(addr::kMenuTexts);
    for (int i = 0; i < 24; ++i) {
        if (texts[i] != kNoText) {
            TextDestroy(texts[i]);
            texts[i] = kNoText;
        }
    }
}

// PauseCreate hook: for Players 2+, remove the Player-1-only session items
// (Restart Run / End Run / Exit) from the native PAUSE menu.
void __cdecl onPauseCreate(int show) {
    g_pauseCreate.original(show);
    if (!show || !g.inMenu || g.currentPlayer <= 0) return;

    GameScreen* scr = gameScreen();
    if (!scr || scr->itemCount == 0) return;

    auto* pauseItems = reinterpret_cast<uint16_t*>(addr::kPauseItems);  // pairs of {action, string}
    auto* texts = reinterpret_cast<uint16_t*>(addr::kMenuTexts);

    int writeIdx = 0;
    const int count = scr->itemCount;
    for (int i = 0; i < count; ++i) {
        const uint16_t action = pauseItems[i * 2];
        const uint16_t str = pauseItems[i * 2 + 1];
        if (action == kPauseActionRestart || action == kPauseActionEndRun) {
            if (texts[i] != kNoText) {
                TextDestroy(texts[i]);
                texts[i] = kNoText;
            }
            continue;
        }
        if (writeIdx != i) {
            pauseItems[writeIdx * 2] = action;
            pauseItems[writeIdx * 2 + 1] = str;
            texts[writeIdx] = texts[i];
            texts[i] = kNoText;
        }
        ++writeIdx;
    }
    scr->itemCount = static_cast<uint8_t>(writeIdx);
    if (scr->selected >= scr->itemCount) scr->selected = 0;
}

}  // namespace

bool install() {
    bool ok = true;
    ok &= g_setGameState.install(fn::SetGameState, &onSetGameState, "SetGameState");
    ok &= g_pauseCreate.install(fn::PauseCreate, &onPauseCreate, "PauseCreate");
    if (ok) BMX_LOG_INFO("startmenu: per-player native Start menu ready");
    return ok;
}

bool active() {
    if (!riders::secondActive()) return false;
    if (global<uint8_t>(addr::kGameState) != 0) return false;
    // Active unless Player 1 has a non-Start-menu full-screen screen showing.
    const uint8_t p1Screen = global<uint8_t>(addr::kGameScreen);
    if (p1Screen != 0 && !g.menus[0].open) return false;
    return true;
}

bool isOpen(int player) {
    if (player < 0 || player >= kMaxPlayers) return false;
    return g.menus[player].open;
}

bool anyOpen() {
    for (const auto& m : g.menus)
        if (m.open) return true;
    return false;
}

bool inPlayerMenu() { return g.inMenu; }

int currentPlayer() { return g.currentPlayer; }

void feedInput(int player, uint32_t bits) {
    if (player < 0 || player >= kMaxPlayers) return;
    if (!active()) {
        g.menus[player].prevBits = bits;
        return;
    }

    PlayerMenuState& m = g.menus[player];
    const uint32_t prev = m.prevBits;
    const uint32_t fresh = bits & ~prev;
    m.prevBits = bits;

    if (!m.open) {
        if ((fresh & kBtnOpen) && hud::ready(player)) {
            asPlayerContext(player, [&] {
                ScreenOpen(1);
                saveCursor(player);
            });
            syncPlayer1Screen();
        }
        return;
    }

    // Feed this player's menu buttons into his controller slot for ScreenTick.
    const int slot = (player == 0) ? 0 : 1;
    uint8_t* ctl = controller(slot);
    std::array<uint8_t, addr::kControllerStride> savedCtl{};
    std::memcpy(savedCtl.data(), ctl, savedCtl.size());
    field<uint32_t>(ctl, kCtlHeld) = bits;
    field<uint32_t>(ctl, kCtlChanged) = bits ^ prev;

    const bool wasOpen = m.open;
    asPlayerContext(player, [&] {
        // Guard against external code having cleared the screen.
        if (global<uint8_t>(addr::kGameScreen) == 0 || !gameScreen()) {
            saveCursor(player);
            return;
        }
        loadCursor(player);
        ScreenTick();
        // If ScreenTick triggered a full-screen transition (e.g. End Run ->
        // RUN FINISHED), onRunEnd/beforeScreenOpen already exited g.inMenu.
        if (g.inMenu) saveCursor(player);
    });

    std::memcpy(ctl, savedCtl.data(), savedCtl.size());

    if (wasOpen && !m.open) {
        input::ignoreHeld(player);
    }
    if (active()) global<uint8_t>(addr::kOverlayLayer) = anyOpen() ? 1 : 0;
    syncPlayer1Screen();
}

void drawForPlayer(int player) {
    if (player <= 0 || player >= kMaxPlayers || !g.menus[player].open) return;
    GameScreen* scr = gameScreen();
    if (!scr) return;

    const bool prevIn = g.inMenu;
    const int prevPlayer = g.currentPlayer;
    g.inMenu = true;
    g.currentPlayer = player;

    loadCursor(player);
    if (scr->draw) {
        scr->draw();
    } else if (scr->itemCount > 0) {
        const uint16_t handle = reinterpret_cast<const uint16_t*>(addr::kMenuTexts)[scr->selected];
        if (handle != kNoText) TextSetColour(handle, kFont, SelectedColour(), 0);
    }
    saveCursor(player);

    g.currentPlayer = prevPlayer;
    g.inMenu = prevIn;
    syncPlayer1Screen();
}

void syncPlayer1Screen() {
    if (!g.menus[0].open) return;
    GameScreen* scr = reinterpret_cast<GameScreen**>(addr::kGameScreenTable)[g.menus[0].screenId];
    if (!scr) return;
    scr->itemCount = g.menus[0].itemCount;
    scr->selected = g.menus[0].selected;
}

void closeAll() {
    if (g.closingAll) return;
    g.closingAll = true;
    for (int p = 0; p < kMaxPlayers; ++p) {
        if (!g.menus[p].open) continue;
        g.menus[p].open = false;
        if (hud::ready(p)) {
            asPlayerContext(p, [&] {
                if (global<uint8_t>(addr::kGameScreen) != 0) {
                    loadCursor(p);
                    ScreenOpen(0);
                }
            });
        }
        g.menus[p].screenId = 0;
        g.menus[p].itemCount = 0;
        g.menus[p].selected = 0;
    }
    g.closingAll = false;
}

void onRunEnd() {
    closeAll();
    g.inMenu = false;
    g.currentPlayer = -1;
}

void beforeScreenOpen(int id) {
    if (g.inMenu && !isStartMenuScreen(id)) {
        g.inMenu = false;
        g.currentPlayer = -1;
        closeAll();
        return;
    }
    if (!g.inMenu && !g.closingAll && id != 0 && riders::secondActive()) {
        closeAll();
    }
    if (id == 0 && riders::secondActive()) {
        destroyMenuTexts();
    }
}

}  // namespace bmx::startmenu
