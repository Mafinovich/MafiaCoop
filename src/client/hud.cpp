#include "hud.h"

#include <cmath>
#include <vector>

#include "game/engine.h"

namespace coop::hud
{
    namespace
    {
        using game::Field;

        struct Vertex  // the engine's, already on the screen
        {
            float x, y, z, rhw;
            uint32_t color, specular;
            float u, v;
        };
        static_assert(sizeof(Vertex) == 32);

        struct Handlers { Handler before, after; };
        std::vector<Handlers> g_handlers;

        using DrawAllFn = void(__fastcall*)(void*, void*);
        DrawAllFn g_drawAll = nullptr;

        void* Hud() { return reinterpret_cast<void*>(game::kHud); }

        void Draw(MafiaSDK::PRIMITIVE_TYPE type, unsigned count, const Point* points, int pointCount, uint32_t color)
        {
            Vertex vertices[8] = {};
            for (int i = 0; i < pointCount; ++i)
                vertices[i] = {points[i].x, points[i].y, 0.0f, 1.0f, color, 0, 0.0f, 0.0f};
            MafiaSDK::GetIGraph()->DrawPrimitiveList(type, count, vertices, MafiaSDK::LS3D_STREAM_TYPE::FILLED);
        }

        void __fastcall DrawAllHook(void* hud, void* edx)
        {
            for (const Handlers& handlers : g_handlers)
                if (handlers.before)
                    handlers.before();
            g_drawAll(hud, edx);

            // The HUD is drawn over the picture, without the z-buffer, and switches it on again at its end
            const auto driver = MafiaSDK::I3DGetDriver();
            driver->SetState(static_cast<MafiaSDK::I3D_RENDERSTATE>(game::kRenderUseZ), 0);
            MafiaSDK::GetIGraph()->SetState(static_cast<MafiaSDK::DX_STATE>(game::kStateAlpha), game::kAlphaBlend);
            for (const Handlers& handlers : g_handlers)
                if (handlers.after)
                    handlers.after();
            driver->SetState(static_cast<MafiaSDK::I3D_RENDERSTATE>(game::kRenderUseZ), 1);
        }

        bool Init() { return game::Hook(game::kHudDrawAll, &DrawAllHook, &g_drawAll); }
    }

    void OnDraw(Handler before, Handler after) { g_handlers.push_back({before, after}); }

    Point Origin() { return *reinterpret_cast<const Point*>(game::kHudLeftTop); }

    Point Size()
    {
        const Point from = Origin(), to = *reinterpret_cast<const Point*>(game::kHudRightBottom);
        return {to.x - from.x, to.y - from.y};
    }

    Point Scale() { return Field<Point>(Hud(), game::kHudScale); }

    bool Shows(uint32_t parts) { return (Field<uint32_t>(Hud(), game::kHudShown) & parts) != 0; }

    void Arrow(const Point& at, const Point& direction, uint32_t color, float size)
    {
        const float length = std::sqrt(direction.x * direction.x + direction.y * direction.y);
        const Point d = length > 1e-4f ? Point{direction.x / length, direction.y / length} : Point{0.0f, -1.0f};
        const float along = Scale().y * 8.0f * size, across = Scale().y * 5.0f * size;
        const Point points[] = {{at.x - d.x * along - d.y * across, at.y - d.y * along + d.x * across},
            {at.x - d.x * along + d.y * across, at.y - d.y * along - d.x * across},
            {at.x + d.x * along * 2.0f, at.y + d.y * along * 2.0f}};
        const Point outline[] = {points[0], points[1], points[2], points[0]};
        MafiaSDK::GetIGraph()->SetTexture(nullptr);
        Draw(MafiaSDK::PRIMITIVE_TYPE::TRIANGLELIST, 1, points, 3, 0xFF000000 | color);
        Draw(MafiaSDK::PRIMITIVE_TYPE::LINESTRIP, 3, outline, 4, 0xC0000000);
    }

    void Text(const Point& at, const char* text, uint32_t color)
    {
        const auto out = reinterpret_cast<float(__thiscall*)(void*, const char*, float, float, float, float, uint32_t, uint32_t, uint32_t,
            const char*)>(game::kHudOutText);
        const Point scale = Scale();
        const float x = Origin().x + at.x * scale.x, y = at.y * scale.y, height = 20.0f * scale.y;  // as the console's (0x5FB060)
        for (const Point& shadow : {Point{1.0f, 1.0f}, Point{-1.0f, 1.0f}, Point{1.0f, -1.0f}, Point{-1.0f, -1.0f}})
            out(Hud(), text, x + shadow.x, y + shadow.y, 10.0f, height, 0xFF000000, 0, game::kHudConsoleFont, nullptr);
        out(Hud(), text, x, y, 10.0f, height, 0xFF000000 | color, 0, game::kHudConsoleFont, nullptr);
    }

    const Module kModule = {"hud", Init, nullptr, nullptr, nullptr};
}
