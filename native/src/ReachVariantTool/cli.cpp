#include "./cli.h"
#include <cstdio>
#include <print>
#include <string_view>
#include "./rvt_version_macros.h"

namespace rvt {
   command_line_params::command_line_params(int argc, char* argv[]) {
      if (argc <= 1)
         return;

      std::string_view operation = argv[1];
      if (operation == "--help" || operation == "/?") {
         this->help = true;
         return;
      }

      if (operation == "--describe-json") {
         this->describe_json.enabled = true;
         if (argc > 2)
            this->describe_json.output = argv[2];
         if (argc > 3) {
            this->has_error = true;
            std::println(stderr, "`--describe-json` takes at most one argument: the file to write the schema to.");
         }
         return;
      }

      if (operation == "--headless") {
         this->headless = true;

         //
         // <rvt-exe> --headless <in-variant> [operations...]
         //
         // See print_cli_help for the list of operations.
         //

         if (argc < 3) {
            this->has_error = true;
            std::println(stderr, "To run RVT headlessly, you must specify a game variant file to modify.");
            return;
         }
         this->game_variant.input = argv[2];

         for (int i = 3; i < argc; ++i) {
            std::string_view arg      = argv[i];
            bool             has_next = i + 1 < argc;

            auto _path_arg = [&](std::filesystem::path& out, const char* what) -> bool {
               if (!has_next) {
                  this->has_error = true;
                  std::println(stderr, "Expected a file path ({}) after `{}`.", what, arg);
                  return false;
               }
               out = argv[++i];
               return true;
            };

            if (arg == "--recompile") {
               if (!_path_arg(this->megalo_source, "to a file with Megalo code"))
                  return;
               continue;
            }
            if (arg == "--dst") {
               if (!_path_arg(this->game_variant.outputs.emplace_back(), "to save the modified game variant to"))
                  return;
               continue;
            }
            if (arg == "--import-json") {
               if (!_path_arg(this->import_json.emplace_back(), "to a JSON file of game variant settings"))
                  return;
               continue;
            }
            if (arg == "--export-json") {
               if (!_path_arg(this->export_json, "to write the game variant's settings to, as JSON"))
                  return;
               continue;
            }
            if (arg == "--decompile") {
               if (!_path_arg(this->decompile_output, "to write the game variant's decompiled script to"))
                  return;
               continue;
            }
            if (arg == "--report") {
               if (!_path_arg(this->report, "to write a JSON report of the results to"))
                  return;
               continue;
            }
            if (arg == "--no-save") {
               this->no_save = true;
               continue;
            }
            if (arg == "--hot-reload") {
               this->hot_reload = true;
               continue;
            }
            if (arg == "--inline-ifs") {
               if (++i >= argc) {
                  this->has_error = true;
                  std::println(stderr, "Parameter `--inline-ifs` must be followed by `on` or `off`.");
                  return;
               }
               std::string value = argv[i];
               if (value == "on" || value == "true" || value == "1") {
                  this->inline_ifs = true;
               } else if (value == "off" || value == "false" || value == "0") {
                  this->inline_ifs = false;
               } else {
                  this->has_error = true;
                  std::println(stderr, "Parameter `--inline-ifs` must be followed by `on` or `off`, not `{}`.", value);
                  return;
               }
               continue;
            }
            this->has_error = true;
            std::println(stderr, "Unrecognized command line parameter; stopping. Parameter was: `{}`", arg);
            return;
         }
      }
   }

   extern void print_cli_help() {
      std::println("ReachVariantTool {}.{}.{}.{}", VER_MAJOR, VER_MINOR, VER_PATCH, VER_BUILD);
      std::println("Available commands:");
      std::println("--headless <in-variant> --recompile <in-source>");
      std::println(
         "   Loads the game variant at the <in-variant> file path. Loads the Megalo \n"
         "   script source code at the <in-source> file path. Attempts to recompile \n"
         "   the game variant's script; if successful, overwrites the game variant.\n"
         "\n"
      );
      std::println("--headless <in-variant> --recompile <in-source> --dst <out-variant>");
      std::println(
         "   Same as above, but the recompiled game variant is saved to <out-variant> \n"
         "   (if and only if recompilation succeeds).\n"
         "\n"
      );
      std::println("--headless <in-variant> [operations...]");
      std::println(
         "   Loads the game variant (a .bin file, or a bare .mglo file), and runs any \n"
         "   combination of the following operations, in this order:\n"
         "\n"
         "   --import-json <in-json>     Applies settings from a JSON file (any subset of \n"
         "                               the keys that --export-json writes). May be \n"
         "                               given more than once; files apply in order. \n"
         "                               // and /* */ comments and trailing commas \n"
         "                               are allowed.\n"
         "   --recompile <in-source>     Compiles Megalo source into the variant. When \n"
         "                               combined with --import-json, the old script is \n"
         "                               cleared first, so that settings it used can be \n"
         "                               replaced.\n"
         "   --export-json <out-json>    Writes all non-script settings as JSON.\n"
         "   --decompile <out-source>    Writes the variant's script as Megalo source.\n"
         "   --dst <out-variant>         Saves the result. May be given more than once. A \n"
         "                               path ending in .mglo saves a bare .mglo file, as \n"
         "                               used by MCC's hot reload feature.\n"
         "   --no-save                   Never save (e.g. to check that a script compiles).\n"
         "   --hot-reload                Sends the result to MCC's hot reload folder, so \n"
         "                               that it can be loaded into a running custom game \n"
         "                               from the pause menu. Offline use only: refused \n"
         "                               while MCC is running with Easy Anti-Cheat.\n"
         "   --inline-ifs <on|off>       Overrides the compiler's \"inline if-blocks\" \n"
         "                               option for this run (by default, the setting \n"
         "                               saved by the editor's Options window is used). \n"
         "                               It changes the compiled output.\n"
         "   --report <out-json>         Writes a machine-readable report of the run: load \n"
         "                               warnings, import errors, compiler messages with \n"
         "                               line/column, file space used, and files written.\n"
         "\n"
         "   If the variant was modified and no --dst is given, the input file is \n"
         "   overwritten. Nothing is saved if any operation fails.\n"
         "\n"
      );
      std::println("--describe-json [<out-json>]");
      std::println(
         "   Writes a description of every key that --export-json can produce (types, \n"
         "   ranges, allowed names), to the given file or to the console.\n"
         "\n"
      );
   }
}
