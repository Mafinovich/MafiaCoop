#pragma once

#include <cstdint>

// Wire format between host and clients. The host is player 0 and relays everything.
//
// A game message is declared once: its struct starts with COOP_MESSAGE(name, channel, delivery) and it
// gets a line in COOP_GAME_MESSAGES. The session (session.h) does the rest: Send(msg) fills in the
// sender and routes it by its delivery, On<Msg>(handler) receives it on the game thread.
namespace coop::net
{
    constexpr uint16_t kProtocolVersion = 54;
    constexpr int kMaxPlayers = 4;
    constexpr uint8_t kHostId = 0;  // the host is always player 0
    constexpr int kNickLength = 48;  // bytes of UTF-8: 23 Russian letters
    constexpr int kMissionLength = 32;
    constexpr int kCarNameLength = 32;

    // What the host plays; it decides how many may join
    enum class GameMode : uint8_t
    {
        Walk = 1,  // a free ride together
        Story = 2,
    };

    constexpr int MaxPlayers(GameMode mode) { return mode == GameMode::Story ? 2 : kMaxPlayers; }

    // Why the host closed the connection: the data of ENet's disconnect
    enum class Refusal : uint32_t
    {
        None = 0,  // it left, or the connection was lost
        Version = 1,
        Full = 2,
        Password = 3,  // none or a wrong one
        Kicked = 4,
    };

    enum Channel : uint8_t
    {
        kChannelReliable = 0,
        kChannelState = 1,
        kChannelCount
    };

    // Who gets a game message
    enum class Delivery : uint8_t
    {
        Broadcast,  // through the host to everyone but the sender
        ToPlayer,   // through the host to the player in the message's `to` field only
        ToHost,     // to the host only
    };

#define COOP_GAME_MESSAGES(X)              \
    X(PlayerState, PlayerStateMsg)         \
    X(Shot, ShotMsg)                       \
    X(Hit, HitMsg)                         \
    X(CarState, CarStateMsg)               \
    X(UseCar, UseCarMsg)                   \
    X(CarHit, CarHitMsg)                   \
    X(CarDamage, CarDamageMsg)             \
    X(CarParts, CarPartsMsg)               \
    X(HitReact, HitReactMsg)               \
    X(CarJack, CarJackMsg)                 \
    X(EntitySpawn, EntitySpawnMsg)         \
    X(EntityDespawn, EntityDespawnMsg)     \
    X(EntitiesReset, EntitiesResetMsg)     \
    X(TrafficCarState, TrafficCarStateMsg) \
    X(TrafficCrew, TrafficCrewMsg)         \
    X(TrafficCrewArms, TrafficCrewArmsMsg) \
    X(PedestrianState, PedestrianStateMsg) \
    X(AiHumanState, AiHumanStateMsg)       \
    X(AiHumanHit, AiHumanHitMsg)           \
    X(AiHumanHitReact, AiHumanHitReactMsg) \
    X(PedestrianHit, PedestrianHitMsg)     \
    X(PedestrianHitReact, PedestrianHitReactMsg) \
    X(TrafficSeatHit, TrafficSeatHitMsg)   \
    X(WeaponDrop, WeaponDropMsg)           \
    X(WeaponItem, WeaponItemMsg)           \
    X(WeaponPickup, WeaponPickupMsg)       \
    X(LeftoversAsk, LeftoversAskMsg)       \
    X(CarAsk, CarAskMsg)                   \
    X(CarSaved, CarSavedMsg)               \
    X(Wreck, WreckMsg)                     \
    X(WeaponOnGround, WeaponOnGroundMsg)   \
    X(Throw, ThrowMsg)                     \
    X(Grenade, GrenadeMsg)                 \
    X(Detonation, DetonationMsg)           \
    X(Wanted, WantedMsg)                   \
    X(WantedText, WantedTextMsg)           \
    X(Arrest, ArrestMsg)                   \
    X(RailState, RailStateMsg)             \
    X(UseRail, UseRailMsg)                 \
    X(DevRail, DevRailMsg)                 \
    X(Bridges, BridgesMsg)                 \
    X(Chat, ChatMsg)                       \
    X(MadeCar, MadeCarMsg)                 \
    X(PoliceWish, PoliceWishMsg)           \
    X(PrivateChat, PrivateChatMsg)         \
    X(Death, DeathMsg)                     \
    X(HostStatus, HostStatusMsg)           \
    X(Skin, SkinMsg)

    enum class MsgType : uint8_t
    {
        // Session control, handled inside the session
        Hello = 1,     // client -> host, first message after connecting
        Welcome,       // host -> client, assigns the client's player id
        PlayerJoined,  // host -> clients
        PlayerLeft,    // host -> clients
#define COOP_MESSAGE_TYPE(name, msg) name,
        COOP_GAME_MESSAGES(COOP_MESSAGE_TYPE)
#undef COOP_MESSAGE_TYPE
        Count
    };

