// achievements.cpp - The game's achievements in its language, their unlock notice and the F1 menu's list.
//
// The game unlocks its achievements through XGIUserWriteAchievements; the
// runtime (AchievementManager) keeps them in <user_data_root>\achievements\
// 454108D8.toml. Its catalog comes from the title's XDBF when the XEX loads,
// before lang::Install sets the console's language, so it is always English.
// Setup builds it again in the game's language: the disc has English, German,
// French, Spanish and Italian; Russian is the table below. Unlocks are kept by
// id, untouched.
//
// The downloadable content brings achievements of its own: on the console a
// content package's SPA (spa.bin, an XDBF like the title's) takes over from the
// title's, so "Chapters of Deceit" adds 60-67. The title's XDBF does not have
// them, and the runtime drops the unlock of an achievement it does not know, so
// Setup adds the achievements of each installed package (<user_data_root>\
// 0000000000000000\454108D8\00000002\<package>\spa.bin) that the title lacks.
// Their icons are the PNGs Export writes to the cache (the runtime's icon cache
// looks in the title's XDBF only).
//
// Setup also writes the catalog, every language, and the icons to
// <cache_root>\achievements (catalog.tsv, icons\<image id>.png), for a
// launcher to show them: the text and the pictures are the game's, not the
// port's.
//
// The unlock notice is the port's own (with the native renderer nothing draws
// the SDK's): a toast in the notices' overlay layer (perf_host.h SetToast), in
// the look of the Xbox 360's: a green glass ball with the icon rises at the
// bottom of the screen and pops, a charcoal pill opens out of it to both sides
// with "Achievement unlocked", the name and the score, a shine runs over it,
// and it closes again. Unlocks that come together queue up. Each toast plays a
// short soft tone as it shows (ao2_achievement_sound), synthesized here and
// played with PlaySound beside the game's audio. ao2_achievement_notices off:
// neither.
//
// The F1 menu's Achievements section (DrawTab): every achievement by group
// with its icon, score and unlock date; the texts are the game's, in its
// language.
#include "achievements.h"
#include "audio_settings.h"

#include <algorithm>
#include <atomic>
#include <iterator>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>

#include <rex/cvar.h>
#include <rex/filesystem.h>
#include <rex/logging.h>
#include <rex/system/achievement_manager.h>
#include <rex/system/kernel_state.h>
#include <rex/system/util/xdbf_utils.h>
#include <rex/system/xcontent.h>

#include "game_language.h"
#include "perf_host.h"
#include "ui_theme.h"

#include <cmath>
#include <deque>
#include <memory>
#include <mutex>
#include <random>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>

#include <imgui.h>

#include <rex/runtime.h>
#include <rex/ui/immediate_drawer.h>
#include <rex/ui/overlay/achievement_icon_cache.h>

REXCVAR_DEFINE_BOOL(ao2_achievement_notices, true, "General",
                    "Show the achievement unlock notice (and its sound); off: achievements still unlock, silently");
REXCVAR_DEFINE_DOUBLE(ao2_achievement_sound, 0.4, "General",
                      "Volume of the achievement unlock sound, 0..1; 0 = no sound");

namespace
{
  float g_scroll_by = 0.0f; // ScrollBy, UI thread
  using rex::system::XLanguage;

  struct Section
  {
    const char *name, *name_ru;
    uint32_t ids[12]; // 0: no more
  };

  constexpr Section kSections[] = {
      {"STORY", "СЮЖЕТ", {21, 22, 23, 24, 25, 26, 27, 28}},
      {"COMBAT", "БОЙ", {29, 30, 31, 32, 33, 34, 35, 36, 37, 44}},
      {"CO-OP", "НАПАРНИК", {38, 39, 40, 41, 42, 43, 45}},
      {"CHOICES", "ВЫБОР", {54, 56, 55, 57, 58, 46, 47, 59}},
      {"COLLECTION", "КОЛЛЕКЦИЯ", {48, 49, 50, 51, 52, 53}},
      {"VERSUS", "ПРОТИВОСТОЯНИЕ", {8, 18, 9, 10, 11, 12, 13, 14, 15, 16, 17}},
      {"CHAPTERS OF DECEIT", "CHAPTERS OF DECEIT", {62, 63, 60, 64, 61, 65, 66, 67}},
  };

  int SectionOf(uint32_t id)
  {
    for (int s = 0; s < static_cast<int>(std::size(kSections)); ++s)
    {
      for (uint32_t i : kSections[s].ids)
      {
        if (i == id)
        {
          return s;
        }
      }
    }
    return -1;
  }

  // The port's own words, in English or Russian with the game.
  const char *L(const char *english, const char *russian)
  {
    // Asked once: the language is set before the game starts.
    static const bool in_russian = ao2::lang::Russian();
    return in_russian ? russian : english;
  }

  // The Russian text (the disc has none). The words are the Russian
  // localization's: Контрактник, агро, ложная сдача, парный снайпинг,
  // радиопередачи, Противостояние, Иона.
  struct Russian
  {
    uint32_t id;
    const char *label, *description, *locked; // locked: nullptr when it is the description
  };

  constexpr const char *kSecretRu = "Продолжайте играть, чтобы открыть это секретное достижение.";

