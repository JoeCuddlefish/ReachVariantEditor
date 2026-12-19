#pragma once
#include <QString>

class GameVariant;

//
// MCC's hot reload feature: when a bare *.mglo file is placed in MCC's hot reload folder, a
// player in a custom game can open the pause menu, choose Hot Reload, and press OK to load it
// into the running game. This is the file-based approach used by Universal Gametype Editor
// (https://github.com/Sopitive/UniversalGametypeEditor); nothing here touches the game's memory.
//
// It's meant for offline play with Easy Anti-Cheat disabled, so sending is refused while MCC is
// running alongside an Easy Anti-Cheat process.
//
namespace rvt::hot_reload {
   struct result {
      bool    success     = false;
      bool    mcc_running = false;
      QString path;
      QString error;
   };

   extern QString target_path(); // %USERPROFILE%/AppData/LocalLow/MCC/Temporary/HaloReach/HotReload/.mglo
   extern bool    can_send(const GameVariant&); // only multiplayer variants can be saved as bare *.mglo files
   extern result  send(GameVariant&);
   extern QString in_game_instructions();
}
