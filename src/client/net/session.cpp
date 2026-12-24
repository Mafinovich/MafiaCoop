#include "session.h"

#include <enet/enet.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "../log.h"

namespace coop::net
{
    namespace
    {
        constexpr uint8_t kNoId = 0xFF;
        constexpr enet_uint32 kServiceWaitMs = 5;

        // Something that happened on the network, waiting for the game thread
        struct Inbound
        {
            enum class Kind
            {
                Joined,
                Left,
                Refused,
                Message
            } kind;
            uint8_t id = 0;
            char nick[kNickLength] = {};
            std::vector<uint8_t> bytes;  // a game message as it came off the wire
            Refusal refusal = Refusal::None;
            DWORD at = GetTickCount();
        };

        // The game stands still in some menus and while it loads. A shot is only drawn here (its shooter's game knows
        // what it hit): those fired meanwhile are of no use any more, and would all go off in one frame.
        constexpr DWORD kShotKeptMs = 1000;

        // How each game message type travels, from its COOP_MESSAGE declaration
        struct Rule
        {
            size_t size = 0;  // 0: not a game message
            Channel channel = kChannelReliable;
            Delivery delivery = Delivery::Broadcast;
            size_t toOffset = 0;  // Delivery::ToPlayer: where the recipient's id is
        };

        template <typename Msg>
        constexpr size_t RecipientOffset()
        {
            if constexpr (Msg::kDelivery == Delivery::ToPlayer)
                return offsetof(Msg, to);
            else
                return 0;
        }

        constexpr size_t kSenderOffset = 1;

