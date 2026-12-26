#include "view.h"

#include <Windows.h>
#include <Psapi.h>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>

#include "game/engine.h"
#include "log.h"
#include "net/session.h"
#include "players/remote_players.h"

namespace coop::view
{
    namespace
    {
        using game::Field;

        constexpr float kShortRange = 20.0f, kLongRange = 450.0f;

        Config g_config;

        // --- applying ---
        using UpdateSettingsFn = void(__fastcall*)(void*);
        UpdateSettingsFn g_updateSettings = nullptr;

        bool CityIsOpen() { return Field<bool>(reinterpret_cast<void*>(game::kCityCache), game::kCityCacheOn); }

        // The options' level of detail stays what the player chose, ours multiplies it
        void ApplyDetail(void* mission)
        {
            void* driver = *reinterpret_cast<void**>(game::kDriver);
            if (!driver || !mission)
                return;
            float level = Field<float>(mission, game::kMissionLevelOfDetail);
            if (!CityIsOpen())
                level = std::max(level, 1.0f);  // as the engine does
            level *= g_config.detail;
            uint32_t bits;
            memcpy(&bits, &level, sizeof(bits));
            const auto setState = reinterpret_cast<void(__stdcall*)(void*, int, uint32_t)>(Field<uintptr_t>(*reinterpret_cast<void**>(driver), game::kDriverSetState));
            setState(driver, game::kStateLodQuality, bits);
        }

        void __fastcall UpdateSettingsHook(void* mission)
        {
            // The mission's own camera range, stock 250 to 400 m in the city. A short one elsewhere is a room's, a long one
            // the designers' wish: both stay
            float& range = Field<float>(mission, game::kMissionFarRange);
            if (range < g_config.distance && (CityIsOpen() || (range > kShortRange && range < kLongRange)))
                range = g_config.distance;
            g_updateSettings(mission);
            ApplyDetail(mission);
        }

        // The two radii are constants in the code: a block appears within the first and goes beyond the second
        void ApplyDistance()
        {
            if (g_config.distance <= 0.0f)
                return;
            const float show = g_config.distance, hide = show + 30.0f;
            for (const auto& [address, value] : {std::pair{game::kBlocksShowRadius, show}, std::pair{game::kBlocksHideRadius, hide}})
            {
                DWORD old = 0;
                auto* const at = reinterpret_cast<void*>(address);
                if (!VirtualProtect(at, sizeof(float), PAGE_EXECUTE_READWRITE, &old))
                    continue;
                memcpy(at, &value, sizeof(value));
                VirtualProtect(at, sizeof(float), old, &old);
                FlushInstructionCache(GetCurrentProcess(), at, sizeof(float));
            }
        }

        // --- measuring ---
        struct Frames
        {
            float time = 0.0f, worst = 0.0f;
            float render = 0.0f, worstRender = 0.0f, thisRender = 0.0f;  // the game holds 62 fps by waiting: this is the cost
            int count = 0;
            uint32_t objects = 0, simpler = 0;  // drawn, drawn as a simpler model
            uint32_t switches = 0;              // a level changed before our eyes
        };
        Frames g_frames;

        using RenderFn = int(__stdcall*)(void*);
        RenderFn g_render = nullptr;

        // In a wagon the camera stands still over our feet, and a head gets in front of it as soon as its owner stirs: our own (with a
        // weapon out the engine does not show us there, without one it forgets to), and that of a player who came in by the same
        // door and stands where we do. They are off only for the picture: bullets pass what is off
        class HeadsInTheWay
        {
        public:
            HeadsInTheWay()
            {
                auto* player = game::LocalPlayer();
                S_vector camera;
                if (!player || !game::RailwayOf(player) || !game::CameraPosition(camera)
                    || Field<int>(&Field<uint8_t>(game::Game(), game::kGameCamera), game::kCameraMode) != game::kCameraInWagon)
                {
                    Tell(false, 0);
                    return;
                }
                Hide(player->GetInterface()->humanObject.entity.frame);
                const bool ourselves = m_count > 0;
                for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
                    if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
                        if (auto* frame = puppet->GetInterface()->entity.frame; frame && game::RailwayOf(puppet) == game::RailwayOf(player))
                        {
                            const S_vector& at = Field<S_vector>(frame, game::kFramePosition);
                            if (std::hypot(at.x - camera.x, at.z - camera.z) < kTooClose)
                                Hide(frame);
                        }
                Tell(ourselves, m_count - ourselves);
            }
            ~HeadsInTheWay()
            {
                for (int i = 0; i < m_count; ++i)
                    Field<uint32_t>(m_frames[i], game::kFrameFlags) |= 1;
            }
            HeadsInTheWay(const HeadsInTheWay&) = delete;