    // Opens every game message: its rules, then the type and the sender's id on the wire. The sender's id
    // is filled in by Send and, on the host, overwritten with the real sender's: never trust what a client claims.
#define COOP_MESSAGE(name, channel, delivery)                 \
    static constexpr MsgType kType = MsgType::name;           \
    static constexpr Channel kChannel = channel;              \
    static constexpr Delivery kDelivery = Delivery::delivery; \
    MsgType type = kType;                                     \
    uint8_t id = 0;

#pragma pack(push, 1)
    struct Vec3
    {
        float x, y, z;
    };

    // Network entities (section 9 of docs/TRAFFIC_SPEC.md), on the wire as (kind, id)
    enum class EntityKind : uint8_t
    {
        None = 0,
        TrafficCar,
        Pedestrian,
        AiHuman,  // a human with AI of its own in the host's game (now: a traffic driver thrown out by a jacker)
    };

    // A car the way every game agrees on it. Each game has its own copy of every scene car (free ride
    // puts each player in "their" TomyhoAuto), so a name alone is ambiguous: a car is the copy of a
    // given player, i.e. that player's scene car, or the replica another game made for that player.
    // A car that is a network entity (a traffic car, also once a player took it) is named by the entity
    // instead: all its frames are called "traffic_element".
    struct CarRef
    {
        uint8_t owner = 0xFF;                  // whose copy
        char name[kCarNameLength] = {};   // actor/frame name, e.g. "TomyhoAuto"
        char model[kCarNameLength] = {};  // model file, e.g. "taxi00.i3d"
        EntityKind kind = EntityKind::None;  // an entity: the host's car of this id, or our replica of it
        uint16_t entity = 0;
    };

    // A human with AI of the host's (police, gangsters...), as an entity of its own or sitting in a car that is one.
    // None: the player who sends the message.
    struct HumanRef
    {
        EntityKind kind = EntityKind::None;  // AiHuman, or TrafficCar with a seat
        uint16_t entity = 0;
        int8_t seat = -1;
    };

    // A wagon of a tram or a metro train (railways.h)
    struct RideRef
    {
        int8_t rail = -1;  // the railway's index, the same in every game; -1: none
        uint8_t wagon = 0;
    };

    // A game's password as it goes over the wire (FNV-1a; the launcher has the same one). 0: none. It keeps strangers out
    // of a game among friends, nothing more.
    inline uint64_t HashOf(const char* password)
    {
        uint64_t hash = 0xCBF29CE484222325ull;
        for (const char* letter = password; *letter; ++letter)
            hash = (hash ^ static_cast<uint8_t>(*letter)) * 0x100000001B3ull;
        return *password ? hash : 0;
    }

    struct HelloMsg
    {
        MsgType type = MsgType::Hello;
        uint16_t version = kProtocolVersion;
        char nick[kNickLength] = {};
        uint64_t password = 0;  // HashOf
    };

    struct WelcomeMsg
    {
        MsgType type = MsgType::Welcome;
        uint8_t yourId = 0;
        GameMode mode = GameMode::Walk;
        char place[kMissionLength] = {};  // as in HostInfo
    };

    // Asked before the game connects, by the launcher and by a client that has to know where to go: one bare UDP
    // packet to the host's port, one back, outside ENet. The launcher has the same layout (launcher/HostQuery.cs),
    // and tells the versions apart by it: the magic, the token and the version stay where they are for good.
    constexpr uint32_t kQueryMagic = 0x5151434D;  // "MCQQ"
    constexpr uint32_t kInfoMagic = 0x4949434D;   // "MCII"

    // What the host chose in the free ride's menu besides the place: everybody starts alike and together
    struct RideChoice
    {
        uint32_t car = 1;       // index in the game's car database, 1 as the menu opens
        uint32_t flags = 0;     // the menu's, with the car
        uint32_t district = 0;  // where in the city, 0 and 1 the first
    };

    struct HostInfo
    {
        uint32_t magic = kInfoMagic;
        uint32_t token = 0;  // the asker's, back
        uint16_t version = kProtocolVersion;
        GameMode mode = GameMode::Walk;
        uint8_t players = 0;
        uint8_t maxPlayers = 0;
        char place[kMissionLength] = {};  // a name of -autostart, empty: the host is still in the menus
        char nick[kNickLength] = {};
        RideChoice ride;
        uint8_t locked = 0;  // the asker's password is not the one
    };

