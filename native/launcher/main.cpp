// Galaxy Angel II launcher: imports the player's disc images once, then starts
// the games. Each disc's recompiled program is its own engine binary next to
// this one; the engines switch discs (and programs) by themselves.
//
// Every setting is also a command-line option (ga2 --help lists them all).
//
//   ga2                         menu (drop .iso files on the window to import)
//   ga2 <iso>...                import the images (once) and start the first one's game
//   ga2 --import <iso>...       import from the command line
//   ga2 --list                  show imported discs and start entries
//   ga2 --start <entry|last>    start a game without the menu
//   --data-dir <dir>            library, memory cards, settings and logs (default: <program folder>/data)
//   --engine-dir <dir>          where the ga2_<disc> engines are (default: next to ga2)
#include "runtime/ga2_gamepad.h"
#include "library.h"
#include "runtime/ga2_menu_select.h"

#include <raylib.h>
#include "runtime/ga2_ui_font.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <cstring>
#include <atomic>
#include <iostream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "process.h"
#include "settings.h"
#include "assets.h"
#include "mods.h"

namespace
{
    using ga2::Settings;
    namespace ui = ga2_ui_font;

    // The UI font (native/fonts, next to the launcher); GA2_UI_FONT overrides it. Missing: raylib's default font.
    void chooseFont()
    {
        const std::string chosen = ga2::getEnvironment("GA2_UI_FONT");
        ui::setFile(chosen.empty() ? ga2::executableDirectory() / "fonts" / "NotoSansJP-Medium.otf"
                                   : ga2::pathFromUtf8(chosen));
    }
    std::filesystem::path settingsFile(const ga2::Library &library) { return library.dataDir() / "settings.ini"; }

    // <data>/mods/<disc program>/ holds files that replace the disc's own
    // (same path as on the disc). The engines read $GA2_MODS.
    // <data>/mods: loose per-disc folders and installed mods (mods.h); sets
    // GA2_MODS / GA2_TEXTURE_PACKS for the chosen language.
    void prepareMods(const ga2::Library &library, const std::string &language)
    {
        const auto mods = library.dataDir() / "mods";
        std::error_code error;
        std::filesystem::create_directories(mods, error);
        for (const auto &known : ga2::knownDiscs())
            std::filesystem::create_directories(mods / (known.bootPath + 1), error);
        std::ofstream readme(mods / "README.txt", std::ios::trunc);
        readme << "Galaxy Angel II mods (full guide: docs/MODDING.md)\n\n"
                  "Installed mods: one folder per mod, holding\n"
                  "  mod.json      {\"name\": ..., \"version\": ..., \"author\": ..., \"description\": ...,\n"
                  "                 \"language\": \"en\"   <- only for language packs}\n"
                  "  files/<disc program>/<disc path>   disc files to replace or add\n"
                  "  textures/.../<hash>.png            texture replacements, any resolution\n"
                  "Turn mods on and order them on the launcher's Mods screen (M).\n"
                  "A language pack is used whenever its language is chosen in Options.\n\n"
                  "Loose files: the folders below replace disc files of the same path, under every mod:\n";
        for (const auto &known : ga2::knownDiscs())
            readme << "  " << (known.bootPath + 1) << "  " << known.label << '\n';
        readme << "Example: SLPM_662.43/ADV.DAT replaces ADV.DAT on the Zettai disc.\n";
        ga2::Mods(library.dataDir()).applyToEnvironment(language);
    }

    // The display's height in pixels: the monitor the launcher's window was on, else (started from the command
    // line, no window yet) read through a hidden window; 0 when there is no display.
    int g_displayHeight = 0;
    int displayHeight()
    {
        if (g_displayHeight > 0)
            return g_displayHeight;
        if (IsWindowReady())
            return g_displayHeight = GetMonitorHeight(GetCurrentMonitor());
        SetTraceLogLevel(LOG_WARNING);
        SetConfigFlags(FLAG_WINDOW_HIDDEN);
        InitWindow(1, 1, "ga2");
        if (IsWindowReady())
        {
            g_displayHeight = GetMonitorHeight(GetCurrentMonitor());
            CloseWindow();
        }
        SetConfigFlags(0);
        return g_displayHeight;
    }

    // Internal resolution "Automatic": decided here, where the display is known, as a PC game picks its detail
    // (the engine's renderer starts before its window and could only guess): 4x (16 samples) from 1200 display
    // lines up, 2x (4) below, native under 700; 2x in VR; native on ARM (the Steam Frame).
    void resolveAutomaticResolution(const Settings &settings)
    {
        const char *value = std::getenv("GA2_PGS_SSAA");
        if (!value || std::string(value) != "auto")
            return;
#if defined(__aarch64__) || defined(_M_ARM64)
        const char *pick = "1";
#else
        const int height = settings.value("vr") == "1" ? 0 : displayHeight();
        const char *pick = settings.value("vr") == "1" ? "4" : height >= 1200 ? "16" : height >= 700 ? "4" : height > 0 ? "1" : "auto";
#endif
        ga2::setEnvironment("GA2_PGS_SSAA", pick);
    }

    // The options as the file has them now (the engines save changes made in game there), handed to the next engine.
    void refreshEnvironment(const ga2::Library &library)
    {
        const Settings settings = Settings::load(settingsFile(library));
        settings.applyToEnvironment(library.dataDir());
        resolveAutomaticResolution(settings);
        prepareMods(library, settings.value("language"));
    }

    // Exit status of an engine that left the next command in the handoff file
    // (LoadExecPS2 to another disc's program); matches the runtime.
    constexpr int kHandoffExitCode = 75;

    // Runs the engine to completion, following program handoffs between the
    // per-disc engines; output goes to <data>/logs/<entry>.log.
    // `refresh` runs before a handoff's next engine starts: the player may have changed options in game (settings.ini).
    int runEngine(std::vector<std::string> command, const std::filesystem::path &log, const std::function<void()> &refresh)
    {
        std::filesystem::create_directories(log.parent_path());
        const auto handoff = log.parent_path() / "handoff.txt";
        ga2::setEnvironment("GA2_HANDOFF_FILE", ga2::pathUtf8(handoff));
#ifndef _WIN32
        // A packaged build keeps libps2_runtime.so next to the engines.
        const std::string engineDir = ga2::pathUtf8(ga2::pathFromUtf8(command.front()).parent_path());
        const std::string previous = ga2::getEnvironment("LD_LIBRARY_PATH");
        ga2::setEnvironment("LD_LIBRARY_PATH", previous.empty() ? engineDir : engineDir + ":" + previous);
#endif
        for (bool append = false;; append = true)
        {
            std::error_code ignored;
            std::filesystem::remove(handoff, ignored);
            const int code = ga2::spawnAndWait(command, log, append);
            if (code != kHandoffExitCode || !std::filesystem::exists(handoff))
                return code;
            std::ifstream in(handoff);
            std::vector<std::string> next;
            for (std::string line; std::getline(in, line);)
            {
                if (!line.empty() && line.back() == '\r') line.pop_back();
                next.push_back(line);
            }
            if (next.empty())
                return code;
            command = std::move(next);
            if (refresh) refresh();
        }
    }