        const std::array<Rule, 256> g_rules = [] {
            std::array<Rule, 256> rules{};
#define COOP_MESSAGE_RULE(name, msg)                                                    \
    static_assert(offsetof(msg, id) == kSenderOffset, #msg " must open with COOP_MESSAGE"); \
    rules[static_cast<size_t>(MsgType::name)] = {sizeof(msg), msg::kChannel, msg::kDelivery, RecipientOffset<msg>()};
            COOP_GAME_MESSAGES(COOP_MESSAGE_RULE)
#undef COOP_MESSAGE_RULE
            return rules;
        }();

        // The rule of a game message that arrived, or null when it is none or has the wrong size
        const Rule* GameRule(const ENetPacket* packet)
        {
            const Rule& rule = g_rules[packet->data[0]];
            return rule.size && rule.size == packet->dataLength ? &rule : nullptr;
        }

        struct OutgoingPacket
        {
            std::vector<uint8_t> bytes;
            Channel channel;
            uint8_t to;  // a player id, or kNoId for everyone
        };

        // Network thread only
        struct PlayerInfo
        {
            bool present = false;
            char nick[kNickLength] = {};
            ENetPeer* peer = nullptr;  // host side only
        };

        Config g_config;

        // Game thread only
        std::vector<detail::RawHandler> g_handlers[256];
        std::vector<PlayerJoinedHandler> g_joinedHandlers;
        std::vector<PlayerLeftHandler> g_leftHandlers;
        std::vector<RefusedHandler> g_refusedHandlers;
        ENetHost* g_host = nullptr;
        ENetPeer* g_server = nullptr;  // client side only
        PlayerInfo g_players[kMaxPlayers];
        Refusal g_refused = Refusal::None;  // client side only: the last reason told to the player

        std::atomic<uint8_t> g_localId{kNoId};
        std::atomic<uint16_t> g_ping[kMaxPlayers];
        std::atomic<uint32_t> g_kicked{0};  // a bit a player: the network thread turns them out
        std::atomic<GameMode> g_gameMode{GameMode::Story};  // the host's

        std::mutex g_queueMutex;

        std::mutex g_placeMutex;  // g_config.place and g_ride: the menus write them, the network thread tells them
        RideChoice g_ride;
        void CopyPlace(char (&to)[kMissionLength])
        {
            std::lock_guard lock(g_placeMutex);
            strncpy(to, g_config.place.c_str(), kMissionLength - 1);
        }
        std::vector<Inbound> g_inbox;
        std::vector<OutgoingPacket> g_outbox;

        void PushEvent(Inbound event)
        {
            std::lock_guard lock(g_queueMutex);
            g_inbox.push_back(std::move(event));
        }

        void PushMessage(std::vector<uint8_t> bytes)
        {
            Inbound event{Inbound::Kind::Message};
            event.bytes = std::move(bytes);
            PushEvent(std::move(event));
        }

        ENetPacket* MakePacket(const void* data, size_t size, Channel channel)
        {
            const enet_uint32 flags = channel == kChannelReliable ? ENET_PACKET_FLAG_RELIABLE : 0;
            return enet_packet_create(data, size, flags);
        }

        template <typename T>
        void SendTo(ENetPeer* peer, const T& msg, Channel channel)
        {
            enet_peer_send(peer, channel, MakePacket(&msg, sizeof(msg), channel));
        }

        void SendBytes(ENetPeer* peer, const void* data, size_t size, Channel channel)
        {
            enet_peer_send(peer, channel, MakePacket(data, size, channel));
        }

        void BroadcastBytes(const void* data, size_t size, Channel channel, ENetPeer* except = nullptr)
        {
            for (auto& player : g_players)
                if (player.peer && player.peer != except)
                    enet_peer_send(player.peer, channel, MakePacket(data, size, channel));
        }

        template <typename T>
        void Broadcast(const T& msg, Channel channel, ENetPeer* except = nullptr)
        {
            BroadcastBytes(&msg, sizeof(msg), channel, except);
        }

        uint8_t PeerId(ENetPeer* peer)
        {
            return static_cast<uint8_t>(reinterpret_cast<uintptr_t>(peer->data));
        }

        void AddPlayer(uint8_t id, const char* nick)
        {
            g_players[id].present = true;
            strncpy(g_players[id].nick, nick, kNickLength - 1);
            LOG("player %u \"%s\" joined", id, g_players[id].nick);
            if (id == g_localId)
                return;

            Inbound event{Inbound::Kind::Joined};
            event.id = id;
            strcpy(event.nick, g_players[id].nick);
            PushEvent(event);
        }

        void RemovePlayer(uint8_t id)
        {
            if (!g_players[id].present)
                return;
            LOG("player %u \"%s\" left", id, g_players[id].nick);
            g_players[id] = {};

            Inbound event{Inbound::Kind::Left};
            event.id = id;
            PushEvent(event);
        }

        bool PasswordFits(uint64_t hash)
        {
            const uint64_t ours = HashOf(g_config.password.c_str());
            return !ours || hash == ours;
        }

        void HostHandleHello(ENetPeer* peer, const HelloMsg& hello)
        {
            if (hello.version != kProtocolVersion)
            {
                LOG("rejecting client with protocol %u (ours %u)", hello.version, kProtocolVersion);
                enet_peer_disconnect(peer, static_cast<enet_uint32>(Refusal::Version));
                return;
            }

            if (!PasswordFits(hello.password))
            {
                LOG("rejecting \"%.*s\": the password", kNickLength - 1, hello.nick);
                enet_peer_disconnect(peer, static_cast<enet_uint32>(Refusal::Password));
                return;
            }

            uint8_t id = kNoId;
            for (uint8_t i = 1; i < MaxPlayers(g_config.gameMode) && id == kNoId; ++i)
                if (!g_players[i].present)
                    id = i;
            if (id == kNoId)
            {
                LOG("rejecting \"%.*s\": no free place", kNickLength - 1, hello.nick);
                enet_peer_disconnect(peer, static_cast<enet_uint32>(Refusal::Full));
                return;
            }

            peer->data = reinterpret_cast<void*>(static_cast<uintptr_t>(id));
            g_players[id].peer = peer;

            WelcomeMsg welcome;
            welcome.yourId = id;
            welcome.mode = g_config.gameMode;
            CopyPlace(welcome.place);
            SendTo(peer, welcome, kChannelReliable);

            // Tell the newcomer about everyone already here, then everyone about the newcomer
            for (uint8_t i = 0; i < kMaxPlayers; ++i)
            {
                if (!g_players[i].present)
                    continue;
                PlayerJoinedMsg joined;
                joined.id = i;
                strcpy(joined.nick, g_players[i].nick);
                SendTo(peer, joined, kChannelReliable);
            }

            AddPlayer(id, hello.nick);
            PlayerJoinedMsg joined;
            joined.id = id;
            strcpy(joined.nick, g_players[id].nick);
            Broadcast(joined, kChannelReliable, peer);
        }

        void HostHandlePacket(ENetPeer* peer, const ENetPacket* packet)
        {
            const auto type = static_cast<MsgType>(packet->data[0]);
            const uint8_t senderId = PeerId(peer);  // never trust the id a client claims
            const bool fromPlayer = senderId < kMaxPlayers && g_players[senderId].present;

            if (type == MsgType::Hello && packet->dataLength >= offsetof(HelloMsg, nick))
            {
                // Another version's hello may be of another size: only the version is where we expect it
                HelloMsg hello;
                memcpy(&hello, packet->data, std::min(packet->dataLength, sizeof(hello)));
                hello.nick[kNickLength - 1] = 0;
                if (packet->dataLength != sizeof(hello) && hello.version == kProtocolVersion)
                    return;
                if (!fromPlayer)
                    HostHandleHello(peer, hello);
            }
            else if (const Rule* rule = GameRule(packet); rule && fromPlayer)
            {
                std::vector<uint8_t> bytes(packet->data, packet->data + packet->dataLength);
                bytes[kSenderOffset] = senderId;
                switch (rule->delivery)
                {
                case Delivery::Broadcast:
                    BroadcastBytes(bytes.data(), bytes.size(), rule->channel, peer);
                    PushMessage(std::move(bytes));
                    break;
                case Delivery::ToPlayer:
                {
                    const uint8_t to = bytes[rule->toOffset];
                    if (to == kHostId)
                        PushMessage(std::move(bytes));
                    else if (to < kMaxPlayers && g_players[to].peer)
                        SendBytes(g_players[to].peer, bytes.data(), bytes.size(), rule->channel);
                    break;
                }
                case Delivery::ToHost:
                    PushMessage(std::move(bytes));
                    break;
                }
            }
        }

        void ClientHandlePacket(const ENetPacket* packet)
        {
            const auto type = static_cast<MsgType>(packet->data[0]);
            const uint8_t localId = g_localId;

            if (type == MsgType::Welcome && packet->dataLength == sizeof(WelcomeMsg))
            {
                const auto& welcome = *reinterpret_cast<const WelcomeMsg*>(packet->data);
                const uint8_t id = welcome.yourId;
                if (id >= kMaxPlayers)
                    return;
                g_players[id].present = true;
                strncpy(g_players[id].nick, g_config.nick.c_str(), kNickLength - 1);
                g_gameMode = welcome.mode;
                g_localId = id;
                LOG("joined the host as player %u, mode %u, place \"%.*s\"", id, static_cast<unsigned>(welcome.mode),
                    kMissionLength - 1, welcome.place);
                g_refused = Refusal::None;
            }
            else if (type == MsgType::PlayerJoined && packet->dataLength == sizeof(PlayerJoinedMsg))
            {
                const auto& msg = *reinterpret_cast<const PlayerJoinedMsg*>(packet->data);
                if (msg.id < kMaxPlayers)
                    AddPlayer(msg.id, msg.nick);
            }
            else if (type == MsgType::PlayerLeft && packet->dataLength == sizeof(PlayerLeftMsg))
            {
                const auto& msg = *reinterpret_cast<const PlayerLeftMsg*>(packet->data);
                if (msg.id < kMaxPlayers)
                    RemovePlayer(msg.id);
            }
            else if (const Rule* rule = GameRule(packet))
            {
                const uint8_t sender = packet->data[kSenderOffset];
                if (sender >= kMaxPlayers)
                    return;
                const bool forUs = rule->delivery == Delivery::Broadcast
                    ? sender != localId && g_players[sender].present
                    : rule->delivery == Delivery::ToPlayer && packet->data[rule->toOffset] == localId;
                if (forUs)
                    PushMessage(std::vector<uint8_t>(packet->data, packet->data + packet->dataLength));
            }
        }

        void ClientLostConnection(Refusal reason)
        {
            LOG("disconnected from the host, reason %u", static_cast<unsigned>(reason));
            // We keep asking to be let in: once told is enough
            if (reason != Refusal::None && reason != g_refused)
            {
                Inbound event{Inbound::Kind::Refused};
                event.refusal = reason;
                PushEvent(event);
                g_refused = reason;
            }
            const uint8_t localId = g_localId;
            for (uint8_t i = 0; i < kMaxPlayers; ++i)
                if (i != localId)
                    RemovePlayer(i);
            if (localId < kMaxPlayers)
                g_players[localId] = {};
            g_server = nullptr;
            g_localId = kNoId;
        }

        void FlushOutbox()
        {
            std::vector<OutgoingPacket> outgoing;
            {
                std::lock_guard lock(g_queueMutex);
                outgoing.swap(g_outbox);
            }

            for (const OutgoingPacket& packet : outgoing)
            {
                if (g_config.mode == Mode::Host && packet.to < kMaxPlayers)
                {
                    if (ENetPeer* peer = g_players[packet.to].peer)
                        enet_peer_send(peer, packet.channel, MakePacket(packet.bytes.data(), packet.bytes.size(), packet.channel));
                }
                else if (g_config.mode == Mode::Host)
                    BroadcastBytes(packet.bytes.data(), packet.bytes.size(), packet.channel);
                else if (g_server)
                    enet_peer_send(g_server, packet.channel, MakePacket(packet.bytes.data(), packet.bytes.size(), packet.channel));
            }
        }

        void HandleEvent(ENetEvent& event)
        {
            switch (event.type)
            {
            case ENET_EVENT_TYPE_CONNECT:
                if (g_config.mode == Mode::Host)
                {
                    event.peer->data = reinterpret_cast<void*>(static_cast<uintptr_t>(kNoId));
                }
                else
                {
                    LOG("connected, saying hello");
                    HelloMsg hello;
                    strncpy(hello.nick, g_config.nick.c_str(), kNickLength - 1);
                    hello.password = HashOf(g_config.password.c_str());
                    SendTo(event.peer, hello, kChannelReliable);
                }
                break;

            case ENET_EVENT_TYPE_RECEIVE:
                if (event.packet->dataLength > 0)
                {
                    if (g_config.mode == Mode::Host)
                        HostHandlePacket(event.peer, event.packet);
                    else
                        ClientHandlePacket(event.packet);
                }
                enet_packet_destroy(event.packet);
                break;

            case ENET_EVENT_TYPE_DISCONNECT:
                if (g_config.mode == Mode::Host)
                {
                    const uint8_t id = PeerId(event.peer);
                    if (id < kMaxPlayers)
                    {
                        RemovePlayer(id);
                        PlayerLeftMsg left;
                        left.id = id;
                        Broadcast(left, kChannelReliable, event.peer);
                    }
                }
                else
                {
                    ClientLostConnection(static_cast<Refusal>(event.data));
                }
                break;

            default:
                break;
            }
        }

        // A packet that is not ENet's: somebody asks what we play before connecting
        int ENET_CALLBACK AnswerQuery(ENetHost* host, ENetEvent*)
        {
            HostQuery query;
            // Another version's may be of another length: it hears ours, which is at the start
            constexpr size_t kVersionEnd = offsetof(HostInfo, mode);
            if (host->receivedDataLength < kVersionEnd)
                return 0;
            memcpy(&query, host->receivedData, std::min(host->receivedDataLength, sizeof(query)));
            if (query.magic != kQueryMagic)
                return 0;

            HostInfo info;
            info.token = query.token;
            info.mode = g_config.gameMode;
            info.maxPlayers = static_cast<uint8_t>(MaxPlayers(g_config.gameMode));
            for (const PlayerInfo& player : g_players)
                info.players += player.present;
            CopyPlace(info.place);
            {
                std::lock_guard lock(g_placeMutex);
                info.ride = g_ride;
            }
            strcpy(info.nick, g_players[kHostId].nick);
            info.locked = !PasswordFits(query.password);
            ENetBuffer buffer;
            buffer.data = &info;
            buffer.dataLength = std::min(host->receivedDataLength, sizeof(info));  // never more than was asked with
            enet_socket_send(host->socket, &host->receivedAddress, &buffer, 1);
            return 1;
        }

        constexpr int kSparePeers = 4;  // for those we turn away: without a peer they would never hear why
        constexpr DWORD kReconnectMs = 3000;

        // A client that lost the host, or tried before the host was listening, keeps trying
        void ReconnectIfLost(DWORD& lostAt)
        {
            if (g_config.mode != Mode::Client || g_server || g_refused == Refusal::Version || g_refused == Refusal::Password
                || g_refused == Refusal::Kicked)
            {
                lostAt = 0;
                return;
            }
            const DWORD now = GetTickCount();
            if (!lostAt)
                lostAt = now;
            if (now - lostAt < kReconnectMs)
                return;
            lostAt = now;
            ENetAddress address = {};
            enet_address_set_host(&address, g_config.address.c_str());
            address.port = g_config.port;
            g_server = enet_host_connect(g_host, &address, kChannelCount, 0);
            LOG("connecting to %s:%u again", g_config.address.c_str(), g_config.port);
        }

        // The host's: who is turned out, and how far everybody is
        void LookAfterPeers()
        {
            const uint32_t kicked = g_kicked.exchange(0);
            for (uint8_t id = 0; id < kMaxPlayers; ++id)
            {
                ENetPeer* const peer = g_config.mode == Mode::Host ? g_players[id].peer : nullptr;
                g_ping[id] = peer ? static_cast<uint16_t>(std::clamp<enet_uint32>(peer->roundTripTime, 1, 9999)) : 0;
                if (peer && (kicked >> id & 1))
                {
                    LOG("player %u is turned out", id);
                    enet_peer_disconnect_later(peer, static_cast<enet_uint32>(Refusal::Kicked));
                }
            }
        }

        void NetworkThread()
        {
            DWORD lostAt = 0;
            for (;;)
            {
                ReconnectIfLost(lostAt);
                FlushOutbox();
                LookAfterPeers();

                ENetEvent event;
                int serviced = enet_host_service(g_host, &event, kServiceWaitMs);
                while (serviced > 0)
                {
                    HandleEvent(event);
                    serviced = enet_host_check_events(g_host, &event);
                }
                if (serviced < 0)
                {
                    LOG("enet_host_service failed (WSA error %d)", WSAGetLastError());
                    Sleep(100);
                }
            }
        }
    }

