#pragma once
#include <filesystem>
#include <optional>
#include <vector>

namespace rvt {
   struct command_line_params {
      command_line_params() {}
      command_line_params(int argc, char* argv[]);

      bool has_error = false;
      bool headless  = false;
      bool help      = false;
      struct {
         bool enabled = false;
         std::filesystem::path output; // if not specified, print to stdout
      } describe_json;
      struct {
         std::filesystem::path input;
         std::vector<std::filesystem::path> outputs; // if none are specified and the variant was modified, overwrite the input
      } game_variant;
      std::vector<std::filesystem::path> import_json; // applied in order
      std::filesystem::path megalo_source;            // --recompile
      std::filesystem::path export_json;
      std::filesystem::path decompile_output;
      std::filesystem::path report;                   // machine-readable summary of the run, as JSON
      bool no_save = false;
      bool hot_reload = false;                        // send the result to MCC's hot reload folder
      std::optional<bool> inline_ifs;                 // overrides the "inline if-blocks" compiler setting from the INI

      // Operations run in this order: load; import JSON; recompile; export JSON; decompile; save; hot reload.
      inline bool modifies_variant() const noexcept {
         return !this->megalo_source.empty() || !this->import_json.empty();
      }
      inline bool has_operation() const noexcept {
         return this->modifies_variant() || !this->export_json.empty() || !this->decompile_output.empty() || !this->game_variant.outputs.empty() || this->hot_reload;
      }
   };

   extern void print_cli_help();
}