    std::filesystem::path logFor(const ga2::Library &library, const ga2::StartEntry &entry)
    {
        return library.dataDir() / "logs" / (std::string(entry.id) + ".log");
    }

    const ga2::StartEntry *entryById(std::string_view id)
    {
        for (const auto &entry : ga2::startEntries())
            if (id == entry.id) return &entry;
        return nullptr;
    }

    // --- menu ---------------------------------------------------------------

    struct Palette
    {
        Color background{12, 16, 34, 255}, panel{24, 32, 64, 255}, accent{120, 180, 255, 255};
        Color text{230, 236, 250, 255}, dim{130, 140, 170, 255}, warn{255, 190, 90, 255}, ok{120, 220, 150, 255};
    };

    class Menu
    {
    public:
        Menu(ga2::Library &library, std::filesystem::path engineDir)
            : m_library(library), m_engineDir(std::move(engineDir)), m_settings(Settings::load(settingsFile(library))) {}

        ~Menu()
        {
            if (m_worker.joinable())
            {
                m_progress.cancel = true;
                m_worker.join();
            }
        }

        void run()
        {
            chooseFont();
            for (;;)
            {
                openWindow();
                const ga2::StartEntry *start = loop();
                if (start) m_settings.lastGame = start->id;
                // Largest whole multiple of 640x448 that fits the monitor.
                const int monitor = GetCurrentMonitor();
                m_settings.windowScale = std::max(1, std::min(GetMonitorWidth(monitor) * 9 / 10 / 640,
                                                              GetMonitorHeight(monitor) * 9 / 10 / 448));
                g_displayHeight = GetMonitorHeight(monitor);
                m_settings.save(settingsFile(m_library));
                ui::shutdown(); // the atlases are textures of this window
                CloseWindow();
                if (!start) return;
                try
                {
                    m_settings.applyToEnvironment(m_library.dataDir());
                    resolveAutomaticResolution(m_settings);
                    prepareMods(m_library, m_settings.value("language"));
                    const int code = runEngine(m_library.engineCommand(*start, m_engineDir), logFor(m_library, *start),
                                               [this] { refreshEnvironment(m_library); });
                    std::lock_guard lock(m_mutex);
                    m_status = code == 0 ? std::string("Returned from ") + start->title
                                         : std::string(start->title) + " stopped (code " + std::to_string(code) +
                                               "); see " + logFor(m_library, *start).string();
                }
                catch (const std::exception &error)
                {
                    std::lock_guard lock(m_mutex);
                    m_status = std::string("Could not start ") + start->title + ": " + error.what();
                }
                m_settings = Settings::load(settingsFile(m_library));
            }
        }

    private:
        void openWindow()
        {
            SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT);
            InitWindow(1280, 720, "Galaxy Angel II PC " GA2_VERSION);
            SetTargetFPS(60);
            SetExitKey(KEY_NULL);
        }

        bool importing() const { return m_worker.joinable() && !m_workerDone; }
        // Disc import (not just skybox rendering) in progress: games wait for it.
        bool importingDiscs() const { return importing() && m_discImport; }

        void startImport(std::vector<std::filesystem::path> images)
        {
            if (m_worker.joinable()) m_worker.join();
            m_workerDone = false;
            m_discImport = true;
            m_worker = std::thread([this, images = std::move(images)] {
                for (const auto &image : images)
                {
                    {
                        std::lock_guard lock(m_mutex);
                        m_importing = ga2::pathUtf8(image.filename());
                    }
                    try
                    {
                        const std::string id = m_library.import(image, &m_progress);
                        const ga2::KnownDisc *known = ga2::knownDisc(id);
                        {
                            std::lock_guard lock(m_mutex);
                            m_status = "Added " + std::string(known->label) + "; rendering its space skybox...";
                        }
                        std::string why;
                        const bool sky = ga2::ensureSkybox(m_library, *known, m_engineDir, why);
                        std::lock_guard lock(m_mutex);
                        m_status = "Added " + std::string(known->label) + (sky ? "" : " (no skybox: " + why + ")");
                    }
                    catch (const std::exception &error)
                    {
                        std::lock_guard lock(m_mutex);
                        m_status = error.what();
                    }
                }
                m_workerDone = true;
            });
        }

        // Disc images in the isos folders (<data folder>/isos and isos beside the
        // launcher) that are not added yet. For systems without drag and drop: the
        // Steam Frame, Steam Deck game mode, a TV with a pad.
        std::vector<std::filesystem::path> folderImages() const
        {
            std::set<std::filesystem::path> known;
            std::error_code ec;
            for (const auto &disc : m_library.discs())
                known.insert(std::filesystem::weakly_canonical(disc.image, ec));
            std::vector<std::filesystem::path> out;
            for (const auto &dir : {m_library.dataDir() / "isos", m_engineDir / "isos"})
                for (const auto &entry : std::filesystem::directory_iterator(dir, ec))
                {
                    std::string ext = entry.path().extension().string();
                    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
                    if (ext == ".iso" && entry.is_regular_file(ec) &&
                        !known.count(std::filesystem::weakly_canonical(entry.path(), ec)))
                    {
                        // A second image of a disc that can be played already is left alone (dropping it on the window
                        // still replaces the first); hashing it at every start would take minutes.
                        const std::string id = ga2::Library::identify(entry.path());
                        const auto disc = id.empty() ? std::nullopt : m_library.disc(id);
                        if (!disc || !disc->available) // (or its image was moved here)
                            out.push_back(entry.path());
                    }
                }
            return out;
        }

        void importFolderImages()
        {
            if (importing())
                return;
            std::vector<std::filesystem::path> images = folderImages();
            if (images.empty())
            {
                std::lock_guard lock(m_mutex);
                m_status = "No new disc images in " + ga2::pathUtf8(m_library.dataDir() / "isos");
                return;
            }
            startImport(std::move(images));
        }