  constexpr Russian kRussian[] = {
      // Versus (the game keeps them secret until unlocked).
      {8, "Какая встреча!", "Противостояние: пригласите друга до входа в лобби и сыграйте открытый матч.", kSecretRu},
      {9, "Охота на крупную дичь", "Противостояние: убейте обоих бойцов одной пары за открытый матч.", kSecretRu},
      {10, "Соискатель",
       "Противостояние: в открытых матчах убейте игрока основным или дополнительным оружием из каждого набора.",
       kSecretRu},
      {11, "ЧВК своими руками",
       "Противостояние: создайте свою маску на сайте (www.armyoftwo.com) и наденьте ее в открытом матче.", kSecretRu},
      {12, "Торговец смертью", "Противостояние: убейте 10 игроков в голову на одной карте в открытом матче.",
       kSecretRu},
      {13, "Сильная пара",
       "Противостояние: наберите лучший счет пары в открытом матче «Кооперативный бой насмерть», «Контроль» или "
       "«Зона боевых действий».",
       kSecretRu},
      {14, "Из всех стволов", "Противостояние: в открытых матчах убейте игрока из каждого оружия, включая особое.",
       kSecretRu},
      {15, "Связаны на всю жизнь",
       "Противостояние: в открытом матче пройдите карту «Эвакуации» без единой смерти в команде.", kSecretRu},
      {16, "Царь горы",
       "Противостояние: выиграйте открытый матч на каждой карте в режимах «Кооперативный бой насмерть», «Контроль» и "
       "«Зона боевых действий».",
       kSecretRu},
      {17, "Выживает сильнейший", "Противостояние: пройдите все 16 раундов «Эвакуации» в открытом матче.", kSecretRu},
      {18, "Свежее мясо",
       "Противостояние: вылечите напарника и сделайте парную перезарядку за один открытый матч.", kSecretRu},
      // The campaign.
      {21, "Не то, что я думал", "Пройдите главу 1 на любом уровне сложности.", nullptr},
      {22, "Крутой спуск", "Пройдите главу 2 на любом уровне сложности.", nullptr},
      {23, "Порядочное животное", "Пройдите главу 3 на любом уровне сложности.", nullptr},
      {24, "Приемный покой", "Пройдите главу 4 на любом уровне сложности.", nullptr},
      {25, "Поход по магазинам", "Пройдите главу 5 на любом уровне сложности.", nullptr},
      {26, "Выживший?", "Пройдите игру на любом уровне сложности.", nullptr},
      {27, "Софткор", "Пройдите половину игры на уровне «Контрактник».", nullptr},
      {28, "Хардкор", "Пройдите игру на уровне «Контрактник».", nullptr},
      {29, "Мешок с мясом", "Прикройтесь 15 врагами как живым щитом.", nullptr},
      {30, "В атакууу!", "Сбейте с ног 20 врагов на бегу.", nullptr},
      {31, "Зверь", "Убейте 6666 человек в кампании.", nullptr},
      {32, "Гренадер", "Убейте 3 и более врагов одной гранатой.", nullptr},
      {33, "Пистолетчик", "Убейте 150 врагов из пистолета.", nullptr},
      {34, "Старый добрый", "Убейте 400 врагов из штурмовых винтовок, пистолетов-пулеметов или дробовиков.", nullptr},
      {35, "Один выстрел - один труп", "Убейте 100 врагов из снайперской винтовки.", nullptr},
      {36, "Быстрая рука", "Убейте 25 врагов быстрым выстрелом из ложной сдачи.", nullptr},
      {37, "Пощечина!", "Убейте 50 врагов в ближнем бою или штыком.", nullptr},
      {38, "Несокрушимый",
       "Пройдите целый уровень за один сеанс, ни разу не упав, на нормальной сложности или выше.", nullptr},
      {39, "Не так уж и плох", "Свяжите 15 вражеских бойцов вместо того, чтобы казнить их.", nullptr},
      {40, "Целитель", "Вылечите напарника 10 раз.", nullptr},
      {41, "Парный снайпер", "Убейте 5 врагов парным снайпингом.", nullptr},
      {42, "Отвлекающий маневр", "Дайте напарнику снять из снайперской винтовки 5 врагов, пока вы в ложной сдаче.",
       nullptr},
      {43, "Синхронно", "Убейте двух врагов одновременными быстрыми выстрелами в парной ложной сдаче.", nullptr},
      {44, "Тыквенная грядка", "Попадите в голову 2 врагам одной пулей.", nullptr},
      {45, "Камень, ножницы, бумага", "Обыграйте напарника в «камень, ножницы, бумага» три раза подряд.", kSecretRu},
      {46, "Кулак к кулаку", "Завершите игру лучшими друзьями.", nullptr},
      {47, "Кулак мимо", "Завершите игру с треснувшей дружбой.", nullptr},
      {48, "Истина где-то здесь", "Прослушайте все радиопередачи.", nullptr},
      {49, "Грабь и разоряй", "Соберите $1 000 000.", nullptr},
      {50, "Полный арсенал", "Соберите все оружие и все детали к нему.", nullptr},
      {51, "Не тронь кота без перчатки", "Расстреляйте всех котов манэки-нэко в игре.", nullptr},
      {52, "Разжигатель ненависти", "Настройте оружие на высокое агро.", nullptr},
      {53, "Старьевщик", "Соберите ствол из 3 самодельных деталей.", kSecretRu},
      {54, "Оптимист", "Сделайте положительный моральный выбор.", nullptr},
      {55, "Пурист", "Делайте только положительный выбор.", kSecretRu},
      {56, "Пессимист", "Сделайте отрицательный моральный выбор.", nullptr},
      {57, "Бессердечный", "Делайте только отрицательный выбор.", kSecretRu},
      {58, "Гуманист", "Спасите всех заложников.", nullptr},
      {59, "Видения будущего", "Откройте все варианты будущего.", kSecretRu},
      // Chapters of Deceit.
      {60, "Люди из народа", "Проводите всех заложников в безопасное место.", nullptr},
      {61, "Новое лицо", "Найдите одну новую маску в Chapters of Deceit.",
       "По городу разбросаны крутые маски. Найдите одну-две и смените облик."},
      {62, "Попал и промазал", "Пройдите по следу разведданных и выстрелите в Иону. Только будьте готовы к последствиям.",
       "Пройдите главу 8 на любом уровне сложности."},
      {63, "Крушение поезда", "Переживите главу 9, а заодно вставьте FDI палку в колеса.",
       "Пройдите главу 9 на любом уровне сложности."},
      {64, "Доктора Ву к телефону", "Защитите доктора Ву от бойцов FDI.",
       "Доктор Ву добывает для вас сведения. Не дайте ему погибнуть, пока он их не найдет."},
      {65, "Хорошие парни", "Положительный моральный выбор: оставьте предательницу в живых.",
       "Мэйлинь Цзюнь предала гражданское сопротивление, но если вам это неважно, пощадите ее."},
      {66, "Славные парни", "Отрицательный моральный выбор: убейте предательницу.",
       "Мэйлинь Цзюнь - стукачка и предательница. Пусть получит по заслугам."},
      {67, "Неужели все так просто?", "Убейте главаря FDI. Неужели это так легко?",
       "У вас есть шанс убрать Иону, главаря FDI. Не упустите его."},
  };

  const Russian *TranslationOf(uint32_t id)
  {
    for (const Russian &r : kRussian)
    {
      if (r.id == id)
      {
        return &r;
      }
    }
    return nullptr;
  }

  // The launcher's codes, the disc's languages.
  constexpr std::pair<const char *, XLanguage> kDiscLanguages[] = {
      {"en", XLanguage::kEnglish}, {"de", XLanguage::kGerman},  {"fr", XLanguage::kFrench},
      {"es", XLanguage::kSpanish}, {"it", XLanguage::kItalian},
  };

  struct Text
  {
    std::string label, description, locked;
  };

