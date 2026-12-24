#include "map_marks.h"

#include <algorithm>
#include <cmath>

#include "../game/engine.h"
#include "../hud.h"
#include "../net/session.h"
#include "remote_players.h"
#include "skins.h"

namespace coop::map_marks
{
    namespace
    {
        using game::Field;
        using hud::Point;

        // The numbers of the HUD's own drawing (0x5FB060), decompiled
        constexpr float kMapScaleX = 0.00022986f, kMapScaleZ = -0.00050728f;  // the world on the map's picture, 0 to 1
        constexpr float kMapX = 0.734642386f, kMapZ = 0.470245987f;
        constexpr float kMapShownY = 0.55f;  // the part of the picture shown around us; across: see Operand
        constexpr float kMapHeight = 0.74f;  // the part of the HUD it takes, in the middle
        constexpr float kRadarCorner = 29.0f, kRadarSize = 144.0f;  // of 800x600
        constexpr float kRadarRim = 13.0f;                        // the metal around the glass and half an arrow
        constexpr float kRadarArrow = 0.6f;                       // smaller than on the map: a car there is a few pixels

        struct Place
        {
            S_vector position, facing;
        };

        Place Of(MafiaSDK::I3D_Frame* frame)
        {
            // The world's matrix: a passenger's own facing is in the car's space
            return {Field<S_vector>(frame, game::kFramePosition), Field<S_vector>(frame, game::kFrameDirection)};
        }

        // Where the player is in this game: the puppet, or the car it sits in
        bool PlaceOf(uint8_t id, Place& place)
        {
            if (id == net::LocalId() || !players::RemotePose(id, place.position, place.facing))
                return false;
            if (auto* puppet = static_cast<MafiaSDK::C_Human*>(players::PuppetOf(id)))
            {
                MafiaSDK::C_Car* car = game::CarOf(puppet);
                auto* frame = car ? reinterpret_cast<MafiaSDK::C_Actor*>(car)->GetInterface()->entity.frame
                                  : puppet->GetInterface()->entity.frame;
                if (frame)
                    place = Of(frame);
            }
            return true;
        }

        bool Camera(Place& place)
        {
            MafiaSDK::I3D_Frame** camera = game::CameraSlot();
            if (!camera || !*camera)
                return false;
            place = Of(*camera);
            return true;
        }

        // The number an instruction of the game reads now
        float Operand(uintptr_t at) { return **reinterpret_cast<const float* const*>(at); }

        void DrawMap()
        {
            const float shownX = 2.0f * Operand(game::kHudMapHalfShownOperand), width = 1.0f - 2.0f * Operand(game::kHudMapMarginOperand);
            Place us;
            if (!Camera(us))
                return;
            // As the game does it: the car we are in, else the camera
            if (MafiaSDK::C_Car* car = game::CarOf(game::LocalPlayer()))
                us = Of(reinterpret_cast<MafiaSDK::C_Actor*>(car)->GetInterface()->entity.frame);
            const auto onPicture = [](const S_vector& at) { return Point{at.x * kMapScaleX + kMapX, at.z * kMapScaleZ + kMapZ}; };
            const Point at = onPicture(us.position);
            const Point middle = {std::clamp(at.x, shownX / 2, 1.0f - shownX / 2), std::clamp(at.y, kMapShownY / 2, 1.0f - kMapShownY / 2)};
            const Point origin = hud::Origin(), size = hud::Size();
            const auto draw = [&](const Place& place, uint8_t id) {
                const Point spot = onPicture(place.position);
                // -0.5 to 0.5 in the window
                Point offset = {(spot.x - middle.x) / shownX, (spot.y - middle.y) / kMapShownY};
                Point direction = {place.facing.x, -place.facing.z};
                const float farthest = std::max(std::fabs(offset.x), std::fabs(offset.y));
                if (farthest > 0.5f)
                {
                    offset = {offset.x * 0.5f / farthest, offset.y * 0.5f / farthest};
                    direction = {place.position.x - us.position.x, us.position.z - place.position.z};
                }
                hud::Arrow({origin.x + size.x * (0.5f + offset.x * width), origin.y + size.y * (0.5f + offset.y * kMapHeight)}, direction,
                    skins::ColorOf(id));
            };
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                Place place;
                if (PlaceOf(id, place))
                    draw(place, id);
            }
            if (at.x >= 0.0f && at.x <= 1.0f && at.y >= 0.0f && at.y <= 1.0f)
                draw(us, net::LocalId());
        }

        void DrawRadar()
        {
            const auto* ours = Field<MafiaSDK::C_Actor*>(reinterpret_cast<void*>(game::kHud), game::kHudRadarOurCar);
            Place camera;
            if (!ours || !Camera(camera))
                return;
            const S_vector us = Of(const_cast<MafiaSDK::C_Actor*>(ours)->GetInterface()->entity.frame).position;
            const S_vector ahead = game::Normalized({camera.facing.x, 0.0f, camera.facing.z});
            const float metre = Field<float>(reinterpret_cast<void*>(game::kHud), game::kHudRadarScale);  // pixels
            const Point origin = hud::Origin(), scale = hud::Scale();
            const Point middle = {origin.x + scale.x * (kRadarCorner + kRadarSize / 2), origin.y + scale.y * (kRadarCorner + kRadarSize / 2)};
            const float radius = scale.y * (kRadarSize / 2 - kRadarRim);
            // The world turns with the camera: ahead is up
            const auto turned = [&](const S_vector& v) { return Point{v.x * ahead.z - v.z * ahead.x, -(v.x * ahead.x + v.z * ahead.z)}; };
            for (uint8_t id = 0; id < net::kMaxPlayers; ++id)
            {
                Place place;
                if (!PlaceOf(id, place) || game::CarOf(players::PuppetOf(id)) == static_cast<const void*>(ours))
                    continue;
                Point offset = turned({place.position.x - us.x, 0.0f, place.position.z - us.z});
                offset = {offset.x * metre, offset.y * metre};
                Point direction = turned(place.facing);
                const float distance = std::sqrt(offset.x * offset.x + offset.y * offset.y);
                if (distance > radius)
                {
                    direction = offset;
                    offset = {offset.x * radius / distance, offset.y * radius / distance};
                }
                hud::Arrow({middle.x + offset.x, middle.y + offset.y}, direction, skins::ColorOf(id), kRadarArrow);
            }
        }

        bool g_mapHeld = false;  // dev: as if its key were down, which the game asks about every frame

        void HoldMap()
        {
            if (g_mapHeld)
                Field<uint32_t>(reinterpret_cast<void*>(game::kHud), game::kHudShown) |= game::kHudMap;
        }

        void Draw()
        {
            if (!net::IsActive() || !game::LocalPlayer() || hud::Shows(game::kHudMenu | game::kHudCutscene | game::kHudFade))
                return;
            if (hud::Shows(game::kHudRadar))
                DrawRadar();
            if (hud::Shows(game::kHudMap) && Field<uint8_t>(reinterpret_cast<void*>(game::kHud), game::kHudMapEnabled))
                DrawMap();
        }

        bool Init()
        {
            hud::OnDraw(HoldMap, Draw);
            return true;
        }
    }

    void DevCommand(const std::string& word)
    {
        if (word == "map")
            g_mapHeld = !g_mapHeld;
    }

    const Module kModule = {"map marks", Init, nullptr, nullptr, nullptr};
}