        // Skyboxes for discs imported before the launcher rendered them.
        void startMissingSkyboxes()
        {
            std::vector<const ga2::KnownDisc *> missing;
            for (const auto &known : ga2::knownDiscs())
                if (const auto disc = m_library.disc(known.id); disc && disc->available &&
                                                               !std::filesystem::exists(ga2::skyboxFile(m_library, known)))
                    missing.push_back(&known);
            if (missing.empty() || importing())
                return;
            if (m_worker.joinable()) m_worker.join();
            m_workerDone = false;
            m_discImport = false;
            m_worker = std::thread([this, missing] {
                for (const ga2::KnownDisc *known : missing)
                {
                    {
                        std::lock_guard lock(m_mutex);
                        m_importing = std::string("space skybox for ") + known->label;
                    }
                    std::string why;
                    if (!ga2::ensureSkybox(m_library, *known, m_engineDir, why))
                    {
                        std::lock_guard lock(m_mutex);
                        m_status = std::string("No space skybox: ") + why;
                        break;
                    }
                }
                m_workerDone = true;
            });
        }

        const ga2::StartEntry *loop()
        {
            const auto &entries = ga2::startEntries();
            {
                std::error_code ec;
                std::filesystem::create_directories(m_library.dataDir() / "isos", ec);
            }
            if (!folderImages().empty())
                importFolderImages();
            startMissingSkyboxes();
            while (!WindowShouldClose())
            {
                if (IsFileDropped())
                {
                    FilePathList dropped = LoadDroppedFiles();
                    std::vector<std::filesystem::path> images;
                    for (unsigned i = 0; i < dropped.count; ++i) images.emplace_back(dropped.paths[i]);
                    UnloadDroppedFiles(dropped);
                    if (!importing()) startImport(std::move(images));
                }
                // R or Triangle / Y: add the images in the isos folders.
                if (IsKeyPressed(KEY_R) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_FACE_UP))
                    importFolderImages();
                const bool up = IsKeyPressed(KEY_UP) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_UP);
                const bool down = IsKeyPressed(KEY_DOWN) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_DOWN);
                const bool confirm = IsKeyPressed(KEY_ENTER) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) ||
                                     IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_FACE_DOWN);
                // A row is highlighted while the pointer is over it, or after Up / Down until the mouse moves again;
                // a click starts the hovered row, Enter / Circle the one the keys chose (and nothing otherwise).
                const Vector2 mouse = GetMousePosition();
                const Vector2 moved = GetMouseDelta();
                const int hovered = entryAt(mouse);
                const bool clicked = hovered >= 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT);
                m_select.begin(hovered, moved.x != 0.0f || moved.y != 0.0f, IsMouseButtonPressed(MOUSE_BUTTON_LEFT));
                if (up) m_select.move(-1, int(entries.size()));
                if (down) m_select.move(1, int(entries.size()));
                const int chosen = clicked ? hovered : confirm ? m_select.keySelection() : -1;
                // Options screen: O key or the Options button.
                // Pads: Select / View opens Mods, Start / Menu Options.
                if (IsKeyPressed(KEY_M) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_MIDDLE_LEFT) ||
                    (CheckCollisionPointRec(mouse, modsButton()) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)))
                {
                    modsScreen();
                    continue;
                }
                if (IsKeyPressed(KEY_O) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_MIDDLE_RIGHT) ||
                    (CheckCollisionPointRec(mouse, optionsButton()) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)))
                {
                    optionsScreen();
                    continue;
                }
                if (IsKeyPressed(KEY_ESCAPE) && !importing()) break;
                if (chosen >= 0 && !importingDiscs())
                {
                    const auto &entry = entries[size_t(chosen)];
                    if (m_library.canStart(entry)) return &entry;
                    std::lock_guard lock(m_mutex);
                    m_status = std::string(entry.title) + " needs discs that are not added yet";
                }
                draw();
            }
            if (m_worker.joinable())
            {
                m_progress.cancel = true;
                m_worker.join();
                m_progress.cancel = false;
            }
            return nullptr;
        }

        static constexpr int kEntryTop = 140, kEntryPitch = 74, kEntryHeight = 66;

        // Start-entry row under a window point, or -1 (the rows draw() lays out).
        static int entryAt(Vector2 point)
        {
            const int w = GetScreenWidth();
            const int count = int(ga2::startEntries().size());
            for (int i = 0; i < count; ++i)
            {
                const int top = kEntryTop + i * kEntryPitch - 8;
                if (point.x >= 48 && point.x < w - 48 && point.y >= top && point.y < top + kEntryHeight)
                    return i;
            }
            return -1;
        }

        static Rectangle optionsButton() { return Rectangle{float(GetScreenWidth() - 220), 40.0f, 170.0f, 38.0f}; }
        static Rectangle modsButton() { return Rectangle{float(GetScreenWidth() - 410), 40.0f, 170.0f, 38.0f}; }

        // Installed mods: Enter / click toggles, [ and ] (or Page Up/Down)
        // change the priority, Esc returns.
        void modsScreen()
        {
            ga2::Mods mods(m_library.dataDir());
            ga2_menu::Selector select; // highlighted row: hovered, or chosen with the keys
            const std::string language = m_settings.value("language");
            while (!WindowShouldClose())
            {
                const auto &list = mods.list();
                const Vector2 mouse = GetMousePosition();
                const Rectangle back{48.0f, float(GetScreenHeight() - 80), 160.0f, 40.0f};
                if (IsKeyPressed(KEY_ESCAPE) || IsKeyPressed(KEY_BACKSPACE) ||
                    IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) ||
                    IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_MIDDLE_LEFT) ||
                    (CheckCollisionPointRec(mouse, back) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)))
                    break;
                auto rowRect = [&](size_t i) {
                    return Rectangle{48.0f, 140.0f + 64.0f * float(i), float(GetScreenWidth() - 96), 58.0f};
                };
                bool changed = false;
                if (!list.empty())
                {
                    int hovered = -1;
                    for (size_t i = 0; i < list.size(); ++i)
                        if (CheckCollisionPointRec(mouse, rowRect(i))) hovered = int(i);
                    select.begin(hovered, GetMouseDelta().x != 0.0f || GetMouseDelta().y != 0.0f, IsMouseButtonPressed(MOUSE_BUTTON_LEFT));
                    if (IsKeyPressed(KEY_UP) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_UP)) select.move(-1, int(list.size()));
                    if (IsKeyPressed(KEY_DOWN) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_DOWN)) select.move(1, int(list.size()));
                    // A click acts on the hovered row; Enter, Space and the priority keys on the row the keys chose.
                    if (hovered >= 0 && IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && list[size_t(hovered)].language.empty())
                    {
                        mods.setEnabled(list[size_t(hovered)].id, !mods.enabled(list[size_t(hovered)].id));
                        changed = true;
                    }
                    const int chosen = select.keySelection();
                    if (chosen >= 0)
                    {
                        const ga2::ModInfo &mod = list[size_t(chosen)];
                        if ((IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_SPACE) ||
                             IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_FACE_DOWN)) && mod.language.empty())
                        {
                            mods.setEnabled(mod.id, !mods.enabled(mod.id));
                            changed = true;
                        }
                        const int delta = (IsKeyPressed(KEY_LEFT_BRACKET) || IsKeyPressed(KEY_PAGE_UP) ||
                                           IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_TRIGGER_1)) ? -1
                                          : (IsKeyPressed(KEY_RIGHT_BRACKET) || IsKeyPressed(KEY_PAGE_DOWN) ||
                                             IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_TRIGGER_1)) ? 1 : 0;
                        if (delta)
                        {
                            const std::string id = mod.id;
                            mods.move(id, delta);
                            for (size_t i = 0; i < mods.list().size(); ++i)
                                if (mods.list()[i].id == id) select.adopt(int(i));
                            changed = true;
                        }
                    }
                }
                if (changed) mods.save();

                const Palette p;
                BeginDrawing();
                ClearBackground(p.background);
                ui::draw("MODS", 60, 40, 44, p.text);
                ui::draw(("Folder: " + (m_library.dataDir() / "mods").string()).c_str(), 64, 92, 18, p.dim);
                if (list.empty())
                    ui::draw("No mods installed. Put mod folders (with a mod.json) in the folder above.", 60, 150, 22, p.dim);
                for (size_t i = 0; i < list.size(); ++i)
                {
                    const ga2::ModInfo &mod = list[i];
                    const Rectangle r = rowRect(i);
                    if (int(i) == select.shown()) DrawRectangleRec(r, p.panel);
                    const bool active = mod.language.empty() ? mods.enabled(mod.id) : mod.language == language;
                    DrawRectangleLines(int(r.x) + 14, int(r.y) + 16, 24, 24, active ? p.ok : p.dim);
                    if (active) DrawRectangle(int(r.x) + 19, int(r.y) + 21, 14, 14, p.ok);
                    std::string title = mod.name + (mod.version.empty() ? "" : "  " + mod.version);
                    if (!mod.language.empty()) title += "   [language pack: " + mod.language + ", follows Options > Language]";
                    ui::draw(title.c_str(), int(r.x) + 54, int(r.y) + 6, 22, mod.error.empty() ? p.text : p.warn);
                    const std::string detail = !mod.error.empty() ? "mod.json: " + mod.error
                                               : mod.description + (mod.author.empty() ? "" : "  -  " + mod.author);
                    ui::draw(detail.c_str(), int(r.x) + 54, int(r.y) + 34, 16, mod.error.empty() ? p.dim : p.warn);
                }
                ui::draw("Enter / A / click: on or off    [ ] or LB / RB: priority (top wins)    Esc / B: back", 60, GetScreenHeight() - 130, 20, p.dim);
                DrawRectangleRec(back, CheckCollisionPointRec(mouse, back) ? p.panel : p.background);
                DrawRectangleLinesEx(back, 1.0f, p.dim);
                ui::draw("Back (Esc)", int(back.x) + 22, int(back.y) + 10, 20, p.text);
                EndDrawing();
            }
        }

        static constexpr int kOptionTop = 130, kOptionPitch = 50;

        // Rows that fit above the help line; the list scrolls past them.
        static size_t visibleOptions() { return size_t(std::max(1, (GetScreenHeight() - kOptionTop - 150) / kOptionPitch)); }

        static Rectangle optionRow(size_t index, size_t first)
        {
            if (index < first || index >= first + visibleOptions()) return Rectangle{0, 0, 0, 0};
            return Rectangle{48.0f, float(kOptionTop + int(index - first) * kOptionPitch), float(GetScreenWidth() - 96), 44.0f};
        }

        // The editable number of a row (the frame rate's Custom): its entry box in the row, or an empty rectangle.
        // The box is drawn after "< Custom:" in the value column.
        static Rectangle numberBox(const Rectangle &row)
        {
            return Rectangle{row.x + row.width * 0.45f + float(ui::measure("< Custom: ", 22)), row.y + 5.0f, 86.0f, row.height - 10.0f};
        }

        // Up/Down choose an option, Left/Right (or clicks: left = next, right = previous) change it; Esc or Back
        // returns. An option with an editable number (Custom) takes typed digits (Enter or leaving the row keeps
        // them, a number in range applies as you type); the mouse wheel over the box steps by 1 (Shift: 10).
        // Nothing is highlighted unless the pointer is over a row or the keys chose one.
        void optionsScreen()
        {
            const auto &table = ga2::options();
            ga2_menu::Selector select;
            size_t first = 0;
            std::string edit; // digits typed into the number of row `editRow`
            int editRow = -1;
            while (GetCharPressed() != 0) {} // nothing typed before this screen counts
            // The typed number, brought into range and kept.
            // `force` (Enter) brings an out-of-range number into range; leaving the row drops it.
            auto commitEdit = [&](bool force = false) {
                int typed = 0;
                if (editRow >= 0 && ga2_options::parseWhole(edit, typed) &&
                    (force || (typed >= table[size_t(editRow)].customMin && typed <= table[size_t(editRow)].customMax)))
                {
                    m_settings.setNumber(size_t(editRow), typed);
                    m_settings.save(settingsFile(m_library));
                }
                edit.clear();
                editRow = -1;
            };
            while (!WindowShouldClose())
            {
                const Vector2 mouse = GetMousePosition();
                const Rectangle back{48.0f, float(GetScreenHeight() - 80), 160.0f, 40.0f};
                const int chosenBefore = select.keySelection();
                const bool customChosen = chosenBefore >= 0 && ga2_options::hasCustom(table[size_t(chosenBefore)]) &&
                                          m_settings.choice(size_t(chosenBefore)) == table[size_t(chosenBefore)].customChoice;
                // Backspace deletes a digit while a number is chosen (Esc leaves).
                if (IsKeyPressed(KEY_ESCAPE) || (IsKeyPressed(KEY_BACKSPACE) && !customChosen) ||
                    IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_FACE_RIGHT) ||
                    (CheckCollisionPointRec(mouse, back) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)))
                {
                    commitEdit();
                    break;
                }
                const float wheel = GetMouseWheelMove();
                const bool shift = IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT);
                const size_t visible = visibleOptions();
                int hovered = -1;
                if (wheel != 0.0f)
                {
                    // Over a number's box the wheel steps it; elsewhere it scrolls the list.
                    bool stepped = false;
                    for (size_t i = first; i < std::min(table.size(), first + visible); ++i)
                        if (ga2_options::hasCustom(table[i]) && m_settings.choice(i) == table[i].customChoice &&
                            CheckCollisionPointRec(mouse, numberBox(optionRow(i, first))))
                        {
                            commitEdit();
                            m_settings.setNumber(i, m_settings.number(i) + (wheel > 0.0f ? 1 : -1) * (shift ? 10 : 1));
                            m_settings.save(settingsFile(m_library));
                            stepped = true;
                        }
                    if (!stepped && table.size() > visible)
                        first = size_t(std::clamp(int(first) - int(wheel), 0, int(table.size() - visible)));
                }
                for (size_t i = 0; i < table.size(); ++i)
                    if (CheckCollisionPointRec(mouse, optionRow(i, first))) hovered = int(i);
                const bool pressed = IsMouseButtonPressed(MOUSE_BUTTON_LEFT), pressedRight = IsMouseButtonPressed(MOUSE_BUTTON_RIGHT);
                select.begin(hovered, GetMouseDelta().x != 0.0f || GetMouseDelta().y != 0.0f, pressed || pressedRight);
                const bool up = IsKeyPressed(KEY_UP) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_UP);
                const bool down = IsKeyPressed(KEY_DOWN) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_DOWN);
                if (up) select.move(-1, int(table.size()));
                if (down) select.move(1, int(table.size()));
                // Digits typed over a row with a number choose that row.
                std::string typed;
                for (int ch = GetCharPressed(); ch != 0; ch = GetCharPressed())
                    if (ch >= '0' && ch <= '9') typed += char(ch);
                if (!typed.empty() && select.keySelection() < 0 && hovered >= 0 && ga2_options::hasCustom(table[size_t(hovered)]))
                    select.adopt(hovered);
                // Clicking the box of the Custom value puts the keys in it.
                if (pressed && hovered >= 0 && ga2_options::hasCustom(table[size_t(hovered)]) &&
                    m_settings.choice(size_t(hovered)) == table[size_t(hovered)].customChoice &&
                    CheckCollisionPointRec(mouse, numberBox(optionRow(size_t(hovered), first))))
                    select.adopt(hovered);
                const int row = select.keySelection();
                if (row != editRow) commitEdit(); // the keys left the row (or the mouse took over)
                int delta = 0, target = -1;
                if (row >= 0)
                {
                    target = row;
                    const ga2_options::Option &option = table[size_t(row)];
                    if (ga2_options::hasCustom(option))
                    {
                        for (char ch : typed)
                            if (edit.size() < 3) { edit += ch; editRow = row; }
                        if ((IsKeyPressed(KEY_BACKSPACE) || IsKeyPressedRepeat(KEY_BACKSPACE)) && !edit.empty()) edit.pop_back();
                        int number = 0;
                        // A number in range applies at once; the rest waits for Enter or leaving the row.
                        if (!typed.empty() && ga2_options::parseWhole(edit, number) && number >= option.customMin && number <= option.customMax)
                        {
                            m_settings.setNumber(size_t(row), number);
                            m_settings.save(settingsFile(m_library));
                        }
                    }
                    if (IsKeyPressed(KEY_ENTER) || IsKeyPressed(KEY_KP_ENTER))
                    {
                        if (!edit.empty()) { commitEdit(true); target = -1; }
                        else delta = 1;
                    }
                    if (IsKeyPressed(KEY_RIGHT) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_RIGHT) ||
                        IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_RIGHT_FACE_DOWN))
                        delta = 1;
                    if (IsKeyPressed(KEY_LEFT) || IsGamepadButtonPressed(ga2_gamepad::index(), GAMEPAD_BUTTON_LEFT_FACE_LEFT))
                        delta = -1;
                    if (delta) commitEdit();
                    // The list scrolls to show the row the keys moved to.
                    if (up || down)
                    {
                        if (row >= int(first) + int(visible)) first = size_t(row) + 1 - visible;
                        if (row < int(first)) first = size_t(row);
                    }
                }
                // A click acts on the hovered row (left: next, right: previous), except inside a number's box.
                if (hovered >= 0 && (pressed || pressedRight))
                {
                    const bool inBox = ga2_options::hasCustom(table[size_t(hovered)]) &&
                                       m_settings.choice(size_t(hovered)) == table[size_t(hovered)].customChoice &&
                                       CheckCollisionPointRec(mouse, numberBox(optionRow(size_t(hovered), first)));
                    if (!inBox) { target = hovered; delta = pressed ? 1 : -1; }
                }
                if (delta && target >= 0)
                {
                    m_settings.step(size_t(target), delta);
                    m_settings.save(settingsFile(m_library));
                }

                const Palette p;
                BeginDrawing();
                ClearBackground(p.background);
                ui::draw("OPTIONS", 60, 40, 44, p.text);
                ui::draw("Saved automatically; used the next time a game starts. In a game, F2 opens these options.", 64, 90, 18, p.dim);
                const int shown = select.shown();
                for (size_t i = first; i < std::min(table.size(), first + visibleOptions()); ++i)
                {
                    const Rectangle r = optionRow(i, first);
                    const bool highlighted = int(i) == shown;
                    if (highlighted)
                    {
                        DrawRectangleRec(r, p.panel);
                        DrawRectangle(int(r.x), int(r.y), 6, int(r.height), p.accent);
                    }
                    ui::draw(table[i].label, int(r.x) + 24, int(r.y) + 12, 22, p.text);
                    const bool custom = ga2_options::hasCustom(table[i]) && m_settings.choice(i) == table[i].customChoice;
                    const Color valueColor = highlighted ? p.accent : p.text;
                    if (custom)
                    {
                        // "< Custom: [173] >": the number sits in an entry box.
                        ui::draw("< Custom: ", int(r.x + r.width * 0.45f), int(r.y) + 12, 22, valueColor);
                        const Rectangle box = numberBox(r);
                        const bool editing = editRow == int(i) && !edit.empty();
                        DrawRectangleRec(box, p.background);
                        DrawRectangleLinesEx(box, 1.0f, highlighted ? p.accent : p.dim);
                        const std::string number = editing ? edit + (int(GetTime() * 2.0) % 2 ? "" : "_") : std::to_string(m_settings.number(i));
                        ui::draw(number.c_str(), int(box.x) + 10, int(r.y) + 12, 22, editing ? p.warn : valueColor);
                        ui::draw(">", int(box.x + box.width) + 12, int(r.y) + 12, 22, valueColor);
                    }
                    else
                    {
                        const std::string value = "< " + m_settings.label(i) + " >";
                        ui::draw(value.c_str(), int(r.x + r.width * 0.45f), int(r.y) + 12, 22, valueColor);
                    }
                }
                if (first > 0) ui::draw("^", GetScreenWidth() - 80, kOptionTop - 26, 22, p.dim);
                if (first + visibleOptions() < table.size())
                    ui::draw("v", GetScreenWidth() - 80, kOptionTop + int(visibleOptions()) * kOptionPitch, 22, p.dim);
                if (shown >= 0)
                {
                    std::string help = table[size_t(shown)].help;
                    if (std::string(table[size_t(shown)].key) == "sides" && m_settings.value("sides") == "skybox" &&
                            !std::filesystem::exists(m_library.dataDir() / "assets" / "skybox"))
                        help = "No skybox rendered yet (done from your discs after import; needs Python 3 + Pillow).";
                    else if (ga2_options::hasCustom(table[size_t(shown)]) && m_settings.choice(size_t(shown)) == table[size_t(shown)].customChoice)
                        help += " Type a rate, or use the wheel on it.";
                    drawWrapped(help, 60, GetScreenHeight() - 150, GetScreenWidth() - 120, 20, p.dim);
                }
                DrawRectangleRec(back, CheckCollisionPointRec(mouse, back) ? p.panel : p.background);
                DrawRectangleLinesEx(back, 1.0f, p.dim);
                ui::draw("Back (Esc)", int(back.x) + 22, int(back.y) + 10, 20, p.text);
                EndDrawing();
            }
        }

        // Words wrapped to `width`, one line under the other.
        static void drawWrapped(const std::string &text, int x, int y, int width, int size, Color color)
        {
            std::string line, word;
            auto flush = [&] {
                if (word.empty()) return;
                const std::string trial = line.empty() ? word : line + " " + word;
                if (!line.empty() && ui::measure(trial.c_str(), size) > width)
                {
                    ui::draw(line.c_str(), x, y, size, color);
                    y += size + 4;
                    line = word;
                }
                else
                    line = trial;
                word.clear();
            };
            for (char ch : text)
            {
                if (ch == ' ') flush(); else word += ch;
            }
            flush();
            if (!line.empty()) ui::draw(line.c_str(), x, y, size, color);
        }

        void draw()
        {
            const Palette p;
            const int w = GetScreenWidth(), h = GetScreenHeight();
            BeginDrawing();
            ClearBackground(p.background);
            ui::draw("GALAXY ANGEL II", 60, 40, 48, p.text);
            ui::draw("PC port", 64, 94, 20, p.dim);

            const Rectangle modsRect = modsButton();
            DrawRectangleRec(modsRect, CheckCollisionPointRec(GetMousePosition(), modsRect) ? p.panel : p.background);
            DrawRectangleLinesEx(modsRect, 1.0f, p.dim);
            ui::draw("Mods (M)", int(modsRect.x) + 32, int(modsRect.y) + 9, 20, p.text);
            const Rectangle button = optionsButton();
            DrawRectangleRec(button, CheckCollisionPointRec(GetMousePosition(), button) ? p.panel : p.background);
            DrawRectangleLinesEx(button, 1.0f, p.dim);
            ui::draw("Options (O)", int(button.x) + 18, int(button.y) + 9, 20, p.text);

            const auto &entries = ga2::startEntries();
            int y = kEntryTop;
            for (size_t i = 0; i < entries.size(); ++i)
            {
                const auto &entry = entries[i];
                const bool selected = int(i) == m_select.shown();
                const bool ready = m_library.canStart(entry);
                if (selected) DrawRectangle(48, y - 8, w - 96, kEntryHeight, p.panel);
                if (selected) DrawRectangle(48, y - 8, 6, kEntryHeight, p.accent);
                ui::draw(entry.title, 72, y, 28, ready ? p.text : p.dim);
                {
                    // The title as on the box, at the right when there is room beside the romanised one.
                    const float width = ui::measure(entry.titleJa, 26);
                    const float left = float(w - 72) - width;
                    if (left > 96.0f + ui::measure(entry.title, 28))
                        ui::draw(entry.titleJa, left, float(y), 26, ready ? p.accent : p.dim);
                }
                std::string detail = entry.detail;
                if (!ready)
                {
                    detail += "  -  needs:";
                    for (const char *id : entry.required)
                        if (!m_library.disc(id)) detail += std::string(" ") + ga2::knownDisc(id)->label + ";";
                }
                else
                    for (const char *id : entry.later)
                        if (!m_library.disc(id))
                            detail += std::string("  -  add ") + ga2::knownDisc(id)->label + " before the story reaches it";
                ui::draw(detail.c_str(), 72, y + 32, 18, ready ? p.dim : p.warn);
                y += kEntryPitch;
            }

            // Disc shelf.
            int x = 60;
            const int shelfY = h - 120;
            ui::draw("Discs", x, shelfY + 12, 20, p.dim);
            x += 80;
            for (const auto &known : ga2::knownDiscs())
            {
                const bool have = m_library.disc(known.id).has_value();
                DrawRectangleLines(x, shelfY, 140, 44, have ? p.ok : p.dim);
                ui::draw(known.shortLabel, x + 14, shelfY + 12, 20, have ? p.text : p.dim);
                ui::draw(have ? "added" : "missing", x + 14, shelfY + 46, 14, have ? p.ok : p.warn);
                x += 152;
            }

            std::string footer;
            if (importing())
            {
                const double total = double(std::max<uint64_t>(m_progress.total, 1u));
                const float fraction = float(double(m_progress.done) / total);
                std::lock_guard lock(m_mutex);
                if (m_discImport)
                {
                    footer = "Checking " + m_importing + " ...";
                    DrawRectangle(60, h - 70, w - 120, 12, p.panel);
                    DrawRectangle(60, h - 70, int(float(w - 120) * fraction), 12, p.accent);
                }
                else
                    footer = "Rendering the " + m_importing + " (games can start meanwhile) ...";
            }
            else
            {
                std::lock_guard lock(m_mutex);
                footer = m_status.empty() ? "Drop disc images (.iso) here, or put them in " +
                                                ga2::pathUtf8(m_library.dataDir() / "isos") + " and press R / Triangle (Y)"
                                          : m_status;
            }
            ui::draw(footer.c_str(), 60, h - 44, 20, p.dim);
            EndDrawing();
        }

        ga2::Library &m_library;
        std::filesystem::path m_engineDir;
        Settings m_settings;
        ga2_menu::Selector m_select; // the highlighted start entry
        std::mutex m_mutex;
        std::string m_status, m_importing;
        std::thread m_worker;
        std::atomic<bool> m_workerDone{true};
        std::atomic<bool> m_discImport{false};
        ga2::ImportProgress m_progress;
    };
}

