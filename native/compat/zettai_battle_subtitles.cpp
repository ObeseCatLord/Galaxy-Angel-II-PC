// Zettai's battle-voice callback already lays out the caption from the
// stage voice table. Enable that box for translated lines and release it
// when the same voice ends. Discovery credited in docs/LANGUAGE_PACKS.md.
#include "game_overrides.h"
#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ga2_settings.h"
#include "runtime/ps2_memory.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace
{
    constexpr uint32_t kVoiceCallback = 0x164c90;
    constexpr uint32_t kSetBoxText = 0x16cc78;
    constexpr uint32_t kVoiceTextReturn = 0x164d98;
    constexpr uint32_t kBattleScene = 0x2cca6c;
    constexpr uint32_t kVoiceUiEnabled = 0x6f4;
    constexpr uint32_t kSceneBox = 0x828;
    constexpr uint32_t kBoxActive = 0x168;
    constexpr uint32_t kBoxWait = 0x174;

    struct Caption
    {
        uint32_t scene = 0, box = 0, text = 0, speaker = 0;
    } g_caption;

    PS2Runtime::RecompiledFunction g_originalCallback = nullptr, g_originalText = nullptr;

    bool readable(uint32_t address, uint32_t size)
    {
        return address >= 0x10000 && address < PS2_RAM_SIZE && size <= PS2_RAM_SIZE - address;
    }

    uint32_t word(const uint8_t *ram, uint32_t address)
    {
        uint32_t value;
        std::memcpy(&value, ram + address, sizeof(value));
        return value;
    }

    void setActive(uint8_t *ram, uint32_t box, uint32_t active)
    {
        std::memcpy(ram + box + kBoxActive, &active, sizeof(active));
    }

    bool linePresent(const uint8_t *ram, uint32_t text)
    {
        if (!readable(text, 1) || !ram[text]) return false;
        const auto limit = std::min(PS2_RAM_SIZE - text, 512u);
        return std::memchr(ram + text, 0, limit) != nullptr;
    }

    void setBoxText(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t box = GPR_U32(ctx, 4);
        const uint32_t text = GPR_U32(ctx, 5);
        const uint32_t scene = word(ram, kBattleScene);
        if (g_caption.scene != scene) g_caption = {};

        if (GPR_U32(ctx, 31) != kVoiceTextReturn)
        {
            // A script can take over the same box for a tutorial or a choice.
            if (g_caption.box == box) g_caption = {};
        }
        else if (ga2_settings::get(ga2_options::BattleSubtitles) == 0 &&
                 readable(scene, kSceneBox + 4) && word(ram, scene + kSceneBox) == box &&
                 word(ram, scene + kVoiceUiEnabled) && readable(box, kBoxWait + 4) &&
                 word(ram, box + kBoxWait) == 0 && linePresent(ram, text))
        {
            // Leave tutorial/choice flags alone. A box already active from a
            // native script remains owned by that script.
            if (word(ram, box + kBoxActive) == 0 || g_caption.box == box)
            {
                setActive(ram, box, 1);
                g_caption = {scene, box, text, GPR_U32(ctx, 17)}; // callback saved a2 (speaker) in s1
            }
        }
        g_originalText(ram, ctx, runtime);
    }

    void voiceCallback(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
    {
        const uint32_t state = GPR_U32(ctx, 5);
        if (g_caption.box && (state == 2 || state == 3) &&
            GPR_U32(ctx, 6) == g_caption.speaker && GPR_U32(ctx, 11) == g_caption.text)
        {
            const uint32_t scene = word(ram, kBattleScene);
            if (scene == g_caption.scene && readable(scene, kSceneBox + 4) &&
                word(ram, scene + kSceneBox) == g_caption.box &&
                word(ram, g_caption.box + kBoxWait) == 0)
                setActive(ram, g_caption.box, 0);
            g_caption = {};
        }
        g_originalCallback(ram, ctx, runtime);
    }

    void bind(PS2Runtime &runtime)
    {
        if (!runtime.hasFunction(kVoiceCallback) || !runtime.hasFunction(kSetBoxText)) return;
        g_caption = {};
        g_originalCallback = runtime.lookupFunction(kVoiceCallback);
        g_originalText = runtime.lookupFunction(kSetBoxText);
        runtime.replaceFunction(kVoiceCallback, voiceCallback);
        runtime.replaceFunction(kSetBoxText, setBoxText);
    }
}

PS2_REGISTER_GAME_OVERRIDE("GA2 Zettai battle subtitles", "SLPM_662.43", 0x00100008u, 0x5E58C415u, bind)
