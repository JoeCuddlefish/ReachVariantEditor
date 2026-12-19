#include "./headless.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <print>
#include <QDataStream>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include "./cli.h"
#include "./editor_state.h"
#include "./game_variants/base.h"
#include "./game_variants/io_process.h"
#include "./game_variants/warnings.h"
#include "./game_variants/types/multiplayer.h"
#include "./game_variants/components/megalo/compiler/compiler.h"
#include "./game_variants/components/megalo/decompiler/decompiler.h"
#include "./game_variants/components/megalo/limits.h"
#include "./json/variant_json.h"
#include "./services/hot_reload.h"
#include "./services/ini.h"

namespace rvt::headless {
   namespace {
      //
      // Summary of the run, written as JSON if --report is given. Meant for tools that drive
      // RVT (e.g. scripts or AI agents), which shouldn't have to parse console output.
      //
      QJsonObject report;

      QString to_qstring(const std::filesystem::path& p) {
         return QString::fromStdWString(p.wstring());
      }

      void fail(const char* stage, const QString& message) {
         report["ok"] = false;
         if (!report.contains("failed_stage"))
            report["failed_stage"] = stage;
         QJsonArray errors = report["errors"].toArray();
         errors.append(message);
         report["errors"] = errors;
         std::println(stderr, "{}", message.toStdString());
      }

      bool write_text_file(const std::filesystem::path& path, const QByteArray& content, const char* stage) {
         QSaveFile file(to_qstring(path));
         if (!file.open(QIODevice::WriteOnly)) {
            fail(stage, QString("Unable to open %1 for writing: %2").arg(to_qstring(path), file.errorString()));
            return false;
         }
         file.write(content);
         if (!file.commit()) {
            fail(stage, QString("Unable to write %1: %2").arg(to_qstring(path), file.errorString()));
            return false;
         }
         return true;
      }

      bool read_file(const std::filesystem::path& path, QByteArray& out, const char* stage, const char* what) {
         QFile file(to_qstring(path));
         if (!file.open(QIODevice::ReadOnly)) {
            fail(stage, QString("Failed to open the %1 (%2): %3").arg(what, to_qstring(path), file.errorString()));
            return false;
         }
         out = file.readAll();
         return true;
      }

      void write_report(const command_line_params& params) {
         if (params.report.empty())
            return;
         if (!report.contains("ok"))
            report["ok"] = true;
         QFile file(to_qstring(params.report));
         if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            std::println(stderr, "Unable to write the report file: {}", file.errorString().toStdString());
            return;
         }
         file.write(QJsonDocument(report).toJson(QJsonDocument::Indented));
      }

      QJsonArray log_entries(const std::vector<Megalo::Compiler::LogEntry>& list) {
         QJsonArray out;
         for (auto& item : list) {
            QJsonObject o;
            o["line"]    = (int)item.pos.line;
            o["col"]     = (int)item.pos.col();
            o["message"] = item.text;
            out.append(o);
         }
         return out;
      }

      // Compiles the code into the loaded variant. If (quiet), nothing is logged; this is
      // used to clear the existing script before a JSON import.
      bool compile(GameVariantDataMultiplayer& mp, const QString& code, bool quiet) {
         Megalo::Compiler compiler(mp);
         compiler.parse(code);

         if (!quiet) {
            for (auto& item : compiler.get_fatal_errors())
               std::println("[FATAL] Line {} Col {}: {}", item.pos.line, item.pos.col(), item.text.toStdString());
            for (auto& item : compiler.get_non_fatal_errors())
               std::println("[ERROR] Line {} Col {}: {}", item.pos.line, item.pos.col(), item.text.toStdString());
            for (auto& item : compiler.get_warnings())
               std::println("[WARN:] Line {} Col {}: {}", item.pos.line, item.pos.col(), item.text.toStdString());
            for (auto& item : compiler.get_notices())
               std::println("[NOTE:] Line {} Col {}: {}", item.pos.line, item.pos.col(), item.text.toStdString());

            QJsonObject o;
            o["fatal"]    = log_entries(compiler.get_fatal_errors());
            o["errors"]   = log_entries(compiler.get_non_fatal_errors());
            o["warnings"] = log_entries(compiler.get_warnings());
            o["notices"]  = log_entries(compiler.get_notices());
            o["success"]  = !compiler.has_errors();
            o["inline_ifs"] = ReachINI::Compiler::bInlineIfs.current.b;
            report["compile"] = o;
         }

         if (compiler.has_errors()) {
            if (!quiet)
               fail("compile", "Compilation failed.");
            return false;
         }

         {
            auto& list = compiler.get_unresolved_string_references();
            if (!list.empty()) {
               if (!quiet)
                  std::println("Creating {} new strings.", list.size());
               QJsonArray created;
               for (auto& item : list)
                  item.pending.action = Megalo::Compiler::unresolved_string_pending_action::create;
               for (auto& key : list.uniqueKeys())
                  created.append(key);
               compiler.handle_unresolved_string_references();
               if (!quiet) {
                  auto o = report["compile"].toObject();
                  o["created_strings"] = created;
                  report["compile"] = o;
               }
            }
         }
         compiler.apply();
         return true;
      }

