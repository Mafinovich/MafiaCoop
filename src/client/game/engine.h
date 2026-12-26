#pragma once

#include <cstdint>
#include <vector>
#include <string> // the SDK uses std::string without including it
#include <MafiaSDK/MafiaSDK.h>

#include "../net/protocol.h"

// What we know about the engine (Steam Game.exe 1.2, SHA-256 303eb95e...f298), in one place.
// The image always loads at 0x400000. Functions are __thiscall unless noted; "decompiled" means read in
// Ghidra (ghidra/MafiaGame), "observed" means confirmed by our own logs in game.
// Window and display addresses stay with their hooks (display.cpp, window.cpp, multi_instance.cpp).
namespace coop::game
{
    // --- C_Human ---
    constexpr uintptr_t kHumanHit = 0x005762A0;           // int Hit(type, dir&, pos&, normal&, damage, attacker, bodyPart, frame); decompiled
    constexpr uintptr_t kHumanForceDeath = 0x005878D0;    // void ForceDeath(): dead at once, no animation
    constexpr uintptr_t kHumanDoShoot = 0x00583590;       // bool Do_Shoot(BOOL shooting, S_vector* target): one call per round
    constexpr uintptr_t kHumanUseActor = 0x00582180;      // bool Use_Actor(actor, action 1 in / 2 out, seat, extra)
    constexpr int kActionGetIn = 1, kActionGetOut = 2;
    constexpr uintptr_t kHumanThrowFromCar = 0x00587D70;  // bool Do_ThrowCocotFromCar(car, seat): pulls the seat's occupant out
    constexpr uintptr_t kHumanPoseSetAimed = 0x00579EA0;  // bool PoseSetPoseAimed(S_vector pose)
    constexpr uintptr_t kHumanPoseSetNormal = 0x00579630; // bool PoseSetPoseNormal(S_vector pose)
    constexpr uintptr_t kHumanPlayAnim = 0x00585E80;      // int Do_PlayAnim(const char* file, loop, b): the animation machine's
                                                          // play (0x40E950), as pedestrians call it; decompiled

    constexpr uintptr_t kHumanChangeModel = 0x00587190;   // void _intern_ChangeModel(const char* file, bool restore): the same frame gets
                                                          // another model, poses and hands are made anew, it stands; restore leaves out
                                                          // InvalidateActor and the weapon model's change; decompiled
    constexpr uintptr_t kHumanDoWeaponDrop = 0x00585D90;  // void __fastcall Do_WeaponDrop(human): the item in hand goes to the ground
                                                          // (DropOutItems), then Do_ChangeWeapon(1, 0) plays the throw
                                                          // (gun_stoj_zahozeni.i3d / gun_drep_ crouched); dying calls it too; decompiled
    constexpr uintptr_t kHumanDropOutItems = 0x0057FAA0;  // bool DropOutItems(std::vector<S_GameItem>*): one C_drop_in_weapon per item,
                                                          // at the hands, added as a temporary actor; every drop (key, death, full
                                                          // hands, car) goes through it; it also starts the stance timer; decompiled
    constexpr uintptr_t kHumanDoChangeWeapon = 0x0057F550;  // void Do_ChangeWeapon(int how, bool): 0 draw / put away, 1 the throw; decompiled

    constexpr uintptr_t kHumanAction = 0x70;              // int, the animation action being played (observed)
    constexpr uintptr_t kHumanActionWanted = 0x74;        // int, the one asked for: low 9 bits the action, the rest weapon pose flags
                                                          // (0x200 fists raised); 0x573E50 composes it; decompiled
    constexpr uintptr_t kHumanAiming = 0x1E5;             // byte (SDK isAiming)
    constexpr uintptr_t kHumanGuarding = 0x22C;           // byte: aimed with fists, a knife or a bat the update raises the hands in
                                                          // guard, an extended animation of the hands; decompiled
    constexpr uintptr_t kHumanDoAimed = 0x0057F830;       // void Do_Aimed(bool): sets kHumanAiming; false also lowers the guard, which
                                                          // clearing the byte alone leaves up for good; decompiled
    constexpr uintptr_t kHumanChangingWeapon = 0x230;     // byte, a weapon change runs: Do_ChangeWeapon does nothing then, the
                                                          // weapon model change 0x57EC20 clears it; decompiled
    constexpr uintptr_t kHumanWeaponClass = 0x1E8;        // int, from the item table +0x5C on a weapon change (fists 1, guns 2/3)
    constexpr uintptr_t kHumanHandFrame = 0x56C;          // I3D_Frame*, where DropOutItems makes the item; none: it makes nothing
    constexpr uintptr_t kHumanStanceTimer = 0x590;        // int ms, the idle timer; the general update 0x572B80 counts it down while
                                                          // +0x2D8 == 0, and when it runs out with byte +0x598 set asks for action
                                                          // 2/3 (0x573E50(0, 1, 0)): an idle fidget, then +0x594 runs (observed)
    constexpr uintptr_t kHumanStanceEnabled = 0x598;      // byte, 1 for players, 0 for Enemy actors (observed)
    constexpr uintptr_t kHumanStanceBlock = 0x2D8;        // pointer, the timer stands while it is set
    constexpr uintptr_t kHumanItemInHand = 0x480 + 0x20;  // inventory at +0x480, the item in hand 0x20 into it: id (16 bit)
    constexpr uintptr_t kHumanAmmoInHand = kHumanItemInHand + 4;     // int, rounds in the magazine
    constexpr uintptr_t kHumanReserveInHand = kHumanItemInHand + 8;  // int, spare rounds
    constexpr uintptr_t kHumanCarAim = 0x5F4;             // float, aim angle when shooting from a car
    constexpr uintptr_t kHumanHealthMax = 0x604;          // float, what the HUD counts health against
    constexpr uintptr_t kPlayerHit = 0x00594210;          // C_player::Hit (vtable +0x7C): C_Human::Hit, then for the local player
                                                          // the HUD's health (health / max * 100) through kHudSetHealth; decompiled
    constexpr uintptr_t kHud = 0x006BF980;                // the indicators object
    constexpr uintptr_t kHudShown = 0x40A4;               // uint32, what is drawn
    constexpr uint32_t kHudWantedBar = 0x10, kHudWantedSymbol = 0x4000000;
    constexpr uint32_t kHudDriving = 0x90102;             // tachometer, speed limiter, car damage, radar: off when the driver gets out
    constexpr uint32_t kHudMenu = 0x1, kHudCutscene = 0x800, kHudMap = 0x2000, kHudFade = 0x8000, kHudRadar = 0x80000;
    constexpr uintptr_t kHudDrawAll = 0x005FB060;         // void __thiscall(): the HUD over the finished picture, every frame
    constexpr uintptr_t kHudOutText = 0x00603880;         // float __thiscall(const char* text, float x, y, width, height, uint argb, flags,
                                                          // font, const char* stop): after mafia-re
    constexpr uint32_t kHudConsoleFont = 3;
    constexpr uintptr_t kHudLeftTop = 0x006C4500, kHudRightBottom = 0x006C44F8;  // its corners on the screen, float x, y
    constexpr uintptr_t kHudScale = 0x40C0;               // float x, y: pixels to a unit of 800x600
    constexpr uintptr_t kHudMapEnabled = 0x46EC;          // byte, this mission has the city's map
    // float*, two operands in the map's drawing: half of the part of its picture shown (0.2) and the screen's part left
    // free on either side (0.1), across. Mafia.WidescreenFix puts its own there, for a wide screen.
    constexpr uintptr_t kHudMapHalfShownOperand = 0x005FF7C6, kHudMapMarginOperand = 0x005FF8A7;
    constexpr uintptr_t kHudRadarOurCar = 0x44A8;         // C_car*, the radar's middle
    constexpr uintptr_t kHudRadarScale = 0x44C0;          // float, pixels to a metre
    constexpr int kRenderUseZ = 3;                        // I3D_driver's state: the z-buffer
    constexpr int kStateAlpha = 0, kAlphaBlend = 1;       // IGraph's state: how what is drawn blends
    constexpr uintptr_t kHudSetSymbol = 0x0047A300;       // void __thiscall(uint symbol, float alpha): 1 to 3 the wanted state, 4 lost
    constexpr uintptr_t kHudWantedLeft = 0x46E8;          // float 0 to 1, the bar
    constexpr uintptr_t kHudAddText = 0x005F9DE0;         // void __thiscall(uint textId, uint32 color)
    constexpr uintptr_t kHudAddLine = 0x005F9D50;         // void __thiscall(const char* text, uint32 color): 63 characters, 5 lines, 5 s
    constexpr uintptr_t kHudSetHealth = 0x005F88E0;       // void __thiscall(int percent)
    constexpr uintptr_t kHudConsole = 0x427C;             // HudConsole: those lines, drawn above the panel, the oldest on top
    constexpr uint32_t kHudConsoleLines = 5;
    struct HudConsole
    {
        char texts[kHudConsoleLines][64];
        uint32_t colors[kHudConsoleLines];  // 0xRRGGBB
        float seconds[kHudConsoleLines];    // left, fading out in the last one
        uint32_t first, count;              // a ring
    };
    static_assert(sizeof(HudConsole) == 0x43EC - kHudConsole);
    constexpr uintptr_t kHumanHealth = 0x644;             // float health, then 4 floats of limb health (Hit drains them; decompiled)
    constexpr int kHumanHealthValues = 5;
    // Items of 16 bytes, the id a uint16 (after mafia-re): the right hand, the pockets, under the coat, the big weapon...
    constexpr uintptr_t kInventoryItems = 0x20;
    constexpr int kInventoryItemCount = 12;
    constexpr uintptr_t kHumanNeckWay = 0x2CC;            // S_vector in its own space, where the head is turned: z 1 is ahead (mafia-re)
    constexpr uintptr_t kHumanPose = 0xA7C;               // S_vector, where the upper body and arms aim (set by PoseSetPose*;
                                                          // C_human's constructor and GameInit leave it as the memory was)
    // Shooting (names from mafia-re). A press of Do_Shoot only aims when the weapon is not up yet (+0x1E5, 250 ms of
    // "aimed" fire steps), and Shooting makes the round once the fire steps of the last one are over. It spreads the
    // line from the muzzle to +0x200 by the weapon's accuracy (item table +0x88) times the shooting property; for the
    // local player only, times the recoil. Then C_game::NewShoot makes the bullet, for humans on foot and in cars alike.
    constexpr uintptr_t kHumanShooting = 0x00584620;      // void Shooting(); decompiled
    constexpr uintptr_t kHumanTriggerHeld = 0x1EC;        // byte, Do_Shoot's press: the update calls Shooting while it is set
    constexpr uintptr_t kHumanFireSteps = 0x1F0;          // {int action, u16 ms}*, the list being played, ends with action 3
    constexpr uintptr_t kHumanFireStep = 0x1F4;           // int, index into it
    constexpr int kFireStepEnd = 3;
    constexpr uintptr_t kFireStepsReady = 0x006368D0;     // the list of a weapon ready to fire: its end only
    constexpr uintptr_t kHumanFireTime = 0x1F8;           // int ms, into the step
    constexpr uintptr_t kHumanFiresBehind = 0x1ED;        // byte: Shooting also shoots at what is behind the human
    constexpr uintptr_t kHumanMuzzle = 0x214;             // int, NewShoot's
    // In a car seat the engine raises the arm by itself: Movement (0x9 action state) sees +0x1E5, opens the window,
    // plays the raising animation and then turns the arm to +0x200; it shoots only once that is over (mafia-re)
    constexpr uintptr_t kHumanCarStance = 0x5E4;          // int, 0 sits, 1 steers, 2 aims
    constexpr uintptr_t kHumanCarStanceTime = 0x5E8;      // int ms, left of the change, below 0: none
    // The engine raises the arm, turns it to the shot target and puts it back by itself (C_human::Movement), as soon as
    // kHumanAiming changes. It must not find the new animation's id in place already: it would not play it.
    constexpr int kCarStanceAims = 2;
    constexpr int kActionBreathFirst = 2, kActionBreathLast = 4;  // the idle fidgets: Shooting waits for 250 ms in them
    constexpr uintptr_t kHumanReloading = 0x1FC;          // byte
    constexpr uintptr_t kHumanLoadingShells = 0x1FE;      // byte, the pump shotgun is loaded shell by shell: +0x1FC goes up and
                                                          // down with every one of them, this stays
    constexpr uintptr_t kHumanAnimMachine = 0xBC;
    constexpr uintptr_t kAnimEndExtended = 0x00410150;    // void __thiscall(machine, float blend): ends the animation the hands
                                                          // play over the walk (reload, shot); the engine gives it 4.0
    constexpr uintptr_t kHumanShotTarget = 0x200;         // S_vector, Do_Shoot's target
    constexpr uintptr_t kHumanMuzzleFrame = 0x210;        // I3D_frame*
    constexpr uintptr_t kHumanType = 0x5FC;               // uint32, a bit per type; 0x58E270 tells who can hit whom, 0: everybody
    constexpr uint32_t kHumanTypePlayer = 1;              // 2: the player's friends, 4: the police (Enemy actors start as that)
    constexpr uintptr_t kHumanFireTarget = 0x6E0;         // I3D_frame*, the script's, over +0x200
    constexpr uintptr_t kHumanPoseFlags = 0xA88;          // int, 2: aimed (PoseSetPoseAimed), 4: none (0x57A560)
    constexpr int kPoseAimed = 2, kPoseNone = 4;
    constexpr uintptr_t kGameNewShoot = 0x005A84A0;       // bool C_game::NewShoot(C_actor* shooter, S_vector from, S_vector line,
                                                          // float power, int muzzle, I3D_frame*, int pellets), ret 0x2C;
                                                          // several pellets are spread inside with rand(); decompiled
    constexpr uintptr_t kRandomSeed = 0x0063A200;         // uint32, the CRT's rand() state