    // Not shorter than the answer: nobody can make a host flood somebody else
    struct HostQuery
    {
        uint32_t magic = kQueryMagic;
        uint32_t token = 0;
        uint64_t password = 0;
        uint8_t padding[sizeof(HostInfo) - 16] = {};
    };

    struct PlayerJoinedMsg
    {
        MsgType type = MsgType::PlayerJoined;
        uint8_t id = 0;
        char nick[kNickLength] = {};
    };

    struct PlayerLeftMsg
    {
        MsgType type = MsgType::PlayerLeft;
        uint8_t id = 0;
    };

    // ~20 Hz
    struct PlayerStateMsg
    {
        COOP_MESSAGE(PlayerState, kChannelState, Broadcast)
        uint8_t inWorld = 1;  // 0: no player of ours in the world (main menu, loading); the rest is unset
        char mission[kMissionLength] = {};
        Vec3 position = {};
        Vec3 rotation = {};
        float health = 0.0f;
        uint8_t animState = 0;
        uint8_t animMode = 0;  // the byte after animState (SDK calls it isInAnimWithCar); part of the anim state
        uint8_t ducking = 0;
        uint8_t aiming = 0;
        uint8_t weapon = 0;  // weapon id in the right hand, 0 = empty hands
        uint8_t inCar = 0;
        uint8_t reloading = 0;
        uint16_t ammo = 0;  // rounds in the magazine of the weapon in hand
        uint8_t drops = 0;  // how many weapons the player dropped so far (WeaponDropMsg.drops), wraps
        uint8_t missionLoads = 0;  // how many missions the player loaded so far (a restart is one), wraps
        uint8_t respawns = 0;      // how many times they came back to life in one (respawn.h), wraps
        Vec3 aimTarget = {};      // the point aimed at: out of a car the engine turns the arm to it
        Vec3 pose = {};              // upper body / arms aim pose (C_Human +0xA7C, set by SetPoseAimed/Normal)
        int8_t seat = -1;   // in a car: 0 = driver, 1..3 = passengers
        CarRef car;         // in a car: which one
        // In a tram or a metro train: `pose` is in the wagon's space too, position and rotation are in the world as ever
        RideRef ride;
        uint8_t inDoors = 0;  // getting in or out of one
        Vec3 ridePosition = {};
        Vec3 rideFacing = {};
        int16_t deathAnim = -1;  // dead: the animation the body lies in (C_Human +0x70)
    };

    // One per trigger pull that made a bullet (C_game::NewShoot's arguments, after the engine spread it), or per swing
    // of fists and melee weapons. The shooter's game decides what it hits; the others draw the same bullet.
    struct ShotMsg
    {
        COOP_MESSAGE(Shot, kChannelReliable, Broadcast)
        HumanRef shooter;  // none: the sender's player
        RideRef ride;      // fired in a wagon: `from` and `line` are in its space
        uint8_t weapon = 0;
        uint8_t melee = 0;  // a strike: the rest is unset
        uint8_t pellets = 1;
        float power = 0.0f;
        Vec3 from = {};     // the muzzle
        Vec3 line = {};     // as long as the weapon's range
        uint32_t seed = 0;  // rand()'s state before the call: a shotgun's pellets spread the same way with it
    };

    // How a car moves, as one game simulates it and the others follow it
    struct CarMotion
    {
        Vec3 position = {};
        Vec3 forward = {};
        Vec3 up = {};
        Vec3 velocity = {};
        Vec3 angularVelocity = {};
        float wheelAngle = 0.0f;   // steering input
        float steerTarget = 0.0f;  // where the steering goes (the driver's hands follow it)
        float engineRpm = 0.0f;
        float accelerating = 0.0f;
        float brake = 0.0f;
        float handBrake = 0.0f;
        float clutch = 0.0f;
        int32_t gear = 0;
        uint8_t engineOn = 0;
        uint8_t horn = 0;
        uint8_t siren = 0;
    };

    // The car a player drives, streamed by the driver (id) at ~20 Hz; or, with `parked`, the player's own
    // car (the one they started the mission in) standing with nobody at the wheel, at ~2 Hz
    struct CarStateMsg
    {
        COOP_MESSAGE(CarState, kChannelState, Broadcast)
        CarRef car;
        CarMotion motion;
        uint8_t parked = 0;
    };

    // Arguments of the engine's C_Human::Use_Actor on a car, replayed on the puppet so it walks up,
    // opens the door and gets in (or out) with the native animations
    struct UseCarMsg
    {
        COOP_MESSAGE(UseCar, kChannelReliable, Broadcast)
        CarRef car;
        int32_t action = 0;  // 1 = get in, 2 = get out
        int32_t seat = 0;
        int32_t extra = 0;
    };