  Text TextIn(const rex::system::util::XdbfGameData &db, const rex::system::util::XdbfAchievementTableEntry &e,
              const char *code)
  {
    if (std::strcmp(code, "ru") == 0)
    {
      if (const Russian *r = TranslationOf(uint32_t(e.id)))
      {
        return {r->label, r->description, r->locked ? r->locked : r->description};
      }
      code = "en";
    }
    XLanguage lang = XLanguage::kEnglish;
    for (const auto &[c, l] : kDiscLanguages)
    {
      if (std::strcmp(c, code) == 0)
      {
        lang = l;
      }
    }
    lang = db.GetExistingLanguage(lang);
    Text t{db.GetStringTableEntry(lang, uint16_t(e.label_id)), db.GetStringTableEntry(lang, uint16_t(e.description_id)),
           db.GetStringTableEntry(lang, uint16_t(e.unachieved_id))};
    if (t.locked.empty())
    {
      // The game's secret ones have no text of their own for it.
      t.locked = "Continue playing to unlock this secret achievement.";
    }
    return t;
  }

  // An achievement and the XDBF its text and icon come from (the title's or a
  // content package's SPA).
  struct Entry
  {
    const rex::system::util::XdbfGameData *db;
    rex::system::util::XdbfAchievementTableEntry e;
  };

  // The installed packages' SPAs (dlc\<package>\spa.bin), kept for the
  // process: the XDBF readers point into the bytes.
  std::vector<std::vector<uint8_t>> g_spa_bytes;
  std::vector<std::unique_ptr<rex::system::util::XdbfGameData>> g_spas;

  void LoadPackageSpas()
  {
    namespace fs = std::filesystem;
    auto *runtime = rex::Runtime::instance();
    if (!g_spas.empty() || !runtime)
    {
      return;
    }
    // The installed packages of this title, whoever's they are.
    fs::path dir = runtime->user_data_root() / "0000000000000000" / "454108D8" / "00000002";
    std::error_code ec;
    if (!fs::is_directory(dir, ec))
    {
      return;
    }
    std::vector<fs::path> files;
    for (const auto &pkg : fs::directory_iterator(dir, ec))
    {
      std::error_code ec2;
      fs::path spa = pkg.path() / "spa.bin";
      if (pkg.is_directory(ec2) && pkg.path().extension() != ".tmp" && fs::is_regular_file(spa, ec2))
      {
        files.push_back(spa);
      }
    }
    std::sort(files.begin(), files.end());
    g_spa_bytes.reserve(files.size()); // no reallocation: the readers keep pointers
    for (const fs::path &spa : files)
    {
      std::ifstream in(spa, std::ios::binary);
      std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      if (bytes.size() < sizeof(rex::system::util::XbdfHeader))
      {
        continue;
      }
      g_spa_bytes.push_back(std::move(bytes));
      auto db = std::make_unique<rex::system::util::XdbfGameData>(g_spa_bytes.back().data(), g_spa_bytes.back().size());
      if (!db->is_valid())
      {
        REXLOG_WARN("achievements: {} is no XDBF", rex::path_to_utf8(spa));
        continue;
      }
      g_spas.push_back(std::move(db));
    }
  }

  // The title's achievements, then those of the installed packages that the
  // title does not have.
  std::vector<Entry> AllAchievements(const rex::system::util::XdbfGameData &title, size_t &from_packages)
  {
    std::vector<Entry> all;
    for (const auto &e : title.GetAchievements())
    {
      all.push_back({&title, e});
    }
    from_packages = 0;
    for (const auto &db : g_spas)
    {
      for (const auto &e : db->GetAchievements())
      {
        if (std::none_of(all.begin(), all.end(), [&](const Entry &x) { return x.e.id == e.id; }))
        {
          all.push_back({db.get(), e});
          ++from_packages;
        }
      }
    }
    return all;
  }

  // Where Export puts an achievement's icon for the launcher.
  std::filesystem::path IconFile(const std::filesystem::path &cache_root, uint32_t image_id)
  {
    return cache_root / "achievements" / "icons" / (std::to_string(image_id) + ".png");
  }

  // Tabs and line breaks out: catalog.tsv is a line per text.
  std::string Field(std::string s)
  {
    std::replace_if(s.begin(), s.end(), [](char c) { return c == '\t' || c == '\r' || c == '\n'; }, ' ');
    return s;
  }

  // Writes `bytes` to `path` unless it already holds them.
  void WriteIfChanged(const std::filesystem::path &path, const std::string &bytes)
  {
    {
      std::ifstream in(path, std::ios::binary);
      std::ostringstream old;
      old << in.rdbuf();
      if (in && old.str() == bytes)
      {
        return;
      }
    }
    std::filesystem::path part = path;
    part += ".tmp";
    {
      std::ofstream out(part, std::ios::binary | std::ios::trunc);
      out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
      if (!out.flush())
      {
        return;
      }
    }
    std::error_code ec;
    std::filesystem::rename(part, path, ec);
    if (ec)
    {
      std::filesystem::remove(part, ec);
    }
  }

  // catalog.tsv and the icons for the launcher.
  void Export(const std::filesystem::path &cache_root, const std::vector<Entry> &all)
  {
    namespace fs = std::filesystem;
    fs::path dir = cache_root / "achievements";
    std::error_code ec;
    fs::create_directories(dir / "icons", ec);
    if (ec)
    {
      REXLOG_WARN("achievements: cannot create {}: {}", rex::path_to_utf8(dir), ec.message());
      return;
    }
    // A line per achievement (A), then one per language (T):
    //   A  id  section  gamerscore  image id  secret
    //   T  id  language  label  description  description while locked
    std::string tsv = "# Army of Two: The 40th Day achievements, written by the game for a launcher\n";
    for (const auto &[db, e] : all)
    {
      bool secret = !(e.flags & 0x8); // XDBF: shown before it is unlocked
      tsv += "A\t" + std::to_string(e.id) + "\t" + std::to_string(SectionOf(e.id)) + "\t" +
             std::to_string(e.gamerscore) + "\t" + std::to_string(e.image_id) + "\t" + (secret ? "1" : "0") + "\n";
      for (const char *code : {"en", "ru", "de", "fr", "es", "it"})
      {
        Text t = TextIn(*db, e, code);
        tsv += "T\t" + std::to_string(e.id) + "\t" + code + "\t" + Field(t.label) + "\t" + Field(t.description) +
               "\t" + Field(t.locked) + "\n";
      }
      auto icon = db->GetEntry(rex::system::util::XdbfSection::kImage, e.image_id);
      fs::path png = IconFile(cache_root, e.image_id);
      if (icon && !fs::exists(png, ec))
      {
        WriteIfChanged(png, std::string(reinterpret_cast<const char *>(icon.buffer), icon.size));
      }
    }
    WriteIfChanged(dir / "catalog.tsv", tsv);
  }