namespace
{
    std::string lower(std::string text)
    {
        for (char &c : text)
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return text;
    }

    // --resolution 4x, --fps 175, --language en, --filter anime4k ...: a stored value ("2", "175", "en"), a menu
    // label ("4x (2560x1792)", case ignored) or its first word ("4x", "native", "on").
    bool parseOptionValue(size_t option, const std::string &raw, int &choice, int &number)
    {
        const auto &o = ga2::options()[option];
        std::string text = lower(raw);
        if (text == "true" || text == "yes") text = "on";
        if (text == "false" || text == "no") text = "off";
        if (ga2_options::parseStored(option, raw, choice, number) || ga2_options::parseStored(option, text, choice, number))
            return true;
        for (size_t c = 0; c < o.choices.size(); ++c)
        {
            if (int(c) == o.customChoice) continue;
            const std::string label = lower(o.choices[c].label);
            const std::string first = label.substr(0, label.find_first_of(" (:"));
            if (text == label || text == first || text == lower(o.choices[c].value))
            {
                choice = int(c);
                return true;
            }
        }
        return false;
    }

    std::string optionFlag(const ga2::Option &o)
    {
        std::string flag = std::string("--") + o.key;
        std::replace(flag.begin(), flag.end(), '_', '-');
        return flag;
    }

