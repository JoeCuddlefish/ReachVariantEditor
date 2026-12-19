#pragma once
#include <filesystem>

namespace rvt {
   struct command_line_params;
}

namespace rvt::headless {
   // Runs all operations requested on the command line (see command_line_params), and
   // returns the process exit code. Requires a QCoreApplication.
   extern int run(const command_line_params&);

   // Handles --describe-json. Returns the process exit code.
   extern int describe_json(const command_line_params&);

   // Attempt to load a game variant, and give it to ReachEditorState if successful.
   // Returns true if successful.
   extern bool load_game_variant(const std::filesystem::path&);

   // Assumes the game variant is already loaded.
   extern bool recompile(const command_line_params&);

   extern bool save_game_variant(const std::filesystem::path&);
}
