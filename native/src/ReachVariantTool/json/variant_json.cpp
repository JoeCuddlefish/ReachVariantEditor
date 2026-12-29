#include "./variant_json.h"
#include <cmath>
#include <cstring>
#include <algorithm>
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QTimeZone>
#include "../game_variants/base.h"
#include "../game_variants/types/multiplayer.h"
#include "../game_variants/data/object_types.h"
#include "../helpers/bitwriter.h"
#include "../helpers/stream.h"
#include "../rvt_version_macros.h"

//
// Design notes:
//
// Each component of a game variant is described exactly once, by a function template of
// the form `template<class V> void visit_xyz(V&, Xyz&)`, which lists the component's
// JSON keys and the data members they map to. Three "visitor" classes give that list
// meaning: the exporter writes JSON, the importer reads JSON (validating as it goes), and
// the describer emits a schema. Because all three walk the same list, export, import, and
// documentation cannot drift apart.
//
// All data is serialized from its in-memory state. Where RVT transforms data at save time
// (e.g. disabled teams always being written with no initial designator), that transform
// applies equally to imported data, so export -> import -> save reproduces the same bytes.
//

namespace rvt::json {
   namespace {
      #pragma region Enum name tables
      struct enum_table {
         std::vector<std::pair<int64_t, QString>> entries;
         //
         const QString* name_of(int64_t v) const noexcept {
            for (auto& e : this->entries)
               if (e.first == v)
                  return &e.second;
            return nullptr;
         }
         bool value_of(const QString& name, int64_t& out) const noexcept {
            for (auto& e : this->entries) {
               if (e.second.compare(name, Qt::CaseInsensitive) == 0) {
                  out = e.first;
                  return true;
               }
            }
            return false;
         }
         QJsonArray names() const {
            QJsonArray out;
            QSet<QString> seen;
            for (auto& e : this->entries) {
               if (seen.contains(e.second))
                  continue;
               seen.insert(e.second);
               out.append(e.second);
            }
            return out;
         }
      };
      #define RVT_ENUM(id, ...) const enum_table& id() { static const enum_table t = { { __VA_ARGS__ } }; return t; }

      RVT_ENUM(E_ability, {-4, "random"}, {-3, "unchanged"}, {-2, "map_default"}, {-1, "none"}, {0, "sprint"}, {1, "jetpack"}, {2, "armor_lock"}, {3, "unused_power_fist"}, {4, "active_camo"}, {5, "unused_ammo_pack"}, {6, "unused_sensor_pack"}, {7, "hologram"}, {8, "evade"}, {9, "drop_shield"})
      RVT_ENUM(E_ability_usage, {0, "unchanged"}, {1, "disabled"}, {2, "not_with_objectives"}, {3, "enabled"})
      RVT_ENUM(E_active_camo, {0, "unchanged"}, {1, "off"}, {2, "worst"}, {3, "poor"}, {4, "good"}, {5, "best"})
      RVT_ENUM(E_aura, {0, "unchanged"}, {1, "none"}, {2, "team_primary"}, {3, "darken_armor"}, {4, "pastel_armor"}, {5, "unknown_5"}, {6, "unknown_6"})
      RVT_ENUM(E_bool_trait, {0, "unchanged"}, {1, "disabled"}, {2, "enabled"})
      RVT_ENUM(E_damage_multiplier, {0, "unchanged"}, {1, "0%"}, {2, "25%"}, {3, "50%"}, {4, "75%"}, {5, "90%"}, {6, "100%"}, {7, "110%"}, {8, "125%"}, {9, "150%"}, {10, "200%"}, {11, "300%"}, {12, "instant_kill"})
      RVT_ENUM(E_damage_resist, {0, "unchanged"}, {1, "10%"}, {2, "50%"}, {3, "90%"}, {4, "100%"}, {5, "110%"}, {6, "150%"}, {7, "200%"}, {8, "300%"}, {9, "500%"}, {10, "1000%"}, {11, "2000%"}, {12, "invulnerable"})
      RVT_ENUM(E_double_jump, {0, "unchanged"}, {1, "disabled"}, {2, "enabled"}, {3, "enabled_plus_lunge"})
      RVT_ENUM(E_forced_color, {0, "unchanged"}, {1, "none"}, {2, "red"}, {3, "blue"}, {4, "green"}, {5, "orange"}, {6, "purple"}, {7, "gold"}, {8, "brown"}, {9, "pink"}, {10, "white"}, {11, "black"}, {12, "zombie"}, {13, "alt_pink"})
      RVT_ENUM(E_grenade_count, {0, "unchanged"}, {1, "map_default"}, {2, "none"}, {3, "frag_1"}, {4, "frag_2"}, {5, "frag_3"}, {6, "frag_4"}, {7, "plasma_1"}, {8, "plasma_2"}, {9, "plasma_3"}, {10, "plasma_4"}, {11, "each_1"}, {12, "each_2"}, {13, "each_3"}, {14, "each_4"})
      RVT_ENUM(E_health_multiplier, {0, "unchanged"}, {1, "0%"}, {2, "100%"}, {3, "150%"}, {4, "200%"}, {5, "300%"}, {6, "400%"})
      RVT_ENUM(E_health_rate, {0, "unchanged"}, {1, "-25%"}, {2, "-10%"}, {3, "-5%"}, {4, "0%"}, {5, "50%"}, {6, "90%"}, {7, "100%"}, {8, "110%"}, {9, "200%"})
      RVT_ENUM(E_infinite_ammo, {0, "unchanged"}, {1, "disabled"}, {2, "enabled"}, {3, "bottomless"})
      RVT_ENUM(E_movement_speed, {0, "unchanged"}, {1, "0%"}, {2, "25%"}, {3, "50%"}, {4, "75%"}, {5, "90%"}, {6, "100%"}, {7, "110%"}, {8, "120%"}, {9, "130%"}, {10, "140%"}, {11, "150%"}, {12, "160%"}, {13, "170%"}, {14, "180%"}, {15, "190%"}, {16, "200%"}, {17, "300%"})
      RVT_ENUM(E_player_gravity, {0, "unchanged"}, {1, "50%"}, {2, "75%"}, {3, "100%"}, {4, "150%"}, {5, "200%"})
      RVT_ENUM(E_radar_range, {0, "unchanged"}, {1, "10m"}, {2, "15m"}, {3, "25m"}, {4, "50m"}, {5, "75m"}, {6, "100m"}, {7, "150m"})
      RVT_ENUM(E_radar_state, {0, "unchanged"}, {1, "off"}, {2, "allies"}, {3, "normal"}, {4, "enhanced"})
      RVT_ENUM(E_shield_multiplier, {0, "unchanged"}, {1, "0%"}, {2, "100%"}, {3, "150%"}, {4, "200%"}, {5, "300%"}, {6, "400%"})
      RVT_ENUM(E_shield_rate, {0, "unchanged"}, {1, "-25%"}, {2, "-10%"}, {3, "-5%"}, {4, "0%"}, {5, "10%"}, {6, "25%"}, {7, "50%"}, {8, "75%"}, {9, "90%"}, {10, "100%"}, {11, "110%"}, {12, "125%"}, {13, "150%"}, {14, "200%"})
      RVT_ENUM(E_vampirism, {0, "unchanged"}, {1, "0%"}, {2, "10%"}, {3, "25%"}, {4, "50%"}, {5, "100%"})
      RVT_ENUM(E_vehicle_usage, {0, "unchanged"}, {1, "none"}, {2, "passenger_only"}, {3, "driver_only"}, {4, "gunner_only"}, {5, "no_passenger"}, {6, "no_driver"}, {7, "no_gunner"}, {8, "full_use"})
      RVT_ENUM(E_visible_identity, {0, "unchanged"}, {1, "none"}, {2, "allies"}, {3, "everyone"})
      RVT_ENUM(E_weapon, {-4, "random"}, {-3, "unchanged"}, {-2, "map_default"}, {-1, "none"}, {0, "dmr"}, {1, "assault_rifle"}, {2, "plasma_pistol"}, {3, "spiker"}, {4, "energy_sword"}, {5, "magnum"}, {6, "needler"}, {7, "plasma_rifle"}, {8, "rocket_launcher"}, {9, "shotgun"}, {10, "sniper_rifle"}, {11, "spartan_laser"}, {12, "gravity_hammer"}, {13, "plasma_repeater"}, {14, "needle_rifle"}, {15, "focus_rifle"}, {16, "plasma_launcher"}, {17, "concussion_rifle"}, {18, "grenade_launcher"}, {19, "golf_club"}, {20, "fuel_rod_gun"}, {21, "machine_gun_turret"}, {22, "plasma_cannon"}, {23, "target_locator"})
      RVT_ENUM(E_weapon_set, {-3, "random"}, {-2, "map_default"}, {-1, "none"}, {0, "human"}, {1, "covenant"}, {2, "no_snipers"}, {3, "rocket_launchers"}, {4, "no_power_weapons"}, {5, "juggernaut"}, {6, "slayer_pro"}, {7, "rifles_only"}, {8, "mid_range_only"}, {9, "long_range_only"}, {10, "sniper_rifles"}, {11, "melee"}, {12, "energy_swords"}, {13, "gravity_hammers"}, {14, "mass_destruction"})
      RVT_ENUM(E_vehicle_set, {-2, "map_default"}, {0, "mongooses"}, {1, "warthogs"}, {2, "no_aircraft"}, {3, "only_aircraft"}, {4, "no_tanks"}, {5, "only_tanks"}, {6, "no_light_ground"}, {7, "only_light_ground"}, {8, "no_covenant"}, {9, "all_covenant"}, {10, "no_human"}, {11, "all_human"}, {12, "none"}, {13, "all"})
      RVT_ENUM(E_team_changes, {0, "disabled"}, {1, "enabled"}, {2, "balancing_only"})
      RVT_ENUM(E_team_scoring, {0, "sum"}, {1, "minimum"}, {2, "maximum"})
      RVT_ENUM(E_team_species, {0, "player_preference"}, {1, "all_spartans"}, {2, "all_elites"}, {3, "use_team_species"}, {4, "spartans_vs_elites"})
      RVT_ENUM(E_designator_switch, {0, "none"}, {1, "random"}, {2, "rotate"})
      RVT_ENUM(E_team_designator, {-1, "none"}, {0, "team_1"}, {1, "team_2"}, {2, "team_3"}, {3, "team_4"}, {4, "team_5"}, {5, "team_6"}, {6, "team_7"}, {7, "team_8"}, {8, "neutral"})
      RVT_ENUM(E_spartan_or_elite, {0, "spartan"}, {1, "elite"})
      RVT_ENUM(E_map_permission_type, {0, "only_these_maps"}, {1, "never_these_maps"})
      RVT_ENUM(E_stat_format, {0, "number"}, {1, "number_with_sign"}, {2, "percentage"}, {3, "time"})
      RVT_ENUM(E_stat_sort, {0, "ascending"}, {1, "ignored"}, {2, "descending"}, {3, "unused"})
      RVT_ENUM(E_stat_sort_format_1, {-1, "ascending"}, {0, "ignored"}, {1, "descending"}, {2, "obsolete_2"}, {3, "ascending"}) // one step off; see format_version
      RVT_ENUM(E_const_team, {-1, "none"}, {0, "team_1"}, {1, "team_2"}, {2, "team_3"}, {3, "team_4"}, {4, "team_5"}, {5, "team_6"}, {6, "team_7"}, {7, "team_8"}, {8, "neutral"})
      RVT_ENUM(E_content_type, {-1, "none"}, {0, "dlc"}, {1, "campaign_save"}, {2, "screenshot"}, {3, "film"}, {4, "film_clip"}, {5, "map_variant"}, {6, "game_variant"}, {7, "playlist"})
      RVT_ENUM(E_game_mode, {0, "none"}, {1, "campaign"}, {2, "firefight"}, {3, "matchmaking"}, {4, "forge"}, {5, "theater"})
      RVT_ENUM(E_unchanged_m1, {-1, "unchanged"})
      RVT_ENUM(E_loadout_name, {-1, "default"})
      RVT_ENUM(E_no_object_type, {-1, "none"})

      const enum_table& E_object_type() {
         static const enum_table t = []() {
            enum_table t;
            t.entries.emplace_back(-1, "none");
            auto& list = Megalo::enums::object_type;
            for (size_t i = 0; i < list.size(); ++i)
               t.entries.emplace_back((int64_t)i, QString::fromLatin1(list[(int)i].name.c_str()));
            return t;
         }();
         return t;
      }

