// Draw the live battle's animated ship models in the tactical map. Only the
// renderer sees the temporary visibility and scale. Orders and simulation
// continue to use the game's original tactical view and world coordinates.
#include "ga2_tactical_detail.h"

#include "ps2_runtime.h"
#include "ps2_runtime_macros.h"
#include "runtime/ps2_memory.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unordered_map>

namespace ga2_tactical_detail
{
    namespace
    {
        struct Disc
        {
            uint32_t manager, mode, units, lastSlot;
            uint32_t enabled, position, alive, hp, wrapper, shown, partShown;
            uint32_t render, item, matrix, drawFence, afterDraw;
        };

        // Verified against the five disc executables. The first and second
        // Mugen discs use different battle engine layouts.
        constexpr Disc kDiscs[] = {
            {0x2cca6c, 0x448, 0x174, 0, 0x178, 0x180, 0x364, 0x1d0, 0x624, 0x7dc, 0xb0,
             0x117be0, 0x1182f0, 0x22fc88, 0x226470, 0x117d70},
            {0x2e8fbc, 0x450, 0x178, 0x2b8, 0x180, 0x190, 0x3bc, 0x204, 0x684, 0x84c, 0xac,
             0x117cb8, 0x118408, 0x2496e0, 0x23e4a0, 0x117e68},
            {0x2ce58c, 0x448, 0x174, 0, 0x178, 0x180, 0x364, 0x1d0, 0x624, 0x7dc, 0xb0,
             0x117c60, 0x118370, 0x231738, 0x227f20, 0x117df0},
            {0x2f7070, 0x4f0, 0x178, 0x308, 0x184, 0x190, 0x3ec, 0x208, 0x764, 0x93c, 0xac,
             0x117cb8, 0x118408, 0x2563e0, 0x24b1a0, 0x117e68},
            {0x2ea06c, 0x450, 0x178, 0x2b8, 0x180, 0x190, 0x3bc, 0x204, 0x684, 0x84c, 0xac,
             0x117cb8, 0x118408, 0x24a750, 0x23f510, 0x117e68},
        };

        constexpr uint32_t kVisible = 0xd0;
        constexpr uint32_t kAlpha = 0xd4;
        constexpr uint32_t kMaxShipParts = 64;
        constexpr float kMapScale = 0.001f;
        // Keep fighter silhouettes readable at normal tactical distances.
        // Scale articulated parts about their unit's origin, so joints still
        // line up and selecting the ship uses the original world position.
        constexpr float kModelScale = 0.003f;

        using Vec3 = std::array<float, 3>;
        using Matrix = std::array<float, 16>;
        struct RenderModel
        {
            uint32_t visible, alpha;
            Vec3 origin;
        };

        const Disc *g_disc = nullptr;
        PS2Runtime::RecompiledFunction g_render, g_item, g_matrix, g_fence;
        std::unordered_map<uint32_t, RenderModel> g_models;
        std::unordered_map<uint32_t, Vec3> g_matrices;
        uint32_t g_scaled = 0;
        bool g_debug = false;
        bool g_reported = false;

        bool readable(uint32_t address, uint32_t bytes)
        {
            return address >= 0x100000u && address <= PS2_RAM_SIZE && bytes <= PS2_RAM_SIZE - address && (address & 3u) == 0;
        }

        template <typename T>
        T load(const uint8_t *ram, uint32_t address)
        {
            T result;
            std::memcpy(&result, ram + address, sizeof(T));
            return result;
        }

        template <typename T>
        void store(uint8_t *ram, uint32_t address, const T &value)
        {
            std::memcpy(ram + address, &value, sizeof(T));
        }

        uint32_t word(const uint8_t *ram, uint32_t address) { return load<uint32_t>(ram, address); }

        void rememberModel(uint8_t *ram, uint32_t model, const Vec3 &origin)
        {
            if (!readable(model, kAlpha + 4) || word(ram, model) != 0)
                return;
            const auto [it, fresh] = g_models.try_emplace(model, RenderModel{word(ram, model + kVisible), word(ram, model + kAlpha), origin});
            if (!fresh)
                return;
            store(ram, model + kVisible, 1u);
            const float alpha = load<float>(ram, model + kAlpha);
            if (!std::isfinite(alpha) || alpha <= 0.0f || alpha > 1.0f)
                store(ram, model + kAlpha, 1.0f);
        }

