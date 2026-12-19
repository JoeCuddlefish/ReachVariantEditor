#pragma once
#include <QJsonObject>
#include <QString>
#include <QStringList>

class GameVariant;

//
// JSON import/export for game variant settings.
//
// Everything that the GUI can edit outside of the script code itself -- metadata, all
// Custom Game options, player traits, loadouts, teams, option visibility, Title Update
// settings, scripted options/traits/stats/widgets, Forge labels, map permissions, player
// rating parameters, the string table, and the raw file headers -- can be exported to a
// JSON object and imported back. A full export followed by an import into any other
// multiplayer or Forge variant reproduces the original settings exactly; script code is
// carried separately, as Megalo source (see the --decompile and --recompile commands).
//
// Import uses "patch" semantics: only the keys present in the JSON are changed, so a
// small object like { "general": { "score_to_win": 50 } } is a valid import. Unknown
// keys, wrongly-typed values, and out-of-range values are reported as errors (with the
// path to the offending key) and cause the import to fail as a whole.
//
namespace rvt::json {
   constexpr int format_version = 1;

   struct report {
      QStringList errors;
      QStringList warnings;
      //
      inline bool ok() const noexcept { return this->errors.isEmpty(); }
   };

   // Returns false (and fills the report) if the variant can't be exported, e.g. because
   // it's a Firefight variant.
   extern bool export_variant(GameVariant&, QJsonObject& out, report&);

   // Applies the JSON to the variant. Returns false if any errors were found; in that case
   // the variant may have been partially modified, and should be discarded.
   extern bool import_variant(GameVariant&, const QJsonObject& in, report&);

   // Describes every key that export_variant can produce: its type, range or allowed
   // values, and (for arrays) item layout. Intended for tooling and AI agents.
   extern QJsonObject describe_schema();
}