    bool Start(const Config& config)
    {
        static bool started = false;
        if (started)
            return true;
        started = true;
        g_config = config;
        if (config.mode == Mode::Off)
            return true;

        if (enet_initialize() != 0)
        {
            LOG("enet_initialize failed");
            return false;
        }

        if (config.mode == Mode::Host)
        {
            ENetAddress address = {};
            address.host = ENET_HOST_ANY;
            address.port = config.port;
            g_host = enet_host_create(&address, kMaxPlayers - 1 + kSparePeers, kChannelCount, 0, 0);
            if (!g_host)
            {
                LOG("cannot listen on port %u (already in use?)", config.port);
                return false;
            }
            g_host->intercept = &AnswerQuery;
            g_players[kHostId].present = true;
            strncpy(g_players[kHostId].nick, config.nick.c_str(), kNickLength - 1);
            g_localId = kHostId;
            LOG("hosting on port %u as \"%s\", mode %u, place \"%s\", up to %d players", config.port, g_players[kHostId].nick,
                static_cast<unsigned>(config.gameMode), config.place.c_str(), MaxPlayers(config.gameMode));
        }
        else
        {
            g_host = enet_host_create(nullptr, 1, kChannelCount, 0, 0);
            ENetAddress address = {};
            enet_address_set_host(&address, config.address.c_str());
            address.port = config.port;
            g_server = g_host ? enet_host_connect(g_host, &address, kChannelCount, 0) : nullptr;
            if (!g_server)
            {
                LOG("cannot start connecting to %s:%u", config.address.c_str(), config.port);
                return false;
            }
            LOG("connecting to %s:%u as \"%s\"", config.address.c_str(), config.port, config.nick.c_str());
        }

        // From here on only the network thread touches ENet
        std::thread(NetworkThread).detach();
        return true;
    }

