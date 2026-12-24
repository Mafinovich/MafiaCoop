#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <type_traits>

#include "protocol.h"

// All ENet work runs on a dedicated network thread, so the connection survives the game's
// pause menu and loading screens. The game thread only queues outgoing messages and, in Poll(),
// receives what arrived.
namespace coop::net
{
    enum class Mode
    {
        Off,
        Host,
        Client
    };

    struct Config
    {
        Mode mode = Mode::Off;
        std::string address = "127.0.0.1";
        uint16_t port = 27015;
        std::string nick = "Player";    // UTF-8
        GameMode gameMode = GameMode::Walk;  // the host's: what we play and how many may join
        std::string password;           // UTF-8, empty: none. The host's to get in, a client's to be let in
        std::string place;               // the host's: a name of -autostart, told to whoever asks
    };

    // Once; later calls do nothing
    bool Start(const Config& config);

    // Asks the host what it plays and waits for the answer. False: nobody answered
    bool AskHost(const Config& config, uint32_t timeoutMs, HostInfo& info);

    // Delivers queued network events to the game; call once per game frame
    void Poll();

    bool IsActive();
    Mode GetMode();  // as configured; a client stays a client while it is not connected yet
    uint8_t LocalId();
    GameMode GetGameMode();  // what the host plays; before a client has joined, nothing to rely on
    const char* LocalNick();  // UTF-8
    uint16_t PingOf(uint8_t id);  // host: ms there and back
    void Kick(uint8_t id);        // host
    void SetPlace(const char* place, const RideChoice& ride);  // the host's from now on; empty: in the menus

    // Handlers run in Poll(), i.e. on the game thread. Register them before Start.
    using PlayerJoinedHandler = std::function<void(uint8_t id, const char* nick)>;
    using PlayerLeftHandler = std::function<void(uint8_t id)>;
    void OnPlayerJoined(PlayerJoinedHandler handler);
    void OnPlayerLeft(PlayerLeftHandler handler);

    // Client: the host does not let us in
    using RefusedHandler = std::function<void(Refusal reason)>;
    void OnRefused(RefusedHandler handler);

    namespace detail
    {
        using RawHandler = std::function<void(const uint8_t* bytes)>;
        void AddHandler(MsgType type, RawHandler handler);
        void QueueMessage(const void* bytes, size_t size);
    }

    // Every game message of this type that reaches us (already checked: size, sender, recipient)
    template <typename Msg>
    void On(std::function<void(const Msg&)> handler)
    {
        detail::AddHandler(Msg::kType, [handler = std::move(handler)](const uint8_t* bytes) {
            handler(*reinterpret_cast<const Msg*>(bytes));
        });
    }

    // Fills in our id and sends the message the way its type says (COOP_MESSAGE delivery)
    template <typename Msg>
    void Send(Msg msg)
    {
        static_assert(std::is_trivially_copyable_v<Msg>, "messages go on the wire as they are");
        if (!IsActive())
            return;
        msg.id = LocalId();
        detail::QueueMessage(&msg, sizeof(msg));
    }
}