    // --- C_car / C_vehicle ---
    constexpr uintptr_t kCarHit = 0x00423600;             // bool C_car::Hit(type, dir*, pos*, normal*, damage, attacker, flags, part)
    constexpr uintptr_t kCarExplosion = 0x00421D60;       // void C_car::Explosion(flags)
    constexpr uintptr_t kCarDropOutWheel = 0x00426DD0;    // void __fastcall C_car::PrepareDropOutWheel(car, wheel, speed*, extra*)
    constexpr uintptr_t kCarDropOutPart = 0x00426EC0;     // bool __fastcall(car, part, speed*, extra*): a lamp, a bumper, a door falls off;
                                                          // from Hit, Deform (a callback) and Explosion; decompiled
    constexpr uintptr_t kCarAI = 0x0041F780;              // void C_car::AI(frameMs): input, collisions, then C_Vehicle::Tick
    constexpr uintptr_t kVehicleDeform = 0x004D5610;      // void C_vehicle::Deform(pos*, dir*, radius, force, flags, callbackDir*)
    constexpr uintptr_t kVehicleDeformGlass = 0x004D6670; // void C_vehicle::DeformGlass(zone, pos*)
    constexpr uintptr_t kVehicleDamage = 0x004D6720;      // void C_vehicle::Damage(amount)
    constexpr uintptr_t kVehicleSyncFromFrame = 0x004CDE90; // void __fastcall(C_vehicle*): takes the pose from the model frame; decompiled

    constexpr uintptr_t kCarVehicle = 0x70;               // C_vehicle inside C_car
    constexpr uintptr_t kVehicleFlags = 0x1A4;            // uint32 in C_vehicle; bit 0: moving, without it the vehicle
    constexpr uint32_t kVehicleMoving = 0x1;              // update skips physics and the model stays put (0x4E0C73)
    constexpr uintptr_t kVehicleSteerTarget = 0x628;      // float in C_vehicle, next to the steering input (+0x624, SDK wheel_angle)
    constexpr uintptr_t kCarWheelCount = 0x534;           // int (vehicle + 0x4C4)
    constexpr uintptr_t kCarWheels = 0xCA8;               // wheel** (vehicle + 0xC38)
    constexpr uintptr_t kWheelHealth = 0x18C;             // float, in a wheel
    constexpr uintptr_t kCarIsWreck = 0x220C;             // byte: what Explosion made, another car, in place of the one it hides
    constexpr uintptr_t kCarExplodesAlone = 0x20;         // byte: set, Explosion throws nothing about and hurts nobody
    constexpr uintptr_t kWheelFlags = 0x120;              // uint32, in a wheel
    constexpr uint32_t kWheelGone = 0x40000000;           // dropped out
    // What the engine writes of a vehicle into a saved game: a header with its motion and health, then the lights, the
    // parts (doors, glass, body) with every vertex a crash or a bullet moved, the seats, the wheels; decompiled
    constexpr uintptr_t kVehicleSave = 0x004CEE00;        // bool __thiscall(C_vehicle*, void* data)
    constexpr uintptr_t kVehicleSaveSize = 0x004CEB30;    // int __fastcall(C_vehicle*)
    constexpr uintptr_t kVehicleLoad = 0x004CFAB0;        // bool __thiscall(C_vehicle*, const void* data)
    constexpr uintptr_t kVehicleFuel = 0xC30;             // float in C_vehicle, up to the tank's size
    constexpr uintptr_t kVehicleTank = 0x1FA0;
    constexpr uintptr_t kVehicleHealth = 0x1B4;           // float in C_vehicle, of the maximum after it (the engine's: smoke, fire)
    constexpr uintptr_t kVehicleParts = 0x218;            // std::vector's begin, end in C_vehicle
    constexpr uintptr_t kPartSize = 0x34;
    constexpr uintptr_t kPartKind = 0xC;                  // uint16, 3: glass
    constexpr uint16_t kPartGlass = 3;
    constexpr uintptr_t kPartFlags = 0xE;                 // uint16, bit 0: gone (glass broken, a door or a bonnet lost)
    constexpr uintptr_t kPartCracksBelow = 0x1C;          // float: DeformGlass gives the glass its cracked look below this health
    constexpr uintptr_t kPartHealth = 0x20;               // float; at 0 glass breaks, a lamp (kind 5) or a door falls off
    constexpr uint16_t kPartLamp = 5;
    constexpr uintptr_t kVehicleLights = 0x100;           // std::vector's begin, end in C_vehicle: what shines, apart from the lamps
    constexpr uintptr_t kLightSize = 0x20;                // +0 frame
    constexpr uintptr_t kLightGroup = 8;                  // int, of its beam and corona
    constexpr uintptr_t kLightFlags = 0x14;               // uint32, bit 0: broken, bit 31: switched on
    constexpr uintptr_t kLightHealth = 0x18;              // float
    constexpr uintptr_t kVehicleLightOut = 0x004D6580;    // void C_vehicle::(group, uint16 sides left: 1 or 2), when a light that is on
                                                          // breaks; decompiled
    constexpr int kDriverSeat = 0;                        // C_Car::GetOwner(seat)