    // Arguments of the engine's C_Human::Do_ThrowCocotFromCar: the jacker pulls whoever sits in that seat
    // out of the car. Replayed by the jacker's puppet everywhere, so in the victim's own game it is the
    // victim's real player who gets thrown out.
    struct CarJackMsg
    {
        COOP_MESSAGE(CarJack, kChannelReliable, Broadcast)  // id: the jacker, unless `jacker` is one
        uint8_t victim = 0;  // the player in the seat; 0xFF: a traffic car's own driver (car is an entity)
        CarRef car;
        int32_t seat = 0;
        HumanRef jacker;     // an AI human of the host's (a policeman pulls a player out)
    };

    // Arguments of the engine's C_Car::Hit, replayed on every game's copy of the car so glass, lights,
    // wheels and body take the same damage. Points and directions are in the car's own frame
    // (x right, y up, z forward): the copies never stand at exactly the same spot.
    struct CarHitMsg
    {
        COOP_MESSAGE(CarHit, kChannelReliable, Broadcast)  // id: the shooter
        CarRef car;
        int32_t hitType = 0;
        Vec3 direction = {};
        Vec3 position = {};
        Vec3 normal = {};
        float damage = 0.0f;
        uint32_t flags = 0;
        char part[kCarNameLength] = {};  // name of the hit frame inside the car model
        HumanRef attacker;               // none: the sender's player
    };

    // Damage outcomes, applied only by the car's authority (its driver, or the host for a car nobody
    // drives) and replayed everywhere else with the same arguments (and the same rand() seed), so every copy ends up
    // damaged the same way.
    enum class CarDamageKind : uint8_t
    {
        Deform = 1,     // C_vehicle::Deform(position a, direction b, radius f1, force f2, flags u, callback c)
        Glass,          // C_vehicle::DeformGlass(zone i, position a), its health f1: cracked or broken
        Damage,         // C_vehicle::Damage(f1)
        Explosion,      // C_car::Explosion(u)
        WheelDropOut,   // C_car::PrepareDropOutWheel(wheel i, speed b, extra c)
        WheelHealth,    // health of wheels 0..i-1 in values
        PartDropOut,    // C_car's drop of a part, a lamp or a door (part i, speed b, extra c)
    };

    struct CarDamageMsg
    {
        COOP_MESSAGE(CarDamage, kChannelReliable, Broadcast)  // id: the car's authority
        CarRef car;
        CarDamageKind kind = CarDamageKind::Damage;
        Vec3 a = {};  // points and directions in the car's own frame, like CarHitMsg
        Vec3 b = {};
        Vec3 c = {};
        uint8_t hasC = 0;
        float f1 = 0.0f;
        float f2 = 0.0f;
        int32_t i = 0;
        uint32_t u = 0;
        uint32_t seed = 0;  // Deform: rand()'s state before the call, it moves every vertex by a random share
        float values[6] = {};
    };

    // The health of a car's parts (glass, lamps, doors) and lights that changed: it goes down inside the engine's hit, and
    // decides what cracks and falls off, so only the car's authority counts it
    struct CarPartsMsg
    {
        COOP_MESSAGE(CarParts, kChannelReliable, Broadcast)  // id: the car's authority
        static constexpr size_t kMost = 16;
        struct Part
        {
            uint8_t light = 0;  // 1: `index` is of a light, not of a part
            uint8_t index = 0;
            uint8_t gone = 0;   // fallen off, broken
            float health = 0.0f;
        };
        CarRef car;
        uint8_t count = 0;
        Part parts[kMost];
    };

    // A game has made a replica of a car, whole: how does the car look by now? To whoever's copy it is, the host for traffic
    struct CarAskMsg
    {
        COOP_MESSAGE(CarAsk, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        CarRef car;
    };

    // The answer when it is damaged: the car as the engine saves it for a saved game (car_snapshot.h), in parts, in order
    struct CarSavedMsg
    {
        COOP_MESSAGE(CarSaved, kChannelReliable, ToPlayer)
        static constexpr size_t kPart = 1024;
        uint8_t to = 0;
        CarRef car;
        uint16_t size = 0;    // of the whole
        uint16_t offset = 0;  // of this part
        uint8_t data[kPart] = {};
    };

    // What is left of an exploded car, part of the answer to LeftoversAskMsg
    struct WreckMsg
    {
        COOP_MESSAGE(Wreck, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        char mission[kMissionLength] = {};
        char model[kCarNameLength] = {};  // the car's before it exploded
        CarMotion motion;
    };

    // Arguments of the engine's C_Human::Hit: the attacker's (id) game decided it hit the victim (to),
    // whose own player takes it
    struct HitMsg
    {
        COOP_MESSAGE(Hit, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        HumanRef attacker;  // none: the sender's player
        int32_t hitType = 0;
        Vec3 direction = {};
        Vec3 position = {};
        Vec3 normal = {};
        float damage = 0.0f;
        uint32_t bodyPart = 0;
    };