    // An option with an "On" choice: the bare flag (--vr, --onscreen-pad) means on.
    int onChoice(const ga2::Option &o)
    {
        for (size_t c = 0; c < o.choices.size(); ++c)
            if (std::string(o.choices[c].value) == "1") return int(c);
        return -1;
    }

    void usage()
    {
        std::cout <<
            "Galaxy Angel II PC " GA2_VERSION "\n\n"
            "usage: ga2 [options] [disc image.iso ...]\n\n"
            "Without arguments the launcher opens. Disc images given on the command line are imported (once) and the\n"
            "first one's game starts.\n\n"
            "  --start <game>         start a game without the launcher: zettai, mugen, mugen-extra, eigou, eigou-2,\n"
            "                         or last (the game started last)\n"
            "  --import <iso>...      import disc images, then exit (with --start: then start)\n"
            "  --list                 imported discs and which games can start\n"
            "  --data-dir <dir>       saves, settings, imported discs, mods, logs (default: the data folder next to\n"
            "                         this program; the per-user folder of earlier versions while it holds data)\n"
            "  --cache-dir <dir>      shader and upscaling caches (default: <data>/cache)\n"
            "  --copy-data-here       copy the per-user data folder of earlier versions into the data folder next to\n"
            "                         this program and use that from now on (the old one is left as it is)\n"
            "  --fullscreen, --windowed\n"
            "  --window-scale <n>     window size as a multiple of 640x448 (1-8)\n"
            "  --engine-dir <dir>     where the ga2_<disc> programs are (default: next to ga2)\n"
            "  --version, --help\n\n"
            "Settings (this run only; the saved settings are unchanged). Values as in the Options screen:\n";
        for (const auto &o : ga2::options())
        {
            std::string values;
            for (size_t c = 0; c < o.choices.size(); ++c)
            {
                if (!values.empty()) values += ", ";
                values += int(c) == o.customChoice ? std::to_string(o.customMin) + "-" + std::to_string(o.customMax)
                                                   : std::string(o.choices[c].value);
            }
            std::string flag = optionFlag(o) + " <value>";
            flag.resize(std::max<size_t>(flag.size() + 1, 25), ' ');
            std::cout << "  " << flag << o.label << ": " << values << "\n";
        }
        std::cout << "\nExamples: ga2 --start zettai --resolution 4x --fps 175 --fullscreen\n"
                     "          ga2 --data-dir /games/ga2-data \"Galaxy Angel II - Zettai Ryouiki no Tobira (Japan).iso\"\n";
    }