    // --- weapons on the ground ---
    // A dropped weapon is a C_drop_in_weapon actor (ctor 0x4435B0, 0x3D4 bytes, type 0x25) with physics of its own
    // (it falls); its GameInit 0x443870 registers the use-key record inside it. Once it lies still (~1.5-3 s,
    // observed) 0x4436C0 turns it into a plain use-key record: the actor is removed (RemoveTemporaryActor from
    // 0x443734), a new record (owned, frame-bound) keeps the model frame and the item. The use-key menu (0x594300)
    // takes an item with an actor by removing the actor, one without by deleting its record; decompiled
    constexpr uintptr_t kGameRemoveTemporaryActor = 0x005A79A0;  // void C_game::RemoveTemporaryActor(actor): a queued delete
    constexpr uintptr_t kDroppedWeaponSettle = 0x004436C0;  // void __fastcall(actor): the above, when actor +0x1C == 1
    constexpr uintptr_t kTakeActorReturn = 0x00594931;    // return address of the menu's RemoveTemporaryActor
    constexpr uintptr_t kTakeRecordReturn = 0x00594948;   // return address of the menu's DelObject
    constexpr uintptr_t kActorType = 0x10;                // int
    constexpr uintptr_t kActorFrame = 0x68;               // I3D_Frame*
    constexpr uintptr_t kActorSetState = 0x00406DA0;      // void __thiscall(actor, int): 0 acts, 1 sleeps, 2 goes; the game takes note next tick
    constexpr uintptr_t kActorState = 0x1C;               // int, 0x4436C0 works with 1 (2: drops the record and the model)
    constexpr int kActorDroppedWeapon = 0x25;
    constexpr int kActorCar = 4;      // a C_car, e.g. the attacker of a run-over hit (type 8)
    constexpr int kActorEnemy = 0x1B;  // a C_human with AI (ctor 0x5071A0), e.g. a traffic driver thrown out of its car
    constexpr uintptr_t kDroppedItem = 0x38C;             // S_GameItem {u16 id, u16, int ammo, int reserve, S_using_object*}
    constexpr uintptr_t kDroppedUseItem = 0x3C4;          // its copy in the use-key record (S_using_object at +0x39C, item at 0x28)

    // Use-key records (S_using_object, 0x38 bytes): +0x00 S_vector position (frame + 0.? up), +0x14 flags (1 owned:
    // freed on delete, 2 frame-bound: the frame is released), +0x18 frame, +0x1C actor or null, +0x28 S_GameItem
    constexpr uintptr_t kGameUsingObjects = 0x29EC;       // in C_game: the registry, std::vector<S_using_object*> at +4/+8
    constexpr uintptr_t kUsingObjectsDel = 0x0055DF10;    // void __thiscall(registry, record), ret 4
    // What is within the player's reach, void __thiscall(registry, S_vector* point, S_vector* facing, vector* found,
    // sector), ret 0x10; point: 0.8 m ahead of the player, 0.9 m up. Only the use key's handler asks (decompiled).
    constexpr uintptr_t kUsingObjectsCollect = 0x0055E180;
    constexpr uintptr_t kPlayerUse = 0x00594300;          // void __thiscall(player): the use key on foot, the menu or the action
    constexpr uintptr_t kUseRecordFrame = 0x18;
    constexpr uintptr_t kUseRecordActor = 0x1C;
    constexpr uintptr_t kUseRecordItem = 0x28;            // S_GameItem
    constexpr uintptr_t kHumanDropTouched = 0x1E5;        // DropOutItems clears bytes of the human from here (a shot, a charged
    constexpr uintptr_t kHumanDropTouchedEnd = 0x21D;     // throw) to +0x21C, and sets the stance timer; decompiled

    // --- grenades and Molotovs (addresses from reference/MafiaOnline, same exe; decompiled) ---
    // Holding the fire button with a throwable charges (+0x21C set, +0x218 when it started); letting go after more
    // than 400 ms plays the throw (action 163), whose animation note 41 calls NewGrenade with a copy of the model in
    // the hand. C_grenade::AI makes it go off: NewExplosion with itself as the source (every actor around gets
    // Hit(2, ...) with the grenade as the attacker), or a Molotov's NewSmallFires + NewFire (no attacker at all).
    constexpr uintptr_t kGameNewGrenade = 0x005AC580;     // C_grenade* C_game::NewGrenade(int type, S_vector* pos, S_vector* impulse,
                                                          // bool activate, I3D_frame* model or null), ret 0x14
    constexpr uintptr_t kGameNewExplosion = 0x005AAE10;   // void (C_actor* source, S_vector* pos, float radius, float damage,
                                                          // bool hurts, bool wide, bool smoky, int sound), ret 0x20;
                                                          // hurts false: only particles, smoke, sound, light
    constexpr uintptr_t kGameNewFire = 0x005ABE10;        // void (S_vector* pos, I3D_frame* parent, int lifeMs, float radius,
                                                          // float damage, bool damageActors), ret 0x18
    constexpr uintptr_t kGameNewSmallFires = 0x005ABB90;  // void (S_vector* pos, int count), ret 8
    constexpr uintptr_t kGrenadeAI = 0x004452C0;          // void C_grenade::AI(frameMs), ret 4
    constexpr uintptr_t kGrenadeDestructor = 0x00445290;  // C_grenade scalar deleting destructor (flags), ret 4
    constexpr uintptr_t kGrenadeIgnoreDynamic = 0x134;    // bool, its flight passes through moving actors
    constexpr uintptr_t kGrenadeFuse = 0x138;             // bool, goes off when the timer at +0x13C runs out
    constexpr uintptr_t kGrenadeOnImpact = 0x140;         // bool, goes off on its first collision
    constexpr int kExplosionSound = 18;
    constexpr int kSmallFireCount = 4;
    constexpr uintptr_t kHumanThrowCharging = 0x21C;      // byte
    constexpr uintptr_t kHumanThrowChargeStart = 0x218;   // int, game time of the charge's start
    constexpr int kItemTypeThrowable = 4;                 // +0x1E8 with a grenade or Molotov in hand
    constexpr int kActionThrow = 163;                     // action (low 9 bits of +0x70 / +0x74)
    constexpr uint8_t kItemShotgun = 11;
    constexpr uint8_t kItemMolotov = 5;
    constexpr uint8_t kItemGrenade = 15;

    // --- frames, mission, game ---
    constexpr uintptr_t kFrameName = 0x100;               // char*, e.g. "TomyhoAuto"; child frames are "<root>.<part>"
    constexpr uintptr_t kFrameDirection = 0x30, kFramePosition = 0x40;  // S_vector, rows of its matrix in the world
    constexpr uintptr_t kFrameModel = 0x154;              // char*, model file, e.g. "Models\taxi00.i3d"
    constexpr uintptr_t kFrameRotation = 0x9C;            // S_quat, local rotation, 4 floats (I3D_Frame::SetRot writes it)
    constexpr uintptr_t kMissionActors = 0x38;            // std::vector<C_actor*> of scene actors (FindActorByName scans it)
    constexpr uintptr_t kGameActors = 0x124;              // std::vector<C_actor*> of temporary actors (AddTemporaryActor)

    // C_Input::GetState(float** actions, bool pressedOnly): one value per bound game action
    constexpr uintptr_t kInput = 0x00647C30;
    constexpr uintptr_t kInputGetState = 0x004F01A0;
    constexpr uintptr_t kInputUpdate = 0x004F0620;        // void __thiscall(bool): reads the devices into those values, every frame
    constexpr uintptr_t kInputBindings = 0xB4;            // std::vector<ControlBinding>: begin, end; the values' indices
    constexpr uint16_t kMouseX = 0x100, kMouseY = 0x200;  // ControlBinding::code of the mouse's moves