    // A hit the victim's own player took (from anyone: players, NPCs, the world). Puppets never take
    // damage, so the others replay it on the victim's puppet only for the hit reaction, or, for the hit
    // that killed the victim, for the death animation.
    struct HitReactMsg
    {
        COOP_MESSAGE(HitReact, kChannelReliable, Broadcast)  // id: the victim
        uint8_t fatal = 0;
        int32_t hitType = 0;
        Vec3 direction = {};
        Vec3 position = {};
        Vec3 normal = {};
        float damage = 0.0f;
        uint32_t bodyPart = 0;
    };

    // --- the police, which run on the host (police.cpp) ---

    // What they think of the player, for that player's HUD
    struct WantedMsg
    {
        COOP_MESSAGE(Wanted, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        uint8_t symbol = 0;  // the HUD's: 0 none, 1 a fine, 2 arrest, 3 shoot to kill, 4 lost
        uint8_t seen = 0;
        uint8_t bar = 0;     // the wanted time is shown
        uint8_t left = 0;    // of it, 255 the whole
    };

    struct WantedTextMsg
    {
        COOP_MESSAGE(WantedText, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        uint16_t text = 0;   // the game's text id
    };

    // A policeman has got a client's player. First they must stand still, then the scene plays in every game
    struct ArrestMsg
    {
        COOP_MESSAGE(Arrest, kChannelReliable, Broadcast)
        uint8_t player = 0;  // the arrested one
        uint8_t fine = 0;    // only a fine
        uint8_t scene = 0;   // 0: stand still, 1: the scene, from this place
        HumanRef policeman;
        Vec3 position = {};
        Vec3 direction = {};
    };

    // --- network entities (docs/TRAFFIC_SPEC.md section 9): objects one game (the authority) simulates
    // and every other game shows as a replica. The host tells each client which ones are relevant to it.

    struct EntitySpawnMsg
    {
        COOP_MESSAGE(EntitySpawn, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        EntityKind kind = EntityKind::TrafficCar;
        uint16_t entity = 0;
        char mission[kMissionLength] = {};
        char model[kCarNameLength] = {};  // model file, e.g. "foraro12.i3d"
        CarMotion motion;                 // where it is and how it moves (cars; pedestrians: position, forward)
        char seated[2][kCarNameLength] = {};  // model files of the people in it (traffic car: driver, passenger)
        uint16_t from = 0;    // AI human: the traffic car entity it was thrown out of (0: none); the client's
        int8_t fromSeat = -1; // own human thrown out of that replica's seat becomes the replica
        EntityKind fromKind = EntityKind::None;  // AI human: TrafficCar as above, or Pedestrian: the pedestrian
                                                 // entity `from` became this human, its replica's human is this one
        uint8_t crew = 0;     // traffic car: which crew `seated` is (TrafficCrewMsg)
    };

    struct EntityDespawnMsg
    {
        COOP_MESSAGE(EntityDespawn, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        EntityKind kind = EntityKind::TrafficCar;
        uint16_t entity = 0;
    };

    // A client lost every replica (a mission load): the host forgets what it told it
    struct EntitiesResetMsg
    {
        COOP_MESSAGE(EntitiesReset, kChannelReliable, ToHost)
    };

    struct TrafficCarStateMsg
    {
        COOP_MESSAGE(TrafficCarState, kChannelState, ToPlayer)
        uint8_t to = 0;
        uint16_t entity = 0;
        CarMotion motion;
        uint8_t seated = 0;  // bit 0: its driver sits in it, bit 1: its passenger (they get out as pedestrians),
                             // bit 2: the driver is getting out, bit 3: a player took it (whoever leaves
                             // a seat now was thrown out: a human of the host's, not a pedestrian),
                             // bits 4/5: the driver / passenger was shot dead in it (stays seated, dead),
                             // bit 6: the passenger is getting out, bit 7: the host's AI took it from traffic (police,
                             // gangsters): its people are humans, and go on as AI humans once out
        uint8_t crew = 0;    // which crew `seated` is about: a state older or newer than the replica's moves only the car
    };

    // Somebody new sits in a traffic car: a pedestrian got into one left by its driver, or the police or gangsters took
    // it over (then the car is another, full-detail one as well)
    struct TrafficCrewMsg
    {
        COOP_MESSAGE(TrafficCrew, kChannelReliable, Broadcast)
        uint16_t entity = 0;
        uint8_t crew = 0;     // counts these
        uint8_t changed = 0;  // bit per seat: the new ones
        char model[kCarNameLength] = {};      // the car's
        char seated[2][kCarNameLength] = {};  // everyone in it now, as in EntitySpawnMsg
        EntityKind fromKind = EntityKind::None;  // the one new in `fromSeat` was this entity until now (a pedestrian, an
        uint16_t from = 0;                       // AI human): its replica's human gets in
        uint8_t fromSeat = 0;
        uint8_t getsIn = 0;  // plays getting in; 0: sits there already
    };