  // --- The unlock toast ---

  constexpr float kLife = 6.2f; // seconds on screen
  // The toast's console palette: charcoal pill, green ball.
  constexpr ImU32 kXPill = IM_COL32(32, 34, 36, 255);
  constexpr ImU32 kXBall = IM_COL32(26, 44, 14, 255);
  constexpr ImU32 kXGreen = IM_COL32(139, 195, 40, 255);
  constexpr ImU32 kXGreenLight = IM_COL32(190, 236, 96, 255);

  struct Toast
  {
    rex::system::AchievementInfo info;
    double start = -1.0; // ImGui time it showed; < 0: waiting
  };

  std::mutex g_toast_mutex;
  std::deque<Toast> g_toasts; // under g_toast_mutex
  std::unique_ptr<rex::ui::AchievementIconCache> g_icons; // UI thread
  rex::ui::ImmediateDrawer *g_icons_drawer = nullptr;

  rex::ui::ImmediateTexture *IconOf(const rex::system::AchievementInfo &info)
  {
    rex::ui::ImmediateDrawer *drawer = ao2::menu::NoticeImmediateDrawer();
    if (!drawer)
    {
      return nullptr;
    }
    if (!g_icons || g_icons_drawer != drawer)
    {
      g_icons = std::make_unique<rex::ui::AchievementIconCache>(drawer, rex::Runtime::instance());
      g_icons_drawer = drawer;
    }
    return g_icons->GetIcon(info);
  }

  // 0..1 over [from, from + len].
  float Seg(float t, float from, float len)
  {
    return ao2::ui::Clamp01((t - from) / len);
  }

  float EaseInCubic(float t)
  {
    t = ao2::ui::Clamp01(t);
    return t * t * t;
  }

  // A band of light across [x0, x1] (bright in the middle, clear at the
  // edges), its top shifted by `slant`.
  void Shine(ImDrawList *dl, float x0, float x1, float top, float bottom, float slant, ImU32 col)
  {
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    ImU32 clear = col & ~IM_COL32_A_MASK;
    const float xs[3] = {x0, (x0 + x1) * 0.5f, x1};
    const ImU32 cs[3] = {clear, col, clear};
    dl->PrimReserve(12, 6);
    auto base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
    for (int i = 0; i < 3; ++i)
    {
      dl->PrimWriteVtx(ImVec2(xs[i] + slant, top), uv, cs[i]);
      dl->PrimWriteVtx(ImVec2(xs[i], bottom), uv, cs[i]);
    }
    for (int i = 0; i < 2; ++i)
    {
      auto v = static_cast<ImDrawIdx>(base + i * 2);
      dl->PrimWriteIdx(v);
      dl->PrimWriteIdx(static_cast<ImDrawIdx>(v + 2));
      dl->PrimWriteIdx(static_cast<ImDrawIdx>(v + 3));
      dl->PrimWriteIdx(v);
      dl->PrimWriteIdx(static_cast<ImDrawIdx>(v + 3));
      dl->PrimWriteIdx(static_cast<ImDrawIdx>(v + 1));
    }
  }

  // --- The unlock sound ---
  //
  // Short and soft, in the spirit of a console's unlock notice: a quick
  // rising pop, then a round tone (E6 over its lower octave) that dies away
  // in half a second, a little wide, with a small room. A 16-bit stereo WAV
  // in memory.

  constexpr int kRate = 44100;
  constexpr double kPi = 3.14159265358979, kTau = 2.0 * kPi;

  // A small room (Schroeder): four damped feedback combs, two allpasses;
  // `stretch` lengthens the delays (the right channel's, for width).
  std::vector<double> Room(const std::vector<double> &in, double stretch)
  {
    const int n = int(in.size());
    std::vector<double> wet(n, 0.0);
    for (double ms : {29.7, 37.1, 41.1, 43.7})
    {
      int d = int(ms * stretch * kRate / 1000.0);
      std::vector<double> buf(d, 0.0);
      double damp = 0.0;
      for (int i = 0; i < n; ++i)
      {
        double y = buf[i % d];
        damp = 0.6 * y + 0.4 * damp;
        buf[i % d] = in[i] + 0.7 * damp;
        wet[i] += 0.25 * y;
      }
    }
    for (double ms : {5.0, 1.7})
    {
      int d = int(ms * stretch * kRate / 1000.0);
      std::vector<double> buf(d, 0.0);
      for (int i = 0; i < n; ++i)
      {
        double b = buf[i % d];
        double x = wet[i] + 0.5 * b;
        buf[i % d] = x;
        wet[i] = b - 0.5 * x;
      }
    }
    return wet;
  }