      const char* const language_keys[reach::language_count] = {
         "english", "japanese", "german", "french", "spanish", "mexican", "italian", "korean",
         "chinese_traditional", "chinese_simplified", "portuguese", "polish",
      };
      #pragma endregion

      #pragma region bitnumber helpers
      template<int B, typename U, bool O, typename P, U A>
      std::pair<int64_t, int64_t> bitnumber_range(const cobb::bitnumber<B, U, O, P, A>&) {
         using I = cobb::strip_enum_t<U>;
         constexpr bool has_presence = !std::is_same_v<P, cobb::bitnumber_no_presence_bit>;
         constexpr bool as_signed    = std::is_signed_v<U> && !has_presence && !O; // mirrors bitnumber::write_as_signed
         int64_t lo;
         int64_t hi;
         if constexpr (as_signed) {
            lo = -(int64_t(1) << (B - 1));
            hi =  (int64_t(1) << (B - 1)) - 1;
         } else {
            lo = O ? -1 : 0;
            hi = (B >= 63 ? std::numeric_limits<int64_t>::max() : (int64_t)((uint64_t(1) << B) - 1)) - (O ? 1 : 0);
            if constexpr (std::is_signed_v<I> && B == sizeof(I) * 8)
               lo = std::numeric_limits<I>::min(); // value is truncated to B bits and re-read as I, so all of I round-trips
         }
         if (lo < (int64_t)std::numeric_limits<I>::min())
            lo = (int64_t)std::numeric_limits<I>::min();
         if constexpr (sizeof(I) < 8 || std::is_signed_v<I>) {
            if (hi > (int64_t)std::numeric_limits<I>::max())
               hi = (int64_t)std::numeric_limits<I>::max();
         }
         return { lo, hi };
      }

      // Authoritative validity test: encode the value exactly as the game variant would,
      // decode it again, and see whether we got the same value back.
      template<int B, typename U, bool O, typename P, U A>
      bool bitnumber_roundtrips(int64_t n) {
         using I  = cobb::strip_enum_t<U>;
         using BN = cobb::bitnumber<B, U, O, P, A>;
         if constexpr (std::is_unsigned_v<I> && sizeof(I) == 8) {
            return true; // every bit pattern is valid (values above INT64_MAX arrive here as negative numbers)
         } else {
            if (n < (int64_t)std::numeric_limits<I>::min() || n > (int64_t)std::numeric_limits<I>::max())
               return false;
         }
         BN v;
         v.value = (U)(I)n;
         cobb::bitwriter w;
         v.write(w);
         cobb::reader r(w.data(), w.get_bytespan());
         BN out;
         out.read(r.bits);
         return out.value == v.value;
      }

      QString utf16_to_qstring(const char16_t* s, size_t max) {
         size_t n = 0;
         while (n < max && s[n])
            ++n;
         return QString::fromUtf16(s, (qsizetype)n);
      }
      QString hex_bytes(const uint8_t* p, size_t n) {
         return QString::fromLatin1(QByteArray((const char*)p, (qsizetype)n).toHex());
      }
      QString hex_u64(uint64_t v) {
         return QString("0x%1").arg(v, 16, 16, QChar('0')).toUpper().replace("0X", "0x");
      }
      QString hex_u32(uint32_t v) {
         return QString("0x%1").arg(v, 8, 16, QChar('0')).toUpper().replace("0X", "0x");
      }
      QJsonValue float_to_json(float f) {
         if (std::isfinite(f))
            return (double)f;
         uint32_t bits;
         memcpy(&bits, &f, sizeof(bits));
         return hex_u32(bits); // JSON has no NaN/infinity; preserve the exact bits instead
      }
      #pragma endregion

      #pragma region Schema helpers
      QJsonObject schema_integer(int64_t lo, int64_t hi, const enum_table* e = nullptr, const char* note = nullptr) {
         QJsonObject o;
         o["type"] = e ? "integer_or_name" : "integer";
         o["min"]  = (double)lo;
         o["max"]  = (double)hi;
         if (e)
            o["names"] = e->names();
         if (note)
            o["description"] = note;
         return o;
      }
      QJsonObject schema_simple(const char* type, const char* note = nullptr) {
         QJsonObject o;
         o["type"] = type;
         if (note)
            o["description"] = note;
         return o;
      }
      QJsonObject schema_string(int max_length, const char* note = nullptr) {
         QJsonObject o = schema_simple("string", note);
         if (max_length > 0)
            o["max_length"] = max_length;
         return o;
      }
      QJsonObject schema_localized(const char* note = nullptr) {
         QJsonObject o = schema_simple("localized_string", note);
         QJsonArray langs;
         for (auto* l : language_keys)
            langs.append(l);
         o["format"] = "Either a plain string (all languages identical) or an object keyed by language; a null language value means the localization is absent from the file. When importing an object, missing languages copy the English value.";
         o["languages"] = langs;
         return o;
      }
      QJsonObject schema_strref(bool optional) {
         QJsonObject o = schema_simple("string_reference");
         o["format"] = "Index into script.strings, or a string (matched against English text; created at the end of the table if not found), or null.";
         if (optional)
            o["null_means"] = "no string";
         else
            o["null_means"] = "no string (saved as index 0)";
         return o;
      }
      #pragma endregion

      struct state {
         GameVariant& variant;
         GameVariantDataMultiplayer& mp;
         report& rep;
         //
         // Surplus strings are removed only after everything else has been imported, since 
         // until then, old options/traits/etc. may still refer to them. -1 means "nothing 
         // to remove".
         //
         int64_t string_truncate_to = -1;
         //
         // Whether the names of `sort_order` are those of format version 1.
         //
         bool format_1_stat_sort = false;
      };

      class importer;

      #pragma region exporter
      class exporter {
         public:
            static constexpr bool is_import   = false;
            static constexpr bool is_describe = false;
            //
            state&      st;
            QJsonObject obj;
            //
            exporter(state& s) : st(s) {}
            //
            template<int B, typename U, bool O, typename P, U A>
            void field(const char* key, cobb::bitnumber<B, U, O, P, A>& v, const enum_table* e = nullptr, const char* note = nullptr) {
               int64_t n = (int64_t)(cobb::strip_enum_t<U>)v.value;
               if (e)
                  if (auto* name = e->name_of(n)) {
                     this->obj[key] = *name;
                     return;
                  }
               if constexpr (std::is_unsigned_v<cobb::strip_enum_t<U>> && sizeof(U) == 8) {
                  this->obj[key] = hex_u64((uint64_t)v.value);
               } else {
                  this->obj[key] = (double)n;
               }
            }
            void field(const char* key, cobb::bitbool& v, const char* note = nullptr) { this->obj[key] = (bool)v; }
            void field(const char* key, bool& v, const char* note = nullptr) { this->obj[key] = v; }
            template<typename E> void plain_enum(const char* key, E& v, int bits, const enum_table& e, const char* note = nullptr) {
               int64_t n = (int64_t)(std::underlying_type_t<E>)v;
               if (auto* name = e.name_of(n))
                  this->obj[key] = *name;
               else
                  this->obj[key] = (double)n;
            }
            void f32(const char* key, float& v, float lo = -INFINITY, float hi = INFINITY, const char* note = nullptr) {
               this->obj[key] = float_to_json(v);
            }
            template<typename F> void flag(const char* key, F& flags, uint32_t mask, const char* note = nullptr) {
               this->obj[key] = ((uint32_t)flags.value & mask) != 0;
            }
            template<typename F> void flags_other(const char* key, F& flags, uint32_t known_mask) {
               uint32_t rest = (uint32_t)flags.value & ~known_mask;
               if (rest)
                  this->obj[key] = (double)rest;
            }
            template<typename Fn> void object(const char* key, Fn&& fn, const char* note = nullptr) {
               exporter sub(this->st);
               fn(sub);
               this->obj[key] = sub.obj;
            }
            template<typename Fn> void fixed_array(const char* key, size_t count, Fn&& fn, const char* note = nullptr) {
               QJsonArray arr;
               for (size_t i = 0; i < count; ++i) {
                  exporter sub(this->st);
                  fn(sub, i);
                  arr.append(sub.obj);
               }
               this->obj[key] = arr;
            }
            template<typename List, typename Fn> void indexed_list(const char* key, List& list, Fn&& fn, const char* note = nullptr) {
               QJsonArray arr;
               for (auto& item : list) {
                  exporter sub(this->st);
                  fn(sub, item);
                  arr.append(sub.obj);
               }
               this->obj[key] = arr;
            }
            template<typename ExportFn, typename ImportFn>
            void custom(const char* key, QJsonObject schema, ExportFn&& ex, ImportFn&&) {
               this->obj[key] = ex();
            }
            template<typename HasFn, typename ExportFn, typename ImportFn>
            void custom_optional(const char* key, QJsonObject schema, HasFn&& has, ExportFn&& ex, ImportFn&&) {
               if (has())
                  this->obj[key] = ex();
            }
      };
      #pragma endregion