    // Keep any existing portable files. In particular, leave links alone when
    // matching legacy directories, so staging cannot copy through them.
    void mergeLegacyData(const std::filesystem::path &source, const std::filesystem::path &dest)
    {
        namespace fs = std::filesystem;
        for (const auto &entry : fs::directory_iterator(source))
        {
            const auto target = dest / entry.path().filename();
            const auto type = fs::symlink_status(target).type();
            if (type == fs::file_type::not_found)
                fs::copy(entry.path(), target, fs::copy_options::recursive | fs::copy_options::copy_symlinks);
            else if (type == fs::file_type::directory && fs::is_directory(entry.symlink_status()))
                mergeLegacyData(entry.path(), target);
        }
    }

    // --copy-data-here: the old per-user folder, copied whole (nothing is moved or deleted).
    bool copyLegacyData(std::filesystem::path &dataDir)
    {
        const auto legacy = ga2::Library::legacyDataDir(), portable = ga2::Library::portableDataDir();
        if (!ga2::Library::holdsData(legacy))
        {
            std::cerr << "no data from an earlier version in " << legacy.string() << "\n";
            return false;
        }
        if (ga2::Library::holdsData(portable))
        {
            std::cerr << portable.string() << " already holds data; nothing was copied\n";
            return false;
        }
        namespace fs = std::filesystem;
        const auto work = portable.parent_path() / ".ga2-data-migration";
        const auto staged = work / "staged", previous = work / "previous";
        bool ownsWork = false, keepWork = false;
        try
        {
            ownsWork = fs::create_directory(work);
            if (!ownsWork)
                throw std::runtime_error("a migration is already in progress or has recovery files in " + work.string());
            if (fs::is_symlink(portable))
                throw std::runtime_error("the portable data folder is a symbolic link");
            const bool hadPortable = fs::exists(portable);
            const auto recursive = fs::copy_options::recursive;
            if (hadPortable)
                fs::copy(portable, staged, recursive | fs::copy_options::copy_symlinks);
            else
                fs::create_directory(staged);
            mergeLegacyData(legacy, staged);

            if (hadPortable)
                fs::rename(portable, previous);
            try
            {
                fs::rename(staged, portable);
            }
            catch (...)
            {
                if (hadPortable)
                {
                    std::error_code restoreError;
                    fs::rename(previous, portable, restoreError);
                    if (restoreError) keepWork = true;
                }
                throw;
            }
        }
        catch (const std::exception &error)
        {
            std::error_code ignored;
            if (ownsWork && !keepWork) fs::remove_all(work, ignored);
            std::cerr << "copying " << legacy.string() << " to " << portable.string() << " failed: " << error.what() << "\n";
            if (keepWork) std::cerr << "The previous portable folder is in " << previous.string() << "\n";
            return false;
        }
        std::error_code ignored;
        fs::remove_all(work, ignored);
        std::cout << "copied " << legacy.string() << " to " << portable.string() << "; it is used from now on (the old folder can be deleted)\n";
        dataDir = portable;
        return true;
    }