  std::vector<uint8_t> MakeUnlockSound(double volume)
  {
    constexpr double kSeconds = 1.0;
    const int n = int(kRate * kSeconds);
    std::vector<double> left(n, 0.0), right(n, 0.0);
    double pop_phase = 0.0;
    for (int i = 0; i < n; ++i)
    {
      double t = double(i) / kRate;
      // The pop: 40 ms, swept up from 380 to 1320 Hz.
      double sweep = 1.0 - std::exp(-t / 0.012);
      pop_phase += kTau * (380.0 + 940.0 * sweep) / kRate;
      double pop = t < 0.05 ? std::sin(pop_phase) * std::sin(kPi * std::min(1.0, t / 0.04)) * 0.45 : 0.0;
      // The tone from 25 ms: a smooth 10 ms attack, then it dies away.
      double tt = t - 0.025;
      double tone_l = 0.0, tone_r = 0.0;
      if (tt > 0.0)
      {
        double attack = std::sin(0.5 * kPi * std::min(1.0, tt / 0.010));
        double env = attack * attack * std::exp(-tt * 6.5);
        // E6 with a little of its octave below; each side a hair detuned.
        for (double cents : {-4.0, 4.0})
        {
          double k = std::pow(2.0, cents / 1200.0);
          double v = std::sin(kTau * 1318.51 * k * tt) + 0.35 * std::sin(kTau * 659.26 * k * tt) +
                     0.08 * std::exp(-tt * 10.0) * std::sin(kTau * 2637.02 * k * tt);
          (cents < 0.0 ? tone_l : tone_r) = env * v;
        }
      }
      left[i] = pop + 0.5 * tone_l;
      right[i] = pop + 0.5 * tone_r;
    }
    std::vector<double> wl = Room(left, 1.0), wr = Room(right, 1.07);
    for (int i = 0; i < n; ++i)
    {
      left[i] += 0.18 * wl[i];
      right[i] += 0.18 * wr[i];
    }

    double peak = 1e-9;
    for (int i = 0; i < n; ++i)
    {
      peak = std::max({peak, std::abs(left[i]), std::abs(right[i])});
    }
    double gain = 0.85 / peak * std::clamp(volume, 0.0, 1.0);
    int fade = kRate / 5; // the last 200 ms
    std::vector<uint8_t> wav(44 + size_t(n) * 4);
    auto put32 = [&](size_t at, uint32_t v) { std::memcpy(&wav[at], &v, 4); };
    auto put16 = [&](size_t at, uint16_t v) { std::memcpy(&wav[at], &v, 2); };
    std::memcpy(&wav[0], "RIFF", 4);
    put32(4, uint32_t(wav.size() - 8));
    std::memcpy(&wav[8], "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1); // PCM
    put16(22, 2); // stereo
    put32(24, kRate);
    put32(28, kRate * 4);
    put16(32, 4);
    put16(34, 16);
    std::memcpy(&wav[36], "data", 4);
    put32(40, uint32_t(n * 4));
    for (int i = 0; i < n; ++i)
    {
      double g = gain * std::min(1.0, double(n - i) / fade);
      put16(44 + size_t(i) * 4, uint16_t(int16_t(std::clamp(left[i] * g, -1.0, 1.0) * 32767.0)));
      put16(46 + size_t(i) * 4, uint16_t(int16_t(std::clamp(right[i] * g, -1.0, 1.0) * 32767.0)));
    }
    return wav;
  }

  // UI thread, as a toast shows. Asynchronous; the next one cuts this one.
  void PlayUnlockSound()
  {
    static std::vector<uint8_t> sound;
    static double sound_volume = -1.0;
    // The notice plays beside the game's output: the master volume and mute too.
    double volume = REXCVAR_GET(ao2_achievement_sound) * std::min(1.0, ao2::audio::UiGain());
    if (volume <= 0.0)
    {
      return;
    }
    if (volume != sound_volume)
    {
      PlaySoundW(nullptr, nullptr, 0); // the old buffer is about to go
      sound = MakeUnlockSound(volume);
      sound_volume = volume;
    }
    PlaySoundW(reinterpret_cast<LPCWSTR>(sound.data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
  }

  // One toast `t` seconds after it showed; false when it is over.
  bool DrawToast(const Toast &toast, float t)
  {
    namespace ui = ao2::ui;
    using ui::FontKind;
    if (t >= kLife)
    {
      return false;
    }
    const auto &info = toast.info;
    ImDrawList *dl = ImGui::GetForegroundDrawList();
    const ImGuiViewport *vp = ImGui::GetMainViewport();
    float s = ui::Scale();
    float now = float(ImGui::GetTime());

    // As on the console: the green ball rises and pops, the pill opens out of it to both sides, the text fades
    // in ... the text fades, the pill closes round the ball, the ball drops out.
    float pop = ui::EaseOutBack(Seg(t, 0.0f, 0.45f));
    float unfold = ui::EaseOutCubic(Seg(t, 0.4f, 0.5f)) * (1.0f - EaseInCubic(Seg(t, kLife - 0.8f, 0.45f)));
    float text_a = Seg(t, 0.75f, 0.3f) * (1.0f - Seg(t, kLife - 1.0f, 0.25f));
    float out = EaseInCubic(Seg(t, kLife - 0.32f, 0.32f));
    float a = ui::Clamp01(t / 0.12f) * (1.0f - out);

    const char *caption = L("ACHIEVEMENT UNLOCKED", "ДОСТИЖЕНИЕ ОТКРЫТО");
    char name[160];
    std::snprintf(name, sizeof(name), "%s", info.label.c_str());
    char score[16];
    std::snprintf(score, sizeof(score), "%uG", info.gamerscore);

    float R = 33.0f * s; // the ball's radius
    float h = 2.0f * R + 6.0f * s;
    float name_w = ui::TextSize(FontKind::kBody, name).x + 10.0f * s + ui::TextSize(FontKind::kBody, score).x;
    float text_w = std::max(name_w, ui::CapsSize(FontKind::kHeading, caption).x);
    float full_w = std::clamp(h + text_w + 34.0f * s, 380.0f * s, vp->Size.x * 0.7f);
    float w = h + (full_w - h) * unfold;
    float cx = vp->Pos.x + vp->Size.x * 0.5f;
    float bottom = vp->Pos.y + vp->Size.y * 0.9f + ((1.0f - Seg(t, 0.0f, 0.3f)) * 22.0f + out * 36.0f) * s;
    // The pill grows from the ball: the ball stays at the left end of the pill, which is centred while open.
    ImVec2 mn(cx - w * 0.5f, bottom - h);
    ImVec2 mx(cx + w * 0.5f, bottom);
    float round = h * 0.5f;
    ImVec2 c(mn.x + h * 0.5f, mn.y + h * 0.5f);

    // The pill: a soft shadow, charcoal glass with a gloss on its upper half and a pale rim.
    if (unfold > 0.0f)
    {
      float ca = a * ui::Clamp01(unfold * 3.0f);
      for (int i = 3; i >= 1; --i)
      {
        float g = float(i) * 4.0f * s;
        dl->AddRectFilled(ImVec2(mn.x - g, mn.y - g + 5.0f * s), ImVec2(mx.x + g, mx.y + g + 5.0f * s),
                          ui::Fade(IM_COL32(0, 0, 0, 255), 0.10f * ca), round + g);
      }
      dl->AddRectFilled(mn, mx, ui::Fade(kXPill, 0.97f * ca), round);
      dl->PushClipRect(mn, ImVec2(mx.x, mn.y + h * 0.48f), true);
      dl->AddRectFilled(mn, mx, ui::Fade(ui::kWhite, 0.09f * ca), round);
      dl->PopClipRect();
      dl->AddRect(mn, mx, ui::Fade(ui::kWhite, 0.22f * ca), round, ImDrawFlags_None, 1.0f * s);

      dl->PushClipRect(mn, mx, true);
      // A shine runs over the pill once it is open.
      float k = Seg(t, 0.95f, 0.8f);
      if (k > 0.0f && k < 1.0f)
      {
        float bw = 70.0f * s;
        float x = mn.x - bw + (w + 2.0f * bw) * ui::EaseOutCubic(k);
        Shine(dl, x - bw * 0.5f, x + bw * 0.5f, mn.y, mx.y, 24.0f * s, ui::Fade(ui::kWhite, 0.14f * ca));
      }
      // The text: the caption, then the name with its score in green.
      if (text_a > 0.0f)
      {
        float tx = mn.x + h + 2.0f * s;
        float ta = a * text_a;
        ui::Caps(dl, FontKind::kHeading, ImVec2(tx, mn.y + 12.0f * s), ui::Fade(ui::kWhite, ta), caption);
        ui::Text(dl, FontKind::kBody, ImVec2(tx, mn.y + 40.0f * s), ui::Fade(ui::kMuted, ta), name);
        float nx = tx + ui::TextSize(FontKind::kBody, name).x + 10.0f * s;
        ui::Text(dl, FontKind::kBody, ImVec2(nx, mn.y + 40.0f * s), ui::Fade(kXGreenLight, ta), score);
      }
      dl->PopClipRect();
    }

    // The ball: a green flash as it lands, then a glassy ball with the icon in it.
    float r = R * pop * (1.0f - out);
    float flash = Seg(t, 0.2f, 0.7f);
    if (flash > 0.0f && flash < 1.0f)
    {
      float e = ui::EaseOutCubic(flash);
      dl->AddCircle(c, R * (1.0f + 0.6f * e), ui::Fade(kXGreenLight, (1.0f - flash) * 0.7f * a), 48,
                    (3.0f - 2.0f * flash) * s);
    }
    if (r > 0.5f)
    {
      float glow = 0.5f + 0.5f * std::sin(now * 3.0f);
      for (int i = 3; i >= 1; --i)
      {
        dl->AddCircleFilled(c, r + float(i) * 3.0f * s, ui::Fade(kXGreen, (0.05f + 0.03f * glow) * a), 48);
      }
      dl->AddCircleFilled(c, r, ui::Fade(kXBall, a), 48);
      float ir = r - 6.0f * s;
      if (rex::ui::ImmediateTexture *icon = IconOf(info))
      {
        dl->AddImageRounded(reinterpret_cast<ImTextureID>(icon), ImVec2(c.x - ir, c.y - ir), ImVec2(c.x + ir, c.y + ir),
                            ImVec2(0, 0), ImVec2(1, 1), ui::Fade(ui::kWhite, a), ir);
      }
      else
      {
        ui::Check(dl, c, ir * 1.1f, 4.0f * s, ui::Fade(ui::kWhite, a));
      }
      // The gloss on the ball's upper half and the green rim.
      dl->PushClipRect(ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y - r * 0.1f), true);
      dl->AddCircleFilled(c, ir, ui::Fade(ui::kWhite, 0.14f * a), 48);
      dl->PopClipRect();
      dl->AddCircle(c, r - 1.5f * s, ui::Fade(kXGreen, a), 48, 3.0f * s);
      dl->AddCircle(c, r, ui::Fade(kXGreenLight, 0.5f * a), 48, 1.0f * s);
    }
    return true;
  }

  // The toast slot (UI thread, in an ImGui frame): the queue's first toast,
  // then the next; false once the queue is empty.
  bool DrawToasts()
  {
    Toast toast;
    double now = ImGui::GetTime();
    bool ring = false;
    {
      std::lock_guard lock(g_toast_mutex);
      if (g_toasts.empty())
      {
        return false;
      }
      if (g_toasts.front().start < 0.0)
      {
        g_toasts.front().start = now;
        ring = true;
      }
      toast = g_toasts.front();
    }
    if (ring)
    {
      PlayUnlockSound();
    }
    if (DrawToast(toast, float(now - toast.start)))
    {
      return true;
    }
    std::lock_guard lock(g_toast_mutex);
    g_toasts.pop_front();
    return !g_toasts.empty();
  }

  // Any thread (the achievement manager's notification).
  void PushToast(const rex::system::AchievementInfo &info)
  {
    if (!REXCVAR_GET(ao2_achievement_notices))
    {
      return;
    }
    {
      std::lock_guard lock(g_toast_mutex);
      g_toasts.push_back({info});
    }
    ao2::menu::SetToast(DrawToasts);
  }

  // --- The achievements menu ---

  const char *SectionTitle(int section)
  {
    return L(kSections[section].name, kSections[section].name_ru);
  }

  // "dd.mm.yyyy" in local time; empty without a time.
  std::string DateOf(uint64_t filetime)
  {
    if (!filetime)
    {
      return {};
    }
    FILETIME utc{DWORD(filetime), DWORD(filetime >> 32)}, local;
    SYSTEMTIME st;
    if (!FileTimeToLocalFileTime(&utc, &local) || !FileTimeToSystemTime(&local, &st))
    {
      return {};
    }
    char text[16];
    std::snprintf(text, sizeof(text), "%02u.%02u.%04u", unsigned(st.wDay), unsigned(st.wMonth), unsigned(st.wYear));
    return text;
  }

  // The list (UI thread, inside the F1 menu's window): the achievements
  // by section, the unlocked ones with their icon, score and date, the locked
  // ones dimmed (a secret one hides its name and icon). The wheel (over it),
  // the arrows, Page Up / Down, Home and End scroll.
  struct AchievementsMenu
  {
    struct Group
    {
      int section;
      std::vector<rex::system::AchievementInfo> items;
    };

    std::vector<Group> groups;
    float scroll = 0.0f, scroll_target = 0.0f;

    explicit AchievementsMenu(const std::vector<rex::system::AchievementInfo> &list)
    {
      for (int s = 0; s < static_cast<int>(std::size(kSections)); ++s)
      {
        Group group{s, {}};
        for (uint32_t id : kSections[s].ids)
        {
          if (!id)
          {
            break;
          }
          auto it = std::find_if(list.begin(), list.end(), [id](const auto &a) { return a.id == id; });
          if (it != list.end())
          {
            group.items.push_back(*it);
          }
        }
        if (!group.items.empty())
        {
          groups.push_back(std::move(group));
        }
      }
    }

    struct RowText
    {
      const char *name;
      const char *description;
      bool secret;
    };

    static RowText TextFor(const rex::system::AchievementInfo &info, bool unlocked)
    {
      if (!unlocked && !(info.flags & 0x8))
      {
        return {L("Secret achievement", "Секретное достижение"),
                L("Details appear when unlocked.", "Описание появится после открытия."), true};
      }
      const auto &desc = !unlocked && !info.unachieved_description.empty() ? info.unachieved_description
                                                                          : info.description;
      return {info.label.c_str(), desc.c_str(), false};
    }

    void Draw(ImVec2 mn, ImVec2 mx, float a)
    {
      namespace ui = ao2::ui;
      using ui::FontKind;
      auto *ks = rex::system::kernel_state();
      if (!ks || mx.x <= mn.x || mx.y <= mn.y)
      {
        return;
      }
      auto &am = ks->achievements();
      const float s = ui::Scale();
      ImDrawList *dl = ImGui::GetWindowDrawList();
      const float width = mx.x - mn.x;
      const float summary_h = 84.0f * s;
      const float list_top = mn.y + summary_h + 18.0f * s, list_h = mx.y - list_top;
      if (list_h <= 0.0f)
      {
        return;
      }

      if (groups.empty())
      {
        ui::Text(dl, FontKind::kBody, ImVec2(mn.x + 16.0f * s, mn.y + 16.0f * s), ui::Fade(ui::kPaper, a),
                 L("No achievements available yet.", "Достижения пока недоступны."));
        return;
      }

      const float row_gap = 5.0f * s, group_gap = 15.0f * s;
      const float head_h = ui::FontSize(FontKind::kDisplaySmall) + 12.0f * s;
      const float list_right = mx.x - 15.0f * s;
      const float text_pad = 78.0f * s, stat_w = std::min(136.0f * s, width * 0.27f);
      const float text_w = std::max(1.0f, list_right - mn.x - text_pad - stat_w - 12.0f * s);
      ImFont *heading = ui::Font(FontKind::kHeading), *body = ui::Font(FontKind::kBody);
      const float name_size = ui::FontSize(FontKind::kHeading), desc_size = ui::FontSize(FontKind::kBody);
      struct Row
      {
        RowText text;
        bool unlocked;
        float height, name_height;
      };
      std::vector<Row> rows;
      int got = 0;
      uint32_t score = 0, score_total = 0;
      float content_h = float(groups.size()) * (head_h + group_gap);
      for (const Group &g : groups)
      {
        for (const auto &info : g.items)
        {
          const bool unlocked = am.IsUnlocked(info.id);
          const RowText text = TextFor(info, unlocked);
          const float name_h = heading->CalcTextSizeA(name_size, FLT_MAX, text_w, text.name).y;
          const float desc_h = body->CalcTextSizeA(desc_size, FLT_MAX, text_w, text.description).y;
          const float h = std::max(76.0f * s, 28.0f * s + name_h + desc_h);
          rows.push_back({text, unlocked, h, name_h});
          content_h += h + row_gap;
          score_total += info.gamerscore;
          if (unlocked)
          {
            ++got;
            score += info.gamerscore;
          }
        }
      }
      const int total = static_cast<int>(rows.size());
      ui::FieldPanel(dl, mn, ImVec2(mx.x, mn.y + summary_h), a);
      const float x = mn.x + 16.0f * s, right = mx.x - 16.0f * s;
      char status[96];
      std::snprintf(status, sizeof(status), L("%d/%d UNLOCKED", "ОТКРЫТО %d ИЗ %d"), got, total);
      ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(x, mn.y + 16.0f * s), ui::Fade(ui::kPaper, a), status, 0.07f);
      std::snprintf(status, sizeof(status), "%u / %u G", unsigned(score), unsigned(score_total));
      const float score_w = ui::TextSize(FontKind::kDisplaySmall, status).x;
      ui::Text(dl, FontKind::kDisplaySmall, ImVec2(right - score_w, mn.y + 16.0f * s), ui::Fade(ui::kEmber, a), status);
      const float bar_y = mn.y + 54.0f * s;
      constexpr int ticks = 32;
      const float pitch = (right - x) / ticks;
      for (int i = 0; i < ticks; ++i)
      {
        const float fill = ui::Clamp01(float(got * ticks) / total - i);
        const float left = x + pitch * i;
        dl->AddRectFilled(ImVec2(left, bar_y), ImVec2(left + pitch - 2.0f * s, bar_y + 12.0f * s),
                          ui::Fade(ui::kPaper, 0.12f * a));
        if (fill > 0.0f)
        {
          dl->AddRectFilled(ImVec2(left, bar_y), ImVec2(left + (pitch - 2.0f * s) * fill, bar_y + 12.0f * s),
                            ui::Fade(ui::kEmber, a));
        }
      }

      const float max_scroll = std::max(0.0f, content_h - list_h);
      scroll_target += g_scroll_by;
      g_scroll_by = 0.0f;
      if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows))
      {
        if (ImGui::IsMouseHoveringRect(mn, mx))
        {
          scroll_target -= ImGui::GetIO().MouseWheel * 88.0f * s;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow, true))
        {
          scroll_target += 81.0f * s;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow, true))
        {
          scroll_target -= 81.0f * s;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown, true))
        {
          scroll_target += list_h * 0.9f;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp, true))
        {
          scroll_target -= list_h * 0.9f;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Home, false))
        {
          scroll_target = 0.0f;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_End, false))
        {
          scroll_target = max_scroll;
        }
      }
      scroll_target = std::clamp(scroll_target, 0.0f, max_scroll);
      scroll = ui::Approach(std::min(scroll, max_scroll), scroll_target, 18.0f);

      dl->PushClipRect(ImVec2(mn.x, list_top), mx, true);
      float y = list_top - scroll;
      size_t index = 0;
      for (const Group &g : groups)
      {
        const int unlocked = static_cast<int>(std::count_if(rows.begin() + index, rows.begin() + index + g.items.size(),
                                                            [](const Row &row) { return row.unlocked; }));
        const char *label = SectionTitle(g.section);
        const std::string count = std::to_string(unlocked) + "/" + std::to_string(g.items.size());
        const float count_x = list_right - 8.0f * s - ui::TextSize(FontKind::kDisplaySmall, count.c_str()).x;
        ui::Spaced(dl, FontKind::kDisplaySmall, ImVec2(mn.x + 7.0f * s, y), ui::Fade(ui::kEmber, a), label, 0.10f);
        ui::Text(dl, FontKind::kDisplaySmall, ImVec2(count_x, y), ui::Fade(ui::kDust, a), count.c_str());
        const float line_x = mn.x + 18.0f * s + ui::SpacedSize(FontKind::kDisplaySmall, label, 0.10f).x;
        const float line_y = y + ui::FontSize(FontKind::kDisplaySmall) * 0.57f;
        if (line_x < count_x - 10.0f * s)
        {
          dl->AddLine(ImVec2(line_x, line_y), ImVec2(count_x - 10.0f * s, line_y), ui::Fade(ui::kPaper, 0.16f * a));
        }
        y += head_h;
        for (const auto &info : g.items)
        {
          const Row &row = rows[index++];
          if (y + row.height >= list_top && y <= mx.y)
          {
            const ImVec2 start(mn.x, y), end(list_right, y + row.height);
            ui::FieldPanel(dl, start, end, a);
            const ImU32 tone = row.unlocked ? ui::kEmber : ui::kDust;
            dl->AddRectFilled(start, ImVec2(start.x + 3.0f * s, end.y), ui::Fade(tone, (row.unlocked ? 1.0f : 0.35f) * a));
            const ImVec2 icon_min(start.x + 14.0f * s, y + 12.0f * s), icon_max(icon_min.x + 50.0f * s, icon_min.y + 50.0f * s);
            if (auto *icon = row.text.secret ? nullptr : IconOf(info))
            {
              dl->AddImage(reinterpret_cast<ImTextureID>(icon), icon_min, icon_max, ImVec2(0, 0), ImVec2(1, 1),
                           ui::Fade(ui::kWhite, (row.unlocked ? 1.0f : 0.42f) * a));
            }
            else
            {
              dl->AddRectFilled(icon_min, icon_max, ui::Fade(ui::kPaper, 0.07f * a));
              const ImVec2 q = ui::TextSize(FontKind::kHeading, "?");
              ui::Text(dl, FontKind::kHeading, ImVec2(icon_min.x + (50.0f * s - q.x) * 0.5f,
                                                     icon_min.y + (50.0f * s - q.y) * 0.5f), ui::Fade(tone, a), "?");
            }
            ui::Corners(dl, icon_min, icon_max, 8.0f * s, 1.0f * s, ui::Fade(tone, 0.7f * a));
            const float tx = mn.x + text_pad;
            dl->AddText(heading, name_size, ImVec2(tx, y + 12.0f * s), ui::Fade(ui::kPaper, a), row.text.name, nullptr, text_w);
            dl->AddText(body, desc_size, ImVec2(tx, y + 17.0f * s + row.name_height), ui::Fade(ui::kDust, a),
                        row.text.description, nullptr, text_w);
            char points[24];
            std::snprintf(points, sizeof(points), "%u G", unsigned(info.gamerscore));
            const float edge = end.x - 13.0f * s;
            ui::Text(dl, FontKind::kDisplaySmall,
                     ImVec2(edge - ui::TextSize(FontKind::kDisplaySmall, points).x, y + 12.0f * s), ui::Fade(tone, a), points);
            std::string detail = row.unlocked ? DateOf(am.GetUnlockTime(info.id)) : L("Locked", "Закрыто");
            if (detail.empty())
            {
              detail = L("Unlocked", "Открыто");
            }
            ui::Text(dl, FontKind::kSmall, ImVec2(edge - ui::TextSize(FontKind::kSmall, detail.c_str()).x, y + 42.0f * s),
                     ui::Fade(ui::kDust, a), detail.c_str());
          }
          y += row.height + row_gap;
        }
        y += group_gap;
      }
      dl->PopClipRect();
      if (max_scroll > 0.0f)
      {
        const float tx = mx.x - 4.0f * s;
        const float h = std::min(list_h, std::max(24.0f * s, list_h * list_h / content_h));
        const float top = list_top + (list_h - h) * scroll / max_scroll;
        dl->AddRectFilled(ImVec2(tx, list_top), mx, ui::Fade(ui::kPaper, 0.08f * a));
        dl->AddRectFilled(ImVec2(tx, top), ImVec2(mx.x, top + h), ui::Fade(ui::kEmber, 0.8f * a));
      }
    }
  };
} // namespace