    void SetPlace(const char* place, const RideChoice& ride)
    {
        std::lock_guard lock(g_placeMutex);
        g_config.place = place;
        g_ride = ride;
        LOG("our place: \"%s\", car %u, flags %X, district %u", place, ride.car, ride.flags, ride.district);
    }

    bool AskHost(const Config& config, uint32_t timeoutMs, HostInfo& info)
    {
        if (enet_initialize() != 0)
            return false;
        ENetAddress address = {};
        const ENetSocket socket = enet_socket_create(ENET_SOCKET_TYPE_DATAGRAM);
        bool answered = false;
        if (socket != ENET_SOCKET_NULL && enet_address_set_host(&address, config.address.c_str()) == 0)
        {
            address.port = config.port;
            HostQuery query;
            query.token = GetTickCount() ^ (GetCurrentProcessId() << 16);
            query.password = HashOf(config.password.c_str());
            const DWORD start = GetTickCount();
            while (!answered && GetTickCount() - start < timeoutMs)
            {
                ENetBuffer buffer;
                buffer.data = &query;
                buffer.dataLength = sizeof(query);
                enet_socket_send(socket, &address, &buffer, 1);

                enet_uint32 wait = ENET_SOCKET_WAIT_RECEIVE;
                if (enet_socket_wait(socket, &wait, 500) != 0 || !(wait & ENET_SOCKET_WAIT_RECEIVE))
                    continue;
                HostInfo reply;
                buffer.data = &reply;
                buffer.dataLength = sizeof(reply);
                // Nobody listens there (yet): Windows says so at once, as an error of the read
                const int size = enet_socket_receive(socket, nullptr, &buffer, 1);
                answered = size == sizeof(reply) && reply.magic == kInfoMagic && reply.token == query.token;
                if (answered)
                    info = reply;
                else
                    Sleep(200);
            }
        }
        if (socket != ENET_SOCKET_NULL)
            enet_socket_destroy(socket);
        info.place[kMissionLength - 1] = 0;
        info.nick[kNickLength - 1] = 0;
        return answered;
    }