    // What the police or gangsters sitting in a car they took from traffic hold, along with each TrafficCarStateMsg of it
    struct TrafficCrewArmsMsg
    {
        COOP_MESSAGE(TrafficCrewArms, kChannelState, ToPlayer)
        uint8_t to = 0;
        uint16_t entity = 0;
        uint8_t crew = 0;  // as in TrafficCarStateMsg
        struct Seat
        {
            uint8_t weapon = 0;
            uint8_t aiming = 0;
            Vec3 target = {};  // what they aim at (C_Human +0x200): turns the arm out of the window
        } seats[2];
    };

    struct PedestrianStateMsg
    {
        COOP_MESSAGE(PedestrianState, kChannelState, ToPlayer)
        uint8_t to = 0;
        uint16_t entity = 0;
        Vec3 position = {};
        Vec3 forward = {};   // where it faces
        Vec3 velocity = {};
        int16_t anim = -1;     // the animation the pedestrian plays (C_traffic_element +0x160)
        uint8_t walkStyle = 0; // which walk (+0x1B4)
        uint8_t woman = 0;     // +0x158
        uint8_t loop = 0;      // +0x16C
        uint8_t dead = 0;      // health +0x15C gone
    };

    struct AiHumanStateMsg
    {
        COOP_MESSAGE(AiHumanState, kChannelState, ToPlayer)
        uint8_t to = 0;
        uint16_t entity = 0;
        Vec3 position = {};
        Vec3 rotation = {};  // C_Human facing, as the engine keeps it
        Vec3 velocity = {};
        float health = 0.0f;
        uint8_t animState = 0;  // the locomotion anim state, like a player's
        uint8_t animMode = 0;
        uint8_t ducking = 0;
        uint8_t animSeq = 0;    // counts Do_PlayAnim calls on the host's human; `anim` is the last one's file
        uint8_t animLoop = 0;
        char anim[48] = {};
        uint8_t weapon = 0;     // in the right hand, 0: empty hands
        uint8_t aiming = 0;
        uint8_t reloading = 0;
        uint8_t poseFlags = 0;  // C_Human +0xA88: 2 aimed, 4 none (looks straight ahead)
        Vec3 pose = {};         // C_Human +0xA7C
        uint16_t ammo = 0;
        uint16_t reserve = 0;
        int16_t deathAnim = -1;  // dead: the animation the body lies in (C_Human +0x70)
    };

    // How an AI human was hit (C_Human::Hit arguments)
    struct AiHit
    {
        int32_t hitType = 0;
        Vec3 direction = {};
        Vec3 position = {};
        Vec3 normal = {};
        float damage = 0.0f;
        uint32_t bodyPart = 0;
    };

    // A client's player hit the replica of an AI human: the host's real one takes it, from the client's puppet
    struct AiHumanHitMsg
    {
        COOP_MESSAGE(AiHumanHit, kChannelReliable, ToHost)
        uint16_t entity = 0;
        AiHit hit;
    };

    // The host's AI human took a hit: every replica replays it for its reaction, the fatal one for the death
    struct AiHumanHitReactMsg
    {
        COOP_MESSAGE(AiHumanHitReact, kChannelReliable, Broadcast)
        uint16_t entity = 0;
        uint8_t fatal = 0;
        AiHit hit;
        CarRef attackerCar;  // a car ran it over (hit type 8): the engine knocks it away by that car's motion
    };

    // A client's player hit the replica of a pedestrian: the host's pedestrian (a C_traffic_element) takes it,
    // from the client's puppet. Its reaction or death reaches everyone with its animations.
    struct PedestrianHitMsg
    {
        COOP_MESSAGE(PedestrianHit, kChannelReliable, ToHost)
        uint16_t entity = 0;
        AiHit hit;
        CarRef car;  // run over by the client's car: hit.direction is its velocity, the host's replica of it hits
    };

    // A client's player shot the driver or passenger of a traffic car replica: the host kills its own (the slot's
    // frame, 0x4BADD0), and every replica sees it dead in TrafficCarStateMsg
    struct TrafficSeatHitMsg
    {
        COOP_MESSAGE(TrafficSeatHit, kChannelReliable, ToHost)
        uint16_t entity = 0;  // the car
        uint8_t seat = 0;
        AiHit hit;
    };