namespace ao2::ach
{
  void Setup(const std::filesystem::path &cache_root)
  {
    auto *ks = rex::system::kernel_state();
    if (!ks)
    {
      return;
    }
    const auto db = ks->title_xdbf();
    if (!db.is_valid())
    {
      REXLOG_WARN("achievements: no XDBF in the title");
      return;
    }
    const char *code = ao2::lang::Code();
    LoadPackageSpas();
    size_t from_packages = 0;
    const std::vector<Entry> all = AllAchievements(db, from_packages);
    std::vector<rex::system::AchievementInfo> list;
    for (const auto &[src, e] : all)
    {
      Text t = TextIn(*src, e, code);
      rex::system::AchievementInfo info;
      info.id = uint32_t(e.id);
      info.label = t.label;
      info.description = t.description;
      info.unachieved_description = t.locked;
      info.image_id = uint32_t(e.image_id);
      info.gamerscore = uint32_t(e.gamerscore);
      info.flags = uint32_t(e.flags);
      if (src != &db && !cache_root.empty())
      {
        // Not in the title's XDBF, where the icon cache looks: the PNG Export writes.
        info.icon_path = rex::path_to_utf8(IconFile(cache_root, info.image_id));
      }
      list.push_back(std::move(info));
    }
    size_t count = list.size();
    ks->achievements().ReplaceAchievements(std::move(list));
    static bool registered = false;
    if (!registered)
    {
      registered = true;
      ks->achievements().RegisterNotificationCallback(
          [](const rex::system::AchievementEvent &e) { PushToast(e.achievement); });
    }
    REXLOG_INFO("achievements: {} in '{}' ({} from {} downloadable content package(s))", count, code,
                from_packages, g_spas.size());
    if (!cache_root.empty())
    {
      Export(cache_root, all);
    }
  }

