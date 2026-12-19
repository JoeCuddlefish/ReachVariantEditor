#include "hot_reload.h"
#include <QDir>
#include <QFileInfo>
#include <QObject>
#include <QSaveFile>
#include "../game_variants/base.h"
#include "../game_variants/io_process.h"
#include <Windows.h>
#include <TlHelp32.h>
#include "../helpers/intrusive_windows_defines.h"

namespace {
   //
   // Universal Gametype Editor converts a *.bin to a *.mglo by taking a fixed-size slice of the
   // file, which for a game variant of ReachVariantTool's usual size (21289 bytes) is 19222 bytes.
   // ReachVariantTool's own bare *.mglo output is byte-for-byte the start of that slice, and the
   // rest is zeroes, so we pad with zeroes to the same size: that's what MCC is known to accept.
   // Unlike the fixed slice, we never cut data off when a variant's data is longer than that.
   //
   constexpr qsizetype ce_uge_mglo_size = 19222;

   struct process_state {
      bool mcc        = false;
      bool anti_cheat = false;
   };
   process_state _scan_processes() {
      process_state out;
      HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
      if (snapshot == INVALID_HANDLE_VALUE)
         return out;
      PROCESSENTRY32W entry;
      entry.dwSize = sizeof(entry);
      if (Process32FirstW(snapshot, &entry)) {
         do {
            auto name = QString::fromWCharArray(entry.szExeFile);
            if (name.compare("MCC-Win64-Shipping.exe", Qt::CaseInsensitive) == 0)
               out.mcc = true;
            else if (name.compare("EasyAntiCheat.exe", Qt::CaseInsensitive) == 0 || name.compare("EasyAntiCheat_EOS.exe", Qt::CaseInsensitive) == 0)
               out.anti_cheat = true;
         } while (Process32NextW(snapshot, &entry));
      }
      CloseHandle(snapshot);
      return out;
   }
}

namespace rvt::hot_reload {
   extern QString target_path() {
      auto profile = qEnvironmentVariable("USERPROFILE");
      if (profile.isEmpty())
         profile = QDir::homePath();
      return QDir(profile).filePath("AppData/LocalLow/MCC/Temporary/HaloReach/HotReload/.mglo");
   }

   extern bool can_send(const GameVariant& variant) {
      return variant.multiplayer.type == ReachGameEngine::multiplayer && variant.multiplayer.data != nullptr;
   }

   extern result send(GameVariant& variant) {
      result r;
      r.path = target_path();
      if (!can_send(variant)) {
         r.error = QObject::tr("Only multiplayer game variants can be hot reloaded.");
         return r;
      }
      auto processes = _scan_processes();
      r.mcc_running = processes.mcc;
      if (processes.mcc && processes.anti_cheat) {
         r.error = QObject::tr("MCC is running with Easy Anti-Cheat. Hot reload is for offline play only: quit MCC, launch it with Easy Anti-Cheat disabled, and try again.");
         return r;
      }

      GameVariantSaveProcess save_process;
      save_process.set_flag(GameVariantSaveProcess::flag::save_bare_mglo);
      variant.write(save_process);
      if (save_process.variant_is_editor_only()) {
         r.error = QObject::tr("This game variant exceeds the limits of Halo: Reach's file format, so it can't be sent to the game.");
         return r;
      }
      QByteArray data((const char*)save_process.writer.bytes.data(), save_process.writer.bytes.get_bytespan());
      if (data.size() < ce_uge_mglo_size)
         data.append(QByteArray(ce_uge_mglo_size - data.size(), '\0'));

      QDir().mkpath(QFileInfo(r.path).absolutePath());
      QSaveFile file(r.path);
      if (!file.open(QIODevice::WriteOnly)) {
         r.error = QObject::tr("Unable to write %1: %2").arg(r.path, file.errorString());
         return r;
      }
      file.write(data);
      if (!file.commit()) {
         r.error = QObject::tr("Unable to write %1 (is it open in another program?): %2").arg(r.path, file.errorString());
         return r;
      }
      r.success = true;
      return r;
   }

   extern QString in_game_instructions() {
      return QObject::tr("In MCC (launched with Easy Anti-Cheat off), in a custom game using this game variant: open the pause menu, choose Hot Reload, and press OK.");
   }
}