    // The host's pedestrian died: every replica plays the death that fits the fatal hit, as a human (a replica that
    // only plays the element's death animation gets up when it ends) and stays dead
    struct PedestrianHitReactMsg
    {
        COOP_MESSAGE(PedestrianHitReact, kChannelReliable, Broadcast)
        uint16_t entity = 0;
        AiHit hit;  // the element's hit: type 5 is a car (C_Human's 8), direction its velocity
        CarRef attackerCar;
    };

    // --- weapons on the ground: a dropped weapon is one item for everyone. Every game has its own actor of
    // it; the dropper's game simulates it (it falls) and the others follow. Whoever picks it up takes it
    // away from everyone.

    // How a weapon came to the ground
    enum class WeaponDropKind : uint8_t
    {
        Thrown = 1,  // the drop key (C_Human::Do_WeaponDrop): the puppet throws it away the same way
        Death,       // dropped by dying
        Placed,      // any other drop (taking another weapon from the ground with full hands...)
    };

    struct WeaponDropMsg
    {
        COOP_MESSAGE(WeaponDrop, kChannelReliable, Broadcast)  // id: the dropper
        uint16_t drop = 0;   // the dropper's number for this item (owner id + drop = the item)
        uint8_t drops = 0;   // the dropper's drop count with this one (PlayerStateMsg.drops)
        WeaponDropKind kind = WeaponDropKind::Placed;
        HumanRef dropper;    // none: the sender's player
        char mission[kMissionLength] = {};
        uint16_t weapon = 0;
        int32_t ammo = 0;     // in the magazine
        int32_t reserve = 0;  // spare rounds
        Vec3 position = {};   // where it appeared
    };

    // Where an item came to rest in its dropper's game (it may be sent again if something moves it)
    struct WeaponItemMsg
    {
        COOP_MESSAGE(WeaponItem, kChannelReliable, Broadcast)  // id: the dropper
        uint16_t drop = 0;
        Vec3 position = {};      // model frame position
        float rotation[4] = {};  // model frame rotation (quaternion as the engine keeps it)
    };

    // Someone took the item: it is gone everywhere
    struct WeaponPickupMsg
    {
        COOP_MESSAGE(WeaponPickup, kChannelReliable, Broadcast)  // id: who took it
        uint8_t owner = 0;  // the dropper
        uint16_t drop = 0;
    };

    // A game that has just loaded the mission or come (back) into a session has none of the weapons on the ground and of the
    // burnt-out cars: a
    // client asks the host, the host (after a restart) every client
    struct LeftoversAskMsg
    {
        COOP_MESSAGE(LeftoversAsk, kChannelReliable, ToPlayer)
        uint8_t to = 0;
    };

    // The answer, one for each item there is
    struct WeaponOnGroundMsg
    {
        COOP_MESSAGE(WeaponOnGround, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        uint8_t owner = 0;  // the dropper, who may have left
        uint16_t drop = 0;
        char mission[kMissionLength] = {};
        uint16_t weapon = 0;
        int32_t ammo = 0;
        int32_t reserve = 0;
        Vec3 position = {};      // model frame
        float rotation[4] = {};
    };

    // --- grenades and Molotovs: the thrower's game owns the projectile, the others show a copy that never goes
    // off by itself. Explosions hurt through the thrower's game (it hits the victims' puppets: HitMsg); the
    // others draw them without damage. A Molotov's fire is the world's: every game burns its own player.

    enum class ThrowPhase : uint8_t
    {
        Charge = 1,  // the fire button went down with a throwable in hand
        Release,     // let go after charging: the throw animation
        Cancel,      // let go too early, or the charge broke off
    };

    // How the thrower's hands go, for the puppet
    struct ThrowMsg
    {
        COOP_MESSAGE(Throw, kChannelReliable, Broadcast)  // id: the thrower
        ThrowPhase phase = ThrowPhase::Charge;
        uint8_t weapon = 0;
    };

    // Arguments of the engine's C_game::NewGrenade for our throw
    struct GrenadeMsg
    {
        COOP_MESSAGE(Grenade, kChannelReliable, Broadcast)  // id: the thrower
        uint16_t grenade = 0;  // the thrower's number for it
        char mission[kMissionLength] = {};
        int32_t projectile = 0;  // NewGrenade's type: 0 grenade (fuse), 3 Molotov (goes off when it hits something)
        Vec3 position = {};
        Vec3 impulse = {};
    };

    // What the thrower's projectile did when it went off
    enum class DetonationKind : uint8_t
    {
        Explosion = 1,  // C_game::NewExplosion(position, radius, damage)
        Fire,           // C_game::NewFire(position, life, radius, damage) and small fires around
        Gone,           // removed without going off (fell out of the world)
    };