  void Progress(int &got, int &total)
  {
    got = total = 0;
    auto *ks = rex::system::kernel_state();
    if (!ks)
    {
      return;
    }
    auto &am = ks->achievements();
    for (const auto &info : am.ListAchievements())
    {
      ++total;
      got += am.IsUnlocked(info.id) ? 1 : 0;
    }
  }

  void TestNotice()
  {
    auto *ks = rex::system::kernel_state();
    if (!ks)
    {
      return;
    }
    // One the game shows before it is unlocked, another each time.
    static size_t next = 0;
    const auto list = ks->achievements().ListAchievements();
    for (size_t i = 0; i < list.size(); ++i)
    {
      const auto &info = list[(next + i) % list.size()];
      if (info.flags & 0x8)
      {
        next = (next + i + 1) % list.size();
        PushToast(info);
        return;
      }
    }
  }

  void ScrollBy(float pixels)
  {
    g_scroll_by += pixels;
  }

  void DrawTab(ImVec2 min, ImVec2 max, bool appearing, float alpha)
  {
    static std::unique_ptr<AchievementsMenu> tab;
    auto *ks = rex::system::kernel_state();
    if (!ks)
    {
      return;
    }
    if (appearing || !tab)
    {
      // Built again (the list may have changed), scrolled where it was.
      float scroll = tab ? tab->scroll_target : 0.0f;
      tab = std::make_unique<AchievementsMenu>(ks->achievements().ListAchievements());
      tab->scroll = tab->scroll_target = scroll;
    }
    tab->Draw(min, max, alpha);
  }
} // namespace ao2::ach