    // --- traffic (docs/TRAFFIC_SPEC.md section 8) ---
    constexpr uintptr_t kSetTrafficVisible = 0x005A8470;  // void C_game::SetTrafficVisible(bool): generators, traffic cars, police freeze
    constexpr uintptr_t kTrafficCarAI = 0x004AFC40;       // void C_traffic_car::AI(frameMs): activates and drives every traffic car; decompiled
    constexpr uintptr_t kTrafficCarGameInit = 0x004B54A0; // void C_traffic_car::GameInit(): builds the slot pool; decompiled
    constexpr uintptr_t kTrafficSetupMaxCars = 0x21C;     // int from the mission: GameInit makes the most cars active (+0x220)
                                                          // this times the density setting [0x63D7FC] (0x4B5A50), and
                                                          // the models' spare instances follow; decompiled
    constexpr uintptr_t kTrafficCarScipni = 0x004AAA00;   // C_traffic_car::Scipni(bool): freezes the driven slots' cars
    constexpr uintptr_t kTrafficPlaceCar = 0x004AB910;    // int (0, -1), ret 8: places one car around setup+0x23C/+0x248
    constexpr uintptr_t kTrafficRetireCar = 0x004AB140;   // void (slot index, 0), ret 8
    constexpr uintptr_t kRetireFarCarReturn = 0x004B3081; // ...called for a car far from / behind the camera
    constexpr uintptr_t kRetireForNewCarReturn = 0x004AFF9B; // ...called to free the full pool for a new car
    constexpr uintptr_t kTrafficSetupCameraPos = 0x23C;   // S_vector, the camera's position, copied at every AI tick
    constexpr uintptr_t kTrafficSetupCameraDir = 0x248;   // S_vector, the camera's direction, likewise
    constexpr uintptr_t kTrafficCars = 0x0063D848;        // std::vector<slot*> the traffic AI drives (begin, end at +4)
    constexpr uintptr_t kTrafficLeftCars = 0x0063D838;    // std::vector<slot*> whose driver got out (0x4B0693: the driver
                                                          // becomes a free pedestrian, the slot goes in here); decompiled
    constexpr uintptr_t kTrafficSetupSlots = 0x74;        // slot*[kTrafficSetupSlotCount], entries filled on activation
    constexpr uintptr_t kTrafficSetupActiveCount = 0x218; // int
    constexpr uintptr_t kTrafficSetupSlotCount = 0x220;   // int, most cars active at once
    constexpr uintptr_t kTrafficSlotActive = 0x00;        // byte
    constexpr uintptr_t kTrafficSlotCar = 0x0C;           // C_car*, the slot's for the whole mission (pooled)
    constexpr uintptr_t kTrafficSlotDriver = 0x1C;        // I3D_Frame* model "trf_car_driver" linked into the car
    constexpr uintptr_t kTrafficSlotPassenger = 0x20;     // I3D_Frame* model "trf_car_driver2", often null
    constexpr uintptr_t kTrafficSlotGettingOut = 0x14C;   // byte 1 while the driver plays getting out (0x4B0F2B): the
                                                          // driver frame is hidden and another one plays the get-out
                                                          // at the door; when it ends he is a pedestrian; decompiled
    constexpr uintptr_t kTrafficSlotJacked = 0x14D;       // byte 1 once a jacker took its driver: Do_ThrowCocotFromCar on a
                                                          // traffic car (driver seat empty) calls 0x4B8480 (__fastcall car),
                                                          // which unlinks the passenger frame, else the driver frame, for the
                                                          // thrown human; the car leaves traffic and the slot record is freed
                                                          // (0x4AB140 with +0x154), the car lives on; decompiled
    constexpr uintptr_t kTrafficSwapCar = 0x004BA300;     // C_car* __fastcall(C_car*): Use_Actor calls it on every car it gets
                                                          // a human into (0x5822C0). A car still in the 0x63D848 vector is
                                                          // swapped for a new full-detail car ("<name>0<n>.i3d", named
                                                          // "Corle auto<n>") at its pose, which the human gets into; the
                                                          // traffic car is hidden and its slot gets +0x152; any other car
                                                          // comes back as it is; decompiled
    constexpr uintptr_t kTrafficSlotSwapped = 0x152;      // byte 1 while its car stands hidden after the swap above
    constexpr uintptr_t kTrafficSeatDeath = 0x004BADD0;   // void __fastcall(C_car*, I3D_Frame*): C_car::Hit's bullet on a frame
                                                          // of its own (0x423728) kills the traffic driver or passenger whose
                                                          // slot frame it is: "smrt_auto_ridic01.I3D" on the frame, for the
                                                          // driver car +0x2131 = 1 (it stops); no human, no health; decompiled
    constexpr uintptr_t kCarTrafficDriverDead = 0x2131;   // byte in C_car, set above
    constexpr uintptr_t kTrafficSeatDeathAnim = 0x00634AD8;  // "smrt_auto_ridic01.I3D", the anim it plays (a human's death
                                                          // in a car picks another one, head on the wheel)

    // --- our player's death (respawn.cpp); decompiled ---
    // C_game::Tick opens the failure menu by itself, over a dark screen: at once after kGameFailed, or when the player is dead
    // and kGameDeathTime has run out. Whatever is chosen there goes into kGameMissionEnd: the whole mission is loaded again.
    // The five free rides open it with a script of theirs, as soon as the player's energy is 0: "endofmission 0".
    constexpr uintptr_t kScriptProcess = 0x0046D3B0;      // void __thiscall C_program(uint ms): runs the current command, one a call
    constexpr uintptr_t kScriptCommands = 0x10;           // begin, end of {int command, void* params}
    constexpr uintptr_t kScriptCurrent = 0x1C;            // uint, the index of the command, then the last one's
    constexpr uintptr_t kScriptCommandTime = 0x24;        // uint ms, how long it has run
    constexpr int kScriptEndOfMission = 37;               // params: int, 0 the mission is failed; int, the text
    struct ScriptCommand
    {
        int command;
        const int* params;
    };
    constexpr uintptr_t kGameFailed = 0x2AD8;             // byte: the player fell where one dies, or sits in a car that did
    constexpr uintptr_t kGameDeathTime = 0x2FD4;          // int ms, counted down while the player is dead
    constexpr int32_t kGameDeathTimeWhole = 7000;
    constexpr uintptr_t kActorAlive = 0x5D;               // byte, cleared by the fatal hit; the actor's tick then calls Death
    constexpr uintptr_t kActorDead = 0x5E;                // byte, Death ran: no input, no collisions, no shadow, no police record
    constexpr int kActorStateGone = 2;                    // kActorSetState with it takes a corpse out of the game's lists for good
    constexpr uintptr_t kHumanDrowned = 0x22F;            // byte
    constexpr uintptr_t kHumanActionState = 0x40C;        // int
    constexpr int kHumanStands = 1, kHumanWalks = 2;
    constexpr uintptr_t kHumanFall = 0x418;               // float, then S_vector velocity, float turn, S_vector last velocity,
    constexpr int kHumanMotionValues = 10;                // float ramp: all of them 0 for one who stands
    constexpr uintptr_t kHumanDeadTime = 0x450;           // int ms, from the end of the death's animation to kActorStateGone
    constexpr int32_t kHumanDeadTimeWhole = 500;
    constexpr uintptr_t kHumanKilledByShot = 0x454;       // byte
    constexpr uintptr_t kHumanAgony = 0x458;              // int, the agony's animation, -1 none; then how many of them are left
    constexpr uintptr_t kHumanTrackTest = 0x464;          // byte
    constexpr uintptr_t kHumanBleeding = 0x6E4;           // two ints, how much and how long
    constexpr uintptr_t kHumanBodySettled = 0xA36;        // byte
    constexpr uintptr_t kHumanKiller = 0xA74;             // C_actor*, the death's camera looks at it
    constexpr uintptr_t kInventory = 0x480;               // in C_human
    constexpr uintptr_t kInventoryClear = 0x0047B020;     // void __fastcall(inventory)
    constexpr uintptr_t kCameraLink = 0x005ED1E0;         // void __thiscall(camera, I3D_frame*): with none it goes back behind our player
    constexpr uintptr_t kCameraFrame = 0x4;               // in the camera: I3D_camera*
    constexpr uintptr_t kCameraMode = 0x10;               // int, 1-3 on foot, 6 a death, 7-16 in a car, 22 it stands still (a scene)
    constexpr int kCameraInWagon = 17;                    // from the eyes, 1.85 m over the feet
    constexpr uintptr_t kCameraPushed = 0x6C;             // the states a scene put aside: begin, then the end; 16 bytes each (mode,
    constexpr int kCameraPushedSize = 16;                 // field of view, near, far)
    constexpr uintptr_t kCameraPopAll = 0x005ED120;       // void __fastcall(camera): back to the first of them; as when a game ends
    constexpr uintptr_t kFrameFov = 0x140;                // in I3D_camera: float
    constexpr uintptr_t kHudFadeInOut = 0x005FA370;       // void __thiscall(hud, bool dark, int ms, uint color)