        private:
            static constexpr float kTooClose = 0.6f;  // m

            void Hide(void* frame)
            {
                if (!frame || !(Field<uint32_t>(frame, game::kFrameFlags) & 1))
                    return;
                Field<uint32_t>(frame, game::kFrameFlags) &= ~1u;
                m_frames[m_count++] = frame;
            }

            static void Tell(bool ourselves, int others)
            {
                static int told = 0;
                const int now = others * 2 + ourselves;
                if (now != told)
                    LOG_IF(Rails, "view: not drawn in the wagon: ourselves %d, others %d", ourselves, others);
                told = now;
            }

            void* m_frames[net::kMaxPlayers + 1] = {};
            int m_count = 0;
        };

        int __stdcall RenderHook(void* scene)
        {
            const HeadsInTheWay hidden;
            LARGE_INTEGER from, to, frequency;
            QueryPerformanceCounter(&from);
            const int result = g_render(scene);
            QueryPerformanceCounter(&to);
            QueryPerformanceFrequency(&frequency);
            g_frames.thisRender += float(to.QuadPart - from.QuadPart) / float(frequency.QuadPart);
            return result;
        }

        using ObjectLodFn = int(__fastcall*)(void*, const float*);
        ObjectLodFn g_objectLod = nullptr;

        int __fastcall ObjectLodHook(void* object, const float* distance)
        {
            const uint32_t before = Field<uint32_t>(object, game::kObjectLod);
            const int level = g_objectLod(object, distance);
            const uint32_t now = Field<uint32_t>(object, game::kObjectLod);
            ++g_frames.objects;
            g_frames.switches += now != before;
            g_frames.simpler += now != 0;
            return level;
        }

        void Report(const char* title)
        {
            size_t shown = 0, blocks = 0;
            const auto* const cache = reinterpret_cast<void*>(game::kCityCache);
            if (CityIsOpen())
                for (uintptr_t at = Field<uintptr_t>(cache, game::kCityBlocks); at < Field<uintptr_t>(cache, game::kCityBlocks + 4); at += game::kCityBlockSize, ++blocks)
                    shown += *reinterpret_cast<uint8_t*>(at + game::kCityBlockShown) != 0;

            PROCESS_MEMORY_COUNTERS_EX memory = {};
            K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
            // What a 32-bit game runs out of first is the address space, and the largest piece of it more than the sum
            size_t free = 0, largest = 0;
            MEMORY_BASIC_INFORMATION region;
            for (uintptr_t at = 0; VirtualQuery(reinterpret_cast<void*>(at), &region, sizeof(region)) && at + region.RegionSize > at; at += region.RegionSize)
                if (region.State == MEM_FREE)
                {
                    free += region.RegionSize;
                    largest = std::max<size_t>(largest, region.RegionSize);
                }

            S_vector camera = {};
            game::CameraPosition(camera);
            const auto* const frame = game::CameraSlot() ? *game::CameraSlot() : nullptr;
            const int frames = std::max(g_frames.count, 1);
            LOG("view: %s: detail x%.1f (option %.2f), %.1f fps, worst frame %.1f ms, render %.2f ms, worst %.2f, objects %u, simpler %u, "
                "switches %.0f/s, blocks %u/%u, camera range %.0f, "
                "private %u MB, free %u MB (largest piece %u MB), at (%.0f, %.0f, %.0f)",
                title, g_config.detail, Field<float>(game::Mission(), game::kMissionLevelOfDetail),
                g_frames.time > 0.0f ? g_frames.count / g_frames.time : 0.0f, g_frames.worst * 1000.0f,
                g_frames.render * 1000.0f / frames, g_frames.worstRender * 1000.0f, g_frames.objects / frames, g_frames.simpler / frames,
                g_frames.time > 0.0f ? g_frames.switches / g_frames.time : 0.0f, shown, blocks,
                frame ? Field<float>(frame, game::kCameraFar) : 0.0f, memory.PrivateUsage >> 20, free >> 20, largest >> 20,
                camera.x, camera.y, camera.z);
            g_frames = {};
        }

        constexpr float kTestSettings[] = {1.0f, 2.0f, 4.0f, 8.0f, 1000.0f};
        constexpr int kTestCount = sizeof(kTestSettings) / sizeof(kTestSettings[0]);
        constexpr int kTestPlaces = 6;
        constexpr float kTestArrive = 2.0f, kTestSettle = 0.4f, kTestMeasure = 0.8f;
        int g_test = -1;  // the row of kTestSettings running, the places one after another
        float g_testTime = 0.0f, g_testRestore = 1.0f;