      #pragma region importer
      class importer {
         public:
            static constexpr bool is_import   = true;
            static constexpr bool is_describe = false;
            //
            state&        st;
            QJsonObject   obj;
            QString       path;
            QSet<QString> asked; // all keys this level knows about
            QSet<QString> taken;
            QSet<QString> read_only; // keys that are accepted but ignored
            //
            importer(state& s, const QJsonObject& o, const QString& p) : st(s), obj(o), path(p) {}
            //
            QString key_path(const QString& key) const {
               return this->path.isEmpty() ? key : this->path + "." + key;
            }
            void error(const QString& p, const QString& msg) {
               this->st.rep.errors.push_back(QString("%1: %2").arg(p, msg));
            }
            void warning(const QString& p, const QString& msg) {
               this->st.rep.warnings.push_back(QString("%1: %2").arg(p, msg));
            }
            bool take(const char* key, QJsonValue& out) {
               QString k = QString::fromLatin1(key);
               this->asked.insert(k);
               auto it = this->obj.constFind(k);
               if (it == this->obj.constEnd())
                  return false;
               this->taken.insert(k);
               out = it.value();
               return true;
            }
            void accept_read_only(const char* key) {
               QString k = QString::fromLatin1(key);
               this->asked.insert(k);
               this->read_only.insert(k);
            }
            void finish() {
               for (auto it = this->obj.constBegin(); it != this->obj.constEnd(); ++it) {
                  QString k = it.key();
                  if (this->taken.contains(k) || this->read_only.contains(k))
                     continue;
                  if (k.startsWith("$")) // reserved for comments/metadata, e.g. "$comment"
                     continue;
                  QStringList valid = QStringList(this->asked.begin(), this->asked.end());
                  valid.sort();
                  this->error(this->key_path(k), QString("unknown key. Valid keys here: %1").arg(valid.join(", ")));
               }
            }
            //
            bool parse_integer(const QJsonValue& j, const QString& p, const enum_table* e, int64_t& out) {
               if (j.isDouble()) {
                  double d = j.toDouble();
                  if (!std::isfinite(d) || d != std::floor(d)) {
                     this->error(p, QString("expected an integer, got %1").arg(d));
                     return false;
                  }
                  if (std::fabs(d) > 9007199254740992.0) {
                     this->error(p, "integer too large to represent exactly in JSON; use a hex string like \"0x...\"");
                     return false;
                  }
                  out = (int64_t)d;
                  return true;
               }
               if (j.isString()) {
                  QString s = j.toString().trimmed();
                  if (e && e->value_of(s, out))
                     return true;
                  bool ok = false;
                  if (s.startsWith("0x", Qt::CaseInsensitive)) {
                     uint64_t u = s.mid(2).toULongLong(&ok, 16);
                     if (ok) {
                        out = (int64_t)u;
                        return true;
                     }
                  } else {
                     out = s.toLongLong(&ok, 10);
                     if (ok)
                        return true;
                  }
                  if (e)
                     this->error(p, QString("unknown value \"%1\". Allowed names: %2 (or an integer)").arg(s, QString::fromUtf8(QJsonDocument(e->names()).toJson(QJsonDocument::Compact))));
                  else
                     this->error(p, QString("expected an integer, got the string \"%1\"").arg(s));
                  return false;
               }
               this->error(p, QString("expected %1").arg(e ? "an integer or a name" : "an integer"));
               return false;
            }
            bool parse_bool(const QJsonValue& j, const QString& p, bool& out) {
               if (j.isBool()) {
                  out = j.toBool();
                  return true;
               }
               if (j.isDouble() && (j.toDouble() == 0 || j.toDouble() == 1)) {
                  out = j.toDouble() != 0;
                  return true;
               }
               this->error(p, "expected true or false");
               return false;
            }
            bool parse_string(const QJsonValue& j, const QString& p, QString& out, int max_length = -1) {
               if (!j.isString()) {
                  this->error(p, "expected a string");
                  return false;
               }
               out = j.toString();
               if (max_length >= 0 && out.size() > max_length) {
                  this->error(p, QString("string is %1 characters long; the maximum is %2").arg(out.size()).arg(max_length));
                  return false;
               }
               return true;
            }
            bool parse_float(const QJsonValue& j, const QString& p, float& out, float lo, float hi) {
               if (j.isString()) {
                  QString s = j.toString().trimmed();
                  bool ok = false;
                  if (s.startsWith("0x", Qt::CaseInsensitive)) {
                     uint32_t bits = s.mid(2).toUInt(&ok, 16);
                     if (ok) {
                        memcpy(&out, &bits, sizeof(out));
                        return true;
                     }
                  }
                  this->error(p, "expected a number (or a \"0x...\" string holding raw float bits)");
                  return false;
               }
               if (!j.isDouble()) {
                  this->error(p, "expected a number");
                  return false;
               }
               double d = j.toDouble();
               if (d < lo || d > hi) {
                  this->error(p, QString("value %1 is out of range (%2 to %3)").arg(d).arg(lo).arg(hi));
                  return false;
               }
               out = (float)d;
               return true;
            }
            //
            template<int B, typename U, bool O, typename P, U A>
            void field(const char* key, cobb::bitnumber<B, U, O, P, A>& v, const enum_table* e = nullptr, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               auto p = this->key_path(key);
               int64_t n;
               if (!this->parse_integer(j, p, e, n))
                  return;
               if (!bitnumber_roundtrips<B, U, O, P, A>(n)) {
                  auto range = bitnumber_range(v);
                  QString msg = QString("value %1 can't be stored in this field (valid range %2 to %3").arg(n).arg(range.first).arg(range.second);
                  if (e)
                     msg += QString("; names: %1").arg(QString::fromUtf8(QJsonDocument(e->names()).toJson(QJsonDocument::Compact)));
                  msg += ")";
                  this->error(p, msg);
                  return;
               }
               using I = cobb::strip_enum_t<U>;
               v.value = (U)(I)n;
            }
            void field(const char* key, cobb::bitbool& v, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               bool b;
               if (this->parse_bool(j, this->key_path(key), b))
                  v = b;
            }
            void field(const char* key, bool& v, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               bool b;
               if (this->parse_bool(j, this->key_path(key), b))
                  v = b;
            }
            template<typename E> void plain_enum(const char* key, E& v, int bits, const enum_table& e, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               auto p = this->key_path(key);
               int64_t n;
               if (!this->parse_integer(j, p, &e, n))
                  return;
               // These enums are written as (bits) unsigned bits; accept any value that survives that.
               int64_t mask = (int64_t(1) << bits) - 1;
               bool ok = (n & mask) == n || (n < 0 && e.name_of(n) != nullptr);
               if (!ok) {
                  this->error(p, QString("value %1 doesn't fit in %2 bits; names: %3").arg(n).arg(bits).arg(QString::fromUtf8(QJsonDocument(e.names()).toJson(QJsonDocument::Compact))));
                  return;
               }
               v = (E)(n & mask);
            }
            void f32(const char* key, float& v, float lo = -INFINITY, float hi = INFINITY, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               float f;
               if (this->parse_float(j, this->key_path(key), f, lo, hi))
                  v = f;
            }
            template<typename F> void flag(const char* key, F& flags, uint32_t mask, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               bool b;
               if (!this->parse_bool(j, this->key_path(key), b))
                  return;
               using T = typename F::underlying_type;
               uint32_t value = (uint32_t)flags.value;
               value = b ? (value | mask) : (value & ~mask);
               flags.value = (T)value;
            }
            template<typename F> void flags_other(const char* key, F& flags, uint32_t known_mask) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               auto p = this->key_path(key);
               int64_t n;
               if (!this->parse_integer(j, p, nullptr, n))
                  return;
               uint32_t all = F::bitcount >= 32 ? 0xFFFFFFFF : ((uint32_t(1) << F::bitcount) - 1);
               if (n < 0 || ((uint64_t)n & ~(uint64_t)(all & ~known_mask))) {
                  this->error(p, QString("may only contain bits that have no named key (mask %1)").arg(hex_u32(all & ~known_mask)));
                  return;
               }
               using T = typename F::underlying_type;
               flags.value = (T)(((uint32_t)flags.value & known_mask) | (uint32_t)n);
            }
            template<typename Fn> void object(const char* key, Fn&& fn, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               auto p = this->key_path(key);
               if (!j.isObject()) {
                  this->error(p, "expected an object");
                  return;
               }
               importer sub(this->st, j.toObject(), p);
               fn(sub);
               sub.finish();
            }
            template<typename Fn> void fixed_array(const char* key, size_t count, Fn&& fn, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               auto p = this->key_path(key);
               if (!j.isArray()) {
                  this->error(p, QString("expected an array of up to %1 objects").arg(count));
                  return;
               }
               auto arr = j.toArray();
               if ((size_t)arr.size() > count) {
                  this->error(p, QString("too many items (%1); this array has exactly %2").arg(arr.size()).arg(count));
                  return;
               }
               for (size_t i = 0; i < (size_t)arr.size(); ++i) {
                  auto ip = QString("%1[%2]").arg(p).arg(i);
                  auto item = arr[(qsizetype)i];
                  if (item.isNull()) // null = leave this item alone
                     continue;
                  if (!item.isObject()) {
                     this->error(ip, "expected an object (or null to leave the item unchanged)");
                     continue;
                  }
                  importer sub(this->st, item.toObject(), ip);
                  fn(sub, i);
                  sub.finish();
               }
            }
            //
            // Lists are updated in place, index by index: existing items are patched, new
            // items are appended, and surplus items are removed -- unless something (e.g.
            // the script) still refers to them.
            //
            template<typename List, typename Fn> void indexed_list(const char* key, List& list, Fn&& fn, const char* note = nullptr) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               auto p = this->key_path(key);
               if (!j.isArray()) {
                  this->error(p, "expected an array");
                  return;
               }
               auto arr = j.toArray();
               if ((size_t)arr.size() > List::max_count) {
                  this->error(p, QString("too many items (%1); the maximum is %2").arg(arr.size()).arg(List::max_count));
                  return;
               }
               size_t count = arr.size();
               while (list.size() < count) {
                  auto* item = list.emplace_back();
                  item->is_defined = true;
               }
               for (size_t i = 0; i < count; ++i) {
                  auto ip = QString("%1[%2]").arg(p).arg(i);
                  auto item = arr[(qsizetype)i];
                  if (!item.isObject()) {
                     this->error(ip, "expected an object");
                     continue;
                  }
                  importer sub(this->st, item.toObject(), ip);
                  fn(sub, list[i]);
                  sub.finish();
               }
               for (size_t i = list.size(); i > count; --i) {
                  auto& item = list[i - 1];
                  if (item.get_refcount()) {
                     this->error(QString("%1[%2]").arg(p).arg(i - 1), "can't remove this item, because it is still in use (e.g. by the script). Recompile the script without it first, or keep the item.");
                     return;
                  }
                  list.erase(i - 1);
               }
            }
            template<typename ExportFn, typename ImportFn>
            void custom(const char* key, QJsonObject schema, ExportFn&&, ImportFn&& im) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               im(j, *this, this->key_path(key));
            }
            template<typename HasFn, typename ExportFn, typename ImportFn>
            void custom_optional(const char* key, QJsonObject schema, HasFn&&, ExportFn&&, ImportFn&& im) {
               QJsonValue j;
               if (!this->take(key, j))
                  return;
               im(j, *this, this->key_path(key));
            }
      };
      #pragma endregion

      #pragma region describer
      class describer {
         public:
            static constexpr bool is_import   = false;
            static constexpr bool is_describe = true;
            //
            state&      st;
            QJsonObject props;
            //
            describer(state& s) : st(s) {}
            //
            QJsonObject as_object(const char* note = nullptr) const {
               QJsonObject o;
               o["type"] = "object";
               o["properties"] = this->props;
               if (note)
                  o["description"] = note;
               return o;
            }
            template<int B, typename U, bool O, typename P, U A>
            void field(const char* key, cobb::bitnumber<B, U, O, P, A>& v, const enum_table* e = nullptr, const char* note = nullptr) {
               auto range = bitnumber_range(v);
               if constexpr (std::is_unsigned_v<cobb::strip_enum_t<U>> && sizeof(U) == 8) {
                  this->props[key] = schema_simple("hex_uint64", note ? note : "64-bit value as a hex string, e.g. \"0x0123456789ABCDEF\"");
               } else {
                  this->props[key] = schema_integer(range.first, range.second, e, note);
               }
            }
            void field(const char* key, cobb::bitbool& v, const char* note = nullptr) { this->props[key] = schema_simple("boolean", note); }
            void field(const char* key, bool& v, const char* note = nullptr) { this->props[key] = schema_simple("boolean", note); }
            template<typename E> void plain_enum(const char* key, E& v, int bits, const enum_table& e, const char* note = nullptr) {
               this->props[key] = schema_integer(0, (int64_t(1) << bits) - 1, &e, note);
            }
            void f32(const char* key, float& v, float lo = -INFINITY, float hi = INFINITY, const char* note = nullptr) {
               QJsonObject o = schema_simple("number", note);
               if (std::isfinite(lo))
                  o["min"] = lo;
               if (std::isfinite(hi))
                  o["max"] = hi;
               this->props[key] = o;
            }
            template<typename F> void flag(const char* key, F& flags, uint32_t mask, const char* note = nullptr) {
               this->props[key] = schema_simple("boolean", note);
            }
            template<typename F> void flags_other(const char* key, F& flags, uint32_t known_mask) {
               this->props[key] = schema_simple("integer", "Raw value of flag bits that have no named key. Only exported when nonzero.");
            }
            template<typename Fn> void object(const char* key, Fn&& fn, const char* note = nullptr) {
               describer sub(this->st);
               fn(sub);
               this->props[key] = sub.as_object(note);
            }
            template<typename Fn> void fixed_array(const char* key, size_t count, Fn&& fn, const char* note = nullptr) {
               describer sub(this->st);
               fn(sub, 0);
               QJsonObject o;
               o["type"]   = "array";
               o["length"] = (int)count;
               o["items"]  = sub.as_object();
               o["import"] = "Up to `length` items; a null item leaves that item unchanged.";
               if (note)
                  o["description"] = note;
               this->props[key] = o;
            }
            template<typename List, typename Fn> void indexed_list(const char* key, List& list, Fn&& fn, const char* note = nullptr) {
               describer sub(this->st);
               std::remove_cvref_t<decltype(list[0])> dummy;
               fn(sub, dummy);
               QJsonObject o;
               o["type"]      = "array";
               o["max_items"] = (int)List::max_count;
               o["items"]     = sub.as_object();
               o["import"]    = "Replaces the list, index by index: existing items are patched in place, extra items are appended, and surplus items are removed (unless still in use by the script).";
               if (note)
                  o["description"] = note;
               this->props[key] = o;
            }
            template<typename ExportFn, typename ImportFn>
            void custom(const char* key, QJsonObject schema, ExportFn&&, ImportFn&&) {
               this->props[key] = schema;
            }
            template<typename HasFn, typename ExportFn, typename ImportFn>
            void custom_optional(const char* key, QJsonObject schema, HasFn&&, ExportFn&&, ImportFn&&) {
               schema["optional"] = "Only exported when it differs from the value it would otherwise inherit.";
               this->props[key] = schema;
            }
      };
      #pragma endregion

      #pragma region Localized strings
      // ReachStringTable::add_new leaves the new string's per-language offsets uninitialized, 
      // which makes it random whether an empty localization is saved as "absent" or as an 
      // empty string. Strings that we create are explicitly marked as present in all languages.
      ReachString* new_string(ReachStringTable& table) {
         auto* s = table.add_new();
         if (s)
            for (int i = 0; i < reach::language_count; ++i)
               s->set_localization_present((reach::language)i, true);
         return s;
      }
      QJsonValue export_localized(const ReachString& s) {
         bool all_same = true;
         auto& first = s.get_content(reach::language::english);
         for (int i = 0; i < reach::language_count; ++i) {
            auto l = (reach::language)i;
            if (!s.has_localization(l) || s.get_content(l) != first) {
               all_same = false;
               break;
            }
         }
         if (all_same)
            return QString::fromUtf8(first.c_str());
         QJsonObject o;
         for (int i = 0; i < reach::language_count; ++i) {
            auto l = (reach::language)i;
            if (s.has_localization(l))
               o[language_keys[i]] = QString::fromUtf8(s.get_content(l).c_str());
            else
               o[language_keys[i]] = QJsonValue::Null;
         }
         return o;
      }
      void import_localized(ReachString& s, const QJsonValue& j, importer& im, const QString& p) {
         if (j.isString()) {
            auto text = j.toString().toStdString();
            for (int i = 0; i < reach::language_count; ++i) {
               auto l = (reach::language)i;
               s.set_content(l, text);
               s.set_localization_present(l, true);
            }
            return;
         }
         if (!j.isObject()) {
            im.error(p, "expected a string, or an object keyed by language");
            return;
         }
         auto o = j.toObject();
         for (auto it = o.constBegin(); it != o.constEnd(); ++it) {
            bool known = false;
            for (auto* k : language_keys)
               if (it.key() == k)
                  known = true;
            if (!known && !it.key().startsWith("$")) {
               QStringList langs;
               for (auto* k : language_keys)
                  langs << k;
               im.error(p + "." + it.key(), QString("unknown language. Valid languages: %1").arg(langs.join(", ")));
            }
         }
         QJsonValue english = o.value("english");
         for (int i = 0; i < reach::language_count; ++i) {
            auto l = (reach::language)i;
            QJsonValue v;
            if (o.contains(language_keys[i]))
               v = o.value(language_keys[i]);
            else if (o.contains("english"))
               v = english;
            else
               continue;
            if (v.isNull()) {
               s.set_localization_present(l, false);
               continue;
            }
            if (!v.isString()) {
               im.error(p + "." + language_keys[i], "expected a string or null");
               continue;
            }
            s.set_content(l, v.toString().toStdString());
            s.set_localization_present(l, true);
         }
      }

      // For single-string tables: team names, and the variant's localized name/description/category.
      template<class V> void localized_table(V& v, const char* key, ReachStringTable& table, const char* note = nullptr) {
         v.custom(key, schema_localized(note),
            [&table]() -> QJsonValue {
               if (table.size() == 0)
                  return QJsonValue::Null;
               return export_localized(table.strings[0]);
            },
            [&table](const QJsonValue& j, importer& im, const QString& p) {
               if (j.isNull()) {
                  while (table.size())
                     table.remove(table.size() - 1);
                  return;
               }
               ReachString* s = table.get_entry(0);
               if (!s)
                  s = new_string(table);
               if (!s) {
                  im.error(p, "string table is full");
                  return;
               }
               import_localized(*s, j, im, p);
            }
         );
      }

      // References into the main (script) string table.
      template<class V> void strref(V& v, const char* key, MegaloStringRef& ref, bool optional) {
         auto& table = v.st.mp.scriptData.strings;
         v.custom(key, schema_strref(optional),
            [&ref]() -> QJsonValue {
               if (!ref)
                  return QJsonValue::Null;
               return (double)ref->index;
            },
            [&ref, &table](const QJsonValue& j, importer& im, const QString& p) {
               if (j.isNull()) {
                  ref = nullptr;
                  return;
               }
               if (j.isDouble()) {
                  int64_t n;
                  if (!im.parse_integer(j, p, nullptr, n))
                     return;
                  auto* s = n >= 0 ? table.get_entry((size_t)n) : nullptr;
                  if (!s) {
                     im.error(p, QString("string index %1 is out of range (the table has %2 strings)").arg(n).arg(table.size()));
                     return;
                  }
                  ref = s;
                  return;
               }
               if (j.isString()) {
                  auto text = j.toString();
                  bool multiple = false;
                  if (auto* s = table.lookup(text, multiple)) {
                     ref = s;
                     return;
                  }
                  ReachString* s = nullptr;
                  auto& pending = im.st.string_truncate_to;
                  if (pending >= 0 && (size_t)pending < table.size() && !table.strings[(size_t)pending].get_refcount()) {
                     //
                     // The strings array set the table's length; put the new string in the 
                     // first slot past that length, so it survives the truncation.
                     //
                     s = &table.strings[(size_t)pending];
                     ++pending;
                  } else {
                     s = new_string(table);
                  }
                  if (!s) {
                     im.error(p, "the string table is full (112 strings); can't create a new string");
                     return;
                  }
                  auto utf8 = text.toStdString();
                  for (int i = 0; i < reach::language_count; ++i) {
                     s->set_content((reach::language)i, utf8);
                     s->set_localization_present((reach::language)i, true);
                  }
                  im.warning(p, QString("created new string #%1 \"%2\"").arg(s->index).arg(text));
                  ref = s;
                  return;
               }
               im.error(p, "expected a string index, a string, or null");
            }
         );
      }
      #pragma endregion

      template<typename Bitset>
      QJsonArray bitset_to_json(const Bitset& b, const enum_table* names = nullptr) {
         QJsonArray out;
         for (int i = 0; i < Bitset::flag_count; ++i) {
            if (!b.bits.test(i))
               continue;
            if (names)
               if (auto* n = names->name_of(i)) {
                  out.append(*n);
                  continue;
               }
            out.append(i);
         }
         return out;
      }
      template<typename Bitset>
      void bitset_from_json(Bitset& b, const QJsonValue& j, importer& im, const QString& p, const enum_table* names = nullptr) {
         if (!j.isArray()) {
            im.error(p, "expected an array of indices");
            return;
         }
         Bitset result;
         auto arr = j.toArray();
         for (qsizetype i = 0; i < arr.size(); ++i) {
            auto ip = QString("%1[%2]").arg(p).arg(i);
            int64_t n;
            if (!im.parse_integer(arr[i], ip, names, n))
               continue;
            if (n < 0 || n >= Bitset::flag_count) {
               im.error(ip, QString("index %1 is out of range (0 to %2)").arg(n).arg(Bitset::flag_count - 1));
               continue;
            }
            result.bits.set((uint32_t)n);
         }
         b.bits.clear();
         for (int i = 0; i < Bitset::flag_count; ++i)
            if (result.bits.test(i))
               b.bits.set(i);
      }
      template<typename Bitset>
      QJsonObject schema_bitset(const char* note, const enum_table* names = nullptr) {
         QJsonObject o = schema_simple("index_set", note);
         o["format"] = "Array of the indices whose bit is set; all other bits are cleared.";
         o["max_index"] = Bitset::flag_count - 1;
         if (names)
            o["names"] = names->names();
         return o;
      }

      // cobb::pointer_list::clear doesn't delete the entries it owns (only its destructor and 
      // erase do), so clearing an option's values directly would leak them, along with their 
      // string references.
      void clear_option_values(ReachMegaloOption& o) {
         for (auto* e : o.values)
            delete e;
         o.values.clear();
      }

      #pragma region Component visitors
      template<class V> void visit_traits(V& v, ReachPlayerTraits& t) {
         v.object("defense", [&](V& v) {
            v.field("damage_resistance",        t.defense.damageResist,   &E_damage_resist());
            v.field("health_multiplier",        t.defense.healthMult,     &E_health_multiplier());
            v.field("health_recharge_rate",     t.defense.healthRate,     &E_health_rate());
            v.field("shield_multiplier",        t.defense.shieldMult,     &E_shield_multiplier());
            v.field("shield_recharge_rate",     t.defense.shieldRate,     &E_shield_rate());
            v.field("overshield_recharge_rate", t.defense.overshieldRate, &E_shield_rate());
            v.field("headshot_immunity",        t.defense.headshotImmune, &E_bool_trait());
            v.field("shield_vampirism",         t.defense.vampirism,      &E_vampirism());
            v.field("assassination_immunity",   t.defense.assassinImmune, &E_bool_trait());
            v.field("cannot_die_from_damage",   t.defense.cannotDieFromDamage, &E_bool_trait());
         });
         v.object("offense", [&](V& v) {
            v.field("damage_multiplier",       t.offense.damageMult,      &E_damage_multiplier());
            v.field("melee_damage_multiplier", t.offense.meleeMult,       &E_damage_multiplier());
            v.field("primary_weapon",          t.offense.weaponPrimary,   &E_weapon());
            v.field("secondary_weapon",        t.offense.weaponSecondary, &E_weapon());
            v.field("grenade_count",           t.offense.grenadeCount,    &E_grenade_count());
            v.field("infinite_ammo",           t.offense.infiniteAmmo,    &E_infinite_ammo());
            v.field("grenade_regeneration",    t.offense.grenadeRegen,    &E_bool_trait());
            v.field("weapon_pickup",           t.offense.weaponPickup,    &E_bool_trait());
            v.field("ability_usage",           t.offense.abilityUsage,    &E_ability_usage());
            v.field("abilities_drop_on_death", t.offense.abilitiesDropOnDeath, &E_bool_trait());
            v.field("infinite_ability",        t.offense.infiniteAbility, &E_bool_trait());
            v.field("armor_ability",           t.offense.ability,         &E_ability());
         });
         v.object("movement", [&](V& v) {
            v.field("movement_speed", t.movement.speed,        &E_movement_speed());
            v.field("player_gravity", t.movement.gravity,      &E_player_gravity());
            v.field("vehicle_use",    t.movement.vehicleUsage, &E_vehicle_usage());
            v.field("double_jump",    t.movement.doubleJump,   &E_double_jump(), "Unused by the game.");
            v.field("jump_height",    t.movement.jumpHeight,   &E_unchanged_m1(), "Percentage, or \"unchanged\".");
         });
         v.object("appearance", [&](V& v) {
            v.field("active_camo",  t.appearance.activeCamo,  &E_active_camo());
            v.field("waypoint",     t.appearance.waypoint,    &E_visible_identity());
            v.field("visible_name", t.appearance.visibleName, &E_visible_identity());
            v.field("aura",         t.appearance.aura,        &E_aura());
            v.field("forced_color", t.appearance.forcedColor, &E_forced_color());
         });
         v.object("sensors", [&](V& v) {
            v.field("radar_state", t.sensors.radarState, &E_radar_state());
            v.field("radar_range", t.sensors.radarRange, &E_radar_range());
            v.field("directional_damage_indicator", t.sensors.directionalDamageIndicator);
         });
      }

      template<class V> void visit_general(V& v, GameVariantDataMultiplayer& mp) {
         auto& g = mp.options.general;
         using F = ReachCGGeneralOptions::flags_t;
         v.field("score_to_win",      mp.scoreToWin);
         v.field("time_limit",        g.timeLimit,       nullptr, "Round time limit in minutes; 0 means no limit.");
         v.field("round_limit",       g.roundLimit);
         v.field("rounds_to_win",     g.roundsToWin);
         v.field("sudden_death_time", g.suddenDeathTime, nullptr, "Seconds; -1 means unlimited.");
         v.field("grace_period",      g.gracePeriod,     nullptr, "Seconds.");
         v.flag("teams_enabled",            g.flags, F::teams_enabled);
         v.flag("perfection_enabled",       g.flags, F::perfection_enabled);
         v.flag("new_round_resets_players", g.flags, F::new_round_resets_players);
         v.flag("new_round_resets_map",     g.flags, F::new_round_resets_map);
         v.field("fireteams_enabled", mp.fireteamsEnabled);
         v.field("symmetric",         mp.symmetric);
      }
      template<class V> void visit_respawn(V& v, ReachCGRespawnOptions& r) {
         using F = ReachCGRespawnOptions::flags_t;
         v.flag("sync_with_team",        r.flags, F::sync_with_team);
         v.flag("respawn_with_teammate", r.flags, F::respawn_with_teammate);
         v.flag("respawn_at_location",   r.flags, F::respawn_at_location);
         v.flag("respawn_on_kills",      r.flags, F::respawn_on_kills);
         v.field("lives_per_round",      r.livesPerRound,     nullptr, "0 means unlimited.");
         v.field("team_lives_per_round", r.teamLivesPerRound, nullptr, "0 means unlimited.");
         v.field("respawn_time",         r.respawnTime,       nullptr, "Seconds.");
         v.field("suicide_penalty",      r.suicidePenalty,    nullptr, "Seconds.");
         v.field("betrayal_penalty",     r.betrayalPenalty,   nullptr, "Seconds.");
         v.field("respawn_growth",       r.respawnGrowth,     nullptr, "Seconds.");
         v.field("loadout_camera_time",  r.loadoutCamTime,    nullptr, "Seconds.");
         v.field("respawn_traits_duration", r.traitsDuration, nullptr, "Seconds.");
         v.object("respawn_traits", [&](V& v) { visit_traits(v, r.traits); });
      }
      template<class V> void visit_social(V& v, ReachCGSocialOptions& s) {
         using F = ReachCGSocialOptions::flags_t;
         v.field("observers",    s.observers);
         v.field("team_changes", s.teamChanges, &E_team_changes());
         v.flag("friendly_fire",     s.flags, F::friendly_fire);
         v.flag("betrayal_booting",  s.flags, F::betrayal_booting);
         v.flag("proximity_voice",   s.flags, F::proximity_voice);
         v.flag("global_voice",      s.flags, F::global_voice, "Can players hear enemies on voice chat, regardless of distance?");
         v.flag("dead_player_voice", s.flags, F::dead_player_voice);
      }
      template<class V> void visit_map(V& v, ReachCGMapOptions& m) {
         using F = ReachCGMapOptions::flags_t;
         v.flag("grenades_on_map",         m.flags, F::grenades);
         v.flag("shortcuts",               m.flags, F::shortcuts);
         v.flag("abilities_on_map",        m.flags, F::abilities);
         v.flag("powerups_on_map",         m.flags, F::powerups);
         v.flag("turrets_on_map",          m.flags, F::turrets);
         v.flag("indestructible_vehicles", m.flags, F::indestructible_vehicles);
         v.field("weapon_set",  m.weaponSet,  &E_weapon_set());
         v.field("vehicle_set", m.vehicleSet, &E_vehicle_set());
         v.object("base_player_traits", [&](V& v) { visit_traits(v, m.baseTraits); });
         v.object("powerups", [&](V& v) {
            auto powerup = [&](const char* key, ReachPowerupData& p) {
               v.object(key, [&](V& v) {
                  v.field("duration", p.duration, nullptr, "Seconds.");
                  v.object("traits", [&](V& v) { visit_traits(v, p.traits); });
               });
            };
            powerup("red",    m.powerups.red);
            powerup("blue",   m.powerups.blue);
            powerup("yellow", m.powerups.yellow);
         });
      }
      template<class V> void visit_team(V& v, ReachCGTeamOptions& t) {
         using F = ReachTeamData::Flags;
         v.field("scoring",                t.scoring,              &E_team_scoring());
         v.field("species",                t.species,              &E_team_species());
         v.field("designator_switch_type", t.designatorSwitchType, &E_designator_switch());
         v.fixed_array("teams", 8, [&](V& v, size_t i) {
            auto& team = t.teams[i];
            v.flag("enabled",                  team.flags, F::enabled);
            v.flag("override_primary_color",   team.flags, F::override_color_primary);
            v.flag("override_secondary_color", team.flags, F::override_color_secondary);
            v.flag("override_text_color",      team.flags, F::override_color_text);
            localized_table(v, "name", team.name, "Team name; null for the default name.");
            v.field("initial_designator", team.initialDesignator, &E_team_designator(), "Saved as \"none\" if the team is disabled, and as \"neutral\" if enabled with no designator.");
            v.field("species",            team.spartanOrElite,    &E_spartan_or_elite());
            v.field("primary_color",      team.colorPrimary,      nullptr, "xRGB.");
            v.field("secondary_color",    team.colorSecondary,    nullptr, "xRGB.");
            v.field("text_color",         team.colorText,         nullptr, "Used as the UI background color.");
            v.field("fireteam_count",     team.fireteamCount);
         }, "Teams 1 through 8.");
      }
      template<class V> void visit_loadouts(V& v, ReachCGLoadoutOptions& l) {
         v.flag("spartan_loadouts_enabled", l.flags, 0x01);
         v.flag("elite_loadouts_enabled",   l.flags, 0x02);
         v.object("palettes", [&](V& v) {
            static const char* const names[6] = { "spartan_tier_1", "elite_tier_1", "spartan_tier_2", "elite_tier_2", "spartan_tier_3", "elite_tier_3" };
            for (int i = 0; i < 6; ++i) {
               auto& palette = l.palettes[i];
               v.fixed_array(names[i], 5, [&](V& v, size_t j) {
                  auto& lo = palette.loadouts[j];
                  v.field("visible",          lo.visible);
                  v.field("name",             lo.nameIndex,       &E_loadout_name(), "Index of a built-in loadout name, or \"default\".");
                  v.field("primary_weapon",   lo.weaponPrimary,   &E_weapon());
                  v.field("secondary_weapon", lo.weaponSecondary, &E_weapon());
                  v.field("armor_ability",    lo.ability,         &E_ability());
                  v.field("grenade_count",    lo.grenadeCount,    &E_grenade_count());
               });
            }
         });
      }
      template<class V> void visit_tu1(V& v, ReachGameVariantTU1Options& t) {
         using namespace ReachTU1Flags;
         constexpr uint32_t known = enable_bleed_through | armor_lock_cant_shed_stickies | armor_lock_can_be_stuck | enable_active_camo_modifiers | limit_sword_block_to_sword | enable_automatic_magnum;
         v.flag("enable_bleed_through",          t.flags, enable_bleed_through);
         v.flag("armor_lock_cant_shed_stickies", t.flags, armor_lock_cant_shed_stickies);
         v.flag("armor_lock_can_be_stuck",       t.flags, armor_lock_can_be_stuck);
         v.flag("enable_active_camo_modifiers",  t.flags, enable_active_camo_modifiers);
         v.flag("limit_sword_block_to_sword",    t.flags, limit_sword_block_to_sword);
         v.flag("enable_automatic_magnum",       t.flags, enable_automatic_magnum);
         v.flags_other("other_flag_bits",        t.flags, known);
         v.f32("precision_weapon_bloom",          t.precisionBloom,            0.0F,  2.0F);
         v.f32("armor_lock_damage_drain",         t.armorLockDamageDrain,      0.0F,  2.0F);
         v.f32("armor_lock_damage_drain_limit",   t.armorLockDamageDrainLimit, 0.0F,  2.0F);
         v.f32("active_camo_energy_curve_max",    t.activeCamoEnergyCurveMax,  0.0F,  2.0F);
         v.f32("active_camo_energy_curve_min",    t.activeCamoEnergyCurveMin,  0.0F,  2.0F);
         v.f32("magnum_damage",                   t.magnumDamage,              0.0F, 10.0F);
         v.f32("magnum_fire_delay",               t.magnumFireDelay,           0.0F, 10.0F);
      }
      template<class V> void visit_rating_params(V& v, ReachPlayerRatingParams& r) {
         static const char* const names[15] = {
            "rating_scale", "kill_weight", "assist_weight", "betrayal_weight", "death_weight", "normalize_by_max_kills",
            "base", "range", "loss_scalar", "custom_stat_0", "custom_stat_1", "custom_stat_2", "custom_stat_3",
            "expansion_0", "expansion_1",
         };
         for (int i = 0; i < 15; ++i)
            v.f32(names[i], r.values[i]);
         v.field("show_in_scoreboard", r.showInScoreboard);
      }

      template<class V> void visit_strings(V& v, ReachStringTable& table) {
         QJsonObject schema = schema_simple("array", "The script string table. Other settings refer to these strings by index.");
         schema["max_items"] = table.max_count;
         schema["items"]     = schema_localized();
         schema["import"]    = "Replaces the table, index by index. Surplus strings are removed only if nothing uses them.";
         v.custom("strings", schema,
            [&table]() -> QJsonValue {
               QJsonArray arr;
               for (auto& s : table.strings)
                  arr.append(export_localized(s));
               return arr;
            },
            [&table](const QJsonValue& j, importer& im, const QString& p) {
               if (!j.isArray()) {
                  im.error(p, "expected an array");
                  return;
               }
               auto arr = j.toArray();
               if (arr.size() > table.max_count) {
                  im.error(p, QString("too many strings (%1); the maximum is %2").arg(arr.size()).arg(table.max_count));
                  return;
               }
               size_t count = arr.size();
               for (size_t i = 0; i < count; ++i) {
                  auto* s = table.get_entry(i);
                  if (!s)
                     s = new_string(table);
                  import_localized(*s, arr[(qsizetype)i], im, QString("%1[%2]").arg(p).arg(i));
               }
               if (table.size() > count)
                  im.st.string_truncate_to = (int64_t)count; // see import_variant
            }
         );
      }

      template<class V> void visit_script(V& v, GameVariantDataMultiplayer& mp) {
         auto& sd = mp.scriptData;
         auto& sc = mp.scriptContent;
         visit_strings(v, sd.strings); // must come first: everything below can refer to strings
         v.object("metadata_strings", [&](V& v) {
            strref(v, "generic_name", mp.genericName, true);
            localized_table(v, "name",        mp.localizedName);
            localized_table(v, "description", mp.localizedDesc);
            localized_table(v, "category",    mp.localizedCategory);
         }, "The \"Metadata Strings\" page of the script editor.");
         v.indexed_list("options", sd.options, [&](V& v, ReachMegaloOption& o) {
            strref(v, "name",        o.name, false);
            strref(v, "description", o.desc, false);
            v.custom("type", [] { auto s = schema_simple("string"); s["names"] = QJsonArray{ "enum", "range" }; return s; }(),
               [&o]() -> QJsonValue { return o.isRange ? "range" : "enum"; },
               [&o](const QJsonValue& j, importer& im, const QString& p) {
                  QString t;
                  if (!im.parse_string(j, p, t))
                     return;
                  if (t != "range" && t != "enum") {
                     im.error(p, "expected \"enum\" or \"range\"");
                     return;
                  }
                  bool range = t == "range";
                  if (range == (bool)o.isRange)
                     return;
                  o.isRange = range;
                  //
                  // Drop the old representation: values that aren't saved shouldn't keep 
                  // strings marked as "in use".
                  //
                  if (range) {
                     clear_option_values(o);
                     o.defaultValueIndex = 0;
                     o.currentValueIndex = 0;
                     if (!o.rangeDefault) o.rangeDefault = new ReachMegaloOptionValueEntry;
                     if (!o.rangeMin)     o.rangeMin     = new ReachMegaloOptionValueEntry;
                     if (!o.rangeMax)     o.rangeMax     = new ReachMegaloOptionValueEntry;
                  } else {
                     delete o.rangeDefault;
                     delete o.rangeMin;
                     delete o.rangeMax;
                     o.rangeDefault = nullptr;
                     o.rangeMin     = nullptr;
                     o.rangeMax     = nullptr;
                     o.rangeCurrent = 0;
                  }
               }
            );
            // Enum options:
            v.custom("values", [] {
                  auto s = schema_simple("array", "For enum options: the selectable values (1 to 8).");
                  s["items"] = QJsonObject{ { "value", "integer -512..511" }, { "name", "string_reference" }, { "description", "string_reference" } };
                  return s;
               }(),
               [&o]() -> QJsonValue {
                  if (o.isRange)
                     return QJsonValue::Null;
                  QJsonArray arr;
                  for (auto* e : o.values) {
                     QJsonObject item;
                     item["value"]       = (double)(int16_t)e->value;
                     item["name"]        = e->name ? QJsonValue((double)e->name->index) : QJsonValue::Null;
                     item["description"] = e->desc ? QJsonValue((double)e->desc->index) : QJsonValue::Null;
                     arr.append(item);
                  }
                  return arr;
               },
               [&o](const QJsonValue& j, importer& im, const QString& p) {
                  if (j.isNull())
                     return;
                  if (!j.isArray()) {
                     im.error(p, "expected an array of values");
                     return;
                  }
                  auto arr = j.toArray();
                  if (arr.size() < 1 || arr.size() > Megalo::Limits::max_script_option_values) {
                     im.error(p, QString("an enum option must have 1 to %1 values").arg(Megalo::Limits::max_script_option_values));
                     return;
                  }
                  clear_option_values(o);
                  for (qsizetype i = 0; i < arr.size(); ++i) {
                     auto ip = QString("%1[%2]").arg(p).arg(i);
                     auto* e = o.values.emplace_back(new ReachMegaloOptionValueEntry);
                     if (!arr[i].isObject()) {
                        im.error(ip, "expected an object");
                        continue;
                     }
                     importer sub(im.st, arr[i].toObject(), ip);
                     sub.field("value", e->value);
                     strref(sub, "name",        e->name, false);
                     strref(sub, "description", e->desc, false);
                     sub.finish();
                  }
               }
            );
            v.field("default_index", o.defaultValueIndex, nullptr, "For enum options.");
            v.field("current_index", o.currentValueIndex, nullptr, "For enum options.");
            // Range options:
            v.custom("range", [] {
                  auto s = schema_simple("object", "For range options: integer values from -512 to 511.");
                  s["properties"] = QJsonObject{ { "default", "integer" }, { "min", "integer" }, { "max", "integer" }, { "current", "integer" } };
                  return s;
               }(),
               [&o]() -> QJsonValue {
                  if (!o.isRange)
                     return QJsonValue::Null;
                  QJsonObject r;
                  r["default"] = (o.rangeDefault ? (double)(int16_t)o.rangeDefault->value : 0.0);
                  r["min"]     = (o.rangeMin ? (double)(int16_t)o.rangeMin->value : 0.0);
                  r["max"]     = (o.rangeMax ? (double)(int16_t)o.rangeMax->value : 0.0);
                  r["current"] = (double)(int16_t)o.rangeCurrent;
                  return r;
               },
               [&o](const QJsonValue& j, importer& im, const QString& p) {
                  if (j.isNull())
                     return;
                  if (!j.isObject()) {
                     im.error(p, "expected an object");
                     return;
                  }
                  if (!o.isRange) {
                     im.error(p, "this is an enum option; set \"type\": \"range\" to make it a range option");
                     return;
                  }
                  importer sub(im.st, j.toObject(), p);
                  sub.field("default", o.rangeDefault->value);
                  sub.field("min",     o.rangeMin->value);
                  sub.field("max",     o.rangeMax->value);
                  sub.field("current", o.rangeCurrent);
                  sub.finish();
               }
            );
         }, "Scripted options (script_option[n]).");
         v.indexed_list("traits", sd.traits, [&](V& v, ReachMegaloPlayerTraits& t) {
            strref(v, "name",        t.name, false);
            strref(v, "description", t.desc, false);
            v.object("traits", [&](V& v) { visit_traits(v, t); });
         }, "Scripted player traits (script_traits[n]).");
         v.indexed_list("stats", sc.stats, [&](V& v, ReachMegaloGameStat& s) {
            strref(v, "name", s.name, false);
            v.plain_enum("format",     s.format,    2, E_stat_format());
            v.plain_enum("sort_order", s.sortOrder, 2, v.st.format_1_stat_sort ? E_stat_sort_format_1() : E_stat_sort(), "Named as on RVT's Scripted Stats page. Bungie's own scripts write -1 for ascending, 0 for ignored, and 1 for descending.");
            v.field("group_by_team", s.groupByTeam);
         }, "Scripted stats (script_stat[n]).");
         v.indexed_list("widgets", sc.widgets, [&](V& v, Megalo::HUDWidgetDeclaration& w) {
            v.field("position", w.position, nullptr, "0 to 11; higher values break the variant in MCC.");
         }, "Scripted HUD widgets (script_widget[n]).");
         v.indexed_list("forge_labels", sc.forgeLabels, [&](V& v, Megalo::ReachForgeLabel& l) {
            using F = Megalo::ReachForgeLabel::requirement_flags;
            strref(v, "name", l.name, true);
            v.flag("requires_object_type",   l.requirements, F::objects_of_type);
            v.flag("requires_assigned_team", l.requirements, F::assigned_team);
            v.flag("requires_number",        l.requirements, F::number);
            v.field("object_type",           l.requiredObjectType, &E_object_type());
            v.field("team",                  l.requiredTeam,       &E_const_team());
            v.field("number",                l.requiredNumber);
            v.field("map_must_have_at_least", l.mapMustHaveAtLeast);
         }, "Forge labels. The compiler also creates missing labels that the script uses.");
         v.custom("required_object_types", schema_bitset<ReachGameVariantUsedMPObjectTypeList>("Object types the map must load for this gametype.", &E_object_type()),
            [&sc]() -> QJsonValue { return bitset_to_json(sc.usedMPObjectTypes, &E_object_type()); },
            [&sc](const QJsonValue& j, importer& im, const QString& p) { bitset_from_json(sc.usedMPObjectTypes, j, im, p, &E_object_type()); }
         );
         v.object("map_permissions", [&](V& v) {
            auto& mp_perms = mp.mapPermissions;
            v.field("type", mp_perms.type, &E_map_permission_type());
            v.custom("map_ids", [] { auto s = schema_simple("array", "Map IDs (up to 32)."); s["items"] = "integer -32768..32767"; return s; }(),
               [&mp_perms]() -> QJsonValue {
                  QJsonArray arr;
                  for (auto id : mp_perms.mapIDs)
                     arr.append(id);
                  return arr;
               },
               [&mp_perms](const QJsonValue& j, importer& im, const QString& p) {
                  if (!j.isArray()) {
                     im.error(p, "expected an array of map IDs");
                     return;
                  }
                  auto arr = j.toArray();
                  if (arr.size() > ReachMapPermissions::max_count) {
                     im.error(p, QString("too many map IDs (%1); the maximum is %2").arg(arr.size()).arg(ReachMapPermissions::max_count));
                     return;
                  }
                  std::vector<int16_t> ids;
                  for (qsizetype i = 0; i < arr.size(); ++i) {
                     int64_t n;
                     auto ip = QString("%1[%2]").arg(p).arg(i);
                     if (!im.parse_integer(arr[i], ip, nullptr, n))
                        return;
                     if (n < -32768 || n > 65535) {
                        im.error(ip, "map IDs are 16-bit values");
                        return;
                     }
                     ids.push_back((int16_t)(uint16_t)n);
                  }
                  mp_perms.mapIDs = ids;
               }
            );
         });
         v.object("player_rating_params", [&](V& v) { visit_rating_params(v, mp.playerRatingParams); });
      }

      template<class V> void visit_option_visibility(V& v, GameVariantDataMultiplayer& mp) {
         auto& ot = mp.optionToggles;
         v.object("engine", [&](V& v) {
            auto toggles = [&](const char* key, auto& bitset, const char* note) {
               using T = std::remove_reference_t<decltype(bitset)>;
               v.custom(key, schema_bitset<T>(note),
                  [&bitset]() -> QJsonValue { return bitset_to_json(bitset); },
                  [&bitset](const QJsonValue& j, importer& im, const QString& p) { bitset_from_json(bitset, j, im, p); }
               );
            };
            toggles("disabled", ot.engine.disabled, "Indices of built-in options that are disabled (greyed out) in the lobby.");
            toggles("hidden",   ot.engine.hidden,   "Indices of built-in options that are hidden in the lobby.");
         });
         v.object("script", [&](V& v) {
            auto toggles = [&](const char* key, auto& bitset, const char* note) {
               using T = std::remove_reference_t<decltype(bitset)>;
               v.custom(key, schema_bitset<T>(note),
                  [&bitset]() -> QJsonValue { return bitset_to_json(bitset); },
                  [&bitset](const QJsonValue& j, importer& im, const QString& p) { bitset_from_json(bitset, j, im, p); }
               );
            };
            toggles("disabled", ot.megalo.disabled, "Indices of scripted options that are disabled in the lobby.");
            toggles("hidden",   ot.megalo.hidden,   "Indices of scripted options that are hidden in the lobby.");
         });
      }

      #pragma region Metadata and headers
      // True if a fixed-size buffer holds anything other than zeroes after its first terminator.
      template<typename C, size_t N> bool has_bytes_after_terminator(const C (&buf)[N]) {
         size_t i = 0;
         while (i < N && buf[i])
            ++i;
         for (; i < N; ++i)
            if (buf[i])
               return true;
         return false;
      }
      template<typename C, size_t N> bool import_raw_buffer(C (&buf)[N], const QJsonValue& j, importer& im, const QString& p) {
         auto b = QByteArray::fromHex(j.toString().toLatin1());
         if (!j.isString() || b.size() != (qsizetype)sizeof(buf)) {
            im.error(p, QString("expected a hex string of %1 bytes").arg(sizeof(buf)));
            return false;
         }
         memcpy(buf, b.constData(), sizeof(buf));
         return true;
      }

      QJsonObject export_author(const ReachContentAuthor& a) {
         QJsonObject o;
         o["name"]         = QString::fromLatin1(a.author, (qsizetype)strnlen(a.author, sizeof(a.author)));
         if (has_bytes_after_terminator(a.author))
            o["name_bytes"] = hex_bytes((const uint8_t*)a.author, sizeof(a.author)); // the content header stores the whole buffer
         o["timestamp"]    = (double)(uint64_t)a.timestamp;
         o["xuid"]         = hex_u64(a.xuid);
         o["is_online_id"] = (bool)a.isOnlineID;
         return o;
      }
      bool authors_equal(const ReachContentAuthor& a, const ReachContentAuthor& b) {
         return a.timestamp == b.timestamp && a.xuid == b.xuid && memcmp(a.author, b.author, sizeof(a.author)) == 0 && (bool)a.isOnlineID == (bool)b.isOnlineID;
      }
      QJsonObject schema_author() {
         QJsonObject o = schema_simple("object");
         o["properties"] = QJsonObject{
            { "name",         schema_string(15, "Gamertag (Latin-1).") },
            { "timestamp",    schema_simple("integer_or_datetime", "Seconds since 1970-01-01 UTC, or an ISO 8601 date-time string.") },
            { "xuid",         schema_simple("hex_uint64", "Xbox user ID, e.g. \"0x0000000000000000\" to erase it.") },
            { "is_online_id", schema_simple("boolean") },
            { "name_bytes",   schema_simple("hex_bytes", "Optional, 16 bytes: the raw name buffer, only exported when it holds data after the name's terminator. Applied after `name`.") },
         };
         return o;
      }
      // Applies an author object to one or more ReachContentAuthor instances.
      void import_author(const QJsonValue& j, importer& im, const QString& p, std::initializer_list<ReachContentAuthor*> targets) {
         if (!j.isObject()) {
            im.error(p, "expected an object");
            return;
         }
         auto o = j.toObject();
         importer sub(im.st, o, p);
         QJsonValue v;
         if (sub.take("name", v)) {
            QString name;
            if (sub.parse_string(v, p + ".name", name, 15)) {
               auto latin = name.toLatin1();
               for (auto* t : targets) {
                  memset(t->author, 0, sizeof(t->author));
                  t->set_author_name(latin.constData());
               }
            }
         }
         if (sub.take("name_bytes", v)) {
            char buf[16];
            if (import_raw_buffer(buf, v, sub, p + ".name_bytes"))
               for (auto* t : targets)
                  memcpy(t->author, buf, sizeof(buf));
         }
         if (sub.take("timestamp", v)) {
            int64_t secs = -1;
            if (v.isString() && !v.toString().startsWith("0x", Qt::CaseInsensitive) && v.toString().contains('-')) {
               auto dt = QDateTime::fromString(v.toString(), Qt::ISODate);
               if (!dt.isValid())
                  sub.error(p + ".timestamp", "couldn't parse the date-time; use ISO 8601, e.g. \"2026-02-13T00:00:00Z\"");
               else
                  secs = dt.toSecsSinceEpoch();
            } else {
               if (!sub.parse_integer(v, p + ".timestamp", nullptr, secs))
                  secs = -1;
               else if (secs < 0)
                  sub.error(p + ".timestamp", "timestamps can't be negative");
            }
            if (secs >= 0)
               for (auto* t : targets)
                  t->set_datetime((uint64_t)secs);
         }
         if (sub.take("xuid", v)) {
            if (!v.isString()) {
               sub.error(p + ".xuid", "expected a hex string, e.g. \"0x0123456789ABCDEF\"");
            } else {
               bool ok = false;
               QString s = v.toString().trimmed();
               if (s.startsWith("0x", Qt::CaseInsensitive))
                  s = s.mid(2);
               uint64_t x = s.toULongLong(&ok, 16);
               if (!ok)
                  sub.error(p + ".xuid", "expected a hex string, e.g. \"0x0123456789ABCDEF\"");
               else
                  for (auto* t : targets)
                     t->xuid = x;
            }
         }
         if (sub.take("is_online_id", v)) {
            bool b;
            if (sub.parse_bool(v, p + ".is_online_id", b))
               for (auto* t : targets)
                  t->isOnlineID = b;
         }
         sub.finish();
      }
      void import_title(const QJsonValue& j, importer& im, const QString& p, std::initializer_list<ReachUGCHeader*> targets, bool description) {
         QString s;
         if (!im.parse_string(j, p, s, 127))
            return;
         std::u16string u = s.toStdU16String();
         for (auto* t : targets) {
            if (description)
               t->set_description(u.c_str());
            else
               t->set_title(u.c_str());
         }
      }

      template<class V> void visit_metadata(V& v, GameVariant& gv, GameVariantDataMultiplayer& mp) {
         auto& ch = gv.contentHeader.data;
         auto& mh = mp.variantHeader;
         v.custom("title", schema_string(127, "Applied to the content header and the variant header, like the GUI does."),
            [&mh]() -> QJsonValue { return utf16_to_qstring(mh.title, 128); },
            [&ch, &mh](const QJsonValue& j, importer& im, const QString& p) { import_title(j, im, p, { &ch, &mh }, false); }
         );
         v.custom("description", schema_string(127),
            [&mh]() -> QJsonValue { return utf16_to_qstring(mh.description, 128); },
            [&ch, &mh](const QJsonValue& j, importer& im, const QString& p) { import_title(j, im, p, { &ch, &mh }, true); }
         );
         v.custom("created_by", schema_author(),
            [&mh]() -> QJsonValue { return export_author(mh.createdBy); },
            [&ch, &mh](const QJsonValue& j, importer& im, const QString& p) { import_author(j, im, p, { &ch.createdBy, &mh.createdBy }); }
         );
         v.custom("modified_by", schema_author(),
            [&mh]() -> QJsonValue { return export_author(mh.modifiedBy); },
            [&ch, &mh](const QJsonValue& j, importer& im, const QString& p) { import_author(j, im, p, { &ch.modifiedBy, &mh.modifiedBy }); }
         );
         v.custom("engine_icon", schema_integer(-1, 30, nullptr, "Gametype icon index."),
            [&mp]() -> QJsonValue { return (double)(int8_t)mp.engineIcon; },
            [&ch, &mh, &mp](const QJsonValue& j, importer& im, const QString& p) {
               int64_t n;
               if (!im.parse_integer(j, p, nullptr, n))
                  return;
               if (!bitnumber_roundtrips<5, int8_t, true, cobb::bitnumber_no_presence_bit, 0>(n)) {
                  im.error(p, "value must be from -1 to 30");
                  return;
               }
               mp.engineIcon        = (int8_t)n;
               ch.engineIcon        = (uint32_t)n;
               mh.engineIcon        = (uint32_t)n;
            }
         );
         v.custom("engine_category", schema_integer(-1, 30, nullptr, "Gametype category index (the game's Custom Games menu category)."),
            [&mp]() -> QJsonValue { return (double)(int8_t)mp.engineCategory; },
            [&ch, &mh, &mp](const QJsonValue& j, importer& im, const QString& p) {
               int64_t n;
               if (!im.parse_integer(j, p, nullptr, n))
                  return;
               if (!bitnumber_roundtrips<5, int8_t, true, cobb::bitnumber_no_presence_bit, 0>(n)) {
                  im.error(p, "value must be from -1 to 30");
                  return;
               }
               mp.engineCategory = (int8_t)n;
               ch.engineCategory = (uint32_t)n;
               mh.engineCategory = (uint32_t)n;
            }
         );
      }

      // Raw header fields that the GUI doesn't expose. (is_chdr) selects the byte-aligned
      // content header, which also has build numbers. For fields that `metadata` also sets,
      // a value is only exported here if it differs from what `metadata` would apply.
      template<class V> void visit_header_raw(V& v, ReachUGCHeader& h, GameVariantDataMultiplayer& mp, bool is_chdr) {
         auto& mh = mp.variantHeader;
         if (is_chdr) {
            v.field("build_major", h.build.major);
            v.field("build_minor", h.build.minor);
         }
         v.field("content_type", h.contentType, &E_content_type());
         if constexpr (V::is_import) {
            v.accept_read_only("file_length");
         } else {
            v.field("file_length", h.fileLength, nullptr, "Read-only: recomputed whenever the file is saved.");
         }
         v.field("unk08", h.unk08);
         v.field("unk10", h.unk10);
         v.field("unk18", h.unk18);
         v.field("unk20", h.unk20);
         v.field("activity",  h.activity);
         v.field("game_mode", h.gameMode, &E_game_mode());
         v.field("engine",    h.engine);
         v.field("map_id",    h.mapID);
         v.field("hopper_id", h.hopperID, nullptr, "Only saved in the variant header if activity == 2.");
         v.object("campaign", [&](V& v) {
            v.field("id",               h.campaign.id);
            v.field("difficulty",       h.campaign.difficulty);
            v.field("metagame_scoring", h.campaign.metagameScoring);
            v.field("rally_point",      h.campaign.rallyPoint);
            v.field("unk2A4",           h.campaign.unk2A4);
         });
         if (is_chdr) {
            v.custom("unk284", schema_simple("hex_bytes", "28 bytes."),
               [&h]() -> QJsonValue { return hex_bytes(h.unk284, sizeof(h.unk284)); },
               [&h](const QJsonValue& j, importer& im, const QString& p) {
                  auto b = QByteArray::fromHex(j.toString().toLatin1());
                  if (!j.isString() || b.size() != (qsizetype)sizeof(h.unk284)) {
                     im.error(p, QString("expected a hex string of %1 bytes").arg(sizeof(h.unk284)));
                     return;
                  }
                  memcpy(h.unk284, b.constData(), sizeof(h.unk284));
               }
            );
            v.custom("unk2A8", schema_simple("hex_bytes", "8 bytes."),
               [&h]() -> QJsonValue { return hex_bytes(h.unk2A8, sizeof(h.unk2A8)); },
               [&h](const QJsonValue& j, importer& im, const QString& p) {
                  auto b = QByteArray::fromHex(j.toString().toLatin1());
                  if (!j.isString() || b.size() != (qsizetype)sizeof(h.unk2A8)) {
                     im.error(p, QString("expected a hex string of %1 bytes").arg(sizeof(h.unk2A8)));
                     return;
                  }
                  memcpy(h.unk2A8, b.constData(), sizeof(h.unk2A8));
               }
            );
            //
            // Overrides of metadata fields, for files whose content header disagrees with
            // their variant header:
            //
            v.custom_optional("title", schema_string(127),
               [&h, &mh]() { return utf16_to_qstring(h.title, 128) != utf16_to_qstring(mh.title, 128); },
               [&h]() -> QJsonValue { return utf16_to_qstring(h.title, 128); },
               [&h](const QJsonValue& j, importer& im, const QString& p) { import_title(j, im, p, { &h }, false); }
            );
            v.custom_optional("description", schema_string(127),
               [&h, &mh]() { return utf16_to_qstring(h.description, 128) != utf16_to_qstring(mh.description, 128); },
               [&h]() -> QJsonValue { return utf16_to_qstring(h.description, 128); },
               [&h](const QJsonValue& j, importer& im, const QString& p) { import_title(j, im, p, { &h }, true); }
            );
            v.custom_optional("title_utf16", schema_simple("hex_bytes", "256 bytes: the raw title buffer, only exported when it holds data after the title's terminator. Applied after `title`."),
               [&h]() { return has_bytes_after_terminator(h.title); },
               [&h]() -> QJsonValue { return hex_bytes((const uint8_t*)h.title, sizeof(h.title)); },
               [&h](const QJsonValue& j, importer& im, const QString& p) { import_raw_buffer(h.title, j, im, p); }
            );
            v.custom_optional("description_utf16", schema_simple("hex_bytes", "256 bytes: the raw description buffer, only exported when it holds data after the terminator. Applied after `description`."),
               [&h]() { return has_bytes_after_terminator(h.description); },
               [&h]() -> QJsonValue { return hex_bytes((const uint8_t*)h.description, sizeof(h.description)); },
               [&h](const QJsonValue& j, importer& im, const QString& p) { import_raw_buffer(h.description, j, im, p); }
            );
            v.custom_optional("created_by", schema_author(),
               [&h, &mh]() { return !authors_equal(h.createdBy, mh.createdBy); },
               [&h]() -> QJsonValue { return export_author(h.createdBy); },
               [&h](const QJsonValue& j, importer& im, const QString& p) { import_author(j, im, p, { &h.createdBy }); }
            );
            v.custom_optional("modified_by", schema_author(),
               [&h, &mh]() { return !authors_equal(h.modifiedBy, mh.modifiedBy); },
               [&h]() -> QJsonValue { return export_author(h.modifiedBy); },
               [&h](const QJsonValue& j, importer& im, const QString& p) { import_author(j, im, p, { &h.modifiedBy }); }
            );
         }
         v.custom_optional("engine_icon", schema_integer(0, 0xFFFFFFFF),
            [&h, &mp]() { return (uint32_t)h.engineIcon != (uint32_t)(int32_t)(int8_t)mp.engineIcon; },
            [&h]() -> QJsonValue { return (double)(uint32_t)h.engineIcon; },
            [&h](const QJsonValue& j, importer& im, const QString& p) {
               int64_t n;
               if (im.parse_integer(j, p, nullptr, n)) {
                  if (n < -1 || n > 0xFFFFFFFFLL)
                     im.error(p, "out of range");
                  else
                     h.engineIcon = (uint32_t)n;
               }
            }
         );
         v.custom_optional("engine_category", schema_integer(0, 0xFFFFFFFF),
            [&h, &mp]() { return (uint32_t)h.engineCategory != (uint32_t)(int32_t)(int8_t)mp.engineCategory; },
            [&h]() -> QJsonValue { return (double)(uint32_t)h.engineCategory; },
            [&h](const QJsonValue& j, importer& im, const QString& p) {
               int64_t n;
               if (im.parse_integer(j, p, nullptr, n)) {
                  if (n < -1 || n > 0xFFFFFFFFLL)
                     im.error(p, "out of range");
                  else
                     h.engineCategory = (uint32_t)n;
               }
            }
         );
      }

      template<class V> void visit_advanced(V& v, GameVariant& gv, GameVariantDataMultiplayer& mp) {
         v.custom("engine_version", schema_integer(0, 0xFFFFFFFFLL),
            [&mp]() -> QJsonValue { return (double)mp.engineVersion; },
            [&mp](const QJsonValue& j, importer& im, const QString& p) {
               int64_t n;
               if (!im.parse_integer(j, p, nullptr, n))
                  return;
               if (n < 0 || n > 0xFFFFFFFFLL) {
                  im.error(p, "expected 0 to 4294967295");
                  return;
               }
               mp.engineVersion = (uint32_t)n;
            }
         );
         v.field("is_built_in", mp.isBuiltIn, "If true, MCC shows built-in localized text instead of the title and description. RVT clears this on load.");
         if constexpr (V::is_import) {
            v.accept_read_only("encoding_version");
         } else if constexpr (!V::is_describe) {
            v.obj["encoding_version"] = (double)mp.encodingVersion;
         } else {
            v.props["encoding_version"] = schema_simple("integer", "Read-only. RVT always saves with the Title Update encoding (0x6B).");
         }
         v.object("blam_header", [&](V& v) {
            auto& d = gv.blamHeader.data;
            v.custom("unk0C", schema_integer(0, 0xFFFF),
               [&d]() -> QJsonValue { return (double)d.unk0C; },
               [&d](const QJsonValue& j, importer& im, const QString& p) {
                  int64_t n;
                  if (im.parse_integer(j, p, nullptr, n)) {
                     if (n < 0 || n > 0xFFFF)
                        im.error(p, "expected 0 to 65535");
                     else
                        d.unk0C = (uint16_t)n;
                  }
               }
            );
            v.custom("unk0E", schema_simple("hex_bytes", "32 bytes."),
               [&d]() -> QJsonValue { return hex_bytes(d.unk0E, sizeof(d.unk0E)); },
               [&d](const QJsonValue& j, importer& im, const QString& p) {
                  auto b = QByteArray::fromHex(j.toString().toLatin1());
                  if (!j.isString() || b.size() != (qsizetype)sizeof(d.unk0E)) {
                     im.error(p, QString("expected a hex string of %1 bytes").arg(sizeof(d.unk0E)));
                     return;
                  }
                  memcpy(d.unk0E, b.constData(), sizeof(d.unk0E));
               }
            );
            v.custom("unk2E", schema_integer(0, 0xFFFF),
               [&d]() -> QJsonValue { return (double)d.unk2E; },
               [&d](const QJsonValue& j, importer& im, const QString& p) {
                  int64_t n;
                  if (im.parse_integer(j, p, nullptr, n)) {
                     if (n < 0 || n > 0xFFFF)
                        im.error(p, "expected 0 to 65535");
                     else
                        d.unk2E = (uint16_t)n;
                  }
               }
            );
         });
         v.object("content_header", [&](V& v) { visit_header_raw(v, gv.contentHeader.data, mp, true); }, "The 'chdr' block: a byte-aligned copy of the variant header, read by the game's menus.");
         v.object("variant_header", [&](V& v) { visit_header_raw(v, mp.variantHeader, mp, false); }, "The header inside the 'mpvr' block.");
      }
      #pragma endregion

      template<class V> void visit_variant(V& v, GameVariant& gv, GameVariantDataMultiplayer& mp) {
         v.custom("variant_type", [] { auto s = schema_simple("string"); s["names"] = QJsonArray{ "multiplayer", "forge" }; return s; }(),
            [&mp]() -> QJsonValue { return mp.isForge ? "forge" : "multiplayer"; },
            [&mp](const QJsonValue& j, importer& im, const QString& p) {
               QString t;
               if (!im.parse_string(j, p, t))
                  return;
               if (t == "forge")
                  mp.isForge = true;
               else if (t == "multiplayer")
                  mp.isForge = false;
               else
                  im.error(p, "expected \"multiplayer\" or \"forge\"");
            }
         );
         v.object("metadata",          [&](V& v) { visit_metadata(v, gv, mp); }, "Metadata page: title, description, authors, icon, category.");
         v.object("general",           [&](V& v) { visit_general(v, mp); }, "General Settings page.");
         v.object("respawn",           [&](V& v) { visit_respawn(v, mp.options.respawn); }, "Respawn Settings page.");
         v.object("social",            [&](V& v) { visit_social(v, mp.options.social); }, "Social Settings page.");
         v.object("map_and_game",      [&](V& v) { visit_map(v, mp.options.map); }, "Map and Game Settings page, including base player traits and powerups.");
         v.object("team",              [&](V& v) { visit_team(v, mp.options.team); }, "Team Settings and Team Configuration pages.");
         v.object("loadouts",          [&](V& v) { visit_loadouts(v, mp.options.loadouts); }, "Loadout Settings and Loadout Tier pages.");
         v.object("title_update_1",    [&](V& v) { visit_tu1(v, mp.titleUpdateData); }, "Title Update Settings page.");
         v.object("script",            [&](V& v) { visit_script(v, mp); }, "Script editor data other than code: strings, scripted options/traits/stats/widgets, Forge labels, required object types, map permissions, player rating parameters.");
         v.object("option_visibility", [&](V& v) { visit_option_visibility(v, mp); }, "Option Visibility page. Indices refer to the lists in `script`.");
         bool show_forge = mp.isForge;
         if constexpr (V::is_import || V::is_describe)
            show_forge = true;
         if (show_forge) {
            v.object("forge", [&](V& v) {
               if constexpr (V::is_import) {
                  if (!mp.isForge) {
                     v.error(v.path, "this isn't a Forge variant; set \"variant_type\": \"forge\" first");
                     return;
                  }
               }
               auto& fd = mp.forgeData;
               v.field("flags",          fd.flags);
               v.field("edit_mode_type", fd.editModeType, nullptr, "Values above 1 are invalid.");
               v.field("respawn_time",   fd.respawnTime, nullptr, "Seconds; values above 60 are reset to 5 on load.");
               v.object("editor_traits", [&](V& v) { visit_traits(v, fd.editorTraits); });
            }, "Forge Settings page (Forge variants only).");
         }
         v.object("advanced", [&](V& v) { visit_advanced(v, gv, mp); }, "File-level data that the GUI doesn't expose, needed to reproduce a file exactly.");
      }
      #pragma endregion

      //
      // Format version 1 named every value of a stat's `sort_order` one step off: what it called 
      // "descending" is what the game and RVT's window call Ignored. Those files must keep giving 
      // the same gametype. A file without a version is read with the current names, unless it has 
      // a name that only version 1 used.
      //
      bool uses_format_1_stat_sort(const QJsonObject& in) {
         auto version = in.constFind("format_version");
         if (version != in.constEnd())
            return version->toInt(format_version) < 2;
         for (const auto& stat : in.value("script").toObject().value("stats").toArray())
            if (stat.toObject().value("sort_order").toString().trimmed().compare("obsolete_2", Qt::CaseInsensitive) == 0)
               return true;
         return false;
      }
   }

   extern bool export_variant(GameVariant& variant, QJsonObject& out, report& rep) {
      auto* mp = variant.get_multiplayer_data();
      if (!mp) {
         rep.errors.push_back("Only multiplayer and Forge variants can be exported to JSON at this time.");
         return false;
      }
      state st = { variant, *mp, rep };
      exporter ex(st);
      ex.obj["format"]         = "rvt-gametype-json";
      ex.obj["format_version"] = format_version;
      ex.obj["rvt_version"]    = QString("%1.%2.%3.%4").arg(VER_MAJOR).arg(VER_MINOR).arg(VER_PATCH).arg(VER_BUILD);
      visit_variant(ex, variant, *mp);
      out = ex.obj;
      return true;
   }

   extern bool import_variant(GameVariant& variant, const QJsonObject& in, report& rep) {
      auto* mp = variant.get_multiplayer_data();
      if (!mp) {
         rep.errors.push_back("Only multiplayer and Forge variants can be imported from JSON at this time.");
         return false;
      }
      state st = { variant, *mp, rep };
      st.format_1_stat_sort = uses_format_1_stat_sort(in);
      importer im(st, in, QString());
      {
         QJsonValue v;
         if (im.take("format", v) && v.toString() != "rvt-gametype-json")
            im.error("format", "expected \"rvt-gametype-json\"");
         if (im.take("format_version", v) && v.toInt() > format_version)
            im.error("format_version", QString("this file uses format version %1, but this build of RVT only understands up to version %2. A newer build is needed").arg(v.toInt()).arg(format_version));
         im.accept_read_only("rvt_version");
      }
      size_t old_option_count = mp->scriptData.options.size();
      visit_variant(im, variant, *mp);
      im.finish();
      if (st.string_truncate_to >= 0) {
         auto& table = mp->scriptData.strings;
         for (size_t i = table.size(); i > (size_t)st.string_truncate_to; --i) {
            auto& s = table.strings[i - 1];
            if (s.get_refcount()) {
               rep.errors.push_back(QString("script.strings[%1]: can't remove this string, because it is still in use (by an option, trait, Forge label, stat, or the script). Keep the string, or recompile the script without it.").arg(i - 1));
               break;
            }
            table.remove(i - 1);
         }
      }
      //
      // Like the GUI, give scripted options that were added or removed by this import 
      // default (visible, enabled) visibility, unless the JSON set visibility explicitly.
      //
      {
         auto vis = in.value("option_visibility").toObject().value("script").toObject();
         size_t new_count = mp->scriptData.options.size();
         size_t lo = std::min(old_option_count, new_count);
         size_t hi = std::max(old_option_count, new_count);
         for (size_t i = lo; i < hi; ++i) {
            if (!vis.contains("disabled"))
               mp->optionToggles.megalo.disabled.bits.reset((uint32_t)i);
            if (!vis.contains("hidden"))
               mp->optionToggles.megalo.hidden.bits.reset((uint32_t)i);
         }
      }
      //
      // Checks that span several keys:
      //
      for (auto& o : mp->scriptData.options) {
         auto p = QString("script.options[%1]").arg(o.index);
         if (o.isRange) {
            if (!o.rangeDefault || !o.rangeMin || !o.rangeMax)
               rep.errors.push_back(p + ": range option is missing its range values");
            continue;
         }
         if (o.values.empty()) {
            rep.errors.push_back(p + ": an enum option needs at least one entry in \"values\" (or set \"type\": \"range\")");
            continue;
         }
         if ((size_t)o.defaultValueIndex >= o.values.size())
            rep.errors.push_back(p + QString(".default_index: %1 is out of range; the option has %2 values").arg((int)o.defaultValueIndex).arg(o.values.size()));
         if ((size_t)o.currentValueIndex >= o.values.size())
            rep.errors.push_back(p + QString(".current_index: %1 is out of range; the option has %2 values").arg((int)o.currentValueIndex).arg(o.values.size()));
      }
      return rep.ok();
   }

   extern QJsonObject describe_schema() {
      GameVariant variant;
      GameVariantDataMultiplayer mp(true);
      report rep;
      state st = { variant, mp, rep };
      describer d(st);
      d.props["format"]         = schema_simple("string", "Always \"rvt-gametype-json\".");
      d.props["format_version"] = schema_simple("integer", "Currently 2. In files with 1, the names of a stat's sort_order were one step off (\"descending\" was saved as ignored), and they are still read that way. A file without a version is read with the current names.");
      d.props["rvt_version"]    = schema_simple("string", "Read-only: the RVT version that wrote the file.");
      visit_variant(d, variant, mp);
      QJsonObject out = d.as_object("ReachVariantTool game variant settings. Script code is not included: use --decompile / --recompile.");
      out["format_version"]   = format_version;
      out["import_semantics"] = "Patch: only keys that are present are changed. Unknown keys, bad types, and out-of-range values are errors, and the whole import fails. Keys starting with '$' are ignored. Comments (// and /* */) and trailing commas are allowed.";
      return out;
   }

   extern QJsonDocument parse_document(const QByteArray& raw, QJsonParseError* error) {
      //
      // Blank out comments and trailing commas with spaces (keeping line breaks), so that
      // QJsonDocument can read the rest and its error offsets still match the original.
      // Only ASCII bytes are examined, so UTF-8 text is never split.
      //
      QByteArray text = raw;
      const qsizetype size = text.size();
      qsizetype last_comma = -1; // a comma that may turn out to be trailing
      for (qsizetype i = 0; i < size;) {
         char c = text[i];
         if (c == '"') {
            last_comma = -1;
            for (++i; i < size && text[i] != '"'; )
               i += (text[i] == '\\') ? 2 : 1;
            ++i;
         } else if (c == '/' && i + 1 < size && text[i + 1] == '/') {
            for (; i < size && text[i] != '\n'; ++i)
               text[i] = ' ';
         } else if (c == '/' && i + 1 < size && text[i + 1] == '*') {
            qsizetype end = text.indexOf("*/", i + 2);
            end = (end < 0) ? size : end + 2;
            for (; i < end; ++i)
               if (text[i] != '\r' && text[i] != '\n')
                  text[i] = ' ';
         } else if (c == ',') {
            last_comma = i++;
         } else if (c == '}' || c == ']') {
            if (last_comma >= 0)
               text[last_comma] = ' ';
            last_comma = -1;
            ++i;
         } else {
            if (c != ' ' && c != '\t' && c != '\r' && c != '\n')
               last_comma = -1;
            ++i;
         }
      }
      return QJsonDocument::fromJson(text, error);
   }

   extern QString describe_parse_error(const QByteArray& raw, const QJsonParseError& error) {
      int line   = 1;
      int column = 1;
      const qsizetype end = std::min<qsizetype>(error.offset, raw.size());
      for (qsizetype i = 0; i < end; ++i) {
         if (raw[i] == '\n') {
            ++line;
            column = 1;
         } else if ((raw[i] & 0xC0) != 0x80) { // count characters, not UTF-8 continuation bytes
            ++column;
         }
      }
      return QString("%1 (line %2, column %3)").arg(error.errorString()).arg(line).arg(column);
   }
}