    // The menus (mafia-re)
    constexpr uintptr_t kExecuteMenu = 0x005EBA40;        // uint __fastcall(GM_Menu*, bool tickMission, bool): runs it, returns its choice
    constexpr uintptr_t kReadKeyInEngine = 0x71960;       // offset in LS3DF.dll: uint __stdcall IGraph::ReadKey(this), a DIK_* code
    constexpr uintptr_t kGameMissionEnd = 0x48;           // int in C_game: what the failure menu chose, the game loop does it
    constexpr int32_t kMissionEndRetry = 3;
    constexpr uintptr_t kActiveMenu = 0x006BD890;         // GM_Menu*, the one its loop runs now; null after it
    constexpr uintptr_t kMenuResult = 0x006BD8A8;         // int, not 0: the loop ends and returns it
    constexpr uintptr_t kPauseMenuVtable = 0x00625E58;    // the game loop (0x5BE750) opens it between two ticks of the mission
    constexpr uint32_t kPauseMenuContinue = 0x24;
    constexpr uintptr_t kInventoryMenuVtable = 0x00627584;  // opened from the player's own tick (0x5939xx), inside the mission's.
                                                          // Whatever is chosen in it closes it at once; it reads the inventory as it opens
    constexpr uint32_t kInventoryMenuOf = 0x30;           // the inventory it shows
    constexpr uint32_t kInventoryMenuDropped = 0x34;      // std::vector* of the game's: what was thrown out, for DropOutItems
    constexpr uintptr_t kMenuDestroy = 0x005EA690;        // void __fastcall(GM_Menu*): one never opened too
    constexpr int kControlInventory = 0x18;               // its place in the controls
    constexpr uintptr_t kPlayerShowWeapon = 0x00595E70;   // void __fastcall(player): the name of another weapon in hand, on the HUD
    constexpr uintptr_t kGameDelete = 0x0060FCF6;         // void __cdecl(void*): the game's own
    constexpr uintptr_t kMissionTick = 0x005407E0;        // void __thiscall C_mission::Tick(int ms): the scene, the game, everybody in it
    constexpr uintptr_t kPauseSounds = 0x005B8430;        // __fastcall(C_game*): notes the sounds playing, unreferenced, and stops
    constexpr uintptr_t kPauseMenuSoundsReturn = 0x005BE948;  // them, 0x5B85F0 starts them again; its call before the pause menu
    constexpr uintptr_t kCityCache = 0x0063D268;          // the city's parts loaded around the player, ticked by the game loop
    constexpr uintptr_t kCityCacheOn = 0x24;              // byte
    constexpr uintptr_t kCityCacheTick = 0x004020B0;      // void __thiscall(int ms)
    constexpr uintptr_t kMainMenuVtable = 0x00625EB8;
    constexpr uintptr_t kMenuTick = 0x005EA8C0;           // int __thiscall GM_Menu::Tick(mouse x, y, z, buttons, key, shift, ms), the menu
                                                          // on top, every frame of the menus' loop
    constexpr uintptr_t kMainMenuClick = 0x005E06E0;      // int __thiscall GM_MainMenu::OnClick(uint item)
    constexpr uint32_t kMainMenuFreeRide = 990105;        // the item that opens the free ride's choices: place, car, densities
    constexpr uintptr_t kProfileMenuVtable = 0x006279DC;
    constexpr uint32_t kProfileChosen = 0x10;             // what the profiles' menu returns
    constexpr uintptr_t kPlayLogo = 0x0055D460;           // bool __fastcall(const char* name, -, float, float): a video at the start
    constexpr uintptr_t kLoadSave = 0x006D4628;           // the saved games' object; +4/+8 its profiles
    constexpr uintptr_t kFreeRide = 0x006D4540;           // what the free ride's menu chose: uint car, flags, district (the frame
                                                          // "emeth_<n>" to start at; cleared once loaded), float densities; decompiled
    constexpr uintptr_t kProfiles = 0x4;                  // begin and end of the profiles' heads
    constexpr uintptr_t kProfileSize = 0x54;
    constexpr uintptr_t kProfileNumber = 0x8;             // savegame\mafia<number>.sav
    constexpr uintptr_t kProfileName = 0x10;
    constexpr uintptr_t kProfileSelect = 0x00605570;      // void __thiscall(uint index)
    constexpr uintptr_t kProfileCreate = 0x006055C0;      // bool __thiscall(const char* name): the profile and its file, only a head
    constexpr uintptr_t kProfileSave = 0x006059F0;        // void __thiscall(): the whole file of the chosen profile
    constexpr uintptr_t kFindBinding = 0x00607460;        // int __thiscall(int control, ControlBinding*, bool anyHalf, int except): who else
                                                          // has this key, -1 nobody
    constexpr uintptr_t kProfileLoadSniperReturn = 0x0060592F;  // its call in ProfileLoad (0x6057F0) that decides on the sniper mode
    // In kLoadSave: the chosen profile's head, then what its file keeps
    constexpr uintptr_t kLoadSaveProfile = 0x20;
    constexpr uintptr_t kLoadSaveRaceCars = 0x94;         // uint, a bit for each
    constexpr uintptr_t kLoadSaveFreeRideCars = 0x9C;     // uint, a bit for each letter
    constexpr uintptr_t kLoadSaveFreeRide = 0x1F0;        // uint: 0 the small city, 1 the city, 2 the countryside, 3 Extreme too
    constexpr uintptr_t kLoadSaveBindings = 0x1F4;        // ControlBinding[60]
    struct ControlBinding
    {
        int32_t half;     // of an axis; 0 all of it, and every key
        uint16_t device;
        uint16_t code;    // a key's DirectInput code, a mouse button's bit
        int32_t joystick;
    };
    static_assert(sizeof(ControlBinding) == 12);
    constexpr int32_t kAxisFull = 0;
    constexpr uint16_t kDeviceNone = 0, kDeviceKey = 1, kDeviceMouse = 2;
    constexpr int kControlJump = 0x10, kControlReload = 0x1C, kControlSniper = 0x1D, kControlAccelerate = 0x21, kControlBrake = 0x23,
        kControlSteerLeft = 0x25, kControlSteerRight = 0x27, kControlGearUp = 0x2D, kControlGearDown = 0x2F;
    constexpr int kControlSecondary = 1;                  // the menu's second column, the next index

    // The other two ways a car leaves traffic for a new full-detail one (as in 0x4BA300: slot +0x152, the traffic car
    // hidden and retired later); decompiled
    constexpr uintptr_t kTrafficTakePolice = 0x004B8940;  // void __fastcall(S_vector* around, std::vector<C_car*>* out, int count,
                                                          // bool ahead, C_car* only, float distance2), ret 0x10: police slots
                                                          // (+0x150) near the wanted one become "Police auto<n>" cars, added to
                                                          // `out`; the crime manager (0x49F980) then seats AI humans in them
    constexpr uintptr_t kTrafficTakeGangsters = 0x004B95A0;  // void __fastcall(C_car*, C_actor* attacker): a gangster slot's car
                                                          // (+0x155) hit by the player becomes a new car, a temporary actor, with
                                                          // AI humans of the driver's and passenger's models in it, after them
    constexpr uintptr_t kTrafficProvokeGangsters = 0x004B94D0;  // void __fastcall(C_car*, C_actor* attacker, float force): a hit
                                                          // on a traffic car; calls the one above only for the game's own player
    constexpr float kProvokeForce = 5.0f;                 // from this force on (0x6234B0)
    constexpr uintptr_t kTrafficSlotPolice = 0x150;       // byte
    constexpr uintptr_t kTrafficSlotGangsters = 0x155;    // byte
    // A pedestrian walks up to a car whose driver left (kTrafficLeftCars) and gets in: the slot leaves that list and
    // drives on. The pedestrian (element +0x1A8 = the car) is deactivated right after; a copy of its model is the
    // driver now, in the passenger's place (slot +0x20), while +0x14E is set; decompiled
    constexpr uintptr_t kTrafficGetBackIn = 0x004B8550;   // bool __fastcall(I3D_Frame* model, C_car*)
    constexpr uintptr_t kTrafficSlotNewDriver = 0x14E;    // byte, see above; +0x14C is set while it plays getting in
    constexpr uintptr_t kElementTargetCar = 0x1A8;        // C_car*, the one it walks to
    // The police (C_game +0x2DA0, C_shvestky in mafia-re)
    constexpr uintptr_t kGamePolice = 0x2DA0;
    constexpr uintptr_t kPoliceForceArrest = 0x0049D130;  // void __thiscall(C_human*, bool on, bool): the human is to be arrested
                                                          // whatever they did; decompiled
    constexpr uintptr_t kPoliceAddPerson = 0x0049C7E0;    // void __thiscall(C_human*): a record, once; the engine: its player's
    constexpr uintptr_t kPoliceDelPerson = 0x0049CA50;    // void __thiscall(C_human*); C_human's destructor calls it too
    constexpr uintptr_t kPoliceClearRecord = 0x0049F850;  // void __thiscall(C_human*, bool): forgiven; true counts an offence
    constexpr uintptr_t kPoliceAlert = 0x0049FF80;        // void __thiscall(C_human*): the police cars know (+0x50); the wanted
                                                          // time and the message for the engine's player only; decompiled
    constexpr uintptr_t kPoliceSupport = 0x0049EEE0;      // bool __thiscall(C_human*, int kind, float distance): one more car
    constexpr uintptr_t kPoliceAngryAlive = 0x0049D4B0;   // int __thiscall(C_human*): policemen after the human
    constexpr uintptr_t kPoliceNeverLoses = 0x38;         // byte
    // A record, 0x80 bytes, one per watched human in kCrimeSources; +0 the human (names after mafia-re)
    constexpr uintptr_t kRecordCar = 0x04;
    constexpr uintptr_t kRecordOffenses = 0x28;           // int, fines so far: the third one is an arrest
    constexpr uintptr_t kRecordFlags = 0x08;              // uint16, the crimes going on
    constexpr uint16_t kCrimeHitPoliceman = 0x2000, kCrimeForceArrest = 0x4000;
    constexpr uintptr_t kRecordState = 0x3C;              // uint16: 1 a fine, 2 arrest, 3 shoot to kill
    constexpr int kWantedArrest = 2, kWantedKill = 3;
    constexpr uintptr_t kRecordWantedTime = 0x44;         // int ms, counts down while nobody is after the human
    constexpr uintptr_t kRecordWantedTimeStart = 0x48;
    constexpr uintptr_t kRecordAlerted = 0x50;            // byte
    constexpr uintptr_t kRecordLost = 0x51;               // byte, the police do not know where the human is
    constexpr uintptr_t kRecordKnownCar = 0x54;
    constexpr uintptr_t kRecordKnownOnFoot = 0x58;        // byte
    constexpr uintptr_t kRecordSupport = 0x5C;            // int, reinforcements called so far
    constexpr uintptr_t kRecordReason = 0x64;             // int, -1 none
    constexpr uintptr_t kRecordAngry = 0x74;              // begin, end of the policemen after the human
    constexpr int kTextCrimes = 0x834;                    // text ids: + the record's reason
    constexpr int kTextWanted = 0x898, kTextWantedNoticed = 0x899;
    constexpr uintptr_t kHumanCar = 0x98;
    constexpr uintptr_t kHumanSeat = 0xAC;                // int, -1 out of a car
    constexpr uintptr_t kHumanUsingCar = 0x9C;            // the car (railway) it gets into or out of right now
    // The police's common AI (ai_police_nastenka in mafia-re): a list of chases
    constexpr uintptr_t kPoliceAi = 0x00646D10;
    constexpr uintptr_t kPoliceAiFailureTime = 0x24;      // uint32 ms, counts down to 0: the player is in jail, the manager
                                                          // fades out into the failure menu; -1 none
    constexpr uintptr_t kPoliceAiForget = 0x0053C6F0;     // void __thiscall(C_actor*): an actor goes, chases after it end
    constexpr uintptr_t kPoliceAiChases = 0x0053D3D0;     // bool __thiscall(C_human*): a chase after the human exists
    constexpr uintptr_t kPoliceAiKnowsPlace = 0x0053D220; // bool __thiscall(C_human*): and knows the car or the walk
    constexpr uintptr_t kPoliceAiSees = 0x0053D300;       // bool __thiscall(C_human*): seen lately
    constexpr uintptr_t kPoliceStartArrest = 0x0053CB70;  // void __thiscall(C_human*, C_enemy* policeman): the other chases end;
                                                          // the one call, 0x515CE9, starts the arrest scene; decompiled
    constexpr uintptr_t kArrestGoesOn = 0x0051A498;       // in the enemy AI's tick: this AI item goes on, as for a target that is
                                                          // no player (no freeze of the police). 0.8 s later the scene
    constexpr uintptr_t kArrestCamera = 0x005F3A70;       // void __thiscall(camera, policeman, C_human*): the scene's camera; the
                                                          // one call, 0x5171C1, comes right before both play their animations
    constexpr uintptr_t kArrestCameraEnd = 0x005F3FD0;    // void __thiscall(camera, int)
    constexpr uintptr_t kGameCamera = 0x4C;               // the camera object in C_game
    constexpr uintptr_t kPoliceAiJail = 0x0053CBE0;       // void __thiscall(): kPoliceAiFailureTime is 12 s at most; the one call,
                                                          // 0x517260, starts with the arrest's animations
    constexpr uintptr_t kHumanRemoveHull = 0x00575ED0;    // void __fastcall(C_human*): its collision spheres, so that the two of
    constexpr uintptr_t kHumanAddHull = 0x00575CA0;       // the scene stand close; and back
    constexpr const char* kAnimArrested = "PolicajtZatykany.I3D";
    constexpr const char* kAnimFined = "PolicajtPokutovany.I3D";
    constexpr int kActorPlayer = 2;
    constexpr uintptr_t kArrestKind = 0x44;               // int in the AI item (edi there): 0 arrest, 1 fine
    constexpr int kArrestKindFine = 1;
    constexpr uintptr_t kPoliceAiSceneOn = 0x2C;          // byte, an arrest or a fine of our player is being played; decompiled
    constexpr uintptr_t kEnemyEvent = 0x005240A0;         // void __thiscall C_enemy(C_actor* from, uint event, void*)
    constexpr unsigned kEventDismiss = 0x11;              // a policeman goes back to his beat
    constexpr uintptr_t kPlayerLockControls = 0x00595F00; // void __thiscall C_player(bool)
    constexpr uint32_t kPlayerControlsLocked = 0xADA;     // byte, set by it: an arrest, a scene
    constexpr uintptr_t kIsGlobalActor = 0x00407FB0;      // bool __fastcall(C_actor*): it is alive (the pointer may dangle; mafia-re)
    constexpr uintptr_t kFrameFlags = 0xAC;               // uint32, bit 0: on (visible)