    void Poll()
    {
        std::vector<Inbound> events;
        {
            std::lock_guard lock(g_queueMutex);
            events.swap(g_inbox);
        }

        const DWORD now = GetTickCount();
        for (const Inbound& event : events)
        {
            switch (event.kind)
            {
            case Inbound::Kind::Joined:
                for (const auto& handler : g_joinedHandlers)
                    handler(event.id, event.nick);
                break;
            case Inbound::Kind::Left:
                for (const auto& handler : g_leftHandlers)
                    handler(event.id);
                break;
            case Inbound::Kind::Refused:
                for (const auto& handler : g_refusedHandlers)
                    handler(event.refusal);
                break;
            case Inbound::Kind::Message:
                if (event.bytes[0] == static_cast<uint8_t>(MsgType::Shot) && now - event.at > kShotKeptMs && now >= event.at)
                    break;
                for (const auto& handler : g_handlers[event.bytes[0]])
                    handler(event.bytes.data());
                break;
            }
        }
    }

    void OnPlayerJoined(PlayerJoinedHandler handler)
    {
        g_joinedHandlers.push_back(std::move(handler));
    }

    void OnPlayerLeft(PlayerLeftHandler handler)
    {
        g_leftHandlers.push_back(std::move(handler));
    }

    void OnRefused(RefusedHandler handler)
    {
        g_refusedHandlers.push_back(std::move(handler));
    }