      void report_size(GameVariant& variant) {
         auto* mp = variant.get_multiplayer_data();
         if (!mp)
            return;
         auto size = mp->get_size_data();
         QJsonObject o;
         o["bits_used"]      = (double)size.total_bits();
         o["bits_available"] = (double)size.bits.maximum;
         o["percent_used"]   = std::round(1000.0 * size.total_bits() / size.bits.maximum) / 10.0;
         QJsonObject counts;
         auto count = [&counts](const char* key, size_t used, size_t max) {
            counts[key] = QJsonObject{ { "used", (double)used }, { "max", (double)max } };
         };
         count("triggers",       size.counts.triggers,       Megalo::Limits::max_triggers);
         count("conditions",     size.counts.conditions,     Megalo::Limits::max_conditions);
         count("actions",        size.counts.actions,        Megalo::Limits::max_actions);
         count("strings",        size.counts.strings,        Megalo::Limits::max_variant_strings);
         count("script_options", size.counts.script_options, Megalo::Limits::max_script_options);
         count("script_traits",  size.counts.script_traits,  Megalo::Limits::max_script_traits);
         count("script_stats",   size.counts.script_stats,   Megalo::Limits::max_script_stats);
         count("script_widgets", size.counts.script_widgets, Megalo::Limits::max_script_widgets);
         count("forge_labels",   size.counts.forge_labels,   Megalo::Limits::max_script_labels);
         o["counts"] = counts;
         report["size"] = o;
      }
   }

   extern bool load_game_variant(const std::filesystem::path& path) {
      auto& editor  = ReachEditorState::get();
      auto* variant = new GameVariant;
      {
         auto    w_path = path.wstring();
         QString q_path = QString::fromStdWString(w_path);
         QByteArray buffer;
         if (!read_file(path, buffer, "load", "game variant")) {
            delete variant;
            return false;
         }
         bool success;
         if (q_path.endsWith(".mglo", Qt::CaseInsensitive)) {
            success = variant->read_mglo(buffer.data(), buffer.size());
         } else {
            success = variant->read(buffer.data(), buffer.size());
         }
         if (!success) {
            delete variant;
            fail("load", QString("Failed to load the game variant (%1): the file is not a valid game variant, or uses unsupported features.").arg(q_path));
            return false;
         }
         {
            auto& log = GameEngineVariantLoadWarningLog::get();
            QJsonArray warnings;
            if (!log.warnings.empty()) {
               std::println("The following warnings were encountered:\n");
               for (auto& warning : log.warnings) {
                  std::println(" - {}", warning.toStdString());
                  warnings.append(warning);
               }
            }
            report["load_warnings"] = warnings;
         }

         editor.takeVariant(variant, w_path.c_str());
         return true;
      }
   }

   extern bool recompile(const command_line_params& params) {
      if (params.megalo_source.empty()) {
         fail("compile", "No Megalo source file specified.");
         return false;
      }
      QByteArray raw;
      if (!read_file(params.megalo_source, raw, "compile", "Megalo source file"))
         return false;
      QString code = QString::fromUtf8(raw);

      auto& editor  = ReachEditorState::get();
      auto* variant = editor.variant();
      assert(variant != nullptr);
      auto* mp = variant->get_multiplayer_data();
      if (!mp) {
         fail("compile", "This game variant is not a multiplayer variant, and so cannot have Megalo code.");
         return false;
      }
      if (params.inline_ifs.has_value())
         ReachINI::Compiler::bInlineIfs.current.b = *params.inline_ifs; // this run only; the INI file isn't saved
      return compile(*mp, code, false);
   }

   extern bool save_game_variant(const std::filesystem::path& path) {
      QString q_path = to_qstring(path);

      QSaveFile file(q_path);
      if (!file.open(QIODevice::WriteOnly)) {
         fail("save", QString("Unable to open destination file for writing: %1").arg(file.errorString()));
         return false;
      }

      GameVariantSaveProcess save_process;
      if (q_path.endsWith(".mglo", Qt::CaseInsensitive)) {
         save_process.set_flag(GameVariantSaveProcess::flag::save_bare_mglo);
      }

      ReachEditorState::get().variant()->write(save_process);
      if (save_process.variant_is_editor_only()) {
         fail("save", "The updated game variant exceeds Reach's file format limits. Refusing to save changes.");
         file.cancelWriting();
         return false;
      }

      QDataStream out(&file);
      out.setVersion(QDataStream::Qt_4_5);
      out.writeRawData((const char*)save_process.writer.bytes.data(), save_process.writer.bytes.get_bytespan());
      if (!file.commit()) {
         fail("save", QString("Unable to save %1: %2").arg(q_path, file.errorString()));
         return false;
      }

      QJsonArray saved = report["saved"].toArray();
      saved.append(q_path);
      report["saved"] = saved;
      std::println(stderr, "Updated game variant has been saved.");
      return true;
   }

   extern int describe_json(const command_line_params& params) {
      auto text = QJsonDocument(rvt::json::describe_schema()).toJson(QJsonDocument::Indented);
      if (params.describe_json.output.empty()) {
         fwrite(text.constData(), 1, text.size(), stdout);
         return 0;
      }
      return write_text_file(params.describe_json.output, text, "describe") ? 0 : 1;
   }

   extern int run(const command_line_params& params) {
      report = QJsonObject();
      report["input"] = to_qstring(params.game_variant.input);

      auto _run = [&params]() -> bool {
         if (!load_game_variant(params.game_variant.input))
            return false;
         auto* variant = ReachEditorState::get().variant();
         auto* mp      = variant->get_multiplayer_data();

         if (!params.import_json.empty()) {
            if (!mp) {
               fail("import", "JSON import is only supported for multiplayer and Forge variants.");
               return false;
            }
            if (!params.megalo_source.empty()) {
               //
               // The script is about to be replaced anyway. Clear it first, so that the
               // import can remove or reorder options, traits, strings, etc. that the old
               // script refers to.
               //
               if (!compile(*mp, QString(), true)) {
                  fail("import", "Failed to clear the existing script before importing.");
                  return false;
               }
            }
            QJsonArray errors;
            QJsonArray warnings;
            bool ok = true;
            for (auto& path : params.import_json) {
               QByteArray raw;
               if (!read_file(path, raw, "import", "JSON file"))
                  return false;
               QJsonParseError parse_error;
               auto doc = rvt::json::parse_document(raw, &parse_error); // comments and trailing commas allowed
               if (doc.isNull() || !doc.isObject()) {
                  QString msg = doc.isNull()
                     ? QString("%1: invalid JSON: %2").arg(to_qstring(path)).arg(rvt::json::describe_parse_error(raw, parse_error))
                     : QString("%1: expected a JSON object").arg(to_qstring(path));
                  errors.append(msg);
                  ok = false;
                  continue;
               }
               rvt::json::report rep;
               if (!rvt::json::import_variant(*variant, doc.object(), rep))
                  ok = false;
               for (auto& e : rep.errors)
                  errors.append(e);
               for (auto& w : rep.warnings)
                  warnings.append(w);
            }
            report["import"] = QJsonObject{ { "errors", errors }, { "warnings", warnings }, { "success", ok } };
            for (auto e : errors)
               std::println(stderr, "[IMPORT ERROR] {}", e.toString().toStdString());
            for (auto w : warnings)
               std::println("[IMPORT NOTE] {}", w.toString().toStdString());
            if (!ok) {
               fail("import", "The JSON import failed; nothing was saved.");
               return false;
            }
         }

         if (!params.megalo_source.empty()) {
            if (!recompile(params))
               return false;
         }

         if (!params.export_json.empty()) {
            QJsonObject out;
            rvt::json::report rep;
            if (!rvt::json::export_variant(*variant, out, rep)) {
               for (auto& e : rep.errors)
                  fail("export", e);
               return false;
            }
            if (!write_text_file(params.export_json, QJsonDocument(out).toJson(QJsonDocument::Indented), "export"))
               return false;
            report["exported_json"] = to_qstring(params.export_json);
         }

         if (!params.decompile_output.empty()) {
            if (!mp) {
               fail("decompile", "Only multiplayer and Forge variants have scripts to decompile.");
               return false;
            }
            Megalo::Decompiler decompiler(*variant);
            decompiler.decompile();
            if (!write_text_file(params.decompile_output, decompiler.current_content.toUtf8(), "decompile"))
               return false;
            report["decompiled"] = to_qstring(params.decompile_output);
         }

         if (!params.no_save) {
            std::vector<std::filesystem::path> outputs = params.game_variant.outputs;
            if (outputs.empty() && params.modifies_variant())
               outputs.push_back(params.game_variant.input);
            for (auto& path : outputs)
               if (!save_game_variant(path))
                  return false;
         }

         if (params.hot_reload) {
            auto result = rvt::hot_reload::send(*variant);
            report["hot_reload"] = QJsonObject{
               { "success",     result.success },
               { "path",        result.path },
               { "mcc_running", result.mcc_running },
               { "error",       result.error },
            };
            if (!result.success) {
               fail("hot_reload", result.error);
               return false;
            }
            std::println("Sent to MCC's hot reload folder: {}", result.path.toStdString());
            std::println("{}", rvt::hot_reload::in_game_instructions().toStdString());
         }
         report_size(*variant);
         return true;
      };

      bool ok = _run();
      if (ok)
         report["ok"] = true;
      write_report(params);
      return ok ? 0 : 1;
   }
}