    bool isDiscImage(const std::string &arg)
    {
        const std::string l = lower(arg);
        return l.size() > 4 && (l.ends_with(".iso") || l.ends_with(".bin") || l.ends_with(".img"));
    }
}

int main(int argc, char **rawArgv)
{
    const std::vector<std::string> args = ga2::commandLineArguments(argc, rawArgv);
    std::filesystem::path dataDir, cacheDir;
    std::filesystem::path engineDir = ga2::executableDirectory();
    std::vector<std::filesystem::path> imports, images;
    std::string start;
    bool list = false, copyData = false;
    const auto &table = ga2::options();
    const int count = int(args.size());
    auto value = [&](int &i, std::string_view name) -> std::string {
        if (i + 1 >= count) throw std::runtime_error(std::string(name) + " needs a value (see --help)");
        return args[size_t(++i)];
    };
    try
    {
        for (int i = 1; i < count; ++i)
        {
            std::string arg = args[size_t(i)];
            std::string inlineValue;
            bool hasInline = false;
            if (arg.rfind("--", 0) == 0)
                if (const auto equals = arg.find('='); equals != std::string::npos)
                {
                    inlineValue = arg.substr(equals + 1);
                    arg = arg.substr(0, equals);
                    hasInline = true;
                }
            auto next = [&](std::string_view name) { return hasInline ? inlineValue : value(i, name); };
            if (arg == "--help" || arg == "-h")
            {
                usage();
                return 0;
            }
            else if (arg == "--version")
            {
                std::cout << "Galaxy Angel II PC " GA2_VERSION "\n";
                return 0;
            }
            else if (arg == "--data-dir") dataDir = ga2::pathFromUtf8(next(arg));
            else if (arg == "--cache-dir") cacheDir = ga2::pathFromUtf8(next(arg));
            else if (arg == "--engine-dir") engineDir = ga2::pathFromUtf8(next(arg));
            else if (arg == "--start") start = next(arg);
            else if (arg == "--list") list = true;
            else if (arg == "--copy-data-here") copyData = true;
            else if (arg == "--windowed") Settings::overrideForThisRun(ga2_options::Fullscreen, 0, 0);
            else if (arg == "--window-scale") Settings::overrideWindowScale(std::atoi(next(arg).c_str()));
            else if (arg == "--import")
                while (i + 1 < count && std::string_view(args[size_t(i + 1)]).substr(0, 2) != "--")
                    imports.push_back(ga2::pathFromUtf8(args[size_t(++i)]));
            else if (arg.rfind("--", 0) != 0)
                images.push_back(ga2::pathFromUtf8(arg)); // ga2 <image>: import and play
            else
            {
                size_t option = table.size();
                for (size_t o = 0; o < table.size(); ++o)
                    if (arg == optionFlag(table[o])) option = o;
                if (option == table.size())
                {
                    std::cerr << "unknown option " << arg << " (see --help)\n";
                    return 2;
                }
                const auto &o = table[option];
                int choice = 0, number = o.customDefault;
                const bool bare = !hasInline && (i + 1 >= count || std::string_view(args[size_t(i + 1)]).substr(0, 2) == "--" ||
                                                 isDiscImage(args[size_t(i + 1)]));
                if (bare && onChoice(o) >= 0)
                    choice = onChoice(o); // --fullscreen, --vr
                else
                {
                    const std::string text = next(arg);
                    if (!parseOptionValue(option, text, choice, number))
                    {
                        std::cerr << arg << ": unknown value " << text << " (see --help)\n";
                        return 2;
                    }
                }
                Settings::overrideForThisRun(option, choice, number);
            }
        }
    }
    catch (const std::exception &error)
    {
        std::cerr << "ga2: " << error.what() << '\n';
        return 2;
    }
    if (dataDir.empty())
        if (const std::string env = ga2::getEnvironment("GA2_DATA_DIR"); !env.empty()) dataDir = ga2::pathFromUtf8(env);
    if (copyData && !copyLegacyData(dataDir)) return 1;
    if (dataDir.empty()) dataDir = ga2::Library::defaultDataDir();
    // Caches in the data folder too (the engines read GA2_CACHE_DIR), unless given.
    if (cacheDir.empty())
        if (const std::string env = ga2::getEnvironment("GA2_CACHE_DIR"); !env.empty()) cacheDir = ga2::pathFromUtf8(env);
    if (cacheDir.empty()) cacheDir = dataDir / "cache";
    ga2::setEnvironment("GA2_CACHE_DIR", ga2::pathUtf8(cacheDir));
    try
    {
        ga2::Library library(dataDir);
        int failures = 0;
        std::string imageStart;
        imports.insert(imports.end(), images.begin(), images.end());
        for (const auto &image : imports)
        {
            try
            {
                const std::string id = library.import(image);
                std::cout << image.filename().string() << ": " << ga2::knownDisc(id)->label << '\n';
                std::string why;
                if (!ga2::ensureSkybox(library, *ga2::knownDisc(id), engineDir, why))
                    std::cerr << "  no space skybox: " << why << '\n';
                // ga2 <image>: the game that boots from the first image given.
                if (imageStart.empty() && std::find(images.begin(), images.end(), image) != images.end())
                    for (const auto &entry : ga2::startEntries())
                        if (id == entry.bootDisc)
                        {
                            imageStart = entry.id;
                            break;
                        }
            }
            catch (const std::exception &error)
            {
                std::cerr << image.filename().string() << ": " << error.what() << '\n';
                ++failures;
            }
        }
        if (start.empty()) start = imageStart;
        if (list)
        {
            std::cout << "data  " << library.dataDir().string() << '\n';
            for (const auto &disc : library.discs())
                std::cout << "disc  " << disc.id << "  " << disc.image.string() << '\n';
            for (const auto &entry : ga2::startEntries())
                std::cout << "start " << entry.id << (library.canStart(entry) ? "  ready" : "  missing discs") << '\n';
        }
        if (!start.empty())
        {
            Settings settings = Settings::load(settingsFile(library));
            if (start == "last")
            {
                if (settings.lastGame.empty())
                {
                    std::cerr << "no game started yet (--start last)\n";
                    return 2;
                }
                start = settings.lastGame;
            }
            const ga2::StartEntry *entry = entryById(start);
            if (!entry || !library.canStart(*entry))
            {
                std::cerr << "cannot start " << start << (entry ? " (import its discs first)" : " (see --help)") << '\n';
                return 2;
            }
            settings.lastGame = entry->id;
            settings.save(settingsFile(library));
            settings.applyToEnvironment(library.dataDir());
            resolveAutomaticResolution(settings);
            prepareMods(library, settings.value("language"));
            return runEngine(library.engineCommand(*entry, engineDir), logFor(library, *entry),
                             [&library] { refreshEnvironment(library); });
        }
        if (!imports.empty() || list) return failures ? 1 : 0;
        Menu(library, engineDir).run();
        return 0;
    }
    catch (const std::exception &error)
    {
        std::cerr << "ga2: " << error.what() << '\n';
        return 1;
    }
}