    constexpr uintptr_t kPedestrianGeneratorAI = 0x0044EDB0;  // void C_traffic_generator::AI(frameMs): spawns pedestrians; decompiled
    constexpr uintptr_t kPedestrianTick = 0x00452CD0;     // void C_traffic_element::Tick(frameMs): retires by +0x54
    constexpr uintptr_t kElementPosition = 0x10;          // S_vector
    constexpr uintptr_t kElementCameraDistance2 = 0x54;   // float, squared XZ distance to the camera (TickElements 0x44EF70)
    constexpr uintptr_t kGeneratorActive = 0x78;          // byte, the generator chosen around the camera
    constexpr uintptr_t kPedestrianGeneratorGameInit = 0x0044E500;  // void C_traffic_generator::GameInit(): the pool is the
                                                          // sum of the models' counts, the most active +0xA8 (times the
                                                          // density setting, no more than the pool); decompiled
    constexpr uintptr_t kGeneratorModelCount = 0x9C;      // int
    constexpr uintptr_t kGeneratorModelCounts = 0xA0;     // int[kGeneratorModelCount], instances of each model
    constexpr uintptr_t kGeneratorMaxActive = 0xA8;       // int
    constexpr uintptr_t kGeneratorElements = 0x7C;        // C_traffic_element[kGeneratorElementCount], kGeneratorElementSize each
    constexpr uintptr_t kGeneratorElementCount = 0x84;    // int
    constexpr uintptr_t kGeneratorElementSize = 0x200;
    // Loading a saved state (vtable +0x60; the restart after death does it after a full mission load): the actor's own
    // state (0x406B00, tag 3), then tag 1, byte active, int count at +2, int at +6, and count entries of 0xBC (u16 element index first);
    // every entry's element is put back where it was and activated, through its model frame +0x40; decompiled
    constexpr uintptr_t kPedestrianGeneratorLoadState = 0x0044E120;  // bool __thiscall(const uint8_t** cursor)
    constexpr uintptr_t kActorLoadState = 0x00406B00;     // bool __thiscall C_actor(const uint8_t** cursor): moves the cursor on
    constexpr size_t kGeneratorStateHeader = 10;
    constexpr size_t kGeneratorStateEntry = 0xBC;
    constexpr uintptr_t kPedestrianAddElement = 0x0044EBE0;  // C_traffic_generator::AddElement, ecx = element, no stack args
    constexpr uintptr_t kPedestrianDelElement = 0x0044ED00;  // C_traffic_generator::DelElement, same
    constexpr uintptr_t kPedestrianActivate = 0x004577F0;    // C_traffic_element::Activate: picks its own place and looks
    constexpr uintptr_t kPedestrianDeactivate = 0x004587C0;  // C_traffic_element::Deactivate: may delete a free element
    constexpr uintptr_t kPedestrians = 0x0063D768;        // std::vector<C_traffic_element*> of live pedestrians
    constexpr uintptr_t kElementGenerator = 0x04;         // C_traffic_generator*, null for a free pedestrian
    constexpr uintptr_t kElementActive = 0x0C;            // byte
    constexpr uintptr_t kElementModel = 0x40;             // I3D_Frame*
    constexpr uintptr_t kElementWoman = 0x158;            // byte, 1: walks with walk_woman1.i3d
    constexpr uintptr_t kElementAnim = 0x160;             // int, the animation playing (0x164: the one asked for)
    constexpr uintptr_t kElementAnimLoop = 0x16C;         // byte, passed on to the animation machine
    constexpr uintptr_t kElementWalkStyle = 0x1B4;        // int 0..4, which walk animation 6 is
    constexpr int kElementAnimWalk = 6;
    constexpr uintptr_t kElementKind = 0x15A;             // byte: 4 becomes an AI human when hit (0x459B90), 1/3 when a
                                                          // shot nearby scares it (0x44FDE0); others die as elements
    constexpr uintptr_t kElementHealth = 0x15C;           // float
    constexpr uintptr_t kElementCollision = 0x150;        // byte, its collision volume (+0xC4) is in: Activate puts it in,
                                                          // a hit that knocks it down or kills it takes it out
    constexpr uintptr_t kElementAnimWanted = 0x164;       // int, the animation asked for
    constexpr uintptr_t kElementBecameHuman = 0x1A5;      // byte, set just before Deactivate when it became an AI human
                                                          // (operator new(0x128c), ctor 0x5071A0, AddTemporaryActor 0x5A77C0)
    // Hits on pedestrians: bullets hit the model frame of an element, whose owner is one actor of type 0x13 standing
    // for all of them (C_game +0x2A1C); its Hit (vtable +0x7C, same arguments as C_Human::Hit) finds the element by
    // `frame` == element +0x40 (0x450830) and calls the element's own Hit; decompiled
    constexpr uintptr_t kPedestrianProxyHit = 0x0044CCF0; // int __thiscall(type, dir*, pos*, normal*, damage, attacker, bodyPart,
                                                          // frame); does not use `this`
    constexpr uintptr_t kElementHit = 0x004588D0;         // void __thiscall C_traffic_element::Hit(type, S_vector* dir, int part,
                                                          // C_actor* attacker, float damage): bullets 1 (part 5), cars 5,
                                                          // explosions 3 (0x450780); health and the reaction/death anim
    // A car's hit takes health only when the local player drives the car (0x41DEC0(0) == the player): a client's car,
    // driven by its puppet on the host, only knocks pedestrians down there; decompiled
    constexpr int kElementHitCar = 5;                     // a car's collision (C_don_ocas::Collision 0x44CA50): dir = the
                                                          // car's velocity, damage = speed * [kElementCarDamageScale]
    constexpr int kElementPartAny = 5;
    constexpr uintptr_t kPedestrianProxyCollision = 0x0044CA50;  // int __thiscall(car, ?, ?, ?, ?, element frame), ret 0x18:
                                                          // a car hits a pedestrian; one more than 20 m from the scene
                                                          // camera (element +0x50 clear) is just deactivated (gone), not
                                                          // hit; decompiled
    constexpr uintptr_t kElementCarDamageScale = 0x00623F90;  // float
    constexpr int kHumanHitShot = 0;
    constexpr int kHumanHitExplosion = 2;
    constexpr int kHumanHitCar = 8;                       // C_Human::Hit type of a run-over (attacker: the car)
    // Crimes (police and panic): 0x49F980 __thiscall(manager, C_actor* source, ?, ?, bool, bool) runs for a source in
    // the manager's list (+0x40, entries {actor, ...}, +0x3C level), about every 1.3 s for our player (observed); it
    // scares pedestrians around (0x44FDE0: kinds 1/3 become AI humans) and may turn traffic cars into police
    // (0x4B8940); called from 0x49B448 and 0x515895; decompiled. A client's shots scare the host's pedestrians already.
    constexpr uintptr_t kCrimeReport = 0x0049F980;
    constexpr uintptr_t kCrimeSources = 0x40;             // std::vector<entry*> in the manager, entry +0 the actor
    // C_traffic_element::SetAnim 0x459450: walk (6) by style, any other id through these: decompiled
    constexpr uintptr_t kPedestrianAnimIndex = 0x00408760;  // int __fastcall(int id): index or -1
    constexpr uintptr_t kPedestrianAnimFiles = 0x0062E488;  // {const char* file, ...}[index], 8 bytes each
    constexpr uintptr_t kPedestrianWalkFiles[] = {0x006327A8, 0x00632794, 0x0063277C, 0x00632768, 0x00632758};  // by style
    constexpr uintptr_t kPedestrianWomanWalkFile = 0x006327C0;  // "walk woman1.i3d" (a space, not an underscore)
    constexpr uintptr_t kFrameLocalPosition = 0x80;       // S_vector, in the parent's space
    constexpr uintptr_t kFrameMatrix = 0x10;              // 4x4 floats, rows right, up, forward, position (+0x40)