        // On a street, along it: the waypoints of the traffic, spread over the list
        void GoTo(int place)
        {
            const void* const net = Field<void*>(*reinterpret_cast<void**>(game::kGame), game::kGameWaypoints);
            const uintptr_t begin = Field<uintptr_t>(net, 4);
            const int count = Field<int>(net, game::kWaypointCount);
            for (int i = count * (2 * place + 1) / (2 * kTestPlaces); i < count; ++i)
            {
                const uintptr_t point = begin + i * game::kWaypointSize;
                const auto* const links = *reinterpret_cast<const uint16_t* const*>(point + game::kWaypointLinks);
                if (!links || !*reinterpret_cast<uint8_t*>(point + game::kWaypointLinkCount) || links[0] >= count)
                    continue;
                const S_vector at = *reinterpret_cast<S_vector*>(point), to = *reinterpret_cast<S_vector*>(begin + links[0] * game::kWaypointSize);
                auto* const player = game::LocalPlayer();
                if (game::CarOf(player))
                    reinterpret_cast<MafiaSDK::C_Human*>(player)->Intern_FromCar();
                auto& entity = player->GetInterface()->humanObject.entity;
                entity.position = {at.x, at.y + 0.3f, at.z};
                entity.rotation = game::Normalized(S_vector{to.x - at.x, 0.0f, to.z - at.z});
                return;
            }
        }

        void TickTest(float dt)
        {
            if (g_test < 0)
                return;
            const float before = g_testTime;
            g_testTime += dt;
            if (before < kTestSettle && g_testTime >= kTestSettle)
                g_frames = {};
            if (g_testTime < kTestSettle + kTestMeasure)
                return;
            Report("test");
            g_testTime = 0.0f;
            const bool more = ++g_test < kTestCount * kTestPlaces && game::LocalPlayer();
            g_config.detail = more ? kTestSettings[g_test % kTestCount] : g_testRestore;
            if (more && g_test % kTestCount == 0)
            {
                GoTo(g_test / kTestCount);
                g_testTime = -kTestArrive;
            }
            ApplyDetail(game::Mission());
            if (!more)
                g_test = -1;
        }

        bool Init()
        {
            ApplyDistance();
            const auto engine = reinterpret_cast<uintptr_t>(GetModuleHandleA("LS3DF.dll"));
            if (engine)
                game::Hook(engine + game::kSceneRenderInEngine, &RenderHook, &g_render);
            if (log::Enabled(log::Category::View) && engine)
                game::Hook(engine + game::kObjectLodInEngine, &ObjectLodHook, &g_objectLod);
            return game::Hook(game::kMissionUpdateSettings, &UpdateSettingsHook, &g_updateSettings);
        }

        void Tick(float dt)
        {
            g_frames.time += dt;
            g_frames.worst = std::max(g_frames.worst, dt);
            ++g_frames.count;
            g_frames.render += g_frames.thisRender;
            g_frames.worstRender = std::max(g_frames.worstRender, g_frames.thisRender);
            g_frames.thisRender = 0.0f;
            TickTest(dt);
            if (g_test < 0 && g_frames.time >= 5.0f)
            {
                if (log::Enabled(log::Category::View))
                    Report("5 s");
                g_frames = {};
            }
        }
    }

    void Set(const Config& config) { g_config = config; }

    void DevCommand(const std::string& word)
    {
        if (word == "view")
            Report("now");
        else if (word == "viewtest" && g_test < 0)
        {
            g_testRestore = g_config.detail;
            g_test = 0;
            g_testTime = -kTestArrive;
            GoTo(0);
            g_config.detail = kTestSettings[0];
            ApplyDetail(game::Mission());
        }
        else if (word.rfind("place", 0) == 0)
            GoTo(std::clamp(atoi(word.c_str() + 5), 0, kTestPlaces - 1));
        else if (word.rfind("detail", 0) == 0)
        {
            g_config.detail = static_cast<float>(atof(word.c_str() + 6));
            ApplyDetail(game::Mission());
            g_frames = {};
        }
        else if (word.rfind("blocks", 0) == 0)
        {
            g_config.distance = static_cast<float>(atof(word.c_str() + 6));
            ApplyDistance();
            g_frames = {};
        }
    }

    const Module kModule = {"view", Init, Tick, nullptr, nullptr};
}
