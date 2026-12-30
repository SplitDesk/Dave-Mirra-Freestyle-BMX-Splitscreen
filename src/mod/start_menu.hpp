#pragma once
// Per-player non-pausing Start menu for splitscreen, driving the game's native
// in-game screens (PAUSE, VIEW CHALLENGES, OPTIONS, AUDIO OPTIONS, TRICK LIST,
// VIEW RECORDS, END RUN? / EXIT?) independently inside each player's HUD and
// viewport while keeping the game unpaused.
//
// Players 2+ get their own personal menus (Continue, View Challenges, Options
// [Camera Type, Tutorial Hints, Vibration], Trick List, View Records); shared
// session actions (End Run / Exit) and shared mod/audio options (Split Screen,
// Performance Mode, Collision, Audio Options) are Player 1 only.

#include <cstdint>

namespace bmx::startmenu {

// Installs the hooks that isolate native screens per player without pausing.
bool install();

// Returns whether the splitscreen per-player Start menu system can run right
// now (splitscreen level, actively riding, no full-screen session screen open).
bool active();

// Returns whether player `player` currently has a Start-menu screen open.
bool isOpen(int player);

// Returns whether any player currently has a per-player Start menu open.
bool anyOpen();

// Returns true while the mod is executing a native screen function (ScreenOpen,
// ScreenTick, PauseCreate, OptionsCreate, etc.) on behalf of a per-player
// Start menu.
bool inPlayerMenu();

// Returns the player index (0-based) whose Start menu is currently being
// created/ticked/drawn, or -1 if outside a per-player menu context.
int currentPlayer();

// Processes raw menu button bits (gameinput::k*) for `player` once per frame.
void feedInput(int player, uint32_t bits);

// Draws/pulses player `player`'s open native screen (for players 2+, called
// inside hud::begin(player); Player 1's is drawn by the game's own HudTick).
void drawForPlayer(int player);

// Restores Player 1's saved GameScreen cursor/itemCount into the shared table
// entry so the game's own HudTick pulses/draws Player 1's cursor accurately.
void syncPlayer1Screen();

// Closes all players' open Start menus (level end or full-screen screen open).
void closeAll();

// Called by riders::onTurnSystem(kTurnRunEnd) when a run ends (either by timer
// or Player 1 picking End Run): closes all Start menus and exits per-player
// menu mode so the post-run screen (PLAYERS SCORE / RUN FINISHED) pauses and
// unsplits to full screen cleanly.
void onRunEnd();

// Called by playersscore::onScreenOpen before the game's ScreenOpen (avoids
// attaching two Detours hooks to fn::ScreenOpen in one transaction).
void beforeScreenOpen(int id);

}  // namespace bmx::startmenu