    struct DetonationMsg
    {
        COOP_MESSAGE(Detonation, kChannelReliable, Broadcast)  // id: the thrower
        uint16_t grenade = 0;
        DetonationKind kind = DetonationKind::Explosion;
        Vec3 position = {};
        float radius = 0.0f;
        float damage = 0.0f;
        int32_t life = 0;  // fire, ms
    };

    // --- trams and metro trains (railways.cpp): the host's drive, the others' follow ---

    struct RailStateMsg
    {
        COOP_MESSAGE(RailState, kChannelState, Broadcast)
        uint8_t rail = 0;
        uint8_t count = 0;  // how many the sender's mission has: another number means another scene
        uint8_t isNear = 0;  // to some player: comes often
        uint8_t state = 0;
        uint16_t waypoint = 0;  // the one ahead
        Vec3 position = {};
        Vec3 direction = {};
        float speed = 0.0f;
    };

    // --- the drawbridges (bridges.cpp): the host's, once a second and when one goes into another state ---

    struct BridgesMsg
    {
        COOP_MESSAGE(Bridges, kChannelReliable, Broadcast)
        struct Bridge
        {
            uint8_t state = 0xFF;  // 0xFF: no such bridge
            int32_t timer = 0;     // ms left in the state
        } bridges[2];              // left, right
        struct Steamer
        {
            uint8_t route = 0;
            uint8_t segment = 0;
            float fraction = 0.0f;  // of the segment
            float speed = 0.0f;
        } steamers[2];  // nothing without the right bridge
    };

    // A line of the chat
    struct ChatMsg
    {
        COOP_MESSAGE(Chat, kChannelReliable, Broadcast)
        uint8_t action = 0;   // "/me": what the player does, not says
        char text[121] = {};  // in the game's code page, 1251: a byte a letter
    };

    // "/pm": for one player only
    struct PrivateChatMsg
    {
        COOP_MESSAGE(PrivateChat, kChannelReliable, ToPlayer)
        uint8_t to = 0;
        char text[121] = {};
    };

    enum class DeathCause : uint8_t
    {
        Unknown = 0,  // a fall, water, fire... or a player's weapon, with a killer
        Car,
        Explosion,
        Police,
        People,  // gangsters and whoever else shoots
    };

    // The sender's player has just died
    struct DeathMsg
    {
        COOP_MESSAGE(Death, kChannelReliable, Broadcast)
        DeathCause cause = DeathCause::Unknown;
        uint8_t killer = 0xFF;  // a player, 0xFF: none
    };

    // The sender's player has chosen a skin; told again to whoever joins
    struct SkinMsg
    {
        COOP_MESSAGE(Skin, kChannelReliable, Broadcast)
        int16_t skin = -1;  // in skins::All(), the same in every game of this version; -1: the one of their number
    };

    // The host's, every two seconds and at every change (roster.cpp)
    struct HostStatusMsg
    {
        COOP_MESSAGE(HostStatus, kChannelReliable, Broadcast)
        uint16_t ping[kMaxPlayers] = {};  // ms, there and back
        uint8_t damage = 1;               // players hurt each other
        uint8_t commands = 1;             // everybody may use the chat's commands, not only the host
    };

    // --- the chat's commands (commands.cpp) ---

    // A car the sender made with /car, standing with nobody at the wheel, once a second: whoever has just come sees it
    // too. Whoever drives it streams CarState like for any other.
    struct MadeCarMsg
    {
        COOP_MESSAGE(MadeCar, kChannelReliable, Broadcast)  // in order: nothing about a car comes after its `gone`
        CarRef car;
        CarMotion motion;
        uint8_t gone = 0;  // the sender has deleted it
    };

    // The police run on the host: they are to go after the sender, or to forget everything about them
    struct PoliceWishMsg
    {
        COOP_MESSAGE(PoliceWish, kChannelReliable, ToHost)
        uint8_t wanted = 0;
    };

    // The sender's player walks through the doors
    struct UseRailMsg
    {
        COOP_MESSAGE(UseRail, kChannelReliable, Broadcast)
        uint8_t rail = 0;
        uint8_t in = 0;
    };

    // --- development: takes every player to a tram or a metro train and through its doors (railways.cpp) ---

    enum class DevRailAction : uint8_t
    {
        Go = 1,  // to this place, and to the doors of the one of this name once they are open
        Ride,
        Leave,
        Fire,  // a shot at the nearest player
    };

    struct DevRailMsg
    {
        COOP_MESSAGE(DevRail, kChannelReliable, Broadcast)
        DevRailAction action = DevRailAction::Go;
        uint8_t player = 0xFF;  // all but Go: 0 the host's player, 1 the client's, 0xFF both
        char name[kCarNameLength] = {};
        Vec3 position = {};
        Vec3 facing = {};
    };
#pragma pack(pop)
}