        void rememberUnit(uint8_t *ram, const Disc &disc, uint32_t unit)
        {
            if (!readable(unit, disc.shown + 4) || !word(ram, unit + disc.enabled) ||
                !word(ram, unit + disc.alive) || load<int32_t>(ram, unit + disc.hp) <= 0 ||
                !word(ram, unit + disc.shown))
                return;
            const auto origin = load<Vec3>(ram, unit + disc.position);
            for (float coord : origin)
                if (!std::isfinite(coord))
                    return;
            const uint32_t slot = unit + disc.wrapper;
            const uint32_t wrapper = word(ram, slot);
            if (wrapper == slot + 4)
            {
                rememberModel(ram, word(ram, wrapper + 4), origin);
                return;
            }
            if (wrapper != slot + 0x2c)
                return;
            const uint32_t begin = word(ram, wrapper + 8), end = word(ram, wrapper + 0xc);
            if (end < begin || (end & 3u) || end - begin > kMaxShipParts * 4 || !readable(begin, end - begin))
                return;
            for (uint32_t at = begin; at < end; at += 4)
            {
                const uint32_t part = word(ram, at);
                if (readable(part, disc.partShown + 4) && word(ram, part) == wrapper && word(ram, part + disc.partShown))
                    rememberModel(ram, word(ram, part + 8), origin);
            }
        }

        // A guest scheduler checkpoint can return to the host part way
        // through RenderMgr. Restore when the original render reaches its
        // post-draw call, with the next RenderMgr entry as a fallback.
        void restore(uint8_t *ram)
        {
            if (g_debug && !g_reported && g_scaled > 0)
            {
                std::fprintf(stderr, "[detailed battle] %zu live models, %u mesh transforms in the tactical view\n", g_models.size(), g_scaled);
                g_reported = true;
            }
            for (const auto &[model, original] : g_models)
            {
                store(ram, model + kVisible, original.visible);
                store(ram, model + kAlpha, original.alpha);
            }
            g_models.clear();
            g_matrices.clear();
            g_scaled = 0;
        }

        void render(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            restore(ram);
            const Disc &disc = *g_disc;
            const uint32_t manager = word(ram, disc.manager);
            if (readable(manager, disc.mode + 4) && word(ram, manager + disc.mode) == 0)
            {
                const uint32_t slots = disc.lastSlot ? (disc.lastSlot - disc.units) / 4 : 80;
                const uint32_t last = disc.lastSlot ? word(ram, manager + disc.lastSlot) : slots - 1;
                if (last < slots)
                    for (uint32_t i = 0; i <= last; ++i)
                        rememberUnit(ram, disc, word(ram, manager + disc.units + i * 4));
            }
            g_render(ram, ctx, runtime);
        }

        void item(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t item = GPR_U32(ctx, 4);
            if (!g_models.empty() && readable(item, 0x28))
            {
                const auto model = g_models.find(word(ram, item + 0x24));
                if (model != g_models.end())
                {
                    const uint32_t atomic = word(ram, item + 0x20);
                    const uint32_t frame = readable(atomic, 0x14) ? word(ram, atomic + 0x10) : 0;
                    if (readable(frame, 0x70 + sizeof(Matrix)))
                        g_matrices.insert_or_assign(frame + 0x70, model->second.origin);
                }
            }
            g_item(ram, ctx, runtime);
        }

        void matrix(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            const uint32_t address = GPR_U32(ctx, 5);
            const auto origin = g_matrices.find(address);
            if (GPR_U32(ctx, 4) != 1 || origin == g_matrices.end())
            {
                g_matrix(ram, ctx, runtime);
                return;
            }

            const auto original = load<Matrix>(ram, address);
            auto scaled = original;
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                for (std::size_t row = 0; row < 3; ++row)
                    scaled[row * 4 + axis] *= kModelScale;
                const float centre = origin->second[axis];
                scaled[12 + axis] = centre * kMapScale + (original[12 + axis] - centre) * kModelScale;
            }
            // This function copies the matrix to the game's render state
            // before it can reach a guest dispatch checkpoint.
            store(ram, address, scaled);
            g_matrix(ram, ctx, runtime);
            store(ram, address, original);
            ++g_scaled;
        }

        void fence(uint8_t *ram, R5900Context *ctx, PS2Runtime *runtime)
        {
            if (GPR_U32(ctx, 31) == g_disc->afterDraw)
                restore(ram);
            g_fence(ram, ctx, runtime);
        }
    }

    bool bind(PS2Runtime &runtime, std::size_t index)
    {
        const Disc &disc = kDiscs[index];
        for (const uint32_t address : {disc.render, disc.item, disc.matrix, disc.drawFence})
            if (!runtime.hasFunction(address))
                return false;
        g_disc = &disc;
        g_debug = std::getenv("GA2_DETAILED_BATTLE_DEBUG") != nullptr;
        auto hook = [&](uint32_t address, PS2Runtime::RecompiledFunction &original, PS2Runtime::RecompiledFunction replacement) {
            original = runtime.lookupFunction(address);
            runtime.replaceFunction(address, replacement);
        };
        hook(disc.render, g_render, render);
        hook(disc.item, g_item, item);
        hook(disc.matrix, g_matrix, matrix);
        hook(disc.drawFence, g_fence, fence);
        return true;
    }
}