    // C_Human locomotion animation states (animState)
    constexpr uint8_t kAnimIdle = 1;
    constexpr uint8_t kAnimRunForward = 5;
    constexpr uint8_t kAnimWalkForward = 6;

    // --- trams and metro trains: C_railway (actor type 8, 0x370 bytes, vtable 0x624A70; mafia-re), decompiled ---
    constexpr int kActorRailway = 8;
    constexpr uintptr_t kRailways = 0x0063D7A0;           // std::vector's begin, end: every C_railway after its GameInit
    constexpr uintptr_t kRailPosition = 0x24;             // S_vector, its place; the frames follow in Update
    constexpr uintptr_t kRailDirection = 0x30;
    constexpr uintptr_t kRailSegment = 0x70;              // S_vector, along the rails under it
    constexpr uintptr_t kRailWaypoints = 0x80;            // std::vector<int> begin, end: the waypoint ahead first, then those behind
    constexpr uintptr_t kRailFrontBogie = 0x90;           // S_vector
    constexpr uintptr_t kRailRearBogie = 0x9C;
    constexpr uintptr_t kRailWaypointsAhead = 0xAC;       // std::vector<int> begin, end: farther ahead
    constexpr uintptr_t kRailWagons = 0xC4;               // I3D_frame**, those after the first (whose frame is the actor's)
    constexpr uintptr_t kRailTargetSpeed = 0xD0;          // float, m/s
    constexpr uintptr_t kRailSpeed = 0xD4;
    constexpr uintptr_t kRailTimer = 0xD8;                // int, ms in the state
    constexpr uintptr_t kRailState = 0xDC;                // int: 0 drives, 9 brakes for a stop, 1 opens, 2 people get out, 3 people
                                                          // get in, 4 waits 10 s, 5 waits for lock 0, 6 leaves, 7 something in the
                                                          // way, 10 a red light, 11 stopped, 12 another one ahead
    constexpr int kRailDrives = 0, kRailOpens = 1, kRailPeopleGetOut = 2, kRailPeopleGetIn = 3, kRailWaits = 4, kRailWaitsForDoors = 5,
        kRailLeaves = 6, kRailObstacle = 7, kRailBrakes = 9, kRailRedLight = 10, kRailStopped = 11, kRailAnotherAhead = 12;
    constexpr int kRailNoState = 8;                       // none the AI knows: only the distance state, the doors and the people
    constexpr uintptr_t kRailWagonCount = 0x1A8;          // int, besides the first
    constexpr uintptr_t kRailBogieDistance = 0x1AC;       // float
    constexpr uintptr_t kRailMaxSpeed = 0x1B4;
    constexpr uintptr_t kRailBrakingDistance = 0x1C4;
    constexpr uintptr_t kRailIsMetro = 0x1D8;             // byte
    constexpr uintptr_t kRailPeople = 0x254;              // std::vector's begin, end: passengers
    constexpr uintptr_t kRailLock = 0x288;                // int, how many are in the doors now
    constexpr uintptr_t kRailDistanceState = 0x2A8;       // int: 0 within 500 m of the camera, 3 farther (no stops, no
                                                          // obstacles, not drawn), 2 and 1: just came near, just went far
    constexpr uintptr_t kRailEngineSound = 0x28C;         // I3D_sound*, may be null; vtable +0x24 SetOn, +0x68 its pitch (both stdcall)
    constexpr uintptr_t kRailGameInit = 0x0048A390;       // __thiscall(); its people are random
    constexpr uintptr_t kRailNewPeople = 0x00496400;      // __thiscall(): who gets in at a stop, random
    constexpr uintptr_t kRailAI = 0x00488140;             // void __thiscall(uint ms)
    constexpr uintptr_t kRailMove = 0x0048F860;           // void __thiscall(int ms): along the rails, by its speed
    constexpr uintptr_t kRailPush = 0x00490140;           // void __thiscall(): what stands in the way
    constexpr uintptr_t kRailCloseDoors = 0x00496810;     // void __thiscall()
    constexpr uintptr_t kRailFindWaypointsBehind = 0x00486C30;  // void __thiscall(S_vector front bogie)
    constexpr uintptr_t kRailFindWaypointsAhead = 0x00486DB0;   // void __thiscall(int waypoint, float distance)
    constexpr uintptr_t kRailAddOuterEntries = 0x00495100;      // void __thiscall(): the doors as things our player can use
    constexpr uintptr_t kRailAddInnerEntries = 0x00495160;
    constexpr uintptr_t kRailRemoveOuterEntries = 0x004951C0;
    constexpr uintptr_t kRailRemoveInnerEntries = 0x00495220;
    constexpr uintptr_t kRailGetWagon = 0x00496E10;       // I3D_frame* __thiscall(uint wagon)
    constexpr uintptr_t kRailHitMaterial = 0x2AC;         // int, of the last Hit: 0x23 a passenger, 0x13 the wagon itself, a human's own
    constexpr uintptr_t kRailHit = 0x00490B40;            // bool __thiscall Hit(type, S_vector* line, S_vector* from, S_vector* normal,
                                                          // float damage, C_actor* attacker, uint part, I3D_frame*); C_human::
                                                          // Shooting inside a wagon calls it first and makes a bullet only when it
                                                          // returns false
    constexpr uintptr_t kRailGetEntry = 0x00495D30;       // bool __thiscall(actor, S_vector* pos, S_vector* dir, uint* wagon)
    // A human in a wagon: playersCar is the railway, position and direction are in the wagon's space, the frame hangs on
    // the wagon's. While it uses the doors: in, carLeavingOrEntering is the railway; out, playersCar still is.
    constexpr uintptr_t kHumanWagon = 0x584;              // int, the wagon a human rides in, 0 the first
    constexpr uintptr_t kHumanVehicleAction = 0x410;      // int, 0 none
    constexpr int kVehicleRailwayOut = 4;
    constexpr uintptr_t kHumanUseRailway = 0x00571B90;    // void __thiscall Intern_UseRailway(bool in): at once, without the walk
    // --- the drawbridges: C_bridge (actor type 0x14, vtable 0x625588; mafia-re), decompiled ---
    // Two in the city, opened by two steamers on routes of their own, which only the right bridge's Update moves
    constexpr uintptr_t kBridgeAI = 0x00567FB0;           // void __thiscall(uint ms)
    constexpr uintptr_t kBridgeUpdate = 0x00568540;       // void __thiscall(uint ms)
    constexpr uintptr_t kBridgeGameDone = 0x0056A600;     // void __thiscall()
    constexpr uintptr_t kBridgeCarsOn = 0x004BA930;       // int __fastcall(C_bridge*): cars of traffic on it, it waits for them
    constexpr uintptr_t kBridgeOtherLeaf = 0x90;          // I3D_Frame*, the first is the actor's
    constexpr uintptr_t kBridgeSound = 0x94;              // I3D_sound*: the bell of state 2, then the engines
    constexpr uintptr_t kBridgeShutDown = 0x13C;          // byte, by a script
    constexpr uintptr_t kBridgeSide = 0x140;              // int: 0 left, 1 right
    constexpr uintptr_t kBridgeState = 0x144;             // int
    constexpr int kBridgeDown = 0, kBridgeWarns = 1, kBridgeRings = 2, kBridgeRises = 3, kBridgeOpen = 4, kBridgeSinks = 5;
    constexpr uintptr_t kBridgeAngle = 0x148;             // float, from the state and the time left
    constexpr uintptr_t kBridgeTimer = 0x150;             // int, ms left in the state
    constexpr uintptr_t kBridgeDelay = 0x15C;             // uint ms, does nothing before it is over
    constexpr uintptr_t kBridgeIsOpen = 0x00646F94;       // int[2]: a steamer may pass
    constexpr uintptr_t kBridgeCalled = 0x00646F9C;       // uint[2], a bit for each steamer that is near
    constexpr uintptr_t kSteamers = 0x00646FA8;           // two of kSteamerSize
    constexpr int kSteamerCount = 2, kSteamerSize = 0x24, kSteamerSegments = 6, kSteamerPoints = 7;
    constexpr uintptr_t kSteamerRoute = 0x00;             // int, 0-3
    constexpr uintptr_t kSteamerSegment = 0x04;           // int, 0-5
    constexpr uintptr_t kSteamerLastSegment = 0x08;
    constexpr uintptr_t kSteamerFraction = 0x0C;          // float, of the segment
    constexpr uintptr_t kSteamerFrame = 0x10;             // I3D_Frame*
    constexpr uintptr_t kSteamerSpeed = 0x14;             // float, m/s, up to 5
    constexpr uintptr_t kSteamerLengths = 0x00646FF0;     // float[route * 7 + segment], m