    namespace detail
    {
        void AddHandler(MsgType type, RawHandler handler)
        {
            g_handlers[static_cast<size_t>(type)].push_back(std::move(handler));
        }

        void QueueMessage(const void* data, size_t size)
        {
            const auto* bytes = static_cast<const uint8_t*>(data);
            const Rule& rule = g_rules[bytes[0]];
            uint8_t to = kNoId;  // the host broadcasts, a client always sends to the host
            if (g_config.mode == Mode::Host)
            {
                const uint8_t recipient = rule.delivery == Delivery::ToPlayer ? bytes[rule.toOffset] : kHostId;
                if (recipient >= kMaxPlayers)
                    return;
                if (rule.delivery != Delivery::Broadcast && recipient == kHostId)
                {
                    PushMessage(std::vector<uint8_t>(bytes, bytes + size));  // to ourselves
                    return;
                }
                if (rule.delivery == Delivery::ToPlayer)
                    to = recipient;
            }
            std::lock_guard lock(g_queueMutex);
            g_outbox.push_back({std::vector<uint8_t>(bytes, bytes + size), rule.channel, to});
        }
    }

    Mode GetMode()
    {
        return g_config.mode;
    }

    bool IsActive()
    {
        return g_host && g_localId != kNoId;
    }

    uint8_t LocalId()
    {
        return g_localId;
    }

    GameMode GetGameMode()
    {
        return g_config.mode == Mode::Client ? g_gameMode.load() : g_config.gameMode;
    }

    uint16_t PingOf(uint8_t id)
    {
        return id < kMaxPlayers ? g_ping[id].load() : 0;
    }

    void Kick(uint8_t id)
    {
        if (g_config.mode == Mode::Host && id != kHostId && id < kMaxPlayers)
            g_kicked |= 1u << id;
    }

    const char* LocalNick()
    {
        return g_config.nick.c_str();
    }
}