    // Waypoints of roads and rails: C_game +0x2C, array at +4
    constexpr uintptr_t kGameWaypoints = 0x2C;
    constexpr uintptr_t kWaypointCount = 0x0C;            // int, in the same object
    constexpr int kWaypointSize = 0x1E;                   // position first
    constexpr uintptr_t kWaypointType = 0x0C;             // byte
    constexpr int kWaypointStop = 8;                      // a tram's or the metro's stop
    constexpr uintptr_t kWaypointLinks = 0x18;            // {uint16 index, byte flags (0x80: backwards), ...}, 8 bytes each
    constexpr uintptr_t kWaypointLinkCount = 0x1D;        // byte

    // The world's collisions: a vertical line, nonzero for a hit; `this` does not matter
    constexpr uintptr_t kTestLineV = 0x005D5910;          // int __thiscall(S_vector* from, S_vector* line, S_vector* pos, S_vector* normal,
                                                          // uint flags, uint flags2)
    constexpr uint32_t kTestLineGround = 0x80002;         // the flags humans look for the ground with
    constexpr uint32_t kTestLineGround2 = 0x800000;
    constexpr uintptr_t kTestLineHStatic = 0x005C74D0;    // the same for a horizontal line (one flags argument), the level only: no cars
    constexpr uintptr_t kCollisions = 0x00647F48;         // their `this`

    // The camera frame the stock population is placed around: [[0x63788C]+0x10]+0x17C (position at +0x40)
    constexpr uintptr_t kGame = 0x0063788C;
    constexpr uintptr_t kGameScene = 0x10;
    constexpr uintptr_t kSceneCamera = 0x17C;
    constexpr uintptr_t kCameraFar = 0x148;               // float, how far the camera sees

    // --- how far the world is seen (view.cpp); decompiled ---
    constexpr uintptr_t kMissionUpdateSettings = 0x00545A30;  // void __fastcall UpdateSettings(mission): camera range and RS_LOD_QUALITY
                                                          // from the options, after a load and in the options menu
    constexpr uintptr_t kMissionLevelOfDetail = 0x90;     // float, the option, 0.4 to 2
    constexpr uintptr_t kMissionFarRange = 0x98;          // float, the camera's range, from the scene's file
    constexpr uintptr_t kDriver = 0x00647ED8;             // I3D_driver*
    constexpr uintptr_t kDriverSetState = 0x14;           // in its vtable: __stdcall (driver, state, value)
    constexpr int kStateLodQuality = 20;                  // float bits: times the distances of every mesh's levels of detail
    constexpr uintptr_t kSceneRenderInEngine = 0x49160;   // offset in LS3DF.dll: int __stdcall I3D_scene::Render(this)
    constexpr uintptr_t kObjectLodInEngine = 0x61E30;     // int __fastcall GetObjectLOD(object, const float* distance squared): the
                                                          // level to draw, one past the last: too far to draw at all
    constexpr uintptr_t kObjectLod = 0x20C;               // uint, the level drawn last
    constexpr uintptr_t kCityBlocks = 0x04;               // in kCityCache: the blocks' begin, their end after it
    constexpr uintptr_t kCityBlockSize = 0x74;
    constexpr uintptr_t kCityBlockShown = 4;              // byte in a block
    constexpr uintptr_t kBlocksShowRadius = 0x00402205;   // float in the code of its Tick (0x4020B0), stock 200; Mafia.WidescreenFix
    constexpr uintptr_t kBlocksHideRadius = 0x0040220D;   // writes there too: its New Distance - 50 and - 20; stock 230

    // --- the game's table of cars, tables\carindex.def (commands.cpp); names after mafia-re's G_CarDatabase ---
    constexpr uintptr_t kCarTable = 0x006D4560;           // uint32 count, then the records
    constexpr uintptr_t kCarTableSize = 0xA8;             // a record: the id, 32 bytes; + two digits it is the model's file
    constexpr uintptr_t kCarTableName = 0x60;             // char[32], as the player reads it

    // --- helpers ---
    MafiaSDK::C_Mission* Mission();
    bool CameraPosition(S_vector& position);
    MafiaSDK::I3D_Frame** CameraSlot();  // where the scene keeps its camera's frame; nullptr without a scene
    MafiaSDK::C_Game* Game();
    MafiaSDK::C_Player* LocalPlayer();

    template <typename T>
    T& Field(const void* object, uintptr_t offset)
    {
        return *reinterpret_cast<T*>(reinterpret_cast<uintptr_t>(object) + offset);
    }

    const char* FrameName(const void* frame);   // nullptr for no frame
    const char* FrameModel(const void* frame);  // nullptr for no frame
    const char* WithoutDirectory(const char* path);

    // A human actor of ours (puppets, traffic drivers): model file, frame name, standing at `position`.
    // It takes no notice of weapons. Null when the model does not load.
    MafiaSDK::C_Human* CreateHuman(const char* model, const char* name, const S_vector& position);
    void DeleteHuman(MafiaSDK::C_Human* human);  // out of any car seat first

    // What a human sits or rides in: the engine keeps a car and a tram (metro train) in the same playersCar
    MafiaSDK::C_Car* CarOf(const void* human);  // nullptr in a railway
    void* RailwayOf(const void* human);         // C_railway, nullptr in a car
    bool IsRailway(const void* actor);

    // MinHook detour, created and enabled
    bool Hook(uintptr_t target, void* detour, void** original);

    template <typename Fn>
    bool Hook(uintptr_t target, Fn detour, Fn* original)
    {
        return Hook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original));
    }

    inline uint32_t& RandomSeed() { return *reinterpret_cast<uint32_t*>(kRandomSeed); }

    // rand() starts from this seed while it lives: what the engine draws comes out the same in every game
    class SeedScope
    {
    public:
        explicit SeedScope(uint32_t seed) : m_own(RandomSeed()) { RandomSeed() = seed; }
        ~SeedScope() { RandomSeed() = m_own; }
        SeedScope(const SeedScope&) = delete;
        SeedScope& operator=(const SeedScope&) = delete;

    private:
        uint32_t m_own;
    };

    inline S_vector ToVector(const net::Vec3& v) { return {v.x, v.y, v.z}; }
    inline net::Vec3 ToNet(const S_vector& v) { return {v.x, v.y, v.z}; }
    float Distance(const S_vector& a, const S_vector& b);
    float Distance2D(const S_vector& a, const S_vector& b);  // on the ground
    bool IsFinite(const S_vector& v);

    // The game's temporary actors (kGameActors): everything made since the mission loaded, the newest last. Their number
    // and, in `begin`, the first; look again after a call that may add one.
    size_t TemporaryActors(uintptr_t*& begin);
    inline size_t TemporaryActorCount()
    {
        uintptr_t* begin = nullptr;
        return TemporaryActors(begin);
    }
    bool IsActorOfType(uintptr_t actor, int type);  // false for null
    // The scene's own actors, then those made since; the traffic has its cars to itself
    std::vector<uintptr_t> ActorsOfType(int type);
    S_vector Lerp(const S_vector& a, const S_vector& b, float t);
    S_vector Normalized(const S_vector& v);
    // Moves a human's model at once and turns it to face `facing`; the engine does it a tick later, for the living only
    void TurnFrame(MafiaSDK::I3D_Frame* frame, const S_vector& position, const S_vector& facing);
}
